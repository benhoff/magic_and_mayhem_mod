#pragma once

#include "ordinary_body_shadow_v4.h"

/* V5 uses the V4 marker for the producer's route-motion branch.
 * Flyer details describe the original actor before the draw was appended.
 * The animation view is used only by the original two-cell visual service. */
#define MNM_OBS5_MAGIC "MNMOBS05"
#define MNM_OBS5_VERSION 5u
#define MNM_OBS5_ROW 164u
#define MNM_OBS5_ROUTE_MOTION MNM_OBS4_AIR
#define MNM_OBS5_AIRBORNE 36u
#define MNM_OBS5_BEHAVIOR 37u
#define MNM_OBS5_ACTION 38u
#define MNM_OBS5_HEIGHT_DELTA 39u
#define MNM_OBS5_ART_VIEW 40u
#define MNM_OBS5_CAPTURE_FRAMES 16u
