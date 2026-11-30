#pragma once
#include "hud_composition_v9.h"

#define MNM_HUD_V10_MAGIC 0x414c434du /* MCLA */
#define MNM_HUD_V10_VERSION 10u
#define MNM_CARD_FILL_WIDTH 400u
#define MNM_CARD_FILL_HEIGHT 100u
#define MNM_CARD_TYPED_MAX 64u
#define MNM_CARD_EDGE_AT MNM_HUD_V9_BYTES
#define MNM_CARD_TYPED_AT (MNM_CARD_EDGE_AT + 9u * 4u)
#define MNM_HUD_COPY_META_AT (MNM_CARD_TYPED_AT + MNM_CARD_TYPED_MAX * MNM_CONTROL_LIMIT_RECORD_BYTES)
#define MNM_HUD_COPY_STATS_AT (MNM_HUD_COPY_META_AT + 24u)
#define MNM_HUD_COPY_CLASSES 6u
#define MNM_HUD_COPY_STATS_WORDS 10u
#define MNM_HUD_COPY_MAX_WIDTH 600u
#define MNM_HUD_COPY_MAX_HEIGHT 192u
#define MNM_HUD_COPY_MAX_WORDS (MNM_HUD_COPY_MAX_WIDTH * MNM_HUD_COPY_MAX_HEIGHT)
#define MNM_HUD_COPY_SOURCE_AT (MNM_HUD_COPY_STATS_AT + 8u * MNM_HUD_COPY_CLASSES * MNM_HUD_COPY_STATS_WORDS)
#define MNM_HUD_COPY_MAX_RUNS 16384u
#define MNM_HUD_COPY_RUNS_AT (MNM_HUD_COPY_SOURCE_AT + 2u * MNM_HUD_COPY_MAX_WORDS)
#define MNM_HUD_V10_BYTES (MNM_HUD_COPY_RUNS_AT + 6u * MNM_HUD_COPY_MAX_RUNS)

enum { MNM_CARD_BACKGROUND_PCX, MNM_CARD_BACKGROUND_FILL };
enum {
    MNM_CARD_BACKGROUND, MNM_CARD_CURSOR_ADVANCE, MNM_CARD_TYPED_COUNT,
    MNM_CARD_TYPED_COMMITS, MNM_CARD_TYPED_COMPARES, MNM_CARD_TYPED_GLYPH_SKIPS,
    MNM_CARD_FILL_COMMITS, MNM_CARD_FILL_COMPARES, MNM_CARD_CURSOR_DIFFERENCES
};

/* Command 6 adds separate typed glyph records after the recipient labels.
 * The worker paints the cursor wash at 21 + the original typed advance.
 * A zeroed extension retains the V7 artwork and empty-message layout. */

enum { MNM_HUD_FINAL_COPY = 9 };
enum { MNM_HUD_COPY_PORTRAIT, MNM_HUD_COPY_SPELLS, MNM_HUD_COPY_CHAT, MNM_HUD_COPY_TOOLTIP,
       MNM_HUD_COPY_LIMIT, MNM_HUD_COPY_AUXILIARY };
enum { MNM_HUD_COPY_WIDTH, MNM_HUD_COPY_HEIGHT, MNM_HUD_COPY_KEYED,
       MNM_HUD_COPY_KEY_LOW, MNM_HUD_COPY_KEY_HIGH, MNM_HUD_COPY_RUN_COUNT };
enum { MNM_HUD_COPY_ATTEMPTS, MNM_HUD_COPY_REQUESTS, MNM_HUD_COPY_COMMITS,
       MNM_HUD_COPY_FALLBACKS, MNM_HUD_COPY_TIMEOUTS, MNM_HUD_COPY_COMPARES,
       MNM_HUD_COPY_WORDS, MNM_HUD_COPY_DIFFERENCES, MNM_HUD_COPY_RUNS, MNM_HUD_COPY_ENQUEUES };

/* Command 9 receives the dimensions and, for keyed copies, the current
 * source rectangle as tight RGB565 words.
 * Reply runs are sorted little-endian triples (row, x, count), indexing
 * those same source words. The guest applies them to the current destination
 * only after validating the complete list. Each class has immediate and
 * deferred counters. Original queue slots and aliases stay process-local. */
