/* Included after idle_creatures.h in bridge.c. Executed only on the World/input
 * owner thread. Reads host semantic HUD action requests and publishes read-only
 * HUD state (vitals, mana, control limit, spell/item bar, active units) over
 * the versioned pointer-free hud_actions_v1 (V3) channel. Also owns the live
 * native-HUD ownership lease and #1 post-scene HUD group bypass (0x46ecf0..0x46ed99). */
#include "../../protocols/include/mnm/hud_actions_v1.h"

static u32 hud_ack, hud_outcome, hud_heartbeat, hud_seen, hud_was_ready;
static u32 hud_epoch = 1, hud_session, hud_owner = 80;
static u32 hud_native_active_live, hud_bypass_disabled_checked, hud_bypass_disabled;
static u32 hud_bypass_group1_count, hud_group1_installed;

static const u32 mnm_hud_group1_resume __asm__("mnm_hud_group1_resume") __attribute__((used)) = 0x46ecf5u;
static const u32 mnm_hud_group1_skip   __asm__("mnm_hud_group1_skip")   __attribute__((used)) = 0x46ed99u;

static int hud_bypass_env_disabled(void) {
    if (!hud_bypass_disabled_checked) {
        hud_bypass_disabled_checked = 1u;
        char flag[4];
        u32 n = GetEnvironmentVariableA("MNM_NATIVE_HUD_BYPASS", flag, sizeof flag);
        if (n == 1u && flag[0] == '0') hud_bypass_disabled = 1u;
    }
    return hud_bypass_disabled != 0u;
}

static int hud_any_world(void) {
    return world() || summon_quick_world();
}

static int hud_native_bypass_active(void) {
    if (!enabled || !hud_native_active_live || hud_bypass_env_disabled() || !owned_thread())
        return 0;
    if ((GetTickCount() - hud_seen) > MNM_HUD_ACTIONS_LEASE_MS)
        return 0;
    return hud_any_world();
}

static int hud_group1_bypass_check(void) __asm__("mnm_hud_group1_bypass_check") __attribute__((used));
static int hud_group1_bypass_check(void) {
    const u32 error = GetLastError();
    if (!hud_native_bypass_active()) {
        SetLastError(error);
        return 0;
    }
    /* Preserve spell/item bar non-drawing state in 0x6a2dd0:
     * - Advance selection frame counter (+0x191c mod 12).
     * - On rare ticks with pending cooldown/item-charge expiry (+0x183c != 0),
     *   run original 0x4d69e0 so 0x4d53d0 updates charges/slots, while still
     *   skipping the remaining 7 post-scene HUD draws (0x46ed03..0x46ed99). */
    u8* bar = (u8*)0x6a2dd0u;
    if (readable((void*)0x6a2dd4u, 4u) && get((void*)0x6a2dd4u) != 0u &&
        readable(bar, 0x1924u) && get(bar + 0x1876u) != 0u && bar[0x1920u] == 0u) {
        if (get(bar + 0x183cu) != 0u) {
            typedef void (THIS *SpellBarUpdateFn)(void*);
            ((SpellBarUpdateFn)0x4d69e0u)(bar);
        } else {
            u32 anim = get(bar + 0x191cu) + 1u;
            if (anim >= 12u) anim = 0u;
            put(bar + 0x191cu, anim);
        }
    }
    ++hud_bypass_group1_count;
    SetLastError(error);
    return 1;
}

static void __attribute__((naked)) hud_group1_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n call mnm_hud_group1_bypass_check\n"
        "testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n jmp *mnm_hud_group1_skip\n"
        "1: popal\n popfl\n movl 0x6a2dd4, %eax\n jmp *mnm_hud_group1_resume\n");
}

