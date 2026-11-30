#pragma once
#include "hud_composition_v7.h"

#define MNM_HUD_V8_MAGIC 0x384c434du /* MCL8 */
#define MNM_HUD_V8_VERSION 8u
#define MNM_COMBAT_EXTRA_AT MNM_HUD_V7_BYTES
#define MNM_COMBAT_BADGE_STATS_AT (MNM_COMBAT_EXTRA_AT + 4u)
#define MNM_COMBAT_MANA_STATS_AT (MNM_COMBAT_BADGE_STATS_AT + 16u)
#define MNM_COMBAT_MANA_PALETTES_AT (MNM_COMBAT_MANA_STATS_AT + 56u)
#define MNM_COMBAT_MANA_PALETTE_BYTES 512u
#define MNM_COMBAT_MANA_BANDS 3u
#define MNM_COMBAT_EXTRA_FRAMES_AT (MNM_COMBAT_MANA_PALETTES_AT + MNM_COMBAT_MANA_PALETTE_BYTES * MNM_COMBAT_MANA_BANDS)
#define MNM_COMBAT_EXTRA_FRAME_BYTES 1024u
#define MNM_COMBAT_EXTRA_FRAME_RECORD (16u + MNM_COMBAT_EXTRA_FRAME_BYTES)
#define MNM_COMBAT_BADGE_MAX 10u
#define MNM_COMBAT_MANA_MAX 128u
#define MNM_HUD_V8_BYTES (MNM_COMBAT_EXTRA_FRAMES_AT + MNM_COMBAT_MANA_MAX * MNM_COMBAT_EXTRA_FRAME_RECORD)

enum { MNM_HUD_PORTRAIT_MANA = 7 };
enum { MNM_COMBAT_BADGE_PLANS, MNM_COMBAT_BADGE_COMMITS, MNM_COMBAT_BADGE_COMPARES,
       MNM_COMBAT_BADGE_SKIPPED_DIGITS };

/* The extension starts with an ordered extra-frame count. For a spell slot,
 * these frames follow the V6 artwork. For command 7 they contain all changed
 * mana fragments in original band order. Both use the V6 sparse patch reply.
 * Each record has the V6 length and signed X/Y followed by a selector and
 * RLE bytes. Selector zero is direct RGB565. A mana selector in 1..3 uses
 * the matching copied 256-word RGB565 band palette. */
