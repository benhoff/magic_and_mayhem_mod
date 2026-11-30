#pragma once

/* Optional observation joined to the matching MNMWT001 ordinal and tick.
 * Header, body bindings, visibility inputs, consumer queue, commit trailer.
 * All tokens share the companion record's frame-local identity space.
 * A visibility input describes one sorted row. Mask data follows that row's
 * fixed fields as test and cover DWORD pairs. An absent mask has no rows.
 * Each record is a complete frame and the stream has no reply. */
#define MNM_WA_MAGIC "MNMWAS01"
#define MNM_WA_HEADER 48u
#define MNM_WA_TRAILER 8u
#define MNM_WA_LIMIT (2u*1024u*1024u)
#define MNM_WA_SIZE 12u
#define MNM_WA_WORLD 16u
#define MNM_WA_TICK 20u
#define MNM_WA_ROWS 24u
#define MNM_WA_BODIES 28u
#define MNM_WA_MODE 32u /* 0: skipped, 1: applied, 2: applied with expanded viewport */
#define MNM_WA_MOUSE_X 36u
#define MNM_WA_MOUSE_Y 40u
#define MNM_WA_INPUT_BYTES 44u
#define MNM_WA_BINDING 16u /* asset token, cell token, original caller markers, physical tail token */
#define MNM_WA_VIS_ROW 32u /* cell, role, flags before/after, origin X/Y, mask row count, reserved */
#define MNM_WA_ABSENT 0xffffffffu
