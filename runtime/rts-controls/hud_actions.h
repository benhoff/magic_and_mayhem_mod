/* Included after idle_creatures.h in bridge.c. Executed only on the World/input
 * owner thread. Reads host semantic HUD action requests and publishes read-only
 * HUD state over the versioned pointer-free hud_actions_v1 channel. */
#include "../../protocols/include/mnm/hud_actions_v1.h"

static u32 hud_ack, hud_outcome, hud_heartbeat, hud_seen, hud_was_ready;
static u32 hud_epoch = 1, hud_session, hud_owner = 80;

static void hud_new_epoch(void) {
    if (!++hud_epoch) hud_epoch = 1;
}

static int hud_any_world(void) {
    return world() || summon_quick_world();
}

static int hud_find_wizard(u32* out_slot) {
    for (u32 i = 0; i < snapshot.count; ++i) {
        const MnmRtsActor* a = snapshot.actors + i;
        if (a->active && a->health > 0 && a->wizard && a->owner == snapshot.owner) {
            *out_slot = i;
            return 1;
        }
    }
    return 0;
}

static int hud_cancel_spell(void) {
    static const u8 cancel_prologue[8] = {0x55, 0x8b, 0xe9, 0x8b, 0x0d, 0x20, 0x45, 0x64};
    if (!same(0x509bd0, cancel_prologue, 8)) return 0;
    u32 wiz_slot = 0;
    if (!hud_find_wizard(&wiz_slot)) return 0;
    u32 pool = get((void*)0x6def58);
    void* wiz = (void*)(pool + wiz_slot * 0xe4b);
    typedef void (THIS *CancelSpellFn)(void*, u32);
    ((CancelSpellFn)0x509bd0)(wiz, 0xffffffffu);
    return 1;
}

static int hud_select_actor_slot(u32 slot, int toggle) {
    if (slot >= snapshot.count) return 0;
    const MnmRtsActor* target = snapshot.actors + slot;
    if (!target->active || target->health <= 0 || target->owner != snapshot.owner) return 0;
    for (u32 i = 0; i < 256; ++i) {
        result.selection[i] = 0;
        result.group_write[i] = 0;
        result.groups[i] = 0;
    }
    result.accepted = 1;
    result.selection_write = 1;
    result.focus_slot = UINT32_MAX;
    if (toggle) {
        for (u32 i = 0; i < snapshot.count; ++i) {
            const MnmRtsActor* a = snapshot.actors + i;
            result.selection[i] = (a->active && a->health > 0 && a->owner == snapshot.owner && a->selected) ? 1 : 0;
        }
        result.selection[slot] = result.selection[slot] ? 0 : 1;
    } else {
        result.selection[slot] = 1;
    }
    if (!publish_result()) return 0;
    policy.cycle_valid = 0;
    policy.last_valid = 0;
    click_valid = click_released = 0;
    return 1;
}

static int hud_focus_actor_slot(u32 slot) {
    if (slot == MNM_HUD_SLOT_NONE) {
        if (!hud_find_wizard(&slot)) return 0;
    }
    if (slot >= snapshot.count || !camera_ready()) return 0;
    const MnmRtsActor* target = snapshot.actors + slot;
    if (!target->active || target->health <= 0 || target->owner != snapshot.owner) return 0;
    u32 pool = get((void*)0x6def58);
    typedef void (THIS *FocusFn)(void*, void*);
    ((FocusFn)0x4f7ae0)((void*)0x689930, (void*)(pool + slot * 0xe4b));
    return 1;
}

static int hud_move_camera_cell(u32 cx, u32 cy, u32 cz) {
    if (!camera_ready()) return 0;
    u8* map = (void*)get((void*)0x689955);
    u32 mw = get(map + 4), mh = get(map + 8), ml = get(map + 12);
    if (cx >= mw || cy >= mh) return 0;
    u32 z = cz < ml ? cz : 0u;
    typedef void (THIS *PosFn)(void*, u32, u32, u32);
    ((PosFn)0x4f7a20)((void*)0x689930, cx * 32u + 16u, cy * 32u + 16u, z * 16u);
    return 1;
}

static int hud_rotate_camera(u32 clockwise) {
    if (!camera_ready()) return 0;
    u8* cam = (void*)0x689930;
    if (!readable(cam, 0x229)) return 0;
    put(cam + (clockwise ? 0x221u : 0x225u), 1u);
    return 1;
}

static int hud_select_spell_action(u32 arg0, u32 by_id) {
    if (!by_id) return spell_slot(arg0);
    u8* bar = (void*)0x6a2dd0;
    if (!readable(bar, 0x1925)) return 0;
    u32 count = get(bar + 0x1518);
    if (count > MNM_HUD_MAX_SPELL_SLOTS) return 0;
    for (u32 s = 0; s < count; ++s) {
        if (get(bar + s * 0xc6u + 0x1b5u) == MNM_HUD_SLOT_KIND_SPELL &&
            get(bar + s * 0xc6u + 0x1b1u) == arg0) {
            return spell_slot(s);
        }
    }
    return 0;
}

