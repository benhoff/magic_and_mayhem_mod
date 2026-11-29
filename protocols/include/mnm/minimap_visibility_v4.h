#pragma once

#include "minimap_composition_v3.h"

/* Composition V4 converts owned signed light samples to minimap visibility.
 * The original terrain-only V1 channel still takes resolved booleans. */
#define MNM_MAP_VISIBILITY_MAGIC "MNMMAP04"
#define MNM_MAP_VISIBILITY_VERSION 4u
enum {
    MNM_MAP_VISIBILITY_BYTES = MNM_MAP_COMPOSITION_BYTES + 4,
    MNM_MAP_FOG_ENABLED = MNM_MAP_COMPOSITION + 1,
    MNM_MAP_CONCEALED_SAMPLE,
    MNM_MAP_HIDDEN_CELLS,
    MNM_MAP_VISIBILITY_HASH,
    MNM_MAP_VISIBLE_CREATURES,
    MNM_MAP_CREATURE_ROW_BOUND = 0x100
};

/* V5 keeps V4 inline requests when the reference serial is zero. For a
 * shared request, the cell area contains packed RGB565 followed by one
 * four-bit paired plane per row-major cell (even cell in the low nibble).
 * Creatures carry a paired plane in place of their inline sample. */
#define MNM_MAP_LIGHT_MAGIC "MNMMAP05"
#define MNM_MAP_LIGHT_VERSION 5u
enum {
    MNM_MAP_LIGHT_SERIAL = MNM_MAP_VISIBILITY_BYTES / 4,
    MNM_MAP_LIGHT_GENERATION,
    MNM_MAP_LIGHT_TICK,
    MNM_MAP_LIGHT_LAYERS,
    MNM_MAP_LIGHT_BYTES = (MNM_MAP_LIGHT_LAYERS + 1) * 4
};
