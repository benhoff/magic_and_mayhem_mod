#pragma once

#include "world_terrain_plan_v1.h"
#include "world_terrain_layout_v1.h"

/* Optional reply in the existing leased plan mapping. The V1 bit in
 * MNM_WPR_ARM of the cached plan requests this section. The normal plan commit
 * publishes both sections. All cells and frames are asset ordinals. */
#define MNM_WPV_REQUEST_V1 (1u<<31)
#define MNM_WPV_VISIT_BYTES 36u
#define MNM_WPV_ROW_BYTES 28u
#define MNM_WPV_HEADER 16u
#define MNM_WPV_OFFSET (MNM_WP_BYTES-MNM_WPV_HEADER-MNM_WL_MAX_VISITS*MNM_WPV_VISIT_BYTES-MNM_WT_MAX_QUEUE*MNM_WPV_ROW_BYTES)
#define MNM_WPV_VISITS (MNM_WPV_OFFSET+MNM_WPV_HEADER)
#define MNM_WPV_ROWS (MNM_WPV_VISITS+MNM_WL_MAX_VISITS*MNM_WPV_VISIT_BYTES)
#define MNM_WPV_SIZE 4u
#define MNM_WPV_ROW_COUNT 8u
#define MNM_WPV_CONCEALED 1u
#define MNM_WPV_PLAYER_BLOCKED 2u
#define MNM_WPV_LIVE_LINK_GATE 4u /* Resolve the player gate using live cell links. */
#define MNM_WPV_NO_PICK_FRAME 0xffffffffu