static void hud_actions_step(u32* p) {
    if (!mnm_hud_actions_header(p)) return;
    u32 host[11];
    u32 seq = __atomic_load_n(p + MNM_HACT_HOST_SEQ, __ATOMIC_ACQUIRE);
    if (seq & 1u) return;
    for (u32 i = 0; i < 11u; ++i)
        host[i] = __atomic_load_n(p + MNM_HACT_ALIVE + i, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (seq != __atomic_load_n(p + MNM_HACT_HOST_SEQ, __ATOMIC_ACQUIRE)) return;
    /* host[0]=alive, [1]=heartbeat, [2]=request_id, [3]=expected_epoch,
     * [4]=expected_owner, [5]=action, [6]=arg0, [7]=arg1, [8]=arg2,
     * [9..10]=reserved zero. */
    if (host[0] > 1u || host[5] > MNM_HUD_ACTION_MAX || host[9] || host[10]) return;

    u32 now = GetTickCount();
    if (host[1] != hud_heartbeat) {
        hud_heartbeat = host[1];
        hud_seen = now;
    }
    int ready = host[0] && host[1] && (now - hud_seen <= MNM_HUD_ACTIONS_LEASE_MS) &&
                hud_any_world() && capture();
    if ((!ready && hud_was_ready) ||
        (ready && (snapshot.session != hud_session || snapshot.owner != hud_owner))) {
        hud_new_epoch();
    }
    if (ready) {
        hud_session = snapshot.session;
        hud_owner = snapshot.owner;
    }
    hud_was_ready = (u32)ready;

    if (host[2] && host[2] > hud_ack) {
        hud_ack = host[2];
        hud_outcome = MNM_HUD_OUTCOME_UNAVAILABLE;
        if (ready && host[3] == hud_epoch && host[4] == snapshot.owner) {
            int ok = 0;
            switch (host[5]) {
                case MNM_HUD_ACTION_SELECT_SPELL_SLOT:
                    ok = hud_select_spell_action(host[6], host[7]);
                    break;
                case MNM_HUD_ACTION_CANCEL_SPELL:
                    ok = hud_cancel_spell();
                    break;
                case MNM_HUD_ACTION_SELECT_ACTOR:
                    ok = hud_select_actor_slot(host[6], host[7] != 0u);
                    break;
                case MNM_HUD_ACTION_FOCUS_ACTOR:
                    ok = hud_focus_actor_slot(host[6]);
                    break;
                case MNM_HUD_ACTION_CAMERA_CELL:
                    ok = hud_move_camera_cell(host[6], host[7], host[8]);
                    break;
                case MNM_HUD_ACTION_ROTATE_CAMERA:
                    ok = hud_rotate_camera(host[6]);
                    break;
                case MNM_HUD_ACTION_STOP_SELECTION:
                    ok = stop_selection();
                    break;
                case MNM_HUD_ACTION_TOGGLE_PAUSE:
                    if (original_key) {
                        original_key((void*)0x6cbb78, 0u, 0x100u, 32u, 0u);
                        ok = 1;
                    }
                    break;
                case MNM_HUD_ACTION_OPEN_MENU:
                    if (original_key) {
                        original_key((void*)0x6cbb78, 0u, 0x100u, 27u, 0u);
                        ok = 1;
                    }
                    break;
                case MNM_HUD_ACTION_SELECT_WIZARD: {
                    u32 wiz_slot = 0;
                    if (hud_find_wizard(&wiz_slot) && hud_select_actor_slot(wiz_slot, 0)) {
                        ok = host[6] ? hud_focus_actor_slot(wiz_slot) : 1;
                    }
                    break;
                }
                default:
                    ok = 0;
                    break;
            }
            hud_outcome = ok ? MNM_HUD_OUTCOME_APPLIED : MNM_HUD_OUTCOME_REFUSED;
            /* Refresh snapshot after any selection/spell action for immediate state readout. */
            if (ok) capture();
        }
    }

    u32 out[MNM_HUD_ACTIONS_WORDS - MNM_HACT_READY];
    for (u32 i = 0; i < sizeof(out) / sizeof(out[0]); ++i) out[i] = 0u;
    out[MNM_HACT_READY - MNM_HACT_READY] = (u32)ready;
    out[MNM_HACT_EPOCH - MNM_HACT_READY] = ready ? hud_epoch : 0u;
    out[MNM_HACT_OWNER - MNM_HACT_READY] = ready ? snapshot.owner : 0u;
    out[MNM_HACT_ACK_ID - MNM_HACT_READY] = hud_ack;
    out[MNM_HACT_OUTCOME - MNM_HACT_READY] = hud_outcome;
    out[MNM_HACT_ACTIVE_SPELL_SLOT - MNM_HACT_READY] = MNM_HUD_SLOT_NONE;
    out[MNM_HACT_WIZARD_SLOT - MNM_HACT_READY] = MNM_HUD_SLOT_NONE;

    if (ready) {
        out[MNM_HACT_INPUT_MODE - MNM_HACT_READY] = get((void*)0x6903e8);
        out[MNM_HACT_PAUSED - MNM_HACT_READY] = readable((void*)0x6cbb78, 0xfd5bu)
            ? (u32)(*((u8*)0x6cbb78 + 0xfd5au) != 0u) : 0u;
        out[MNM_HACT_HOVER_KIND - MNM_HACT_READY] = get((void*)0x6a5134);

        u32 selected_count = 0u;
        u32 wiz_slot = MNM_HUD_SLOT_NONE;
        u32 wiz_hp = 0u;
        for (u32 i = 0; i < snapshot.count; ++i) {
            const MnmRtsActor* a = snapshot.actors + i;
            if (!a->active || a->health <= 0 || a->owner != snapshot.owner) continue;
            if (a->selected) ++selected_count;
            if (a->wizard && wiz_slot == MNM_HUD_SLOT_NONE) {
                wiz_slot = i;
                wiz_hp = (u32)a->health;
            }
        }
        out[MNM_HACT_SELECTED_COUNT - MNM_HACT_READY] = selected_count;
        out[MNM_HACT_WIZARD_SLOT - MNM_HACT_READY] = wiz_slot;
        out[MNM_HACT_WIZARD_HEALTH - MNM_HACT_READY] = wiz_hp;

        u8* cam = (void*)0x689930;
        if (readable(cam, 0x35u)) {
            out[MNM_HACT_CAMERA_VIEW - MNM_HACT_READY] = get(cam + 0x31u);
            out[MNM_HACT_WORLD_LEFT - MNM_HACT_READY] = get(cam + 0x11u);
            out[MNM_HACT_WORLD_TOP - MNM_HACT_READY] = get(cam + 0x15u);
            out[MNM_HACT_WORLD_RIGHT - MNM_HACT_READY] = get(cam + 0x19u);
            out[MNM_HACT_WORLD_BOTTOM - MNM_HACT_READY] = get(cam + 0x1du);
        }
        if (camera_ready()) {
            u8* map = (void*)get((void*)0x689955);
            out[MNM_HACT_MAP_WIDTH - MNM_HACT_READY] = get(map + 4u);
            out[MNM_HACT_MAP_HEIGHT - MNM_HACT_READY] = get(map + 8u);
            out[MNM_HACT_MAP_LAYERS - MNM_HACT_READY] = get(map + 12u);
        }

        u8* bar = (void*)0x6a2dd0;
        if (readable(bar, 0x1925u)) {
            u32 count = get(bar + 0x1518u);
            if (count > MNM_HUD_MAX_SPELL_SLOTS) count = MNM_HUD_MAX_SPELL_SLOTS;
            u32 active_slot = get(bar + 0x1908u);
            if (active_slot >= count) active_slot = MNM_HUD_SLOT_NONE;
            out[MNM_HACT_SPELL_SLOT_COUNT - MNM_HACT_READY] = count;
            out[MNM_HACT_ACTIVE_SPELL_SLOT - MNM_HACT_READY] = active_slot;
            for (u32 s = 0; s < count; ++s) {
                u32 base = (MNM_HACT_SLOTS_FIRST - MNM_HACT_READY) + s * MNM_HUD_SLOT_WORDS;
                out[base + 0u] = get(bar + s * 0xc6u + 0x1b5u);
                out[base + 1u] = get(bar + s * 0xc6u + 0x1b1u);
                out[base + 2u] = (s == active_slot) ? MNM_HUD_SLOT_FLAG_SELECTED : 0u;
            }
        }
    }

    u32 eseq = __atomic_load_n(p + MNM_HACT_ENGINE_SEQ, __ATOMIC_RELAXED);
    __atomic_store_n(p + MNM_HACT_ENGINE_SEQ, eseq + 1u, __ATOMIC_SEQ_CST);
    for (u32 i = 0; i < sizeof(out) / sizeof(out[0]); ++i)
        __atomic_store_n(p + MNM_HACT_READY + i, out[i], __ATOMIC_RELAXED);
    __atomic_store_n(p + MNM_HACT_ENGINE_SEQ, eseq + 2u, __ATOMIC_RELEASE);
}

__declspec(dllexport) void WIN RtsHudActionsV1(u32* words, u32 bytes) {
    u32 error = GetLastError();
    if (enabled && bytes == MNM_HUD_ACTIONS_BYTES && words && owned_thread()) {
        hud_actions_step(words);
    }
    SetLastError(error);
}
