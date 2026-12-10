#pragma once

#include "ordinary_body_cache_v2.h"

/* The host requests the guarded pre-pack body path with V3. The fourth
 * observer counter, reserved in V2, counts actual pre-pack insertions. */
#define MNM_OBC3_MAGIC "MNMOBC03"
#define MNM_OBC3_VERSION 3u
#define MNM_OBC3_EARLY_APPENDED 36u
