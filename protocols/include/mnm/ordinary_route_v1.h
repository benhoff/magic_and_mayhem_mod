#ifndef MNM_ORDINARY_ROUTE_V1_H
#define MNM_ORDINARY_ROUTE_V1_H
/* One owned request/reply. REQUEST, REPLY and READY use release/acquire.
 * The game may overwrite the World only after the matching acknowledgement.
 * The reply is fixed route scratch followed by no original heap pointers. */
enum {
    MNM_OR_MAGIC=0x31524f4d, MNM_OR_VERSION=1, MNM_OR_RESUMED_VERSION=2, MNM_OR_WORDS=32,
    MNM_OR_ROUTE_BYTES=0x20c, MNM_OR_WORLD_CAP=4*1024*1024,
    MNM_OR_WORLD_OFFSET=MNM_OR_WORDS*4+MNM_OR_ROUTE_BYTES,
    MNM_OR_SIZE=MNM_OR_WORLD_OFFSET+MNM_OR_WORLD_CAP, MNM_OR_WAIT_MS=32,
    MNM_OR_MAX_BUDGET=53, MNM_OR_RESUMED_REQUESTS=24, MNM_OR_EVENT_WORDS=32, MNM_OR_EVENT_LIMIT=128
};
enum MnmOrdinaryRouteWord {
    OR_MAGIC, OR_VERSION, OR_SIZE, OR_SLOT, OR_READY,
    OR_REQUEST, OR_REPLY, OR_BYTES, OR_EPOCH, OR_GENERATION, OR_ORDER, OR_SUBMISSION,
    OR_TICK, OR_BUDGET, OR_WORLD_HASH, OR_RESULT, OR_REMAINING, OR_PRIORITY, OR_ROUTE_HASH,
    /* v2 request selectors and original-pointer-free best cell ordinal. */
    OR_INIT, OR_PREVIOUS, OR_BEST_CELL, OR_HEURISTIC
};
enum MnmOrdinaryRouteReply { OR_DECLINED=0, OR_COMPLETE=1, OR_PENDING=2 };
enum MnmOrdinaryRouteEvent {
    OR_OFFERED=1, OR_COPIED, OR_MOVED, OR_FALLBACK,
    OR_MISMATCH, OR_CLOSED, OR_CACHED
};
enum MnmOrdinaryRouteRefusal {
    OR_NO_ROUTE=1, OR_DEADLINE, OR_INVALID_REPLY, OR_STALE, OR_EXPECT_CACHE, OR_CACHE_DISAGREES
};
#endif
