#ifndef MNM_HUD_ACTIONS_V1_H
#define MNM_HUD_ACTIONS_V1_H
/* 4096-byte LE <menu-channel>.hud-actions (V5); semantic HUD actions & read-only
 * live HUD/dialogue/modal state snapshot. Pure numeric values, never pointers.
 *
 * Header words 0..3:
 *   0..1: magic ("MNMH", "UDA1"), 2: version (5), 3: bytes (4096).
 *
 * Host words 4..15 (only host writes, seqlock at word 4):
 *   4: host_seq, 5: alive, 6: heartbeat, 7: request_id, 8: expected_epoch,
 *   9: expected_owner, 10: action, 11: arg0, 12: arg1, 13: arg2,
 *   14: host_flags (MNM_HUD_HOST_FLAG_*), 15: reserved zero.
 *
 * Engine words 16..1023 (only PE32 writes, seqlock at word 16):
 *   16: engine_seq, 17: ready, 18: epoch, 19: owner, 20: ack_id, 21: outcome,
 *   22: input_mode, 23: paused, 24: hover_kind, 25: active_spell_slot,
 *   26: spell_slot_count, 27: selected_count, 28: wizard_slot,
 *   29: wizard_health, 30: wizard_max_health,
 *   31: wizard_mana, 32: wizard_max_mana,
 *   33: control_used, 34: control_limit,
 *   35: mana_rate, 36: mana_period, 37: mana_producers,
 *   38: enemy_wizard_health, 39: enemy_wizard_max_health,
 *   40: camera_view, 41: map_width, 42: map_height, 43: map_layers,
 *   44..47: world_rect[4] (left, top, right, bottom),
 *   48: unit_count (0..64), 49: state_flags (MNM_HUD_STATE_FLAG_*),
 *   50..205: 26 spell/item bar slot records (6 u32 words each):
 *     +0: kind (0=spell, 1=item), +1: id, +2: flags, +3: mana_cost,
 *     +4: count, +5: (icon_frame & 0xffff) | ((tooltip_id & 0xffff) << 16),
 *   206..461: 64 active unit records (4 u32 words each):
 *     +0: (slot & 0xff) | ((type & 0xff) << 8) | ((faction & 0x3) << 16) | (uflags << 18)
 *     +1: (health & 0xffff) | ((max_health & 0xffff) << 16)
 *     +2: (cx & 0x3ff) | ((cy & 0x3ff) << 10) | ((cz & 0x3ff) << 20)
 *     +3: (owner & 0xff) | ((action & 0xff) << 8) | ((group_plus_one & 0xf) << 16)
 *   462: camera_cell_x, 463: camera_cell_y,
 *   464: bypass_hud_group1, 465: bypass_minimap, 466: bypass_post_queue,
 *   467: bypass_cursor_overlay,
 *   468..477: control group counts[10] (living owned units in group 0..9),
 *   478: idle_count (living owned idle non-producer creatures),
 *   479: rival_count (0..7),
 *   480..493: 7 rival wizard records (2 u32 words each):
 *     +0: (slot & 0xff) | ((owner & 0xff) << 8) | ((faction & 0x3) << 16) | ((alive & 0x1) << 18)
 *     +1: (health & 0xffff) | ((max_health & 0xffff) << 16)
 *   494..499: rich hovered target snapshot (6 u32 words):
 *     494: hover_valid (0=none, 1=unit, 2=artifact),
 *     495: (slot & 0xff) | ((type & 0xff) << 8) | ((faction & 0x3) << 16) | (uflags << 18),
 *     496: (health & 0xffff) | ((max_health & 0xffff) << 16),
 *     497: (owner & 0xff) | ((action & 0xff) << 8),
 *     498: hover_extra (group_plus_one for unit, artifact_id for artifact),
 *     499: world_tick (live simulation tick from 0x6c4830),
 *   500..525: 26 per-slot cooldown/expiry remaining ticks (u32 each),
 *   526: alert_seq (monotonic counter on new in-game alert/chat message),
 *   527: alert_count (0..4),
 *   528..655: 4 recent alert/chat records (32 u32 words each):
 *     +0: (seq_low16 & 0xffff) | ((ttl_ticks & 0xffff) << 16),
 *     +1..+31: 124 bytes NUL-terminated printable ASCII text,
 *   656..863: active speech/dialogue card snapshot (208 u32 words):
 *     656: dialogue_active (0=none, 1=ready card),
 *     657: dialogue_event (transient speech event ID),
 *     658: dialogue_style (1..33 static speechbox style or 0 if dynamic),
 *     659..662: dialogue_x, dialogue_y, dialogue_w, dialogue_h,
 *     663..664: dialogue_canvas_w, dialogue_canvas_h (800x600 or 640x480),
 *     665..680: dialogue_heading (64 bytes NUL-terminated printable ASCII),
 *     681..696: dialogue_portrait (64 bytes NUL-terminated printable ASCII),
 *     697..863: dialogue_body (668 bytes NUL-terminated printable ASCII),
 *   864..963: active confirmation modal snapshot (100 u32 words):
 *     864: modal_active (0=none, 1=active ConfirmDialog),
 *     865: modal_seq (monotonic open counter),
 *     866: modal_button_count (1 or 2),
 *     867: modal_owner_screen (active screen ID, e.g. 17 Mini, 13 Save),
 *     868..931: modal_prompt (256 bytes NUL-terminated printable ASCII),
 *     932..947: modal_btn0 (64 bytes NUL-terminated printable ASCII),
 *     948..963: modal_btn1 (64 bytes NUL-terminated printable ASCII),
 *   964..1023: reserved zero.
 */
