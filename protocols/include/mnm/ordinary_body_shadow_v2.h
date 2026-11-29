#pragma once

#include "redcap_body_shadow_v1.h"

/* The V1 draw and pose lanes retain their offsets. V2 adds the original
 * creature type so observers can identify the frame catalog for each row. */
#define MNM_OBS_MAGIC "MNMOBS02"
#define MNM_OBS_VERSION 2u
#define MNM_OBS_ROW 116u
#define MNM_OBS_FAMILY 28u
