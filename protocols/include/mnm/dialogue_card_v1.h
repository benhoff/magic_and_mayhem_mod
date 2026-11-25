#ifndef MNM_DIALOGUE_CARD_V1_H
#define MNM_DIALOGUE_CARD_V1_H
/* Optional 64-byte little-endian <menu-channel>.dialogue sidecar. One World
 * thread publishes: magic[2], version, bytes, seqlock, ready, conversation,
 * page (1..2), panel x/y/w/h, canvas w/h, reserved[2]=0. Numeric values only.
 * ready=0 clears presentation. Epoch/page are transient, never seen history.
 * Host must reject stale publication and incompatible geometry. */
#define MNM_DIALOGUE_CARD_BYTES 64u
#define MNM_DIALOGUE_CARD_MAGIC0 0x444d4e4du
#define MNM_DIALOGUE_CARD_MAGIC1 0x31474c41u
static inline int mnm_dialogue_card_header(const unsigned int* p){
    return p[0]==MNM_DIALOGUE_CARD_MAGIC0&&p[1]==MNM_DIALOGUE_CARD_MAGIC1&&
        p[2]==1&&p[3]==MNM_DIALOGUE_CARD_BYTES;
}
#endif
