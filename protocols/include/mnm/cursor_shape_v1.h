#ifndef MNM_CURSOR_SHAPE_V1_H
#define MNM_CURSOR_SHAPE_V1_H
/* Optional 64-byte LE sidecar <menu-channel>.cursor. One PE32 owner writes.
 * DWORDs: magic[2], version, bytes, seqlock, ready, cursor_id (0..22),
 * software_mode (0/1), hidden (0/1), tick, reserved[6]. No host pointers.
 * cursor_id mirrors Chaos.exe 0x5e04c8 / CFG/cursors.cfg (0..21 visible,
 * 22 hidden). Host reads coherent even sequences to render the native Qt
 * cursor at full viewport DPI without 640x480 clamping or stretching. */
#define MNM_CURSOR_SHAPE_BYTES 64u
#define MNM_CURSOR_SHAPE_MAGIC0 0x434d4e4du
#define MNM_CURSOR_SHAPE_MAGIC1 0x31525553u
#define MNM_CURSOR_ID_DEFAULT 16u
#define MNM_CURSOR_ID_HIDDEN 22u
#define MNM_CURSOR_ID_MAX 22u
static inline int mnm_cursor_shape_header(const unsigned int* p){
    return p[0]==MNM_CURSOR_SHAPE_MAGIC0&&p[1]==MNM_CURSOR_SHAPE_MAGIC1&&
        p[2]==1u&&p[3]==MNM_CURSOR_SHAPE_BYTES;
}
#endif
