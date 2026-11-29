#pragma once

/* One synchronous pre-traversal exchange. The request uses just the header,
 * initialized map and published light prefix of MNMWT001. A reply contains
 * ordinary body rows in traversal order. The peer owns the payload from
 * REQUEST through REPLY. Timeout permanently retires this session's slot. */
#define MNM_WP_MAGIC "MNMWTP01"
#define MNM_WP_HEADER 64u
#define MNM_WP_BYTES (MNM_WP_HEADER+10u*1024u*1024u)
#define MNM_WP_STATE 12u
#define MNM_WP_TURN 16u
#define MNM_WP_REQUEST_BYTES 20u
#define MNM_WP_COUNT 24u
#define MNM_WP_COMMIT 28u
#define MNM_WP_BUILT 32u
#define MNM_WP_APPENDED 36u
#define MNM_WP_REFERENCED 40u
#define MNM_WP_TIMED_OUT 44u
#define MNM_WP_REFUSED 48u
#define MNM_WP_READY 52u
#define MNM_WP_READY_BIT 1u
#define MNM_WP_READY_SPARSE_FLAGS 2u
#define MNM_WP_ROW 40u /* cell, frame, key, anchors, palette/shade, depth inputs */
#define MNM_WP_IDLE 0u
#define MNM_WP_REQUEST 1u
#define MNM_WP_REPLY 2u
#define MNM_WP_RETIRED 3u
