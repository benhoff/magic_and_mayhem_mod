#pragma once

#include "world_terrain_snapshot_v1.h"

/* An alternative request payload on the existing synchronous plan channel.
 * The revision is the acknowledged terrain-ring sequence in this session.
 * The generation occupies the otherwise reserved snapshot word. Payload:
 * published paired-layer light, one LE flags8/flags10 pair per cell, then
 * ordered cell ordinal/definition pairs for differences from the cache.
 * Live flags are required even when geometry has not changed: original
 * traversal can update them between two frames in the same map revision. */
#define MNM_WPR_MAGIC "MNMWTR01"
#define MNM_WPR_GENERATION MNM_WT_RESERVED0
#define MNM_WPR_FLAG_BYTES 4u
#define MNM_WPR_OVERRIDES MNM_WT_RESERVED
#define MNM_WPR_OVERRIDE_BYTES 8u
#define MNM_WPR_MAX_OVERRIDES 4096u

/* Opt-in compare metadata in previously unused plan-channel header words. */
#define MNM_WPR_TICK 56u
#define MNM_WPR_ARM 60u
#define MNM_WPR_FULL 0u
#define MNM_WPR_CACHED 1u
#define MNM_WPR_FULL_FALLBACK 2u

/* V2 uses a four-byte publication serial in place of inline light. The
 * enclosing plan header supplies the original World tick for both versions. */
#define MNM_WPR_LIGHT_MAGIC "MNMWTR02"
#define MNM_WPR_LIGHT_SERIAL MNM_WT_HEADER
#define MNM_WPR_LIGHT_REFERENCE_BYTES 4u

/* V3 replaces the dense flag array with sorted unique records containing a
 * cell ordinal and its two live flag words. Unlisted cells inherit the exact
 * acknowledged map revision. A zero light length carries the four-byte
 * publication serial. The definition list still follows the flags. */
#define MNM_WPR_SPARSE_MAGIC "MNMWTR03"
#define MNM_WPR_SPARSE_VERSION 2u
#define MNM_WPR_SPARSE_FLAG_COUNT MNM_WT_QUEUE_COUNT
#define MNM_WPR_SPARSE_FLAG_BYTES 8u
