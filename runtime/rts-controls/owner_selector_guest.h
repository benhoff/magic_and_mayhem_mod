#pragma once
#include "../../protocols/include/mnm/owner_selector_v2.h"
#include "summon_worker_guest.h"

#define MNM_SELECTOR_GUEST 1
#define MNM_SELECTOR_NATIVE_TRANSITIONS 1
static MnmOwnerSelectorV2* selector_wire;
static HANDLE selector_wake;
static u32 selector_deadline, selector_thread, selector_mode, selector_stopped;
static u32 selector_sequence, selector_batch, selector_count, selector_slot;

static void selector_close(void) {
    if (selector_wire)
        UnmapViewOfFile(selector_wire);
    if (selector_wake)
        CloseHandle(selector_wake);
    selector_wire = 0;
    selector_wake = 0;
    selector_thread = selector_stopped = selector_sequence = selector_batch = 0;
}

static void selector_open(void) {
    selector_wire = summon_worker_open("MNM_OWNER_SELECTOR_CHANNEL", MNM_SELECTOR_MAGIC,
                                       2, MNM_SELECTOR_V2_BYTES, &selector_wake, &selector_deadline);
    if (!selector_wire)
        return;
    selector_mode = selector_wire->mode;
    if (selector_mode < SELECTOR_SHADOW || selector_mode > SELECTOR_TRANSITIONS)
        selector_close();
}

static int selector_equal(const void* a, const void* b, u32 size) {
    const u8* x = a;
    const u8* y = b;
    for (u32 i = 0; i < size; ++i)
        if (x[i] != y[i])
            return 0;
    return 1;
}

static int selector_valid(const MnmOwnerSelectorV2* wire, u32 sequence) {
    return wire->magic == MNM_SELECTOR_MAGIC && wire->version == 2 &&
           wire->bytes == sizeof(*wire) && wire->mode == selector_mode &&
           wire->ready == 1 && wire->request == sequence && wire->reply == sequence;
}

/* Validate the shape of the chosen transition before using it as an
 * evaluator index. Only the worker decides whether the grant permits
 * progress. No local budget calculation or reference result is required. */
static int selector_safe_transition(const MnmSelectorInput* in, const MnmSelectorResult* out) {
    if (in->count > MNM_SELECTOR_SLOTS || in->slot > in->count ||
        in->reset > 1 || in->root > 1 || out->slot > in->count ||
        out->score || out->best || out->ties || out->weight || out->consume || out->save)
        return 0;
    if (out->action != SELECTOR_VISIT && out->action != SELECTOR_YIELD &&
        out->action != SELECTOR_FINISH)
        return 0;
    if ((out->action == SELECTOR_VISIT && out->slot == in->count) ||
        (out->action == SELECTOR_FINISH && out->slot != in->count))
        return 0;
    if (in->event == SELECTOR_BEGIN)
        return out->slot == (in->reset ? 0 : in->slot) &&
               out->debit == (in->reset && in->root) &&
               out->prepare == (in->reset && in->count) &&
               (out->action != SELECTOR_YIELD || out->debit);
    return in->event == SELECTOR_EXHAUSTED && !in->reset && in->slot < in->count &&
           !out->debit && out->slot == in->slot + (out->action != SELECTOR_YIELD) &&
           out->prepare == (out->action == SELECTOR_VISIT);
}

/* Return true only after committing a worker decision. The caller can then
 * skip the local transition. Never repeat a callback or consume entropy. */
static int selector_exchange(const MnmSelectorInput* input, MnmSelectorResult* decision) {
    MnmOwnerSelectorV2* wire = selector_wire;
    if (!wire)
        return 0;
    int applied = 0;
    const int native = selector_mode == SELECTOR_TRANSITIONS && input->event != SELECTOR_OFFER;
    const u32 error = GetLastError();
    const u32 thread = GetCurrentThreadId();
    __sync_bool_compare_and_swap(&selector_thread, 0, thread);
    if (__atomic_load_n(&selector_thread, __ATOMIC_RELAXED) != thread || selector_stopped)
        goto done;

    MnmSelectorResult reply = {0};
    if (!selector_valid(wire, selector_sequence))
        goto failed;
    if (input->event == SELECTOR_BEGIN)
        selector_batch = 0;
    if (input->event == SELECTOR_EXHAUSTED && selector_batch) {
        if (wire->batch_request != selector_batch || input->count != selector_count ||
            input->slot != selector_slot || input->slot >= MNM_SELECTOR_SLOTS ||
            input->reset || input->root > 1)
            goto failed;
        const u32 positive = input->budget != 0 && input->budget <= 0x7fffffffu;
        const MnmSelectorTransition next = wire->exhausted[input->slot][positive];
        reply.action = next.action;
        reply.slot = next.slot;
        reply.prepare = next.prepare;
        ++wire->batched;
    } else {
        u32 clock[2];
        if (selector_sequence >= MNM_SELECTOR_LIMIT || !QueryPerformanceCounter(clock))
            goto failed;
        const u32 next = ++selector_sequence;
        copy(&wire->input, input, sizeof(*input));
        wire->result.action = 0;
        if (input->event == SELECTOR_OFFER)
            ++wire->offers;
        if (summon_worker_exchange(selector_wake, selector_deadline,
                &wire->request, &wire->reply, next, clock[0]) != SUMMON_WORKER_REPLIED ||
            !selector_valid(wire, next) || !selector_equal(input, &wire->input, sizeof(*input)))
            goto failed;
        copy(&reply, &wire->result, sizeof(reply));
        if (!reply.action) {
            ++wire->refused;
            goto done;
        }
    }
    if (native) {
        if (!selector_safe_transition(input, &reply))
            goto failed;
    } else if (!selector_equal(&reply, decision, sizeof(reply))) {
        ++wire->mismatched;
        selector_stopped = 1;
        goto done;
    }
    if (input->event != SELECTOR_OFFER) {
        if (reply.action != SELECTOR_VISIT) {
            selector_batch = 0;
        } else {
            if (input->event == SELECTOR_BEGIN) {
                if (wire->batch_request != selector_sequence || input->count > MNM_SELECTOR_SLOTS)
                    goto failed;
                selector_batch = selector_sequence;
                selector_count = input->count;
            }
            selector_slot = reply.slot;
        }
    }
    if (selector_mode != SELECTOR_SHADOW) {
        copy(decision, &reply, sizeof(reply));
        ++wire->applied;
        applied = 1;
    } else {
        ++wire->matched;
    }
    goto done;
failed:
    selector_stopped = 1;
    ++wire->failed;
done:
    SetLastError(error);
    return applied;
}
