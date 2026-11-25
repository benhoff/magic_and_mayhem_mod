#ifndef MNM_CREATURE_HOVER_V1_H
#define MNM_CREATURE_HOVER_V1_H
/* Optional 64-byte LE sidecar <menu-channel>.hover. One World owner writes.
 * DWORDs: magic[2], version, bytes, seqlock, ready, pool epoch, slot+1,
 * creature type, owner, mouse X/Y, camera signature[4]. No host pointers.
 * ready=0 clears the hit. Host requires continuing publication and matching
 * cursor coordinates; this is an observed hit, never allocation identity. */
#define MNM_CREATURE_HOVER_BYTES 64u
#define MNM_CREATURE_HOVER_MAGIC0 0x484d4e4du
#define MNM_CREATURE_HOVER_MAGIC1 0x3152564fu
static inline int mnm_creature_hover_header(const unsigned int* p){
    return p[0]==MNM_CREATURE_HOVER_MAGIC0&&p[1]==MNM_CREATURE_HOVER_MAGIC1&&
        p[2]==1&&p[3]==MNM_CREATURE_HOVER_BYTES;
}
#endif
