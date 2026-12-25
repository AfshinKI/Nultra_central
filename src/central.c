// STM32WB05 stack configuration adapted from ST's BLE_Peripheral_Lite app_ble.c.
// Copyright (c) 2024 STMicroelectronics. All rights reserved.
// Subject to the license accompanying the original ST component.
#include "main.h"
#include "ble.h"
#include "gap_profile.h"
#include "gatt_profile.h"
#include "nvm_db.h"
#include "blenvm.h"
#include "pka_manager.h"
#include "remote.h"
#include "vote.h"
#ifndef READ_ONLY_PROBE
#include "password.h"
#endif

enum {
    SCAN_MS = 2600, RESCAN_MS = 1600, MAX_SCANS = MAX_ATTEMPTS + 2,
    CONNECT_MS = 1500, GATT_MS = 1600, CLOSE_MS = 1400,
    ACTION_MS = 29000, INVALID = 0xffff, CID = BLE_GATT_UNENHANCED_ATT_L2CAP_CID
};
enum Phase { INIT=2, SCAN, STOP_SCAN, CONNECT, DISCOVER, PASSWORD, WRITE, READ, CLOSE, DONE };
static uint32_t pool[(BLE_DYN_ALLOC_SIZE + 3) / 4];
static Vote vote;
static Handles handles;
static uint32_t start;
static uint16_t link = INVALID;
static uint8_t read_value;
static bool scanning, connecting, procedure, success;
static Peer *current;

void HAL_RADIO_TxRxCallback(uint32_t flags) { BLE_STACK_RadioHandler(flags); }

static bool accepted(tBleStatus status)
{
    if (status) trace.error = (trace.phase << 16) | status;
    return status == BLE_STATUS_SUCCESS;
}

static bool init_ble(void)
{
    BLENVM_Init();
    if (PKAMGR_Init() == PKAMGR_ERROR) return false;
    BLE_STACK_InitTypeDef BLE_STACK_InitParams = {
        .BLEStartRamAddress = (uint8_t*)pool,
        .TotalBufferSize = BLE_DYN_ALLOC_SIZE,
        .NumAttrRecords = CFG_BLE_NUM_GATT_ATTRIBUTES,
        .MaxNumOfClientProcs = CFG_BLE_NUM_OF_CONCURRENT_GATT_CLIENT_PROC,
        .NumOfRadioTasks = CFG_BLE_NUM_RADIO_TASKS,
        .NumOfEATTChannels = CFG_BLE_NUM_EATT_CHANNELS,
        .NumBlockCount = CFG_BLE_MBLOCKS_COUNT,
        .ATT_MTU = CFG_BLE_ATT_MTU_MAX,
        .MaxConnEventLength = CFG_BLE_CONN_EVENT_LENGTH_MAX,
        .SleepClockAccuracy = CFG_BLE_SLEEP_CLOCK_ACCURACY,
        .NumOfAdvDataSet = CFG_BLE_NUM_ADV_SETS,
        .NumOfSubeventsPAwR = CFG_BLE_NUM_PAWR_SUBEVENTS,
        .MaxPAwRSubeventDataCount = CFG_BLE_PAWR_SUBEVENT_DATA_COUNT_MAX,
        .NumOfAuxScanSlots = CFG_BLE_NUM_AUX_SCAN_SLOTS,
        .FilterAcceptListSizeLog2 = CFG_BLE_FILTER_ACCEPT_LIST_SIZE_LOG2,
        .L2CAP_MPS = CFG_BLE_COC_MPS_MAX,
        .L2CAP_NumChannels = CFG_BLE_COC_NBR_MAX,
        .NumOfSyncSlots = CFG_BLE_NUM_SYNC_SLOTS,
        .CTE_MaxNumAntennaIDs = CFG_BLE_NUM_CTE_ANTENNA_IDS_MAX,
        .CTE_MaxNumIQSamples = CFG_BLE_NUM_CTE_IQ_SAMPLES_MAX,
        .NumOfSyncBIG = CFG_BLE_NUM_SYNC_BIG_MAX,
        .NumOfBrcBIG = CFG_BLE_NUM_BRC_BIG_MAX,
        .NumOfSyncBIS = CFG_BLE_NUM_SYNC_BIS_MAX,
        .NumOfBrcBIS = CFG_BLE_NUM_BRC_BIS_MAX,
        .NumOfCIG = CFG_BLE_NUM_CIG_MAX,
        .NumOfCIS = CFG_BLE_NUM_CIS_MAX,
        .isr0_fifo_size = CFG_BLE_ISR0_FIFO_SIZE,
        .isr1_fifo_size = CFG_BLE_ISR1_FIFO_SIZE,
        .user_fifo_size = CFG_BLE_USER_FIFO_SIZE
    };
    uint16_t changed, name, appearance, preferred;
    return accepted(BLE_STACK_Init(&BLE_STACK_InitParams)) &&
           accepted(aci_hal_set_tx_power_level(1, 31 /* WB05 high-power PA, +8 dBm */)) &&
           accepted(aci_gatt_srv_profile_init(GATT_INIT_SERVICE_CHANGED_BIT, &changed)) &&
           accepted(aci_gap_init(0, HCI_ADDR_STATIC_RANDOM_ADDR)) &&
           accepted(aci_gap_profile_init(GAP_CENTRAL_ROLE | GAP_OBSERVER_ROLE, 0,
                                         &name, &appearance, &preferred)) &&
           accepted(aci_gap_set_scan_configuration(0, 0, LE_1M_PHY_BIT, 0, 48, 48));
}

