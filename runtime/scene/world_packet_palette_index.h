#ifndef MNM_WORLD_PACKET_PALETTE_INDEX_H
#define MNM_WORLD_PACKET_PALETTE_INDEX_H

#include "world_packet_equal.h"

/* Call only for a complete, canonical 512-byte palette. Equal packets have
 * equal keys. A key match still requires exact palette and frame comparison. */
static inline unsigned mnm_world_palette_key(const unsigned char* palette) {
    unsigned key = mnm_world_packet_word(palette);
    key = (key ^ mnm_world_packet_word(palette + 128)) * 16777619u;
    key = (key ^ mnm_world_packet_word(palette + 256)) * 16777619u;
    return (key ^ mnm_world_packet_word(palette + 384)) * 16777619u;
}

static inline unsigned mnm_world_source_bucket(unsigned frame, unsigned key) {
    return (((frame >> 4) ^ key ^ (key >> 16)) * 2654435761u) & 1023u;
}

/* Balance both paths at each of the two sampling rates every eight turns. */
static inline unsigned mnm_world_previous_packet_lookup(unsigned generation) {
    return ((generation >> 2) ^ (generation >> 3) ^ (generation >> 5)) & 1u;
}

#endif
