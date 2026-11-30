#pragma once
#include "hud_composition_v8.h"

#define MNM_HUD_V9_MAGIC 0x394c434du /* MCL9 */
#define MNM_HUD_V9_VERSION 9u
#define MNM_DISPLAY_FADE_WIDTH 800u
#define MNM_DISPLAY_FADE_HEIGHT 600u
#define MNM_DISPLAY_FADE_WORDS (MNM_DISPLAY_FADE_WIDTH * MNM_DISPLAY_FADE_HEIGHT)
#define MNM_DISPLAY_FADE_STATS_AT MNM_HUD_V8_BYTES
#define MNM_DISPLAY_FADE_DATA_AT (MNM_DISPLAY_FADE_STATS_AT + 8u * 4u)
#define MNM_HUD_V9_BYTES (MNM_DISPLAY_FADE_DATA_AT + 2u * MNM_DISPLAY_FADE_WORDS)

enum { MNM_HUD_DISPLAY_FADE = 8 };
enum { MNM_FADE_SNAPSHOT, MNM_FADE_COMMIT, MNM_FADE_COMPARE };
enum {
 MNM_FADE_ATTEMPTS, MNM_FADE_REQUESTS, MNM_FADE_COMMITS, MNM_FADE_FALLBACKS,
 MNM_FADE_TIMEOUTS, MNM_FADE_COMPARES, MNM_FADE_COMPARED_WORDS, MNM_FADE_DIFFERENCES
};

/* The guest copies the current, tightly packed RGB565 display before setting
 * REQUEST. The worker transforms the same staging words before replying.
 * Only the original lock owner may copy the completed reply to the display. */
