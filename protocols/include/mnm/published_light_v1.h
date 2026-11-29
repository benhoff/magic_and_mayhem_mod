#pragma once

#include "terrain_handoff_v1.h"

/* One session-local, little-endian publication. An odd serial marks a write
 * in progress. Readers check the even serial before and after using the
 * samples. Each successful publication owns all paired-layer bytes. */
#define MNM_PL_MAGIC "MNMLIT01"
#define MNM_PL_HEADER 64u
#define MNM_PL_BYTES (MNM_PL_HEADER + MNM_TH_MAX_XY * MNM_TH_MAX_XY * ((MNM_TH_MAX_Z + 1u) / 2u))

enum MnmPublishedLightWord {
    MNM_PL_SIZE = 2, MNM_PL_SERIAL, MNM_PL_GENERATION, MNM_PL_TICK,
    MNM_PL_WIDTH, MNM_PL_HEIGHT, MNM_PL_LAYERS,
    MNM_PL_CONSUMERS, MNM_PL_PUBLICATIONS, MNM_PL_WORLD_USES, MNM_PL_MINIMAP_USES,
    MNM_PL_SHARED_USES, MNM_PL_WORLD_BYTES_SAVED, MNM_PL_MINIMAP_BYTES_SAVED
};

enum { MNM_PL_WORLD = 1, MNM_PL_MINIMAP = 2 };
