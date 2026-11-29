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
