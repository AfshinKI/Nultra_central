#include "input.h"

Action taps_update(Taps *t, bool pressed, uint32_t now)
{
    if (pressed != t->sample) {
        t->sample = pressed;
        t->edge = now;
    }
    if (pressed != t->down && now - t->edge >= DEBOUNCE_MS) {
        t->down = pressed;
        t->changed = now;
        if (pressed && ++t->count > 2) return CANCEL;
    }
    if (t->down) {
        if (now - t->changed < HOLD_LIMIT_MS) return WAIT;
        // A standalone hold shows the battery immediately. The board
        // resets afterwards and waits for release before it can rearm.
        return t->count == 1 ? BATTERY : CANCEL;
    }
    // Count a new press starting just inside the gap even if its debounce
    // finishes after the gap. No off/on action before the last release.
    if (now - t->changed < TAP_GAP_MS ||
        (pressed && t->edge - t->changed < TAP_GAP_MS)) return WAIT;
    switch (t->count) {
    case 1: return LIGHTS_OFF;
    case 2: return LIGHTS_ON;
    default: return CANCEL;
    }
}

unsigned battery_percent(unsigned mv)
{
    // Original AA discharge curve, in millivolts.
    static const uint16_t voltage[] = {650, 1100, 1200, 1300, 1400, 1500, 1600, 1650};
    static const uint8_t charge[] = {0, 10, 30, 55, 75, 90, 99, 100};
    if (mv <= voltage[0]) return 0;
    for (unsigned i = 1; i < sizeof charge; i++) {
        if (mv <= voltage[i])
            return charge[i-1] + (mv - voltage[i-1]) * (charge[i] - charge[i-1]) /
                                  (voltage[i] - voltage[i-1]);
    }
    return 100;
}
