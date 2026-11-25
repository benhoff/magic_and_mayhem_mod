#ifndef MNM_ORDER_LINES_V2_H
#define MNM_ORDER_LINES_V2_H
#include "order_lines_v1.h"
/* LE .orders ring, sampled at actual World queue entry. The host selects an
 * exact generation AND session nonce; never the newest independent snapshot.
 * Immutable root16 DWORDs: magic,magic1,version2,total bytes,slots,frame bytes,
 * reserved[10]. Each slot retains the V1 header through owner28, then
 * generation29..30,nonce31..32,reserved33..35 and six-DWORD projected rows.
 * Each frame has its own seqlock at4. Ring overwrite/missing identities hide.
 * Process-local MenuOrderLinesFrameV2(owner,genLo,genHi,nonceLo,nonceHi) uses
 * stdcall and numeric values only; optional absence must not affect rendering. */
#define MNM_ORDER_FRAMES_MAGIC1 0x3246524fu
#define MNM_ORDER_FRAME_MAGIC1 0x32524452u
#define MNM_ORDER_FRAMES_HEADER 16u
#define MNM_ORDER_FRAMES_SLOTS 16u
#define MNM_ORDER_FRAME_HEADER 36u
#define MNM_ORDER_FRAME_WORDS (MNM_ORDER_FRAME_HEADER+MNM_ORDER_LINES_MAX*MNM_ORDER_LINES_ROW_WORDS)
#define MNM_ORDER_FRAME_BYTES (MNM_ORDER_FRAME_WORDS*4u)
#define MNM_ORDER_FRAMES_WORDS (MNM_ORDER_FRAMES_HEADER+MNM_ORDER_FRAMES_SLOTS*MNM_ORDER_FRAME_WORDS)
#define MNM_ORDER_FRAMES_BYTES (MNM_ORDER_FRAMES_WORDS*4u)
static inline int mnm_order_frames_header(const unsigned int* p){
 return p[0]==MNM_ORDER_LINES_MAGIC0&&p[1]==MNM_ORDER_FRAMES_MAGIC1&&p[2]==2&&p[3]==MNM_ORDER_FRAMES_BYTES&&p[4]==MNM_ORDER_FRAMES_SLOTS&&p[5]==MNM_ORDER_FRAME_BYTES;
}
static inline int mnm_order_frame_header(const unsigned int* p){
 return p[0]==MNM_ORDER_LINES_MAGIC0&&p[1]==MNM_ORDER_FRAME_MAGIC1&&p[2]==2&&p[3]==MNM_ORDER_FRAME_BYTES;
}
#endif
