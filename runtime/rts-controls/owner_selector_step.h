#pragma once
#include "../../protocols/include/mnm/owner_selector_v1.h"

static void task_checked_step(const MnmSelectorInput* input, MnmSelectorResult* result) {
#ifdef MNM_SELECTOR_GUEST
    selector_exchange(input, result);
#else
    (void)input;
    (void)result;
#endif
}

/* No effects occur until the caller consumes the result. On a native
 * refusal or fault, calculate this step locally without a second request. */
static MnmSelectorResult task_transition_step(const MnmSelectorInput* input) {
#ifdef MNM_SELECTOR_NATIVE_TRANSITIONS
    const int native = selector_wire && selector_mode == SELECTOR_TRANSITIONS;
    if (native) {
        MnmSelectorResult result;
        if (selector_exchange(input, &result))
            return result;
    }
#else
    const int native = 0;
#endif
    const int starting = input->event == SELECTOR_BEGIN;
    const u32 debit = input->reset && input->root;
    const int yield = (!starting || debit) && (int)(input->budget - debit) <= 0;
    const u32 slot = input->slot + (!starting && !yield);
    MnmSelectorResult out = {
        yield ? SELECTOR_YIELD : slot == input->count ? SELECTOR_FINISH : SELECTOR_VISIT,
        slot, slot < input->count && (input->reset || (!starting && !yield)), debit,
        0, 0, 0, 0, 0, 0
    };
    if (!native)
        task_checked_step(input, &out);
    return out;
}
