#pragma once

/* Session-local source IDs are byte offsets into an append-only native
 * catalog. Entries are immutable below USED. The planning exchange owns
 * SETTINGS and ROWS until the corresponding plan reply is acquired. */
#define MNM_TS_MAGIC "MNMWTS02"
#define MNM_TS_FILE "sources.bin"
#define MNM_TS_WIRE "MNM_NATIVE_TERRAIN_SOURCE_CHANNEL"
#define MNM_TS_READY 12u
#define MNM_TS_USED 16u
#define MNM_TS_REQUEST 20u
#define MNM_TS_REPLY 24u
#define MNM_TS_DEFINITIONS 28u
#define MNM_TS_NONCE 32u /* paired World channel nonce, low and high */
#define MNM_TS_PREPARED_DRAWS 40u /* guest count of accepted draws using prepared runs */
/* Optional World-entry refresh recipe in the formerly reserved header words.
 * Producers write the three binary64 coefficients before publishing REQUEST.
 * The planner uses this only for the second (blue) DWORD palette. */
#define MNM_TS_BLUE_TAG 44u
#define MNM_TS_BLUE_MAGIC 0x31425254u
#define MNM_TS_BLUE_RED_GREEN 48u
#define MNM_TS_BLUE_BLUE 120u
#define MNM_TS_BLUE_STYLE 0x80000000u
#define MNM_TS_SETTINGS 64u /* shade count, RGB555 flag, two 24-byte settings */
#define MNM_TS_SETTINGS_BYTES 56u
#define MNM_TS_ROWS 128u
#define MNM_TS_DATA (MNM_TS_ROWS+12000u*4u)
#define MNM_TS_BYTES (MNM_TS_DATA+32u*1024u*1024u)
/* Five little-endian words then the existing canonical frame and palette.
 * The trailing run table stays out of the canonical raster CRC and packets.
 * Each table record carries an opaque row number, then start/end as two u16s. */
#define MNM_TS_ENTRY 20u
#define MNM_TS_PREPARED_ROWS 16u
#define MNM_TS_RUN_BYTES 8u
#define MNM_TS_MAX_ROWS 2048u
#define MNM_TS_ACCEPT_PREPARED 2u
#define MNM_TS_FRAME_MAX (1024u*1024u)
#define MNM_TS_PALETTE 512u
#define MNM_TS_MAX_DEFINITIONS 8192u
/* V3 live native-capability source definition. [8] is ID, [9] is CRC.
 * [16] marks the external source. The definition otherwise has its ordinary
 * raster metadata and carries no bytes in the producer packet. */
#define MNM_TS_REFERENCE 0x3153544du
