#ifndef __ASSEMBLER__
/* Interpose only at the worker boundary of the two isolated i386 fixtures.
 * Emit complete requests and PE32 reference replies before the JSON summary. */
#include "../protocols/include/mnm/owner_selector_v1.h"
#define MNM_SELECTOR_GUEST 1
static void selector_exchange(const MnmSelectorInput* input, MnmSelectorResult* reply) {
    const struct { MnmSelectorInput input; MnmSelectorResult result; } row = {*input, *reply};
    unsigned written;
    __asm__ volatile("int $0x80" : "=a"(written)
                     : "0"(4), "b"(1), "c"(&row), "d"(sizeof row) : "memory");
    if (written != sizeof row)
        __builtin_trap();
}
#endif
