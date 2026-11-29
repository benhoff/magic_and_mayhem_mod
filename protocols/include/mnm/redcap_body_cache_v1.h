#pragma once

/* Little-endian host-prepared data for the ordinary view-zero body appender.
 * Projection entries are signed 16-bit X/Y, indexed by 32*x+y. Frame entries
 * are size and normalized checksum. Only the three counters can change.
 */
#define MNM_RBC_MAGIC "MNMRBC01"
#define MNM_RBC_VERSION 1u
#define MNM_RBC_BUILD 0x40209ca7u
#define MNM_RBC_HEADER 40u
#define MNM_RBC_READY 24u
#define MNM_RBC_APPENDED 28u
#define MNM_RBC_FALLBACK 32u
#define MNM_RBC_PROJECTION (32u*32u*4u)
#define MNM_RBC_MAX_FRAMES 8192u
#define MNM_RBC_FRAME_START (MNM_RBC_HEADER+MNM_RBC_PROJECTION)
