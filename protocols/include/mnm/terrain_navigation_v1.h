#pragma once

/* Immutable native terrain projection, published by file replacement before
 * acknowledging the corresponding terrain ring record. Little-endian words.
 * Cell words carry definition, flags8 and structural flags10 (bits 2..15).
 * Catalog words carry classification_94 and support bit 3 of flags_b0.
 * Cells use canonical layer/row/column order. Occupancy stays in the route
 * request. A release removes the projection before acknowledging the ring. */
enum {
    MNM_TNV_MAGIC = 0x31564e54u,
    MNM_TNV_HEADER_WORDS = 8,
    MNM_TNV_CELL_WORDS = 2,
    MNM_TNV_CATALOG_WORDS = 2,
    MNM_TNV_LINKS = 0x3f00u,
    MNM_TNV_STRUCTURAL = 0xfffcu,
    MNM_TNV_SUPPORT = 8u
};
enum MnmTerrainNavigationWord {
    TNV_MAGIC, TNV_SEQUENCE, TNV_GENERATION, TNV_REVISION,
    TNV_WIDTH, TNV_HEIGHT, TNV_LAYERS, TNV_DEFINITIONS
};
#define MNM_TNV_FILE "navigation.bin"
