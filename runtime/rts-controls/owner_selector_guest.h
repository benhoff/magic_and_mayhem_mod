#pragma once
#include "../../protocols/include/mnm/owner_selector_v1.h"
#include "summon_worker_guest.h"

#define MNM_SELECTOR_GUEST 1
static MnmOwnerSelectorV1* selector_wire;
static HANDLE selector_wake;
static u32 selector_deadline, selector_thread, selector_mode, selector_stopped;

static void selector_close(void) {
    if (selector_wire)
        UnmapViewOfFile(selector_wire);
    if (selector_wake)
        CloseHandle(selector_wake);
    selector_wire = 0;
    selector_wake = 0;
}

static void selector_open(void) {
    selector_wire = summon_worker_open("MNM_OWNER_SELECTOR_CHANNEL", MNM_SELECTOR_MAGIC,
                                       1, MNM_SELECTOR_BYTES, &selector_wake, &selector_deadline);
    if (!selector_wire)
        return;
    selector_mode = selector_wire->mode;
    if (selector_mode != 1 && selector_mode != 2)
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

/* The local decision is already available on every failure path. Never
 * restart a slice, repeat a callback or request a second random word. */
static void selector_exchange(const MnmSelectorInput* input, MnmSelectorResult* decision) {
    if (!selector_wire)
        return;
    const u32 error = GetLastError();
    const u32 thread = GetCurrentThreadId();
    __sync_bool_compare_and_swap(&selector_thread, 0, thread);
    if (__atomic_load_n(&selector_thread, __ATOMIC_RELAXED) != thread || selector_stopped) {
        SetLastError(error);
        return;
    }
    MnmOwnerSelectorV1* wire = selector_wire;
    const u32 next = wire->request + 1;
    u32 clock[2];
    if (!next || next > MNM_SELECTOR_LIMIT || wire->reply != next - 1 ||
        !QueryPerformanceCounter(clock)) {
        selector_stopped = 1;
    } else {
        copy(&wire->input, input, sizeof(*input));
        wire->result.action = 0;
        const int status = summon_worker_exchange(selector_wake, selector_deadline,
            &wire->request, &wire->reply, next, clock[0]);
        MnmSelectorResult reply;
        if (status != SUMMON_WORKER_REPLIED) {
            selector_stopped = 1;
            ++wire->failed;
        } else {
            copy(&reply, &wire->result, sizeof(reply));
            if (wire->magic != MNM_SELECTOR_MAGIC || wire->version != 1 ||
                wire->bytes != sizeof(*wire) || wire->mode != selector_mode ||
                wire->request != next || wire->ready != 1 ||
                !selector_equal(input, &wire->input, sizeof(*input))) {
                selector_stopped = 1;
                ++wire->failed;
            } else if (!reply.action) {
                ++wire->refused;
            } else if (!selector_equal(&reply, decision, sizeof(reply))) {
                selector_stopped = 1;
                ++wire->mismatched;
            } else if (selector_mode == 2) {
                copy(decision, &reply, sizeof(reply));
                ++wire->applied;
            } else {
                ++wire->matched;
            }
        }
    }
    SetLastError(error);
}
