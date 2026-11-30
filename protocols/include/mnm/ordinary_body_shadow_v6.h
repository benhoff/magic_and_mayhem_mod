#pragma once

#include "ordinary_body_shadow_v5.h"

/* V6 records route motion and clip height for every observed family, and
 * the animation view for every two-cell body. The V5 wire offsets are unchanged. */
#define MNM_OBS6_MAGIC "MNMOBS06"
#define MNM_OBS6_VERSION 6u
#define MNM_OBS6_ROW MNM_OBS5_ROW
