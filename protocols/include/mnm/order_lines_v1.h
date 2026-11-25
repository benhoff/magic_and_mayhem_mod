#ifndef MNM_ORDER_LINES_V1_H
#define MNM_ORDER_LINES_V1_H
/* Read-only LE <menu-channel>.orders, projected image coordinates.
 * Header DWORDs: magic[2],version,bytes,seqlock,ready,tick,count,canvas W/H,
 * viewport L/T/R/B,camera signature[14],local owner,reserved[3].
 * Each six-DWORD row: slot+1,kind,from X/Y,to X/Y (signed pixels).
 * One active order per selected living owned actor; no pointers or path claims.
 * Kind1 move cell centre;2 observed attack target;3 observed follow target.
 * Host expires unchanged publications after250ms. Reserved/unused words zero.
 */
#define MNM_ORDER_LINES_MAGIC0 0x4f4d4e4du
#define MNM_ORDER_LINES_MAGIC1 0x31524452u
#define MNM_ORDER_LINES_HEADER_WORDS 32u
#define MNM_ORDER_LINES_MAX 256u
#define MNM_ORDER_LINES_ROW_WORDS 6u
#define MNM_ORDER_LINES_WORDS (32u+256u*6u)
#define MNM_ORDER_LINES_BYTES (MNM_ORDER_LINES_WORDS*4u)
enum {MNM_ORDER_LINE_MOVE=1,MNM_ORDER_LINE_ATTACK=2,MNM_ORDER_LINE_FOLLOW=3};
static inline int mnm_order_lines_header(const unsigned int* p){
 return p[0]==MNM_ORDER_LINES_MAGIC0&&p[1]==MNM_ORDER_LINES_MAGIC1&&p[2]==1&&p[3]==MNM_ORDER_LINES_BYTES;
}
#endif
