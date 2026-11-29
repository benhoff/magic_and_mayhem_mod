#pragma once

#include "ordinary_body_shadow_v2.h"

/* Preserve the V2 lanes. Append the original footprint width and the low
 * three bits of the facing used by the view-zero wide-body depth rule. */
#define MNM_OBS3_MAGIC "MNMOBS03"
#define MNM_OBS3_VERSION 3u
#define MNM_OBS3_ROW 124u
#define MNM_OBS3_WIDTH 29u
#define MNM_OBS3_FACING 30u
