#pragma once

/* Bounded diagnostic stream from one World owner. Each little-endian record
 * contains a frame header, an initialized terrain packet (MNM_TH_VERSION 1),
 * signed published light bytes, post-traversal flags8 words, pre-sort and
 * post-sort mixed queue rows, tagged ordinary body rows and a commit trailer.
 * Map and light are copied just before traversal. The queue is copied on both
 * sides of the original sorter, before the optional visibility pass.
 * Queue source/owner words are frame-local identities, never PE32 addresses.
 */
#define MNM_WT_MAGIC "MNMWT001"
#define MNM_WT_VERSION 1u
#define MNM_WT_BUILD 0x40209ca7u
#define MNM_WT_HEADER 176u
#define MNM_WT_QUEUE_ROW 36u
#define MNM_WT_BODY_ROW 12u
#define MNM_WT_TRAILER 8u
#define MNM_WT_MAX_QUEUE 12000u
#define MNM_WT_MAX_FRAMES 4u
#define MNM_WT_MAX_RECORD (10u*1024u*1024u)

#define MNM_WT_SIZE 12u
#define MNM_WT_WORLD 16u
#define MNM_WT_BUILD_ID 20u
#define MNM_WT_MAP_BYTES 24u
#define MNM_WT_LIGHT_BYTES 28u
#define MNM_WT_FLAG_COUNT 32u
#define MNM_WT_QUEUE_COUNT 36u
#define MNM_WT_BODY_COUNT 40u
#define MNM_WT_MAP_REVISION 44u
#define MNM_WT_CAMERA 48u /* 17 words, in the decoder's declared order */
#define MNM_WT_LIGHTING 116u /* layer light ramp, shade quantum, force visible */
#define MNM_WT_VIEWPORT 128u /* four signed edges after caller expansion */
#define MNM_WT_PICK 144u /* original X, Y, Z, presort row and signed depth */
#define MNM_WT_RESERVED0 164u
#define MNM_WT_FRAME_COUNT 168u /* declared frame count in the resident legacy bag */
#define MNM_WT_RESERVED 172u
