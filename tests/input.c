#include "input.h"
#include <assert.h>
#include <stdio.h>

static Taps first(uint32_t start)
{
    return (Taps){.down=true,.sample=true,.count=1,.changed=start};
}

static Action gesture(unsigned count, unsigned gap, uint32_t start)
{
    Taps t = first(start);
    Action a = WAIT;
    for (unsigned ms = 0; ms < 4000 && a == WAIT; ms++) {
        unsigned period = 80 + gap;
        bool down = ms / period < count && ms % period < 80;
        if (ms == 82 || ms == 84) down = true; // release bounce
        a = taps_update(&t, down, start + ms);
    }
    return a;
}

int main(void)
{
    for (unsigned gap = 40; gap <= TAP_GAP_MS; gap += 10) {
        assert(gesture(1, gap, 0) == LIGHTS_OFF);
        assert(gesture(2, gap, 0) == LIGHTS_ON);
        assert(gesture(3, gap, UINT32_MAX - 100) == CANCEL);
        assert(gesture(4, gap, 0) == CANCEL);
    }
    assert(gesture(2, 500, 0) == LIGHTS_OFF);
    Taps t = first(0);
    assert(taps_update(&t, true, HOLD_LIMIT_MS - 1) == WAIT);
    assert(taps_update(&t, true, HOLD_LIMIT_MS) == BATTERY);
    t = first(UINT32_MAX - 1000);
    assert(taps_update(&t, true, HOLD_LIMIT_MS - 1001) == BATTERY);
    t = first(0);
    assert(taps_update(&t, false, 80) == WAIT);
    assert(taps_update(&t, false, 100) == WAIT);
    assert(taps_update(&t, true, 180) == WAIT);
    assert(taps_update(&t, true, 200) == WAIT);
    assert(taps_update(&t, true, 200 + HOLD_LIMIT_MS) == CANCEL);
    t = first(0);
    assert(taps_update(&t, false, 60) == WAIT);
    assert(taps_update(&t, false, 80) == WAIT);
    assert(taps_update(&t, true, 100) == WAIT);
    assert(taps_update(&t, false, 110) == WAIT);
    assert(taps_update(&t, false, 480) == LIGHTS_OFF);
    assert(battery_percent(600)==0 && battery_percent(1100)==10);
    assert(battery_percent(1175)==25 && battery_percent(1280)==50);
    assert(battery_percent(1400)==75 && battery_percent(1500)==90);
    assert(battery_percent(1600)==99 && battery_percent(1650)==100);
    for (unsigned mv=1; mv<=3600; ++mv)
        assert(battery_percent(mv)>=battery_percent(mv-1) && battery_percent(mv)<=100);
    puts("Tap, debounce, hold, tick rollover and AA battery checks passed");
}