static void connected(uint8_t status, uint16_t handle, uint8_t type, const uint8_t *addr)
{
    connecting = false;
    if (!accepted(status)) return;
    link = handle;
    success = current && current->type == type && !memcmp(current->address, addr, 6);
    if (success) trace.connected++;
}

static void le_event(const hci_le_meta_event *evt)
{
    const void *data = evt->data;
    switch (evt->subevent) {
    case HCI_LE_ADVERTISING_REPORT_SUBEVT_CODE: {
        const hci_le_advertising_report_event_rp0 *e = data;
        const packed_Advertising_Report_t *r = &e->Advertising_Report;
        if (!scanning || !e->Num_Reports || r->Event_Type != 0) break;
        trace.advertisements++;
        if (r->Data_Length >= 11 && !memcmp(r->Data_RSSI+5, "Nultra", 6)) trace.names++;
        observe(&vote, r->Address_Type, r->Address, r->Data_RSSI, r->Data_Length);
        break;
    }
    case HCI_LE_CONNECTION_COMPLETE_SUBEVT_CODE: {
        const hci_le_connection_complete_event_rp0 *e = data;
        connected(e->Status, e->Connection_Handle, e->Peer_Address_Type, e->Peer_Address);
        break;
    }
    case HCI_LE_ENHANCED_CONNECTION_COMPLETE_SUBEVT_CODE: {
        const hci_le_enhanced_connection_complete_event_rp0 *e = data;
        connected(e->Status, e->Connection_Handle, e->Peer_Address_Type, e->Peer_Address);
        break;
    }
    }
}

static void vendor_event(const aci_blecore_event *evt)
{
    const void *data = evt->data;
    switch (evt->ecode) {
    case ACI_GAP_PROC_COMPLETE_VSEVT_CODE: {
        const aci_gap_proc_complete_event_rp0 *e = data;
        if (e->Procedure_Code == GAP_OBSERVATION_PROC) scanning = false;
        if (e->Procedure_Code == GAP_DIRECT_CONNECTION_ESTABLISHMENT_PROC &&
            (trace.phase == CLOSE || e->Status)) connecting = false;
        break;
    }
    case ACI_ATT_CLT_READ_BY_TYPE_RESP_VSEVT_CODE: {
        const aci_att_clt_read_by_type_resp_event_rp0 *e = data;
        if (procedure && link == e->Connection_Handle && trace.phase == DISCOVER &&
            e->Data_Length <= sizeof e->Handle_Value_Pair_Data)
            find_handles(&handles, e->Handle_Value_Pair_Data, e->Data_Length,
                         e->Handle_Value_Pair_Length);
        break;
    }
    case ACI_ATT_CLT_READ_RESP_VSEVT_CODE: {
        const aci_att_clt_read_resp_event_rp0 *e = data;
        if (procedure && link == e->Connection_Handle && trace.phase == READ &&
            e->Event_Data_Length == 1) read_value = e->Attribute_Value[0];
        break;
    }
    case ACI_GATT_CLT_PROC_COMPLETE_VSEVT_CODE: {
        const aci_gatt_clt_proc_complete_event_rp0 *e = data;
        if (procedure && link == e->Connection_Handle && e->CID == CID) {
            procedure = false;
            success = accepted(e->Error_Code);
        }
        break;
    }
    }
}

