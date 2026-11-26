#include "../../protocols/include/mnm/pacer_deadline_v1.h"

enum { PACER_DEADLINE_PERIOD_MS = 50, PACER_DEADLINE_SPIN_MS = 3 };

static u32 pacer_deadline_sleep_ms(u32 tick, u32 previous, u32 period) {
    const u32 elapsed = tick - previous;
    if (period != PACER_DEADLINE_PERIOD_MS || elapsed >= period - PACER_DEADLINE_SPIN_MS)
        return 0;
    return period - elapsed - PACER_DEADLINE_SPIN_MS;
}

static u32 pacer_deadline_read(u32 previous, u32 period, u32 *counters) {
    const u32 error = GetLastError();
    const u32 tick = precise_clock_read(pacer_original_tick, pacer_precise_tick);
    const u32 delay = pacer_deadline_sleep_ms(tick, previous, period);
    if (!delay)
        return tick;
    __atomic_add_fetch(counters + MNM_PACER_DEADLINE_SLEEPS, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(counters + MNM_PACER_DEADLINE_REQUESTED_MS, delay, __ATOMIC_RELAXED);
    Sleep(delay);
    SetLastError(error);
    return precise_clock_read(pacer_original_tick, pacer_precise_tick);
}
