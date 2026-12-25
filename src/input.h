#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { WAIT, LIGHTS_OFF, LIGHTS_ON, BATTERY, CANCEL } Action;
enum { DEBOUNCE_MS = 18, TAP_GAP_MS = 400, HOLD_LIMIT_MS = 2000 };

typedef struct {
    uint32_t edge, changed;
    bool sample, down;
    unsigned count;
} Taps;

// Start after the first debounced falling edge. A held or stuck button
// must not keep the controller awake or generate extra commands.
Action taps_update(Taps *t, bool pressed, uint32_t now);
unsigned battery_percent(unsigned mv);