#define MNM_HUD_ACTIONS_SUFFIX ".hud-actions"
#define MNM_HUD_ACTIONS_BYTES 4096u
#define MNM_HUD_ACTIONS_WORDS 1024u
#define MNM_HUD_ACTIONS_VERSION 5u
#define MNM_HUD_ACTIONS_MAGIC0 0x484d4e4du /* MNMH */
#define MNM_HUD_ACTIONS_MAGIC1 0x31414455u /* UDA1 */
#define MNM_HUD_ACTIONS_LEASE_MS 1000u
#define MNM_HUD_MAX_SPELL_SLOTS 26u
#define MNM_HUD_SLOT_WORDS 6u
#define MNM_HUD_MAX_UNITS 64u
#define MNM_HUD_UNIT_WORDS 4u
#define MNM_HUD_MAX_GROUPS 10u
#define MNM_HUD_MAX_RIVALS 7u
#define MNM_HUD_RIVAL_WORDS 2u
#define MNM_HUD_MAX_ALERTS 4u
#define MNM_HUD_ALERT_WORDS 32u
#define MNM_HUD_ALERT_TEXT_BYTES 124u
#define MNM_HUD_DIALOGUE_HEADING_BYTES 64u
#define MNM_HUD_DIALOGUE_PORTRAIT_BYTES 64u
#define MNM_HUD_DIALOGUE_BODY_BYTES 668u
#define MNM_HUD_MODAL_PROMPT_BYTES 256u
#define MNM_HUD_MODAL_BTN_BYTES 64u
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
    MNM_HUD_ACTION_SELECT_ALL        = 11u,
    MNM_HUD_ACTION_ORDER_MOVE_CELL   = 12u,
    MNM_HUD_ACTION_SELECT_GROUP      = 13u,
    MNM_HUD_ACTION_SELECT_IDLE       = 14u,
    MNM_HUD_ACTION_ADVANCE_DIALOGUE  = 15u,
    MNM_HUD_ACTION_ANSWER_MODAL      = 16u,
    MNM_HUD_ACTION_MAX               = 16u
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
    MNM_HUD_SLOT_FLAG_SELECTED   = 1u << 0,
    MNM_HUD_SLOT_FLAG_DISABLED   = 1u << 1,
    MNM_HUD_SLOT_FLAG_AFFORDABLE = 1u << 2,
    MNM_HUD_SLOT_FLAG_COOLDOWN   = 1u << 3
};

enum {
    MNM_HUD_FACTION_FRIENDLY = 0u,
    MNM_HUD_FACTION_ENEMY    = 1u,
    MNM_HUD_FACTION_NEUTRAL  = 2u
};

