#pragma once

#include "ordinary_body_shadow_v3.h"

/* V4 appends the level-flight marker, current route point, and clip layer.
 * All four lanes after the marker are zero for ordinary ground rows. */
#define MNM_OBS4_MAGIC "MNMOBS04"
#define MNM_OBS4_VERSION 4u
#define MNM_OBS4_ROW 144u
#define MNM_OBS4_AIR 31u
#define MNM_OBS4_ROUTE 32u
#define MNM_OBS4_CLIP_LAYER 35u
