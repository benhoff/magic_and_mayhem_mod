#ifndef MNM_ORDER_LINES_V3_H
#define MNM_ORDER_LINES_V3_H
#include "order_lines_v1.h"
/* LE .orders V3: root16 DWORDs,16 frame slots. Exact uint64 World generation
 * and session nonce retain V2's numeric callback signature. Frame header40:
 * V2 fields0..32, status count33, reserved34..39. Fixed256 order rows of6 words
 * start40; fixed256 status rows of8 words follow. Status row: slot+1,kind,
 * projected anchor X/Y,selected0/1,type0..26,target type+1(or0),reserved0.
 * Kind1 retreat(substate2),2 escape(substate6),3 return(substate7), all behavior11.
 * No inferred fear cause. All unused/reserved words zero. No actor pointers.
 */
#define MNM_ORDER_PRESENT_VERSION 3u
#define MNM_ORDER_PRESENT_MAGIC1 0x3352464fu
#define MNM_ORDER_PRESENT_FRAME_MAGIC1 0x33524452u
#define MNM_ORDER_PRESENT_HEADER 16u
#define MNM_ORDER_PRESENT_SLOTS 16u
#define MNM_ORDER_PRESENT_FRAME_HEADER 40u
#define MNM_ORDER_PRESENT_STATUS_WORDS 8u
#define MNM_ORDER_PRESENT_STATUS_OFFSET (40u+256u*6u)
#define MNM_ORDER_PRESENT_FRAME_WORDS (MNM_ORDER_PRESENT_STATUS_OFFSET+256u*8u)
#define MNM_ORDER_PRESENT_FRAME_BYTES (MNM_ORDER_PRESENT_FRAME_WORDS*4u)
#define MNM_ORDER_PRESENT_WORDS (16u+16u*MNM_ORDER_PRESENT_FRAME_WORDS)
#define MNM_ORDER_PRESENT_BYTES (MNM_ORDER_PRESENT_WORDS*4u)
enum {MNM_CREATURE_RETREAT=1,MNM_CREATURE_ESCAPE=2,MNM_CREATURE_RETURN=3};
static inline int mnm_order_present_header(const unsigned int* p){
 return p[0]==MNM_ORDER_LINES_MAGIC0&&p[1]==MNM_ORDER_PRESENT_MAGIC1&&p[2]==3&&p[3]==MNM_ORDER_PRESENT_BYTES&&p[4]==16&&p[5]==MNM_ORDER_PRESENT_FRAME_BYTES;
}
static inline int mnm_order_present_frame_header(const unsigned int* p){
 return p[0]==MNM_ORDER_LINES_MAGIC0&&p[1]==MNM_ORDER_PRESENT_FRAME_MAGIC1&&p[2]==3&&p[3]==MNM_ORDER_PRESENT_FRAME_BYTES;
}
#endif