enum {
    MNM_HUD_UNIT_FLAG_SELECTED  = 1u << 0,
    MNM_HUD_UNIT_FLAG_WIZARD    = 1u << 1,
    MNM_HUD_UNIT_FLAG_PRODUCING = 1u << 2,
    MNM_HUD_UNIT_FLAG_HASTE     = 1u << 3,
    MNM_HUD_UNIT_FLAG_POISON    = 1u << 4,
    MNM_HUD_UNIT_FLAG_SHIELD    = 1u << 5,
    MNM_HUD_UNIT_FLAG_INVISIBLE = 1u << 6,
    MNM_HUD_UNIT_FLAG_LEVITATE  = 1u << 7
};

enum {
    MNM_HUD_HOST_FLAG_NATIVE_HUD_ACTIVE      = 1u << 0,
    MNM_HUD_HOST_FLAG_NATIVE_CURSOR_ACTIVE   = 1u << 1,
    MNM_HUD_HOST_FLAG_NATIVE_OVERLAYS_ACTIVE = 1u << 2,
    MNM_HUD_HOST_ALL_FLAGS                   = MNM_HUD_HOST_FLAG_NATIVE_HUD_ACTIVE |
                                               MNM_HUD_HOST_FLAG_NATIVE_CURSOR_ACTIVE |
                                               MNM_HUD_HOST_FLAG_NATIVE_OVERLAYS_ACTIVE
};

enum {
    MNM_HUD_STATE_FLAG_DIALOGUE_ACTIVE = 1u << 0,
    MNM_HUD_STATE_FLAG_BANNER_ACTIVE   = 1u << 1,
    MNM_HUD_STATE_ALL_FLAGS            = MNM_HUD_STATE_FLAG_DIALOGUE_ACTIVE |
                                         MNM_HUD_STATE_FLAG_BANNER_ACTIVE
};

enum {
    MNM_HUD_HOVER_TARGET_NONE     = 0u,
    MNM_HUD_HOVER_TARGET_UNIT     = 1u,
    MNM_HUD_HOVER_TARGET_ARTIFACT = 2u
};

