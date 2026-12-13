#ifndef __ASSEMBLER__
/* Interpose only at the worker boundary of the two isolated i386 fixtures.
 * Emit complete requests and PE32 reference replies before the JSON summary. */
#include "../protocols/include/mnm/owner_selector_v6.h"
#define MNM_SELECTOR_GUEST 1
static MnmSweepState selector_mirror;
static int selector_owns_sweep(void) { return 1; }
static void selector_exchange(const MnmSelectorInput* input, MnmSelectorResult* reply) {
    struct { MnmSelectorInput input; MnmSelectorResult result; } row = {*input, *reply};
    /* BEGIN has no candidate. Preserve the normalized chooser snapshot in
     * its unused offer fields for stateful replay of the same 100-byte rows. */
    if (input->event == SELECTOR_BEGIN) {
        row.input.score = selector_mirror.winner;
        row.input.bias = selector_mirror.owner;
        row.input.best = selector_mirror.best;
        row.input.ties = selector_mirror.ties;
        row.input.weight = selector_mirror.weight;
    }
    unsigned written;
    __asm__ volatile("int $0x80" : "=a"(written)
                     : "0"(4), "b"(1), "c"(&row), "d"(sizeof row) : "memory");
    if (written != sizeof row)
        __builtin_trap();
}
#endif
