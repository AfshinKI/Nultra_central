#include "vote.h"
#include <string.h>

// Original v1.5.0 legacy ADV_IND. Require both the advertised state and
// the matching ST board/firmware marker with the advertiser's own address.
void observe(Vote *v, uint8_t type, const uint8_t addr[6], const uint8_t *data, size_t len)
{
    static const uint8_t signature[] = {0x30,0,2,0x8d,0x83,0,0,0};
    bool matched = false;
    int state = -1;
    if (type > 1 || len > 31) return;
    while (len) {
        unsigned n = *data++;
        if (!n || n > --len) return;
        if (data[0] == 0x09 && n == 11 && !memcmp(data + 1, "Nultra", 6)) {
            if (data[7] != '0' && data[7] != '1') return;
            unsigned battery = 0;
            for (int i = 8; i <= 10; i++) {
                if (data[i] < '0' || data[i] > '9') return;
                battery = battery * 10 + data[i] - '0';
            }
            if (battery > 100) return;
            state = data[7] - '0';
        }
        if (data[0] == 0xff && n == 15 && !memcmp(data + 1, signature, sizeof signature)) {
            for (int i = 0; i < 6; i++)
                if (data[9+i] != addr[5-i]) return;
            matched = true;
        }
        data += n;
        len -= n;
    }
    if (!matched || state < 0) return;
    for (int i = 0; i < v->count; i++) {
        Peer *p = &v->peers[i];
        if (p->type == type && !memcmp(p->address, addr, 6)) {
            p->seen = true;
            p->on = state;
            return;
        }
    }
    if (v->count == MAX_PEERS) {
        v->overflow = true;
        return;
    }
    Peer *p = &v->peers[v->count++];
    memcpy(p->address, addr, 6);
    p->type = type;
    p->seen = true;
    p->on = state;
}

static bool pending(const Vote *v, const Peer *p)
{
    return v->read_only ? !p->verified : p->on != v->target;
}

// Called at most once per peer per pass. Neither another advertisement
// nor a rescan resets the per-address attempt count.
bool start_attempt(const Vote *v, Peer *p)
{
    if (v->overflow || !pending(v, p) || p->attempts >= MAX_ATTEMPTS) return false;
    p->attempts++;
    return true;
}

void confirm(Vote *v, Peer *p)
{
    p->verified = true;
    // A later advertisement supersedes even a successful GATT read.
    if (!v->read_only) p->on = v->target;
}

bool complete(const Vote *v)
{
    if (!v->count || v->overflow) return false;
    for (int i = 0; i < v->count; i++)
        if (!v->peers[i].seen || pending(v, &v->peers[i])) return false;
    return true;
}

void find_handles(Handles *h, const uint8_t *pairs, size_t len, unsigned stride)
{
    // ATT characteristic declarations: declaration handle, properties,
    // value handle and little-endian 128-bit UUID.
    static const uint8_t relay[] = {0x19,0xed,0x82,0xae,0xed,0x21,0x4c,0x9d,
                                    0x41,0x45,0x22,0x8e,0x41,0xfe,0,0};
    static const uint8_t password[] = {0x19,0xed,0x82,0xae,0xed,0x21,0x4c,0x9d,
                                       0x41,0x45,0x22,0x8e,0x45,0xfe,0,0};
    if (stride != 21 || len % stride) return;
    for (; len; len -= stride, pairs += stride) {
        uint16_t handle = pairs[3] | ((uint16_t)pairs[4] << 8);
        if ((pairs[2] & 0x0a) == 0x0a && !memcmp(pairs+5, relay, 16)) h->relay = handle;
        if ((pairs[2] & 0x08) && !memcmp(pairs+5, password, 16)) h->password = handle;
    }
}