static void hud_group1_bypass_install(void) {
    if (hud_group1_installed || hud_bypass_env_disabled()) return;
    static const u8 expected_entry[5] = {0xa1, 0xd4, 0x2d, 0x6a, 0x00};
    static const u8 expected_skip[5]  = {0xa1, 0x7c, 0xdf, 0x6d, 0x00};
    static const u8 expected_bar[5]   = {0x51, 0x53, 0x56, 0x8b, 0xf1};
    if (!same(0x46ecf0u, expected_entry, 5u) ||
        !same(0x46ed99u, expected_skip, 5u) ||
        !same(0x4d69e0u, expected_bar, 5u)) {
        return;
    }
    u32 old = 0u, unused = 0u;
    if (!VirtualProtect((void*)0x46ecf0u, 5u, 0x40u, &old)) return;
    *(u8*)0x46ecf0u = 0xe9u;
    put((void*)0x46ecf1u, (u32)&hud_group1_entry - 0x46ecf5u);
    FlushInstructionCache(GetCurrentProcess(), (void*)0x46ecf0u, 5u);
    VirtualProtect((void*)0x46ecf0u, 5u, old, &unused);
    hud_group1_installed = 1u;
}

static u32 hud_query_peer_u32(const char* dll_name, const char* proc_name) {
    typedef u32 (WIN *CountFn)(void);
    void* mod = GetModuleHandleA(dll_name);
    if (!mod) return 0u;
    CountFn fn = (CountFn)GetProcAddress(mod, proc_name);
    return fn ? fn() : 0u;
}

