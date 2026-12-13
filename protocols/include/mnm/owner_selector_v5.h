#pragma once
#include "owner_selector_v4.h"

/* Closed-channel timing history. Each endpoint writes only its own words.
 * Slot (sequence - 1) % 16. Stamps are low word first, never host pointers. */
#define MNM_SELECTOR_HISTORY 16u
#define MNM_SELECTOR_V5_BYTES 3360u
typedef struct {
    uint32_t sequence, event, start[2]; /* guest QPC */
    uint32_t polls, first, previous, last; /* ticks since start */
    uint32_t acknowledged; /* ticks after reply acquire, plus one. Zero if unavailable. */
    uint32_t worker_sequence; /* committed after the post-publication stamp */
    uint32_t received[2], publishing[2], published[2]; /* CLOCK_MONOTONIC ns */
} MnmSelectorExchange;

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
} MnmOwnerSelectorV5;
#ifdef __cplusplus
static_assert(sizeof(MnmOwnerSelectorV5) == MNM_SELECTOR_V5_BYTES);
#else
_Static_assert(sizeof(MnmOwnerSelectorV5) == MNM_SELECTOR_V5_BYTES, "selector clock channel");
#endif
