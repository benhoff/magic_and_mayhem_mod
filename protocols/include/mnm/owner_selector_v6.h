#pragma once
#include "owner_selector_v5.h"

/* V5 prefix, then a guest mirror and native checkpoint. The winner is
 * an evaluator index or 256 for no in-bank winner. Never a World address. */
#define MNM_SELECTOR_V6_BYTES 3432u
enum { SELECTOR_SWEEP = 5, SELECTOR_OWNERS = 8 };
enum { SWEEP_INVALID, SWEEP_STARTED, SWEEP_RESUMED, SWEEP_IMPORTED,
       SWEEP_CONTINUED, SWEEP_LOCAL };
typedef struct {
    uint32_t owner, best, ties, weight, winner, saved;
} MnmSweepState;
typedef struct {
    uint32_t magic, version, bytes, ready, request, reply, mode;
    MnmSelectorInput input;
    MnmSelectorResult result;
    uint32_t matched, applied, refused, failed, mismatched;
    uint32_t batched, offers, batch_request;
    MnmSelectorTransition exhausted[MNM_SELECTOR_SLOTS][2];
    uint32_t weighted, draw_requests, ranked;
    uint32_t frequency, deadline;
    MnmSelectorTiming timing[4];
    MnmSelectorStop stop;
    uint32_t local_after_stop;
    MnmSelectorExchange history[MNM_SELECTOR_HISTORY];
    MnmSweepState mirror, checkpoint;
    uint32_t disposition;
    uint32_t started, resumed, imported, yielded, finished;
} MnmOwnerSelectorV6;
#ifdef __cplusplus
static_assert(sizeof(MnmOwnerSelectorV6) == MNM_SELECTOR_V6_BYTES);
#else
_Static_assert(sizeof(MnmOwnerSelectorV6) == MNM_SELECTOR_V6_BYTES, "owner sweep channel");
#endif
