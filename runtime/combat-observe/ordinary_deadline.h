#ifndef MNM_ORDINARY_DEADLINE_H
#define MNM_ORDINARY_DEADLINE_H

typedef struct {
    unsigned last_missed_order;
    unsigned missed_orders;
} MnmOrdinaryDeadlines;

/* The caller has already validated the nonzero accepted-order serial.
 * Repeating a miss on that order exhausts its retry without counting a
 * second failed order. */
static inline unsigned mnm_ordinary_deadline_miss(MnmOrdinaryDeadlines* state, unsigned order) {
    if (state->last_missed_order == order)
        return 0;
    state->last_missed_order = order;
    return ++state->missed_orders;
}

static inline void mnm_ordinary_deadline_progress(MnmOrdinaryDeadlines* state) {
    *state = (MnmOrdinaryDeadlines){0};
}

#endif
