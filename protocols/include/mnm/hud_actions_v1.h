#ifndef MNM_HUD_ACTIONS_V1_H
#define MNM_HUD_ACTIONS_V1_H
/* 512-byte LE <menu-channel>.hud-actions; semantic HUD actions & read-only HUD
 * state snapshot. Pure numeric values, never host/PE32 pointers.
 * Header words 0..3: magic[2], version, bytes.
 * Host words 4..15 (seqlock at word 4):
 *   4: host_seq, 5: alive, 6: heartbeat, 7: request_id, 8: expected_epoch,
 *   9: expected_owner, 10: action, 11: arg0, 12: arg1, 13: arg2, 14..15: reserved 0.
 * Engine words 16..127 (seqlock at word 16):
 *   16: engine_seq, 17: ready, 18: epoch, 19: owner, 20: ack_id, 21: outcome,
 *   22: input_mode, 23: paused, 24: hover_kind, 25: active_spell_slot,
 *   26: spell_slot_count, 27: selected_count, 28: wizard_slot, 29: wizard_health,
 *   30: camera_view, 31: map_width, 32: map_height, 33: map_layers,
 *   34..37: world_rect[4] (left, top, right, bottom), 38..39: reserved 0,
 *   40..117: 26 spell/item bar slot records (3 u32 words each: kind, id, flags),
 *   118..127: reserved 0.
 */
#define MNM_HUD_ACTIONS_SUFFIX ".hud-actions"
#define MNM_HUD_ACTIONS_BYTES 512u
#define MNM_HUD_ACTIONS_WORDS 128u
#define MNM_HUD_ACTIONS_VERSION 1u
#define MNM_HUD_ACTIONS_MAGIC0 0x484d4e4du /* MNMH */
#define MNM_HUD_ACTIONS_MAGIC1 0x31414455u /* UDA1 */
#define MNM_HUD_ACTIONS_LEASE_MS 1000u
#define MNM_HUD_MAX_SPELL_SLOTS 26u
#define MNM_HUD_SLOT_WORDS 3u
#define MNM_HUD_SLOT_NONE 0xffffffffu

enum {
    MNM_HUD_ACTION_NONE              = 0u,
    MNM_HUD_ACTION_SELECT_SPELL_SLOT = 1u,
    MNM_HUD_ACTION_CANCEL_SPELL      = 2u,
    MNM_HUD_ACTION_SELECT_ACTOR      = 3u,
    MNM_HUD_ACTION_FOCUS_ACTOR       = 4u,
    MNM_HUD_ACTION_CAMERA_CELL       = 5u,
    MNM_HUD_ACTION_ROTATE_CAMERA     = 6u,
    MNM_HUD_ACTION_STOP_SELECTION    = 7u,
    MNM_HUD_ACTION_TOGGLE_PAUSE      = 8u,
    MNM_HUD_ACTION_OPEN_MENU         = 9u,
    MNM_HUD_ACTION_SELECT_WIZARD     = 10u,
    MNM_HUD_ACTION_MAX               = 10u
};

enum {
    MNM_HUD_OUTCOME_NONE        = 0u,
    MNM_HUD_OUTCOME_APPLIED     = 1u,
    MNM_HUD_OUTCOME_UNAVAILABLE = 2u,
    MNM_HUD_OUTCOME_REFUSED     = 3u
};

enum {
    MNM_HUD_SLOT_KIND_SPELL = 0u,
    MNM_HUD_SLOT_KIND_ITEM  = 1u
};

enum {
    MNM_HUD_SLOT_FLAG_SELECTED = 1u
};

enum {
    MNM_HACT_HOST_SEQ          = 4u,
    MNM_HACT_ALIVE             = 5u,
    MNM_HACT_HEARTBEAT         = 6u,
    MNM_HACT_REQUEST_ID        = 7u,
    MNM_HACT_EXPECTED_EPOCH    = 8u,
    MNM_HACT_EXPECTED_OWNER    = 9u,
    MNM_HACT_ACTION            = 10u,
    MNM_HACT_ARG0              = 11u,
    MNM_HACT_ARG1              = 12u,
    MNM_HACT_ARG2              = 13u,
    MNM_HACT_ENGINE_SEQ        = 16u,
    MNM_HACT_READY             = 17u,
    MNM_HACT_EPOCH             = 18u,
    MNM_HACT_OWNER             = 19u,
    MNM_HACT_ACK_ID            = 20u,
    MNM_HACT_OUTCOME           = 21u,
    MNM_HACT_INPUT_MODE        = 22u,
    MNM_HACT_PAUSED            = 23u,
    MNM_HACT_HOVER_KIND        = 24u,
    MNM_HACT_ACTIVE_SPELL_SLOT = 25u,
    MNM_HACT_SPELL_SLOT_COUNT  = 26u,
    MNM_HACT_SELECTED_COUNT    = 27u,
    MNM_HACT_WIZARD_SLOT       = 28u,
    MNM_HACT_WIZARD_HEALTH     = 29u,
    MNM_HACT_CAMERA_VIEW       = 30u,
    MNM_HACT_MAP_WIDTH         = 31u,
    MNM_HACT_MAP_HEIGHT        = 32u,
    MNM_HACT_MAP_LAYERS        = 33u,
    MNM_HACT_WORLD_LEFT        = 34u,
    MNM_HACT_WORLD_TOP         = 35u,
    MNM_HACT_WORLD_RIGHT       = 36u,
    MNM_HACT_WORLD_BOTTOM      = 37u,
    MNM_HACT_SLOTS_FIRST       = 40u
};

static inline int mnm_hud_actions_header(const unsigned int* p) {
    return p[0] == MNM_HUD_ACTIONS_MAGIC0 &&
           p[1] == MNM_HUD_ACTIONS_MAGIC1 &&
           p[2] == MNM_HUD_ACTIONS_VERSION &&
           p[3] == MNM_HUD_ACTIONS_BYTES;
}
#endif
