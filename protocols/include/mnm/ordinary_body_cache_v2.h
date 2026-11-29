#pragma once

/* Little-endian cache for view-zero ordinary creature bodies. One projection
 * table is shared by the family directory. Directory entries contain actor
 * type, first frame and frame count. Frame entries contain size and checksum.
 * Only the three aggregate counters are writable by the observer. */
#define MNM_OBC_MAGIC "MNMOBC02"
#define MNM_OBC_VERSION 2u
#define MNM_OBC_BUILD 0x40209ca7u
#define MNM_OBC_HEADER 40u
#define MNM_OBC_READY 24u
#define MNM_OBC_APPENDED 28u
#define MNM_OBC_FALLBACK 32u
#define MNM_OBC_FAMILIES (MNM_OBC_HEADER+32u*32u*4u)
#define MNM_OBC_FAMILY_BYTES 12u
#define MNM_OBC_MAX_FAMILIES 32u
#define MNM_OBC_MAX_FRAMES 8192u
