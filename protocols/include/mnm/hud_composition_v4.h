#pragma once

#include "hud_composition_v3.h"

/* V4 keeps both older reply offsets and appends a bounded glyph list for
 * one tooltip. The game publishes the atlas and list before the request. */
#define MNM_HUD_V4_MAGIC 0x344c434du /* MCL4 */
#define MNM_HUD_V4_VERSION 4u
#define MNM_HUD_TEXT_GLYPHS 128u
#define MNM_HUD_TEXT_META_AT MNM_HUD_COMPOSE_BYTES
#define MNM_HUD_TEXT_GLYPHS_AT (MNM_HUD_TEXT_META_AT + 32u)
#define MNM_HUD_V4_BYTES (MNM_HUD_TEXT_GLYPHS_AT + MNM_HUD_TEXT_GLYPHS * MNM_CONTROL_LIMIT_RECORD_BYTES)

enum { MNM_HUD_TOOLTIP_TEXT = 2 };
enum {
    MNM_HUD_TEXT_COUNT, MNM_HUD_TEXT_PLANS, MNM_HUD_TEXT_COMMITS,
    MNM_HUD_TEXT_REFERENCE_GLYPHS, MNM_HUD_TEXT_COMPARISONS,
    MNM_HUD_TEXT_COMPARED_WORDS, MNM_HUD_TEXT_DIFFERENCES, MNM_HUD_TEXT_REFUSED
};
