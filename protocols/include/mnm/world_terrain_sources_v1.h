#pragma once

/* Session-local source IDs are byte offsets into an append-only native
 * catalog. Entries are immutable below USED. The planning exchange owns
 * SETTINGS and ROWS until the corresponding plan reply is acquired. */
#define MNM_TS_MAGIC "MNMWTS01"
#define MNM_TS_FILE "sources.bin"
#define MNM_TS_WIRE "MNM_NATIVE_TERRAIN_SOURCE_CHANNEL"
#define MNM_TS_READY 12u
#define MNM_TS_USED 16u
#define MNM_TS_REQUEST 20u
#define MNM_TS_REPLY 24u
#define MNM_TS_DEFINITIONS 28u
#define MNM_TS_NONCE 32u /* paired World channel nonce, low and high */
#define MNM_TS_SETTINGS 64u /* shade count, RGB555 flag, two 24-byte settings */
#define MNM_TS_SETTINGS_BYTES 56u
#define MNM_TS_ROWS 128u
#define MNM_TS_DATA (MNM_TS_ROWS+12000u*4u)
#define MNM_TS_BYTES (MNM_TS_DATA+32u*1024u*1024u)
#define MNM_TS_ENTRY 16u /* frame size, canonical CRC, frame index, shade/ordinal */
#define MNM_TS_FRAME_MAX (1024u*1024u)
#define MNM_TS_PALETTE 512u
#define MNM_TS_MAX_DEFINITIONS 8192u
/* V3 live native-capability source definition. [8] is ID, [9] is CRC.
 * [16] marks the external source. The definition otherwise has its ordinary
 * raster metadata and carries no bytes in the producer packet. */
#define MNM_TS_REFERENCE 0x3153544du
