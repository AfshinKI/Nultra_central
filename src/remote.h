#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    uint32_t magic, phase, error, advertisements, names, peers, target;
    uint32_t attempts, connected, discovered, verified, elapsed, result;
    uint32_t scans, first_count, pending;
#ifdef READ_ONLY_PROBE
    uint32_t adc_raw, battery_mv;
#endif
} Diagnostics;
extern volatile Diagnostics trace;
bool control_lights(bool on);
