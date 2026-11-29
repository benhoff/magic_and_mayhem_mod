#ifndef MNM_ORDINARY_ROUTE_V1_H
#define MNM_ORDINARY_ROUTE_V1_H
/* One owned request/reply. REQUEST, REPLY and READY use release/acquire.
 * The game may overwrite the World only after the matching acknowledgement.
 * The reply is fixed route scratch followed by no original heap pointers. */
enum {
    MNM_OR_MAGIC=0x31524f4d, MNM_OR_VERSION=1, MNM_OR_RESUMED_VERSION=2,
    MNM_OR_AUTOMATIC_VERSION=3, MNM_OR_AUTOMATIC_SLOT=256, MNM_OR_WORDS=32,
    MNM_OR_ROUTE_BYTES=0x20c, MNM_OR_WORLD_CAP=4*1024*1024,
    MNM_OR_WORLD_OFFSET=MNM_OR_WORDS*4+MNM_OR_ROUTE_BYTES,
    MNM_OR_SIZE=MNM_OR_WORLD_OFFSET+MNM_OR_WORLD_CAP, MNM_OR_WAIT_MS=32,
    MNM_OR_MAX_BUDGET=53, MNM_OR_RESUMED_REQUESTS=24, MNM_OR_EVENT_WORDS=32, MNM_OR_EVENT_LIMIT=128,
    MNM_OR_AUTOMATIC_US=5000, MNM_OR_MISS_LIMIT=2
};
enum MnmOrdinaryRouteWord {
    OR_MAGIC, OR_VERSION, OR_SIZE, OR_SLOT, OR_READY,
    OR_REQUEST, OR_REPLY, OR_BYTES, OR_EPOCH, OR_GENERATION, OR_ORDER, OR_SUBMISSION,
    OR_TICK, OR_BUDGET, OR_WORLD_HASH, OR_RESULT, OR_REMAINING, OR_PRIORITY, OR_ROUTE_HASH,
    /* v2 request selectors and original-pointer-free best cell ordinal. */
    OR_INIT, OR_PREVIOUS, OR_BEST_CELL, OR_HEURISTIC,
    /* v3 selects an actor per request. Timings are running totals. Game timings
     * are QPC ticks, worker time is microseconds. Telemetry never owns gameplay. */
    OR_ACTOR, OR_GAME_STATUS, OR_GAME_CLOCK, OR_CAPTURE_TICKS, OR_WAIT_TICKS,
    OR_CHECK_TICKS, OR_WORKER_US, OR_DELIVERIES, OR_MISSES
};
/* Optional PE32 timing at the end of the automatic channel. Request length
 * excludes this area. COUNT publishes up to 64 immutable eight-word samples
 * with one release store each. All durations use OR_GAME_CLOCK ticks. */
enum {
    MNM_OR_CAPTURE_TIMING_MAGIC=0x3154434f, MNM_OR_CAPTURE_TIMING_LIMIT=64,
    MNM_OR_CAPTURE_TIMING_WORDS=8, MNM_OR_CAPTURE_TIMING_HEADER=2,
    MNM_OR_CAPTURE_TIMING_OFFSET=MNM_OR_SIZE-4*(MNM_OR_CAPTURE_TIMING_HEADER+
                                MNM_OR_CAPTURE_TIMING_LIMIT*MNM_OR_CAPTURE_TIMING_WORDS)
};
enum MnmOrdinaryCaptureTimingWord {
    OCT_ORDER, OCT_BYTES, OCT_TOTAL, OCT_CELLS, OCT_CATALOG, OCT_CHECKSUM, OCT_OTHER, OCT_MISSED
};
enum MnmOrdinaryRouteStatus { OR_MAPPED=1, OR_INSTALLED=2, OR_RETIRED=4 };
enum MnmOrdinaryRouteReply { OR_DECLINED=0, OR_COMPLETE=1, OR_PENDING=2 };
enum MnmOrdinaryRouteEvent {
    OR_OFFERED=1, OR_COPIED, OR_MOVED, OR_FALLBACK,
    OR_MISMATCH, OR_CLOSED, OR_CACHED
};
enum MnmOrdinaryRouteRefusal {
    OR_NO_ROUTE=1, OR_DEADLINE, OR_INVALID_REPLY, OR_STALE, OR_EXPECT_CACHE, OR_CACHE_DISAGREES
};
#endif
