#pragma once
#include "hud_composition_v10.h"

#define MNM_HUD_V11_MAGIC 0x424c434du /* MCLB */
#define MNM_HUD_V11_VERSION 11u
#define MNM_HUD_PROGRESS_WIDTH 598u
#define MNM_HUD_PROGRESS_HEIGHT 36u
#define MNM_HUD_PROGRESS_STATS_AT MNM_HUD_V10_BYTES
#define MNM_HUD_FADE_LAYOUT_AT (MNM_HUD_PROGRESS_STATS_AT + 12u * MNM_HUD_COPY_STATS_WORDS)
#define MNM_HUD_V11_BYTES (MNM_HUD_FADE_LAYOUT_AT + 8u)

enum {
    MNM_HUD_PROGRESS_MERGE = 2 * MNM_HUD_COPY_CLASSES + 1,
    MNM_HUD_PROGRESS_DEFERRED_MERGE,
    MNM_HUD_PROGRESS_DISPLAY
};

/* The loading strip reuses command 9 for opaque rectangular copies.
 * Three separate ten-word counters follow the existing copy replies. */

/* Command 8 stages a physical word count and a Boolean RGB555 selector. */
