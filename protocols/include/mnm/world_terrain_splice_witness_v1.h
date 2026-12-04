#pragma once

/* Optional PE32 diagnostic sidecar. All values are little-endian words.
 * Header: magic, resident nonce. Rows: World generation, sequence, shipping
 * cell context (15 words), catalog handle, cell, signed shade, source CRC.
 * A zero context kind denotes refused shipping admission; one denotes a
 * difference in the prepared caller state. No original pointer is exported. */
#define MNM_TSW_MAGIC "MNMSPL01"
#define MNM_TSW_WIRE "MNM_TERRAIN_SPLICE_WITNESS"
#define MNM_TSW_MAX_WORLDS 256u
#define MNM_TSW_WORDS 21u
