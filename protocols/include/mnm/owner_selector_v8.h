#pragma once
#include "owner_selector_v7.h"
#include "owner_kind6_v2.h"

/* V7 prefix followed by typed previous-task filter inputs, dedicated kind-6
 * deadline/timing diagnostics and search-continuation state/reply payloads.
 * No host or guest pointer crosses the channel. */
enum {
    SELECTOR_KIND6_PROPOSAL = 5,
    SELECTOR_KIND6_SEARCH = 6,
};
enum {
    SELECTOR_FILTERED = 6,
    SELECTOR_SEARCH = 7,
};
enum {
    MNM_KIND6_SEARCH_DANGER = 1,
    MNM_KIND6_SEARCH_YIELD_ONLY = 2,
};
typedef struct {
    uint32_t active;
    uint32_t weighted;
    uint32_t value;
    uint32_t improvement;
    uint32_t progress_known;
    uint32_t allow_positive;
} MnmPreviousFilter;

#define MNM_SELECTOR_V8_BYTES 1318928u
typedef struct {
    MnmOwnerSelectorV7 v7;
    MnmPreviousFilter previous;
    uint32_t kind6_deadline;
    MnmSelectorTiming kind6_timing[2]; /* 0: proposal, 1: search */
    uint32_t filtered;
    uint32_t search_request, search_expansions, search_flags;
    uint32_t initial_applied, resumed_applied, search_declined;
    MnmKind6SearchState search;
    MnmKind6SearchReply resumed;
} MnmOwnerSelectorV8;
#ifdef __cplusplus
static_assert(sizeof(MnmOwnerSelectorV8) == MNM_SELECTOR_V8_BYTES);
#else
_Static_assert(sizeof(MnmOwnerSelectorV8) == MNM_SELECTOR_V8_BYTES, "expanded kind-6 sweep channel");
#endif
