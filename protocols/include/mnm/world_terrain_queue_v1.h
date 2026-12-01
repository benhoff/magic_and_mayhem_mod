#pragma once
#include "world_terrain_snapshot_v1.h"

/* One owner publishes a complete pre-sort World. Its request is the snapshot
 * prefix, post-traversal flags8, normalized pre-sort rows, then 16-byte tags
 * (slot, cell, frame, caller markers) and the usual World/extent trailer.
 * For a host-derived layout request the tag count is zero, and a separate
 * committed MNMWTL01 layout immediately follows the snapshot trailer.
 * The separate reply area contains only a permutation of submission slots.
 * A cancelled working request keeps its lease until the worker releases it. */
#define MNM_WQ_MAGIC "MNMWQT01"
#define MNM_WQ_WIRE "MNM_LIVE_TERRAIN_QUEUE_CHANNEL"
#define MNM_WQ_DATA 128u
#define MNM_WQ_REPLY_DATA (MNM_WQ_DATA+MNM_WT_MAX_RECORD)
#define MNM_WQ_BYTES (MNM_WQ_REPLY_DATA+4u*MNM_WT_MAX_QUEUE)
#define MNM_WQ_TAG 16u

#define MNM_WQ_STATE 12u
#define MNM_WQ_READY 16u
#define MNM_WQ_MODE 20u
#define MNM_WQ_TURN 24u
#define MNM_WQ_REQUEST_BYTES 28u
#define MNM_WQ_ART 32u
#define MNM_WQ_MOUSE_X 36u
#define MNM_WQ_MOUSE_Y 40u
#define MNM_WQ_GENERATION 44u
#define MNM_WQ_COMMIT 48u
#define MNM_WQ_COUNT 52u
#define MNM_WQ_REQUESTS 56u
#define MNM_WQ_MATCHED 60u
#define MNM_WQ_BYPASSED 64u
#define MNM_WQ_REFUSED 68u
#define MNM_WQ_TIMED_OUT 72u
#define MNM_WQ_MISMATCHED 76u
#define MNM_WQ_WAIT_MS 80u
#define MNM_WQ_TRAFFIC 84u
#define MNM_WQ_CPU_100NS 88u
#define MNM_WQ_UNAVAILABLE 92u
#define MNM_WQ_OBSERVED_MAP 96u
#define MNM_WQ_OBSERVED 100u
#define MNM_WQ_OBSERVATION_FAILED 104u
#define MNM_WQ_LAYOUT_BYTES 108u

#define MNM_WQ_IDLE 0u
#define MNM_WQ_REQUEST 1u
#define MNM_WQ_WORKING 2u
#define MNM_WQ_REPLY 3u
#define MNM_WQ_CANCELLED 4u
#define MNM_WQ_SHADOW 1u
#define MNM_WQ_SORT 2u
#define MNM_WQ_WAIT_LIMIT 50u