void BLEEVT_App_Notification(const hci_pckt *packet)
{
    const hci_event_pckt *e = (const void *)packet->data;
    const void *data = e->data;
    if (packet->type == HCI_EVENT_EXT_PKT_TYPE)
        data = ((const hci_event_ext_pckt *)e)->data;
    else if (packet->type != HCI_EVENT_PKT_TYPE) return;

    if (e->evt == HCI_LE_META_EVT_CODE) le_event(data);
    if (e->evt == HCI_VENDOR_EVT_CODE) vendor_event(data);
    if (e->evt == HCI_DISCONNECTION_COMPLETE_EVT_CODE) {
        const hci_disconnection_complete_event_rp0 *d = data;
        if (link == d->Connection_Handle) {
            if (trace.phase != CLOSE) trace.error = (trace.phase << 16) | d->Reason;
            link = INVALID;
            procedure = success = false;
        }
    }
}

// All callbacks run from BLE_STACK_Tick. Start new procedures only after
// returning from the callback. The same wake budget covers every wait.
static bool budget(void) { return HAL_GetTick() - start < ACTION_MS; }

static void tick(void)
{
    HAL_RADIO_TIMER_Tick();
    BLE_STACK_Tick();
    NVMDB_Tick();
    if (BLE_STACK_SleepCheck() != POWER_SAVE_LEVEL_RUNNING) __WFI();
}

static bool wait_until_clear(const bool *busy, unsigned ms)
{
    uint32_t then = HAL_GetTick();
    while (*busy && budget() && HAL_GetTick() - then < ms) tick();
    if (*busy) trace.error = (trace.phase << 16) | 0x100;
    return !*busy;
}

static bool scan(unsigned duration)
{
    trace.phase = SCAN;
    for (unsigned i = 0; i < vote.count; i++) vote.peers[i].seen = false;
    scanning = true;
    if (!accepted(aci_gap_start_procedure(GAP_OBSERVATION_PROC, LE_1M_PHY_BIT, 0, 0)))
        return false;
    uint32_t then = HAL_GetTick();
    while (scanning && budget() && HAL_GetTick() - then < duration) tick();
    trace.phase = STOP_SCAN;
    if (!scanning || !accepted(aci_gap_terminate_proc(GAP_OBSERVATION_PROC)) ||
        !wait_until_clear(&scanning, CLOSE_MS)) return false;
    trace.peers = vote.count;
    if (++trace.scans == 1) trace.first_count = vote.count;
    return !vote.overflow && budget();
}

static bool gatt(tBleStatus status)
{
    if (!accepted(status)) return false;
    procedure = true;
    success = false;
    return wait_until_clear(&procedure, GATT_MS) && success && link != INVALID && budget();
}

