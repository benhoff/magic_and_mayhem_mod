#pragma once
#include "owner_selector_v3.h"

/* Little-endian V3 prefix followed by guest-owned diagnostics. Never
 * overwrite the first stop, even when the worker subsequently replies. */
#define MNM_SELECTOR_V4_BYTES 2336u
enum {
    SELECTOR_OK, SELECTOR_LIMIT_REACHED, SELECTOR_START_CLOCK,
    SELECTOR_WAKE_SEEK, SELECTOR_WAKE_WRITE, SELECTOR_WAKE_SHORT,
    SELECTOR_WAIT_CLOCK, SELECTOR_DEADLINE, SELECTOR_STALE_HEADER,
    SELECTOR_REPLY_HEADER, SELECTOR_CHANGED_INPUT, SELECTOR_BATCH_CONTEXT,
    SELECTOR_RANK_CONTEXT, SELECTOR_DRAW_SHAPE, SELECTOR_DRAW_HEADER,
    SELECTOR_RANK_SHAPE, SELECTOR_TRANSITION_SHAPE, SELECTOR_DISAGREEMENT,
    SELECTOR_BATCH_MISSING
};
enum { SELECTOR_BEFORE_SEND, SELECTOR_SENT, SELECTOR_FROM_BATCH };
typedef struct {
    uint32_t samples, peak, total_low, total_high;
} MnmSelectorTiming;
typedef struct {
    uint32_t reason, event, count, slot, sequence, reply, phase;
    uint32_t elapsed, win32_error, drawn;
} MnmSelectorStop;
typedef struct {
    uint32_t magic, version, bytes, ready, request, reply, mode;
    MnmSelectorInput input;
    MnmSelectorResult result;
    uint32_t matched, applied, refused, failed, mismatched;
    uint32_t batched, offers, batch_request;
    MnmSelectorTransition exhausted[MNM_SELECTOR_SLOTS][2];
    uint32_t weighted, draw_requests, ranked;
    uint32_t frequency, deadline;
    MnmSelectorTiming timing[4]; /* event - 1, replies only, counter ticks */
    MnmSelectorStop stop;
    uint32_t local_after_stop;
} MnmOwnerSelectorV4;
#ifdef __cplusplus
static_assert(sizeof(MnmOwnerSelectorV4) == MNM_SELECTOR_V4_BYTES);
#else
_Static_assert(sizeof(MnmOwnerSelectorV4) == MNM_SELECTOR_V4_BYTES, "selector diagnostic channel");
#endif
