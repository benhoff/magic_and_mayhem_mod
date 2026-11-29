#pragma once
#include "world_terrain_sources_v2.h"

/* Optional suffix of the nonce-paired terrain source mapping. The planner
 * publishes one turn before replying to PE32. The renderer consumes that
 * turn before acknowledging the World, while the original owner is waiting. */
#define MNM_TD_MAGIC "MNMWTD01"
#define MNM_TD_OFFSET MNM_TS_BYTES
#define MNM_TD_TURN 8u
#define MNM_TD_COUNT 12u
#define MNM_TD_ROWS 16u
#define MNM_TD_MAX_ROWS 12000u
#define MNM_TD_ROW_BYTES 12u /* canonical source handle, native X, native Y */
#define MNM_TD_BYTES (MNM_TD_OFFSET+MNM_TD_ROWS+MNM_TD_MAX_ROWS*MNM_TD_ROW_BYTES)

/* Compact live V3 packet extensions. The context has no sequence number.
 * After its header it gives the plan turn, canvas/extent, clip, and a common
 * translation from plan coordinates to the raster caller's coordinates.
 * A placement carries its raster sequence and one-based plan ordinal. */
#define MNM_TD_CONTEXT 0x3143544du
#define MNM_TD_CONTEXT_BYTES 56u
#define MNM_TD_PLACEMENT 0x3150544du
#define MNM_TD_PLACEMENT_BYTES 16u