static bool attempt(void)
{
    trace.phase = CONNECT;
    trace.attempts++;
    success = false;
    // Change the connection interval on retries instead of repeating
    // the same timing on a link that failed to establish (HCI 0x3e).
    static const uint8_t intervals[][2] = {{20,24}, {24,32}, {12,16}, {32,40}};
    _Static_assert(sizeof intervals / sizeof intervals[0] == MAX_ATTEMPTS, "retry timing");
    const uint8_t *interval = intervals[current->attempts - 1]; // units of 1.25 ms
    if (!accepted(aci_gap_set_connection_configuration(LE_1M_PHY_BIT, interval[0],
                                                        interval[1], 0, 120, 0, 8))) return false;
    if (!accepted(aci_gap_create_connection(LE_1M_PHY_BIT, current->type, current->address)))
        return false;
    connecting = true;
    if (!wait_until_clear(&connecting, CONNECT_MS) || !success || link == INVALID) return false;

    trace.phase = DISCOVER;
    // Negotiate a larger ATT MTU so the switch can report several
    // characteristic declarations per response. Fall back on retries.
    if (current->attempts == 1 && !gatt(aci_gatt_clt_exchange_config(link))) return false;
    handles = (Handles){0};
    if (!gatt(aci_gatt_clt_disc_all_char_of_service(link, CID, 1, 0xffff)) ||
        !handles.relay || !handles.password || handles.relay == handles.password) return false;
    trace.discovered++;
#ifndef READ_ONLY_PROBE
    trace.phase = PASSWORD;
    if (!gatt(aci_gatt_clt_write(link, CID, handles.password, sizeof command_key, command_key)))
        return false;
    trace.phase = WRITE;
    if (!gatt(aci_gatt_clt_write(link, CID, handles.relay, 1, &vote.target))) return false;
#endif
    // The original switch accepts a GATT write even for a wrong password.
    // Check its reported state before counting a successful operation.
    trace.phase = READ;
    read_value = 0xff;
    if (!gatt(aci_gatt_clt_read(link, CID, handles.relay))) return false;
#ifdef READ_ONLY_PROBE
    return read_value == current->on;
#else
    return read_value == vote.target;
#endif
}

static bool close_link(void)
{
    trace.phase = CLOSE;
    if (connecting) {
        for (unsigned i = 0; i < 2 && connecting && budget(); i++) {
            accepted(aci_gap_terminate_proc(GAP_DIRECT_CONNECTION_ESTABLISHMENT_PROC));
            wait_until_clear(&connecting, CLOSE_MS);
        }
        if (connecting) return false;
    }
    // A missed close event previously aborted the whole group immediately.
    // Give the stack time to release the old link before attempting another.
    for (unsigned i = 0; i < 2 && link != INVALID && budget(); i++) {
        accepted(aci_gap_terminate(link, 0x13));
        uint32_t then = HAL_GetTick();
        while (link != INVALID && budget() && HAL_GetTick() - then < CLOSE_MS) tick();
    }
    return link == INVALID;
}

static bool run_passes(void)
{
    if (!init_ble()) return false;
    for (unsigned pass = 0; pass < MAX_SCANS && budget(); pass++) {
        uint8_t previous = vote.count;
        if (!scan(pass ? RESCAN_MS : SCAN_MS)) return false;

        // Require a separate scan with no new addresses and no outstanding
        // work. A later conflicting advertisement makes a peer pending again.
        if (pass && previous == vote.count && complete(&vote)) return true;

        // New arrivals get a first attempt ahead of all retries. Each peer
        // gets at most one turn between scans, including the very last pass.
        for (unsigned n = 0; n < vote.count && budget(); n++) {
            current = &vote.peers[(previous + n) % vote.count];
            if (!start_attempt(&vote, current)) continue;
            if (attempt()) {
                confirm(&vote, current);
                trace.verified++;
            }
            if (!close_link()) return false;
        }
    }
    // If the deadline prevents a final check, signal incomplete.
    return false;
}

bool control_lights(bool on)
{
    start = HAL_GetTick();
    trace.phase = INIT;
    trace.target = vote.target = on;
#ifdef READ_ONLY_PROBE
    vote.read_only = true;
#endif
    bool ok = run_passes();
    trace.elapsed = HAL_GetTick() - start;
    for (unsigned i = 0; i < vote.count; i++) {
        const Peer *p = &vote.peers[i];
        if (!p->seen || (vote.read_only ? !p->verified : p->on != vote.target)) trace.pending++;
    }
    if (ok) trace.phase = DONE;
    return ok;
}
