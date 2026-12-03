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

/* The planner publishes one table shared by both consumers. The compatibility
 * owner checks the identity and uses the original arguments for its row writes.
 * The raster owner uses the same plan ordinal for source and placement. */
#define MNM_TD_PLAN_MAGIC "MNMWTD02"
#define MNM_TD_PLAN_ROW_BYTES 32u
#define MNM_TD_PLAN_BYTES (MNM_TD_OFFSET+MNM_TD_ROWS+MNM_TD_MAX_ROWS*MNM_TD_PLAN_ROW_BYTES)
#define MNM_TD_PLAN_CELL 12u
#define MNM_TD_PLAN_FRAME 16u
#define MNM_TD_PLAN_KEY 20u
#define MNM_TD_PLAN_STYLE 24u
// For shade -127 the secondary handle is clipped. For shaded blue cells it
// is a native source with the World-entry tint. The primary handle is retained.
#define MNM_TD_PLAN_CLIPPED 28u

/* The assembled variant adds two one-based ordinal tables to the V2 plan.
 * The worker commits both tables with the same release-stamped plan turn. */
#define MNM_TD_ASSEMBLED_MAGIC "MNMWTD03"
#define MNM_TD_ORDER (MNM_TD_ROWS+MNM_TD_MAX_ROWS*MNM_TD_PLAN_ROW_BYTES)
#define MNM_TD_RANK (MNM_TD_ORDER+MNM_TD_MAX_ROWS*4u)
#define MNM_TD_ASSEMBLED_BYTES (MNM_TD_OFFSET+MNM_TD_RANK+MNM_TD_MAX_ROWS*4u)
/* V4 forwards the admitted host's mixed order to the resident decoder.
 * Both sides release-stamp their tables with the existing plan turn.
 * PE32 maps body ordinal to its one-based compatibility slot. The worker
 * maps mixed slot to body ordinal (zero for rows without a plan draw). */
#define MNM_TD_FORWARD_MAGIC "MNMWTD04"
#define MNM_TF_OFFSET MNM_TD_ASSEMBLED_BYTES
#define MNM_TF_GUEST_TURN 0u
#define MNM_TF_GUEST_ROWS 4u
#define MNM_TF_HOST_TURN 8u
#define MNM_TF_HOST_ROWS 12u
#define MNM_TF_GUEST_SLOTS 16u
#define MNM_TF_HOST_ORDER (MNM_TF_GUEST_SLOTS+MNM_TD_MAX_ROWS*4u)
#define MNM_TD_FORWARD_BYTES (MNM_TF_OFFSET+MNM_TF_HOST_ORDER+MNM_TD_MAX_ROWS*4u)

#define MNM_TD_PLAN_BLUE_REFRESH MNM_TD_PLAN_CLIPPED
#define MNM_TD_BLACK_SHADE 0xff81u
#define MNM_TD_BLACK_STYLE 0xffffff81u


/* Compact live V3 packet extensions. The context has no sequence number.
 * After its header it gives the plan turn, canvas/extent, clip, and a common
 * translation from plan coordinates to the raster caller's coordinates.
 * A placement carries its raster sequence and one-based plan ordinal. */
#define MNM_TD_CONTEXT 0x3143544du
#define MNM_TD_CONTEXT_BYTES 56u
#define MNM_TD_PLACEMENT 0x3150544du
#define MNM_TD_CLIPPED_PLACEMENT 0x31505443u
#define MNM_TD_BLUE_PLACEMENT 0x31505442u
#define MNM_TD_PLACEMENT_BYTES 16u

/* A run replaces at least two ordinary placements at this exact operation
 * position: size, first logical sequence, type, first plan rank, count. */
#define MNM_TD_RUN 0x3152544du
#define MNM_TD_RUN_BYTES 20u


/* Ordinary draws from the pinned compatibility splice carry the ordinal
 * in the low 16 bits. Consecutive ranks use the usual run extent. */
#define MNM_TD_SHORT_TAG 0x4d540000u
#define MNM_TD_SHORT_MASK 0xffff0000u
#define MNM_TD_SHORT_BYTES 12u
#define MNM_TD_SHORT_RUN 0x3252544du