static void hud_new_epoch(void) {
    if (!++hud_epoch) hud_epoch = 1;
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

static u32 hud_actor_max_health(u8* actor, u32 fallback_hp) {
    static const u8 max_hp_prologue[7] = {0x56, 0x8b, 0xb1, 0xac, 0x00, 0x00, 0x00};
    u8* profile = (void*)get(actor + 0xac);
    if (readable(profile, 0x20) && same(0x5075f0, max_hp_prologue, 7)) {
        typedef int (THIS *MaxHpFn)(void*);
        int mh = ((MaxHpFn)0x5075f0)(actor);
        if (mh > 0 && mh < 65536) return (u32)mh;
    }
    return fallback_hp > 0 ? fallback_hp : 1u;
}

static u32 hud_actor_faction(u32 owner, u32 local_owner) {
    if (owner == local_owner) return MNM_HUD_FACTION_FRIENDLY;
    if (owner < 8u && local_owner < 8u && readable((void*)0x643a80, 8u * 0x154u)) {
        u8 rel = *(const u8*)(0x643a80u + owner * 0x154u + 0x18u + local_owner);
        if (rel != 0u) return MNM_HUD_FACTION_FRIENDLY;
        return MNM_HUD_FACTION_ENEMY;
    }
    return MNM_HUD_FACTION_NEUTRAL;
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

static int hud_select_all_friendly(void) {
    for (u32 i = 0; i < 256; ++i) {
        result.selection[i] = 0;
        result.group_write[i] = 0;
        result.groups[i] = 0;
    }
    u32 chosen = 0u;
    for (u32 i = 0; i < snapshot.count; ++i) {
        const MnmRtsActor* a = snapshot.actors + i;
        if (a->active && a->health > 0 && a->owner == snapshot.owner && !a->wizard) {
            result.selection[i] = 1;
            ++chosen;
        }
    }
    if (!chosen) {
        u32 wiz_slot = 0u;
        if (!hud_find_wizard(&wiz_slot)) return 0;
        result.selection[wiz_slot] = 1;
    }
    result.accepted = 1;
    result.selection_write = 1;
    result.focus_slot = UINT32_MAX;
    if (!publish_result()) return 0;
    policy.cycle_valid = 0;
    policy.last_valid = 0;
    click_valid = click_released = 0;
    return 1;
}

static int hud_order_move_cell(u32 cx, u32 cy, u32 cz) {
    if (!camera_ready()) return 0;
    u8* map = (void*)get((void*)0x689955);
    u32 mw = get(map + 4u), mh = get(map + 8u), ml = get(map + 12u);
    if (cx >= mw || cy >= mh) return 0;
    u32 z = cz < ml ? cz : 0u;
    if (cx > 65535u || cy > 65535u || z > 65535u) return 0;

    u32 selected = 0u;
    for (u32 i = 0; i < snapshot.count; ++i) {
        const MnmRtsActor* a = snapshot.actors + i;
        if (a->active && a->health > 0 && a->owner == snapshot.owner && a->selected) {
            ++selected;
        }
    }
    if (!selected) return 0;

    u8* manager = (void*)0x6a2898;
    u32 capacity = get(manager + 0x28u), cursor = get(manager + 0x30u), base = get(manager + 0x24u);
    if (!get(manager + 0x34u) || !capacity || capacity > 65536u || cursor > capacity) return 0;
    u32 index = (cursor ? cursor : capacity) - 1u;
    if (index > (UINT32_MAX - base) / 21u) return 0;
    u8* node = (void*)(base + index * 21u);
    if (!readable(node, 21u) || get(node + 12u) > get(node + 4u) ||
        get(node + 4u) - get(node + 12u) < selected * 21u ||
        !readable((void*)get(node + 8u), selected * 21u) ||
        !readable((void*)get(node), 20u)) {
        return 0;
    }

    typedef void (THIS *SubmitFn)(void*, const void*);
    for (u32 i = 0; i < snapshot.count; ++i) {
        const MnmRtsActor* a = snapshot.actors + i;
        if (!a->active || a->health <= 0 || a->owner != snapshot.owner || !a->selected) continue;
        u8 command[21] = {0};
        put(command + 4u, 5u);
        put(command + 8u, sizeof(command));
        command[12] = (u8)i;
        command[13] = (u8)cx; command[14] = (u8)(cx >> 8);
        command[15] = (u8)cy; command[16] = (u8)(cy >> 8);
        command[17] = (u8)z;  command[18] = (u8)(z >> 8);
        command[19] = 0u;
        command[20] = 0u;
        ((SubmitFn)0x537bd0)((void*)0x6a2898, command);
    }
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

/* Activate either a spell slot (kind == 0) or an item slot (kind == 1) on the
 * live bar via the verified 0x4d4d60 handler. */
static int hud_activate_bar_slot(u32 slot) {
    static const u8 slot_prologue[8] = {0x83, 0xec, 0x14, 0x55, 0x56, 0x8b, 0xf1, 0x57};
    u8* bar = (void*)0x6a2dd0;
    if (!readable(bar, 0x1925u) || !same(0x4d4d60, slot_prologue, 8)) return 0;
    u32 count = get(bar + 0x1518u);
    if (count > MNM_HUD_MAX_SPELL_SLOTS || slot >= count) return 0;
    u8* actor = (void*)get(bar + 0x18ecu);
    u32 pool = get((void*)0x6def58);
    if (!readable(actor, 0xe4bu)) return 0;
    u32 index = get(actor);
    if (index >= snapshot.count || actor != (u8*)(pool + index * 0xe4bu) ||
        !snapshot.actors[index].active || snapshot.actors[index].health <= 0 ||
        !snapshot.actors[index].wizard || snapshot.actors[index].owner != snapshot.owner) {
        return 0;
    }
    u32 kind = get(bar + slot * 0xc6u + 0x1b5u);
    if (kind > MNM_HUD_SLOT_KIND_ITEM) return 0;
    if (kind == MNM_HUD_SLOT_KIND_SPELL && get(bar + 0x1908u) == slot) return 1;
    typedef u32 (THIS *SlotFn)(void*, u32);
    ((SlotFn)0x4d4d60)(bar, slot);
    return 1;
}

static int hud_select_spell_action(u32 arg0, u32 by_id) {
    if (!by_id) return hud_activate_bar_slot(arg0);
    u8* bar = (void*)0x6a2dd0;
    if (!readable(bar, 0x1925u)) return 0;
    u32 count = get(bar + 0x1518u);
    if (count > MNM_HUD_MAX_SPELL_SLOTS) return 0;
    for (u32 s = 0; s < count; ++s) {
        if (get(bar + s * 0xc6u + 0x1b5u) == MNM_HUD_SLOT_KIND_SPELL &&
            get(bar + s * 0xc6u + 0x1b1u) == arg0) {
            return hud_activate_bar_slot(s);
        }
    }
    return 0;
}

static void hud_pack_unit(u32* dst, u32 slot, u8* p, const MnmRtsActor* a, u32 faction) {
    u32 uflags = 0u;
    if (a->selected) uflags |= MNM_HUD_UNIT_FLAG_SELECTED;
    if (a->wizard) uflags |= MNM_HUD_UNIT_FLAG_WIZARD;
    if (get(p + 0xfcu) != 0u) uflags |= MNM_HUD_UNIT_FLAG_PRODUCING;
    if (get(p + 0x8d1u) != 0u) uflags |= MNM_HUD_UNIT_FLAG_HASTE;
    if (get(p + 0x8d5u) != 0u) uflags |= MNM_HUD_UNIT_FLAG_POISON;
    if (get(p + 0x744u) != 0u) uflags |= MNM_HUD_UNIT_FLAG_SHIELD;
    if (get(p + 0x798u) != 0u) uflags |= MNM_HUD_UNIT_FLAG_INVISIBLE;
    if (get(p + 0x108u) != 0u) uflags |= MNM_HUD_UNIT_FLAG_LEVITATE;

    u32 hp = a->health > 0 ? (u32)a->health : 0u;
    u32 mh = hud_actor_max_health(p, hp);
    if (hp > 65535u) hp = 65535u;
    if (mh > 65535u) mh = 65535u;
    if (mh < hp) mh = hp;

    u32 cx = get(p + 8u) & 0x3ffu;
    u32 cy = get(p + 12u) & 0x3ffu;
    u32 cz = get(p + 16u) & 0x3ffu;
    u32 action = get(p + 0x5fcu) & 0xffu;

    dst[0] = (slot & 0xffu) | ((a->type & 0xffu) << 8) | ((faction & 0x3u) << 16) | (uflags << 18);
    dst[1] = (hp & 0xffffu) | ((mh & 0xffffu) << 16);
    dst[2] = cx | (cy << 10) | (cz << 20);
    dst[3] = (a->owner & 0xffu) | (action << 8);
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
    if (host[0] > 1u || host[5] > MNM_HUD_ACTION_MAX ||
        (host[9] & ~MNM_HUD_HOST_ALL_FLAGS) != 0u || host[10]) return;

    u32 now = GetTickCount();
    if (host[1] != hud_heartbeat) {
        hud_heartbeat = host[1];
        hud_seen = now;
    }
    int ready = host[0] && host[1] && (now - hud_seen <= MNM_HUD_ACTIONS_LEASE_MS) &&
                hud_any_world() && capture();
    hud_native_active_live = (ready && (host[9] & MNM_HUD_HOST_FLAG_NATIVE_HUD_ACTIVE)) ? 1u : 0u;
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
                case MNM_HUD_ACTION_SELECT_ALL:
                    ok = hud_select_all_friendly();
                    break;
                case MNM_HUD_ACTION_ORDER_MOVE_CELL:
                    ok = hud_order_move_cell(host[6], host[7], host[8]);
                    break;
                default:
                    ok = 0;
                    break;
            }
            hud_outcome = ok ? MNM_HUD_OUTCOME_APPLIED : MNM_HUD_OUTCOME_REFUSED;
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
    out[MNM_HACT_CAMERA_CELL_X - MNM_HACT_READY] = 0xffffffffu;
    out[MNM_HACT_CAMERA_CELL_Y - MNM_HACT_READY] = 0xffffffffu;
    out[MNM_HACT_BYPASS_HUD_GROUP1 - MNM_HACT_READY] = hud_bypass_group1_count;
    out[MNM_HACT_BYPASS_MINIMAP - MNM_HACT_READY] =
        hud_query_peer_u32("MnmMinimapWriters.dll", "MinimapBypassCountV1");
    out[MNM_HACT_BYPASS_POST_QUEUE - MNM_HACT_READY] =
        hud_query_peer_u32("MnmScene.dll", "ScenePostQueueBypassCountV1");

    if (ready) {
        u32 pool = get((void*)0x6def58);
        out[MNM_HACT_INPUT_MODE - MNM_HACT_READY] = get((void*)0x6903e8);
        out[MNM_HACT_PAUSED - MNM_HACT_READY] = readable((void*)0x6cbb78, 0xfd5bu)
            ? (u32)(*((u8*)0x6cbb78 + 0xfd5au) != 0u) : 0u;
        out[MNM_HACT_HOVER_KIND - MNM_HACT_READY] = get((void*)0x6a5134);

        u32 selected_count = 0u;
        u32 wiz_slot = MNM_HUD_SLOT_NONE;
        u32 wiz_hp = 0u, wiz_max_hp = 0u, wiz_mana = 0u, wiz_max_mana = 0u;
        u32 control_used = 0u, control_limit = 0u, mana_producers = 0u;
        u32 enemy_wiz_hp = 0u, enemy_wiz_max_hp = 0u;
        for (u32 i = 0; i < snapshot.count; ++i) {
            const MnmRtsActor* a = snapshot.actors + i;
            if (!a->active || a->health <= 0) continue;
            u8* ap = (void*)(pool + i * 0xe4bu);
            if (a->owner == snapshot.owner) {
                if (a->selected) ++selected_count;
                if (get(ap + 0xfcu) != 0u) ++mana_producers;
                if (a->wizard && wiz_slot == MNM_HUD_SLOT_NONE) {
                    wiz_slot = i;
                    wiz_hp = (u32)a->health;
                    wiz_max_hp = hud_actor_max_health(ap, wiz_hp);
                    u32 raw_mana = get(ap + 0xe8u);
                    wiz_mana = ((int)raw_mana > 0) ? (raw_mana >> 8) : 0u;
                    wiz_max_mana = get(ap + 0xecu);
                    control_used = get(ap + 0x8f5u);
                    control_limit = get(ap + 0x8f1u);
                }
            } else if (a->wizard && enemy_wiz_max_hp == 0u &&
                       hud_actor_faction(a->owner, snapshot.owner) == MNM_HUD_FACTION_ENEMY) {
                enemy_wiz_hp = (u32)a->health;
                enemy_wiz_max_hp = hud_actor_max_health(ap, enemy_wiz_hp);
            }
        }
        out[MNM_HACT_SELECTED_COUNT - MNM_HACT_READY] = selected_count;
        out[MNM_HACT_WIZARD_SLOT - MNM_HACT_READY] = wiz_slot;
        out[MNM_HACT_WIZARD_HEALTH - MNM_HACT_READY] = wiz_hp;
        out[MNM_HACT_WIZARD_MAX_HEALTH - MNM_HACT_READY] = wiz_max_hp;
        out[MNM_HACT_WIZARD_MANA - MNM_HACT_READY] = wiz_mana;
        out[MNM_HACT_WIZARD_MAX_MANA - MNM_HACT_READY] = wiz_max_mana;
        out[MNM_HACT_CONTROL_USED - MNM_HACT_READY] = control_used;
        out[MNM_HACT_CONTROL_LIMIT - MNM_HACT_READY] = control_limit;
        if (readable((void*)0x5e1904, 8u)) {
            out[MNM_HACT_MANA_PERIOD - MNM_HACT_READY] = get((void*)0x5e1904);
            out[MNM_HACT_MANA_RATE - MNM_HACT_READY] = get((void*)0x5e1908);
        }
        out[MNM_HACT_MANA_PRODUCERS - MNM_HACT_READY] = mana_producers;
        out[MNM_HACT_ENEMY_WIZARD_HEALTH - MNM_HACT_READY] = enemy_wiz_hp;
        out[MNM_HACT_ENEMY_WIZARD_MAX_HEALTH - MNM_HACT_READY] = enemy_wiz_max_hp;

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
        if (readable((void*)0x689ba1u, 0x6188u)) {
            out[MNM_HACT_CAMERA_CELL_X - MNM_HACT_READY] = get((void*)(0x689ba1u + 0x6180u));
            out[MNM_HACT_CAMERA_CELL_Y - MNM_HACT_READY] = get((void*)(0x689ba1u + 0x6184u));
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
                u32 kind = get(bar + s * 0xc6u + 0x1b5u);
                u32 id = get(bar + s * 0xc6u + 0x1b1u);
                u32 overlay = get(bar + s * 0xc6u + 0x139u);
                u32 slot_count = get(bar + s * 0xc6u + 0x176u);
                u32 icon_frame = get(bar + s * 0xc6u + 0x155u);
                u32 tooltip_id = get(bar + s * 0xc6u + 0x131u);
                u32 mana_cost = 0u;
                if (kind == MNM_HUD_SLOT_KIND_SPELL && id < 103u &&
                    readable((void*)(0x6b1270u + id * 0x2d1u), 4u)) {
                    mana_cost = get((void*)(0x6b1270u + id * 0x2d1u));
                }
                u32 flags = 0u;
                if (s == active_slot) flags |= MNM_HUD_SLOT_FLAG_SELECTED;
                if (overlay == 2u) flags |= MNM_HUD_SLOT_FLAG_DISABLED;
                if (kind == MNM_HUD_SLOT_KIND_ITEM || wiz_mana >= mana_cost) {
                    flags |= MNM_HUD_SLOT_FLAG_AFFORDABLE;
                }
                out[base + 0u] = kind;
                out[base + 1u] = id;
                out[base + 2u] = flags;
                out[base + 3u] = mana_cost;
                out[base + 4u] = slot_count;
                out[base + 5u] = (icon_frame & 0xffffu) | ((tooltip_id & 0xffffu) << 16);
            }
        }

        /* Pack up to 64 active living units in priority order:
         * 0=local wizard, 1=selected friendly, 2=other friendly, 3=visible hostile/neutral. */
        u32 unit_count = 0u;
        for (u32 pass = 0; pass < 4u && unit_count < MNM_HUD_MAX_UNITS; ++pass) {
            for (u32 i = 0; i < snapshot.count && unit_count < MNM_HUD_MAX_UNITS; ++i) {
                const MnmRtsActor* a = snapshot.actors + i;
                if (!a->active || a->health <= 0) continue;
                u8* ap = (void*)(pool + i * 0xe4bu);
                u32 faction = hud_actor_faction(a->owner, snapshot.owner);
                int match = 0;
                if (pass == 0u) {
                    match = (a->owner == snapshot.owner && a->wizard);
                } else if (pass == 1u) {
                    match = (a->owner == snapshot.owner && !a->wizard && a->selected);
                } else if (pass == 2u) {
                    match = (a->owner == snapshot.owner && !a->wizard && !a->selected);
                } else {
                    if (a->owner == snapshot.owner) continue;
                    /* Only publish non-owned units sighted by the local player. */
                    if (snapshot.owner < 8u && !get(ap + 0x24u + snapshot.owner * 4u)) continue;
                    match = 1;
                }
                if (!match) continue;
                u32 ubase = (MNM_HACT_UNITS_FIRST - MNM_HACT_READY) + unit_count * MNM_HUD_UNIT_WORDS;
                hud_pack_unit(out + ubase, i, ap, a, faction);
                ++unit_count;
            }
        }
        out[MNM_HACT_UNIT_COUNT - MNM_HACT_READY] = unit_count;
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

__declspec(dllexport) u32 WIN RtsControlsNativeHudActiveV1(void) {
    u32 error = GetLastError();
    u32 active = hud_native_bypass_active() ? 1u : 0u;
    SetLastError(error);
    return active;
}
