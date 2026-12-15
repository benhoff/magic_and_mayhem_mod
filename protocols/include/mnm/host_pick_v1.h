#ifndef MNM_HOST_PICK_V1_H
#define MNM_HOST_PICK_V1_H
/* 256-byte LE <world-continuous>.pick; numeric slot indices, never pointers.
 * Header words 0..3: magic[2], version, bytes.
 * Host words 4..47 (only host writes, seqlock at word 4):
 *   4: host_seq, 5: active (0/1), 6: heartbeat, 7: flags,
 *   8: map_generation, 9..10: world_lo/hi,
 *   11..12: cursor_x/y (native viewport i32), 13..14: viewport_w/h,
 *   15..17: ground_x/y/z (i32, -1 if none),
 *   18..20: ground_depth, actor_depth, artifact_depth (i32),
 *   21: actor_slot (0xffffffff if none), 22: artifact_slot (0xffffffff if none),
 *   23: hover_kind (0..3), 24: box_commit_seq,
 *   25..28: box_left/top/right/bottom (i32),
 *   29..36: box_actor_mask[8] (256-bit mask of creature slots 0..255),
 *   37: non_water_count (water-layer open cells for 0x4ff1d0 ambient water audio),
 *   38..47: reserved zero.
 * Engine words 48..63 (only PE32 writes, seqlock at word 48):
 *   48: engine_seq, 49: applied_worlds, 50: sync_clicks,
 *   51: box_commit_ack, 52: box_commit_selected,
 *   53: resolved_hover_kind, 54: input_mode,
 *   55..58: pe32_viewport[4] (left, top, right, bottom),
 *   59: rim_maint_worlds, 60: rim_maint_cells, 61: direct_maint_worlds,
 *   62..63: reserved zero.
 */
#define MNM_HOST_PICK_SUFFIX ".pick"
#define MNM_HOST_PICK_ENABLE "MNM_HOST_PICKING"
#define MNM_HOST_PICK_BYTES 256u
#define MNM_HOST_PICK_WORDS 64u
#define MNM_HOST_PICK_VERSION 1u
#define MNM_HOST_PICK_MAGIC0 0x50484e4du /* MNHP */
#define MNM_HOST_PICK_MAGIC1 0x314b4349u /* ICK1 */
#define MNM_HOST_PICK_LEASE_MS 1000u
#define MNM_HOST_PICK_NONE_SLOT 0xffffffffu
#define MNM_HOST_PICK_MASK_WORDS 8u

enum {
    MNM_HOST_PICK_FLAG_VALID        = 1u << 0,
    MNM_HOST_PICK_FLAG_GROUND       = 1u << 1,
    MNM_HOST_PICK_FLAG_ACTOR        = 1u << 2,
    MNM_HOST_PICK_FLAG_ARTIFACT     = 1u << 3,
    MNM_HOST_PICK_FLAG_BOX_SELECT   = 1u << 4,
    MNM_HOST_PICK_FLAG_BOX_COMMIT   = 1u << 5,
    MNM_HOST_PICK_FLAG_BOX_ADDITIVE = 1u << 6,
    MNM_HOST_PICK_FLAG_HUD_CAPTURED = 1u << 7,
    MNM_HOST_PICK_FLAG_WATER_COUNT  = 1u << 8,
    MNM_HOST_PICK_ALL_FLAGS         = 0x1ffu
};

enum {
    MNM_HPK_HOST_SEQ        = 4u,
    MNM_HPK_ACTIVE          = 5u,
    MNM_HPK_HEARTBEAT       = 6u,
    MNM_HPK_FLAGS           = 7u,
    MNM_HPK_MAP_GENERATION  = 8u,
    MNM_HPK_WORLD_LO        = 9u,
    MNM_HPK_WORLD_HI        = 10u,
    MNM_HPK_CURSOR_X        = 11u,
    MNM_HPK_CURSOR_Y        = 12u,
    MNM_HPK_VIEWPORT_W      = 13u,
    MNM_HPK_VIEWPORT_H      = 14u,
    MNM_HPK_GROUND_X        = 15u,
    MNM_HPK_GROUND_Y        = 16u,
    MNM_HPK_GROUND_Z        = 17u,
    MNM_HPK_GROUND_DEPTH    = 18u,
    MNM_HPK_ACTOR_DEPTH     = 19u,
    MNM_HPK_ARTIFACT_DEPTH  = 20u,
    MNM_HPK_ACTOR_SLOT      = 21u,
    MNM_HPK_ARTIFACT_SLOT   = 22u,
    MNM_HPK_HOVER_KIND      = 23u,
    MNM_HPK_BOX_COMMIT_SEQ  = 24u,
    MNM_HPK_BOX_LEFT        = 25u,
    MNM_HPK_BOX_TOP         = 26u,
    MNM_HPK_BOX_RIGHT       = 27u,
    MNM_HPK_BOX_BOTTOM      = 28u,
    MNM_HPK_BOX_MASK_FIRST  = 29u,
    MNM_HPK_NON_WATER_COUNT = 37u,
    MNM_HPK_HOST_RES_FIRST  = 38u,
    MNM_HPK_ENGINE_SEQ      = 48u,
    MNM_HPK_APPLIED_WORLDS  = 49u,
    MNM_HPK_SYNC_CLICKS     = 50u,
    MNM_HPK_BOX_COMMIT_ACK  = 51u,
    MNM_HPK_BOX_COMMIT_SEL  = 52u,
    MNM_HPK_RESOLVED_HOVER  = 53u,
    MNM_HPK_INPUT_MODE      = 54u,
    MNM_HPK_PE32_VP_LEFT    = 55u,
    MNM_HPK_PE32_VP_TOP     = 56u,
    MNM_HPK_PE32_VP_RIGHT   = 57u,
    MNM_HPK_PE32_VP_BOTTOM  = 58u,
    MNM_HPK_RIM_MAINT_WORLDS = 59u,
    MNM_HPK_RIM_MAINT_CELLS  = 60u,
    MNM_HPK_DIRECT_MAINT_WORLDS = 61u,
    MNM_HPK_ENGINE_RES_FIRST = 62u
};

static inline int mnm_host_pick_header(const unsigned int* p) {
    return p[0] == MNM_HOST_PICK_MAGIC0 &&
           p[1] == MNM_HOST_PICK_MAGIC1 &&
           p[2] == MNM_HOST_PICK_VERSION &&
           p[3] == MNM_HOST_PICK_BYTES;
}
#endif
