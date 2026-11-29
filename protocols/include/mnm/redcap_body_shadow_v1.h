#pragma once

/* Little-endian companion to the World terrain diagnostic stream. A body is
 * identified by its World and original insertion ordinal. No game addresses.
 * The header contains size, version, build, World, tick, map generation,
 * view, and body count after the eight-byte magic.
 */
#define MNM_RBS_MAGIC "MNMRBS01"
#define MNM_RBS_VERSION 1u
#define MNM_RBS_BUILD 0x40209ca7u
#define MNM_RBS_HEADER 40u
#define MNM_RBS_ROW 112u
#define MNM_RBS_MAX_BODIES 256u
#define MNM_RBS_TRAILER 8u

/* Row offsets are in words. Coordinates and ANI offsets are signed. */
#define MNM_RBS_ORDINAL 0u
#define MNM_RBS_ACTOR 1u
#define MNM_RBS_CELL 2u
#define MNM_RBS_FINE 5u
#define MNM_RBS_RESIDUAL 8u
#define MNM_RBS_ANCHOR 10u
#define MNM_RBS_LAYER 12u
#define MNM_RBS_SPR_FRAME 13u
#define MNM_RBS_SPR_BOUND 14u
#define MNM_RBS_ANI_OFFSET 15u
#define MNM_RBS_SPR_BYTES 17u
#define MNM_RBS_SPR_CHECKSUM 18u
#define MNM_RBS_PRIORITY 19u
#define MNM_RBS_DRAW 20u
#define MNM_RBS_NATIVE 26u
#define MNM_RBS_PACKED_FLAGS 27u