enum {
    MNM_HACT_HOST_SEQ               = 4u,
    MNM_HACT_ALIVE                  = 5u,
    MNM_HACT_HEARTBEAT              = 6u,
    MNM_HACT_REQUEST_ID             = 7u,
    MNM_HACT_EXPECTED_EPOCH         = 8u,
    MNM_HACT_EXPECTED_OWNER         = 9u,
    MNM_HACT_ACTION                 = 10u,
    MNM_HACT_ARG0                   = 11u,
    MNM_HACT_ARG1                   = 12u,
    MNM_HACT_ARG2                   = 13u,
    MNM_HACT_HOST_FLAGS             = 14u,
    MNM_HACT_ENGINE_SEQ             = 16u,
    MNM_HACT_READY                  = 17u,
    MNM_HACT_EPOCH                  = 18u,
    MNM_HACT_OWNER                  = 19u,
    MNM_HACT_ACK_ID                 = 20u,
    MNM_HACT_OUTCOME                = 21u,
    MNM_HACT_INPUT_MODE             = 22u,
    MNM_HACT_PAUSED                 = 23u,
    MNM_HACT_HOVER_KIND             = 24u,
    MNM_HACT_ACTIVE_SPELL_SLOT      = 25u,
    MNM_HACT_SPELL_SLOT_COUNT       = 26u,
    MNM_HACT_SELECTED_COUNT         = 27u,
    MNM_HACT_WIZARD_SLOT            = 28u,
    MNM_HACT_WIZARD_HEALTH          = 29u,
    MNM_HACT_WIZARD_MAX_HEALTH      = 30u,
    MNM_HACT_WIZARD_MANA            = 31u,
    MNM_HACT_WIZARD_MAX_MANA        = 32u,
    MNM_HACT_CONTROL_USED           = 33u,
    MNM_HACT_CONTROL_LIMIT          = 34u,
    MNM_HACT_MANA_RATE              = 35u,
    MNM_HACT_MANA_PERIOD            = 36u,
    MNM_HACT_MANA_PRODUCERS         = 37u,
    MNM_HACT_ENEMY_WIZARD_HEALTH    = 38u,
    MNM_HACT_ENEMY_WIZARD_MAX_HEALTH = 39u,
    MNM_HACT_CAMERA_VIEW            = 40u,
    MNM_HACT_MAP_WIDTH              = 41u,
    MNM_HACT_MAP_HEIGHT             = 42u,
    MNM_HACT_MAP_LAYERS             = 43u,
    MNM_HACT_WORLD_LEFT             = 44u,
    MNM_HACT_WORLD_TOP              = 45u,
    MNM_HACT_WORLD_RIGHT            = 46u,
    MNM_HACT_WORLD_BOTTOM           = 47u,
    MNM_HACT_UNIT_COUNT             = 48u,
    MNM_HACT_STATE_FLAGS            = 49u,
    MNM_HACT_SLOTS_FIRST            = 50u,
    MNM_HACT_UNITS_FIRST            = 206u,
    MNM_HACT_CAMERA_CELL_X          = 462u,
    MNM_HACT_CAMERA_CELL_Y          = 463u,
    MNM_HACT_BYPASS_HUD_GROUP1      = 464u,
    MNM_HACT_BYPASS_MINIMAP         = 465u,
    MNM_HACT_BYPASS_POST_QUEUE      = 466u,
    MNM_HACT_BYPASS_CURSOR_OVERLAY  = 467u,
    MNM_HACT_GROUP_COUNTS_FIRST     = 468u,
    MNM_HACT_IDLE_COUNT             = 478u,
    MNM_HACT_RIVAL_COUNT            = 479u,
    MNM_HACT_RIVALS_FIRST           = 480u,
    MNM_HACT_HOVER_VALID            = 494u,
    MNM_HACT_HOVER_ID               = 495u,
    MNM_HACT_HOVER_VITALS           = 496u,
    MNM_HACT_HOVER_META             = 497u,
    MNM_HACT_HOVER_EXTRA            = 498u,
    MNM_HACT_WORLD_TICK             = 499u,
    MNM_HACT_SLOT_COOLDOWNS_FIRST   = 500u,
    MNM_HACT_ALERT_SEQ              = 526u,
    MNM_HACT_ALERT_COUNT            = 527u,
    MNM_HACT_ALERTS_FIRST           = 528u,
    MNM_HACT_DIALOGUE_ACTIVE        = 656u,
    MNM_HACT_DIALOGUE_EVENT         = 657u,
    MNM_HACT_DIALOGUE_STYLE         = 658u,
    MNM_HACT_DIALOGUE_X             = 659u,
    MNM_HACT_DIALOGUE_Y             = 660u,
    MNM_HACT_DIALOGUE_W             = 661u,
    MNM_HACT_DIALOGUE_H             = 662u,
    MNM_HACT_DIALOGUE_CANVAS_W      = 663u,
    MNM_HACT_DIALOGUE_CANVAS_H      = 664u,
    MNM_HACT_DIALOGUE_HEADING_FIRST = 665u,
    MNM_HACT_DIALOGUE_PORTRAIT_FIRST = 681u,
    MNM_HACT_DIALOGUE_BODY_FIRST    = 697u,
    MNM_HACT_MODAL_ACTIVE           = 864u,
    MNM_HACT_MODAL_SEQ              = 865u,
    MNM_HACT_MODAL_BTN_COUNT        = 866u,
    MNM_HACT_MODAL_OWNER_SCREEN     = 867u,
    MNM_HACT_MODAL_PROMPT_FIRST     = 868u,
    MNM_HACT_MODAL_BTN0_FIRST       = 932u,
    MNM_HACT_MODAL_BTN1_FIRST       = 948u,
    MNM_HACT_ENGINE_RES_FIRST       = 964u
};

static inline int mnm_hud_actions_header(const unsigned int* p) {
    return p[0] == MNM_HUD_ACTIONS_MAGIC0 &&
           p[1] == MNM_HUD_ACTIONS_MAGIC1 &&
           p[2] == MNM_HUD_ACTIONS_VERSION &&
           p[3] == MNM_HUD_ACTIONS_BYTES;
}
#endif
