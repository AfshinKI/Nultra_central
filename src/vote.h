#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { MAX_PEERS = 32, MAX_ATTEMPTS = 4 };

typedef struct {
    uint8_t address[6], type, on, attempts;
    bool verified, seen;
} Peer;

typedef struct {
    Peer peers[MAX_PEERS];
    uint8_t count, target;
    bool overflow, read_only;
} Vote;

void observe(Vote *v, uint8_t type, const uint8_t addr[6], const uint8_t *data, size_t len);
bool start_attempt(const Vote *v, Peer *p);
void confirm(Vote *v, Peer *p);
bool complete(const Vote *v);

typedef struct { uint16_t relay, password; } Handles;
void find_handles(Handles *h, const uint8_t *pairs, size_t len, unsigned stride);
