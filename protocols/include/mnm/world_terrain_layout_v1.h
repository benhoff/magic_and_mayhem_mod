#pragma once

/* Joined to MNMWT001 by World and tick. Payload in order:
 * visit triples (cell ordinal, cell token, cumulative legacy rows),
 * sprite tokens indexed by resident terrain frame, tail tokens indexed by
 * physical queue slot, and compact legacy rows in emission order.
 * The legacy prefix precedes the first visit. Remaining rows after the last
 * visit belong to the outer World owner. No terrain row positions are sent.
 * Tokens share the companion record's identity space and expire per World. */
#define MNM_WL_MAGIC "MNMWTL01"
#define MNM_WL_HEADER 44u
#define MNM_WL_TRAILER 8u
#define MNM_WL_SIZE 12u
#define MNM_WL_WORLD 16u
#define MNM_WL_TICK 20u
#define MNM_WL_ROWS 24u
#define MNM_WL_VISITS 28u
#define MNM_WL_FRAMES 32u
#define MNM_WL_LEGACY 36u
#define MNM_WL_PREFIX 40u
#define MNM_WL_VISIT 12u
#define MNM_WL_MAX_FRAMES 8u
#define MNM_WL_MAX_VISITS 16384u
#define MNM_WL_LIMIT (1024u*1024u)
