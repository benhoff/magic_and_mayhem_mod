#include "../../protocols/include/mnm/pacer_deadline_v2.h"

enum {
    PACER_DEADLINE_PERIOD_MS = 50,
    PACER_DEADLINE_SPIN_MS = 5,
    PACER_DEADLINE_SHORT_MIN_REMAINING_MS = 15,
    PACER_DEADLINE_SHORT_SLEEP_MS = 4,
    PACER_DEADLINE_POLL_UPDATES = 16
};
typedef struct {
    u32 attempted;
    u32 late_wakes;
    u32 late_entries;
    u32 poll_updates;
    int polling;
    int short_sleep;
} PacerDeadline;

static void pacer_deadline_begin(PacerDeadline *state, int late) {
    state->attempted = 0;
    state->late_entries = ((state->late_entries << 1) | late) & 0xffu;
    /* Repeated late arrivals indicate sustained frame pressure. Give the
     * original poll path a quiet window before trying another timed wait. */
    if (state->late_entries & (state->late_entries - 1))
        state->poll_updates = PACER_DEADLINE_POLL_UPDATES;
    else if (state->poll_updates)
        --state->poll_updates;
}

static int pacer_deadline_allowed(const PacerDeadline *state) {
    return !state->attempted && !state->polling && !state->poll_updates;
}

static u32 pacer_deadline_sleep_ms(u32 tick, u32 previous, u32 period, int short_sleep) {
    const u32 elapsed = tick - previous;
    if (period != PACER_DEADLINE_PERIOD_MS || elapsed >= period)
        return 0;

    const u32 remaining = period - elapsed;
    if (short_sleep)
        return remaining >= PACER_DEADLINE_SHORT_MIN_REMAINING_MS ? PACER_DEADLINE_SHORT_SLEEP_MS : 0;
    return remaining > PACER_DEADLINE_SPIN_MS ? remaining - PACER_DEADLINE_SPIN_MS : 0;
}

static void pacer_deadline_record(u32 *control, u32 target, u32 wake, u32 deadline) {
    const u32 index = __atomic_load_n(control + MNM_PACER_DEADLINE_SLEEPS, __ATOMIC_RELAXED);
    u32 *sample = control + MNM_PACER_DEADLINE_HEADER_WORDS +
        (index % MNM_PACER_DEADLINE_RING) * MNM_PACER_DEADLINE_SAMPLE_WORDS;
    sample[0] = target;
    sample[1] = wake;
    sample[2] = deadline;
    __atomic_store_n(control + MNM_PACER_DEADLINE_SLEEPS, index + 1, __ATOMIC_RELEASE);
}

static u32 pacer_deadline_read(PacerDeadline *state, u32 previous, u32 period, u32 *control) {
    state->attempted = 1;
    const u32 error = GetLastError();
    const u32 tick = precise_clock_read(pacer_original_tick, pacer_precise_tick);
    const u32 delay = pacer_deadline_sleep_ms(tick, previous, period, state->short_sleep);
    if (!delay)
        return tick;

    Sleep(delay);
    SetLastError(error);
    const u32 wake = precise_clock_read(pacer_original_tick, pacer_precise_tick);
    if (control)
        pacer_deadline_record(control, tick + delay, wake, previous + period);

    /* Three late wakes in the last 32 sleeps latch polling for this process.
     * Compare elapsed times to keep the original clock's DWORD wrap semantics. */
    state->late_wakes = (state->late_wakes << 1) | (wake - previous > period);
    u32 late = state->late_wakes;
    late &= late - 1;
    state->polling = (late & (late - 1)) != 0;
    return wake;
}
