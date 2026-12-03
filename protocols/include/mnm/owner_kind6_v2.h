#ifndef MNM_OWNER_KIND6_V2_H
#define MNM_OWNER_KIND6_V2_H

#include "owner_kind6_v1.h"

#define MNM_KIND6_V2_VERSION UINT32_C(2)
#define MNM_KIND6_FRONTIER 4096u

enum { MNM_KIND6_PROPOSE = 0, MNM_KIND6_RESUME_SEARCH = 1 };
#define MNM_KIND6_NO_REGION UINT32_MAX

typedef struct {
    uint32_t region, priority, predecessor, cost, danger;
} MnmKind6SearchRecord;

typedef struct {
    uint32_t priority, region;
} MnmKind6SearchNode;

/* Regions are indices into the request graph. The frontier is in increasing
 * signed priority order, with equal-priority nodes in original insertion order.
 * The record array is in region-index order. */
typedef struct {
    uint32_t reset, best, heuristic, record_count, open_count;
    MnmKind6SearchRecord records[MNM_KIND6_REGIONS];
    MnmKind6SearchNode open[MNM_KIND6_FRONTIER];
} MnmKind6SearchState;

typedef struct {
    uint32_t accepted, expansions, decode_ns, evaluate_ns;
    MnmKind6SearchState state;
} MnmKind6SearchReply;

typedef struct {
    uint32_t magic, version, bytes, ready, request, reply, mode;
    MnmKind6Request input;
    MnmKind6Reply output;
    uint32_t operation, expansions, danger_penalty;
    MnmKind6SearchState search;
    MnmKind6SearchReply resumed;
} MnmKind6ChannelV2;

#define MNM_KIND6_V2_BYTES UINT32_C(1315432)
#ifdef __cplusplus
static_assert(sizeof(MnmKind6ChannelV2) == MNM_KIND6_V2_BYTES);
#else
_Static_assert(sizeof(MnmKind6ChannelV2) == MNM_KIND6_V2_BYTES, "kind-6 v2 channel size");
#endif
#endif
