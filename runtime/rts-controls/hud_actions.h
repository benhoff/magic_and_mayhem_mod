/* Included after idle_creatures.h in bridge.c. Executed only on the World/input
 * owner thread (except RtsControlsNativeCursorActiveV1 which is an atomic load).
 * Reads host semantic HUD action requests and publishes read-only HUD, dialogue
 * card, and confirmation modal state over the versioned pointer-free
 * hud_actions_v1 (V5) channel. Also owns the live native-HUD ownership lease,
 * #1 post-scene HUD group bypass (0x46ecf0..0x46ed99), #6 legacy tooltip/alert/
 * speech/modal blit bypasses (0x4db7e0 / 0x4d84b0 / 0x5746b0 / 0x4cfa70),
 * alert capture (0x4d86e0), and ConfirmDialog lifecycle hooks (0x4cf3b0/0x4cefa0). */
#include "../../protocols/include/mnm/hud_actions_v1.h"

static u32 hud_ack, hud_outcome, hud_heartbeat, hud_seen, hud_was_ready;
static u32 hud_epoch = 1, hud_session, hud_owner = 80;
static u32 hud_native_active_live, hud_native_cursor_live, hud_native_overlays_live;
static u32 hud_bypass_disabled_checked, hud_bypass_disabled;
static u32 hud_bypass_group1_count, hud_bypass_overlay_count;
static u32 hud_group1_installed, hud_overlay_hooks_installed;
static u32* hud_words_live;

typedef struct {
    u32 seq;
    u32 ttl;
    char text[MNM_HUD_ALERT_TEXT_BYTES];
} HudCapturedAlert;

static HudCapturedAlert hud_alerts[MNM_HUD_MAX_ALERTS];
static u32 hud_alert_seq;

static u32 hud_modal_active, hud_modal_dlg, hud_modal_seq;
static u32 hud_modal_btn_count, hud_modal_owner_screen;
static char hud_modal_prompt[MNM_HUD_MODAL_PROMPT_BYTES];
static char hud_modal_btn0[MNM_HUD_MODAL_BTN_BYTES];
static char hud_modal_btn1[MNM_HUD_MODAL_BTN_BYTES];

static u32 hud_out_buf[MNM_HUD_ACTIONS_WORDS - MNM_HACT_READY];
static u32 hud_modal_out_buf[MNM_HUD_ACTIONS_WORDS - MNM_HACT_READY];

static const u32 mnm_hud_group1_resume __asm__("mnm_hud_group1_resume") __attribute__((used)) = 0x46ecf5u;
static const u32 mnm_hud_group1_skip   __asm__("mnm_hud_group1_skip")   __attribute__((used)) = 0x46ed99u;
static const u32 mnm_hud_tooltip_resume __asm__("mnm_hud_tooltip_resume") __attribute__((used)) = 0x4db7e7u;
static const u32 mnm_hud_alert_draw_resume __asm__("mnm_hud_alert_draw_resume") __attribute__((used)) = 0x4d84b6u;
static const u32 mnm_hud_alert_add_resume __asm__("mnm_hud_alert_add_resume") __attribute__((used)) = 0x4d86e8u;
static const u32 mnm_hud_speech_draw_resume __asm__("mnm_hud_speech_draw_resume") __attribute__((used)) = 0x5746b5u;
static const u32 mnm_hud_confirm_open_resume __asm__("mnm_hud_confirm_open_resume") __attribute__((used)) = 0x4cf3b7u;
static const u32 mnm_hud_confirm_destroy_resume __asm__("mnm_hud_confirm_destroy_resume") __attribute__((used)) = 0x4cefa7u;
static const u32 mnm_hud_confirm_draw_resume __asm__("mnm_hud_confirm_draw_resume") __attribute__((used)) = 0x4cfa78u;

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
    return local_world_allowing_dialogue(5u) || local_world_allowing_dialogue(1u);
}

static int hud_native_bypass_active(void) {
    if (!enabled || !hud_native_active_live || hud_bypass_env_disabled() || !owned_thread())
        return 0;
    if ((GetTickCount() - hud_seen) > MNM_HUD_ACTIONS_LEASE_MS)
        return 0;
    return hud_any_world();
}

static int hud_native_overlays_active(void) {
    return hud_native_overlays_live && hud_native_bypass_active();
}

static void hud_copy_ascii(char* dst, u32 cap, const char* raw, int keep_newlines) {
    if (cap == 0u) return;
    u32 n = 0u;
    if (raw && readable(raw, 1u)) {
        for (u32 i = 0u; i + 1u < cap; ++i) {
            if (!readable(raw + i, 1u)) break;
            u8 ch = (u8)raw[i];
            if (ch == 0u) break;
            if (ch == '\r') continue;
            if (ch == '\n') {
                dst[n++] = keep_newlines ? '\n' : ' ';
            } else if (ch == '\t') {
                dst[n++] = ' ';
            } else if (ch >= 32u && ch <= 126u) {
                dst[n++] = (char)ch;
            }
        }
    }
    while (n > 0u && dst[n - 1u] == ' ') --n;
    for (u32 i = n; i < cap; ++i) dst[i] = '\0';
}

static u32 hud_query_peer_u32(const char* dll_name, const char* proc_name);

static void hud_pack_modal_fields(u32* out) {
    out[MNM_HACT_MODAL_ACTIVE - MNM_HACT_READY] = hud_modal_active ? 1u : 0u;
    out[MNM_HACT_MODAL_SEQ - MNM_HACT_READY] = hud_modal_active ? hud_modal_seq : 0u;
    out[MNM_HACT_MODAL_BTN_COUNT - MNM_HACT_READY] = hud_modal_active ? hud_modal_btn_count : 0u;
    out[MNM_HACT_MODAL_OWNER_SCREEN - MNM_HACT_READY] = hud_modal_active ? hud_modal_owner_screen : 0u;
    if (hud_modal_active) {
        copy(&out[MNM_HACT_MODAL_PROMPT_FIRST - MNM_HACT_READY], hud_modal_prompt, MNM_HUD_MODAL_PROMPT_BYTES);
        copy(&out[MNM_HACT_MODAL_BTN0_FIRST - MNM_HACT_READY], hud_modal_btn0, MNM_HUD_MODAL_BTN_BYTES);
        copy(&out[MNM_HACT_MODAL_BTN1_FIRST - MNM_HACT_READY], hud_modal_btn1, MNM_HUD_MODAL_BTN_BYTES);
    }
}

static void hud_actions_publish_modal_only(u32* p) {
    if (!p || !mnm_hud_actions_header(p)) return;
    u32* out = hud_modal_out_buf;
    for (u32 i = 0u; i < MNM_HUD_ACTIONS_WORDS - MNM_HACT_READY; ++i) out[i] = 0u;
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
    out[MNM_HACT_BYPASS_CURSOR_OVERLAY - MNM_HACT_READY] =
        hud_bypass_overlay_count + hud_query_peer_u32("MnmDraw.dll", "NativeDrawCursorSkippedV1");
    hud_pack_modal_fields(out);

    u32 eseq = __atomic_load_n(p + MNM_HACT_ENGINE_SEQ, __ATOMIC_RELAXED);
    __atomic_store_n(p + MNM_HACT_ENGINE_SEQ, eseq + 1u, __ATOMIC_SEQ_CST);
    for (u32 i = 0u; i < MNM_HUD_ACTIONS_WORDS - MNM_HACT_READY; ++i)
        __atomic_store_n(p + MNM_HACT_READY + i, out[i], __ATOMIC_RELAXED);
    __atomic_store_n(p + MNM_HACT_ENGINE_SEQ, eseq + 2u, __ATOMIC_RELEASE);
}

static void hud_alerts_push(const char* raw, u32 duration) {
    if (!raw || !readable(raw, 1u)) return;
    char clean[MNM_HUD_ALERT_TEXT_BYTES];
    u32 out_len = 0u;
    for (u32 i = 0u; i < MNM_HUD_ALERT_TEXT_BYTES - 1u; ++i) {
        if (!readable(raw + i, 1u)) break;
        u8 ch = (u8)raw[i];
        if (ch == 0u) break;
        if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
        if (ch >= 32u && ch <= 126u) {
            clean[out_len++] = (char)ch;
        }
    }
    while (out_len > 0u && clean[out_len - 1u] == ' ') --out_len;
    clean[out_len] = '\0';
    if (out_len == 0u) return;

    u32 ttl = duration > 0u ? duration : 80u;
    if (ttl > 65535u) ttl = 65535u;
    ++hud_alert_seq;

    /* Avoid duplicate consecutive spam with identical text by refreshing TTL. */
    if (hud_alerts[0].ttl > 0u) {
        int same_msg = 1;
        for (u32 i = 0u; i <= out_len; ++i) {
            if (hud_alerts[0].text[i] != clean[i]) { same_msg = 0; break; }
        }
        if (same_msg) {
            hud_alerts[0].seq = hud_alert_seq;
            hud_alerts[0].ttl = ttl;
            return;
        }
    }
    for (u32 i = MNM_HUD_MAX_ALERTS - 1u; i > 0u; --i) {
        copy(&hud_alerts[i], &hud_alerts[i - 1u], sizeof(hud_alerts[0]));
    }
    hud_alerts[0].seq = hud_alert_seq;
    hud_alerts[0].ttl = ttl;
    for (u32 i = 0u; i < MNM_HUD_ALERT_TEXT_BYTES; ++i) {
        hud_alerts[0].text[i] = (i <= out_len) ? clean[i] : '\0';
    }
}

static void hud_alerts_decay(void) {
    for (u32 i = 0u; i < MNM_HUD_MAX_ALERTS; ++i) {
        if (hud_alerts[i].ttl > 0u) --hud_alerts[i].ttl;
    }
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
     * - For pending cooldown/item-charge timers (+0x183c entries at +0x17ec),
     *   decrement all timers natively without locking/drawing whenever none
     *   expire this tick; only call original 0x4d69e0 on the rare expiry tick
     *   where an entry reaches <= 1 so 0x4d53d0 compacts/removes the slot. */
    u8* bar = (u8*)0x6a2dd0u;
    if (readable((void*)0x6a2dd4u, 4u) && get((void*)0x6a2dd4u) != 0u &&
        readable(bar, 0x1924u) && get(bar + 0x1876u) != 0u && bar[0x1920u] == 0u) {
        u32 pending = get(bar + 0x183cu);
        int needs_original = 0;
        if (pending > 0u) {
            if (pending > 10u) {
                needs_original = 1;
            } else {
                for (u32 i = 0u; i < pending; ++i) {
                    i32 rem = (i32)get(bar + 0x17ecu + i * 8u + 4u);
                    if (rem <= 1) {
                        needs_original = 1;
                        break;
                    }
                }
            }
        }
        if (needs_original) {
            typedef void (THIS *SpellBarUpdateFn)(void*);
            ((SpellBarUpdateFn)0x4d69e0u)(bar);
        } else {
            for (u32 i = 0u; i < pending; ++i) {
                u32 addr = (u32)(bar + 0x17ecu + i * 8u + 4u);
                i32 rem = (i32)get((void*)addr) - 1;
                put((void*)addr, (u32)rem);
            }
            u32 anim = get(bar + 0x191cu) + 1u;
            if (anim >= 12u) anim = 0u;
            put(bar + 0x191cu, anim);
        }
    }
    ++hud_bypass_group1_count;
    SetLastError(error);
    return 1;
}

static int hud_tooltip_bypass_check(u32 self) __asm__("mnm_hud_tooltip_bypass_check") __attribute__((used));
static int hud_tooltip_bypass_check(u32 self) {
    const u32 error = GetLastError();
    if (self == 0x657fe8u && hud_native_bypass_active()) {
        ++hud_bypass_overlay_count;
        SetLastError(error);
        return 1;
    }
    SetLastError(error);
    return 0;
}

static int hud_alert_draw_bypass_check(u32 self) __asm__("mnm_hud_alert_draw_bypass_check") __attribute__((used));
static int hud_alert_draw_bypass_check(u32 self) {
    const u32 error = GetLastError();
    if (self == 0x6ddf78u && hud_native_bypass_active()) {
        /* Preserve exact per-line countdown semantics from 0x4d84b0 without
         * blitting the legacy 800x600 chat/alert surface onto 0x6a49e0. */
        u8* obj = (u8*)self;
        if (readable(obj, 0x160u)) {
            u32 count = get(obj + 0x15au);
            u32* timers = (u32*)get(obj + 0xcu);
            if (count > 0u && count <= 32u && timers && readable(timers, count * 4u)) {
                for (u32 i = 0u; i < count; ++i) {
                    if ((i32)timers[i] > 0) --timers[i];
                }
            }
        }
        hud_alerts_decay();
        ++hud_bypass_overlay_count;
        SetLastError(error);
        return 1;
    }
    SetLastError(error);
    return 0;
}

static void hud_alert_add_observe(u32 self, const char* text, u32 line, u32 duration)
    __asm__("mnm_hud_alert_add_observe") __attribute__((used));
static void hud_alert_add_observe(u32 self, const char* text, u32 line, u32 duration) {
    (void)line;
    const u32 error = GetLastError();
    if (self == 0x6ddf78u && enabled && owned_thread()) {
        hud_alerts_push(text, duration);
    }
    SetLastError(error);
}

static int hud_speech_draw_bypass_check(u32 self) __asm__("mnm_hud_speech_draw_bypass_check") __attribute__((used));
static int hud_speech_draw_bypass_check(u32 self) {
    const u32 error = GetLastError();
    if (self == 0x6c4838u && hud_native_overlays_active()) {
        if (readable((void*)0x5e16fcu, 4u)) put((void*)0x5e16fcu, 1u);
        ++hud_bypass_overlay_count;
        SetLastError(error);
        return 1;
    }
    SetLastError(error);
    return 0;
}

static void hud_confirm_open_observe(u32 dlg, u32 cb, const char* prompt, const char* btn0, const char* btn1)
    __asm__("mnm_hud_confirm_open_observe") __attribute__((used));
static void hud_confirm_open_observe(u32 dlg, u32 cb, const char* prompt, const char* btn0, const char* btn1) {
    const u32 error = GetLastError();
    if (enabled && owned_thread() && dlg && cb) {
        hud_modal_active = 1u;
        hud_modal_dlg = dlg;
        if (!++hud_modal_seq) hud_modal_seq = 1u;
        hud_copy_ascii(hud_modal_prompt, MNM_HUD_MODAL_PROMPT_BYTES, prompt, 1);
        hud_copy_ascii(hud_modal_btn0, MNM_HUD_MODAL_BTN_BYTES, btn0, 0);
        hud_copy_ascii(hud_modal_btn1, MNM_HUD_MODAL_BTN_BYTES, btn1, 0);
        if (hud_modal_btn0[0] == '\0') {
            hud_modal_btn0[0] = 'O'; hud_modal_btn0[1] = 'K'; hud_modal_btn0[2] = '\0';
        }
        hud_modal_btn_count = (hud_modal_btn1[0] != '\0') ? 2u : 1u;
        u32 owner_obj = readable((void*)0x6f34e0u, 4u) ? get((void*)0x6f34e0u) : 0u;
        hud_modal_owner_screen = (owner_obj && readable((void*)owner_obj, 8u)) ? get((u8*)owner_obj + 4u) : 0u;
        if (hud_words_live) hud_actions_publish_modal_only(hud_words_live);
    }
    SetLastError(error);
}

static void hud_confirm_destroy_observe(u32 dlg)
    __asm__("mnm_hud_confirm_destroy_observe") __attribute__((used));
static void hud_confirm_destroy_observe(u32 dlg) {
    const u32 error = GetLastError();
    if (enabled && owned_thread() && hud_modal_active && dlg == hud_modal_dlg) {
        hud_modal_active = 0u;
        hud_modal_dlg = 0u;
        hud_modal_btn_count = 0u;
        hud_modal_owner_screen = 0u;
        hud_modal_prompt[0] = '\0';
        hud_modal_btn0[0] = '\0';
        hud_modal_btn1[0] = '\0';
        if (hud_words_live) hud_actions_publish_modal_only(hud_words_live);
    }
    SetLastError(error);
}

static int hud_confirm_draw_check(u32 dlg) __asm__("mnm_hud_confirm_draw_check") __attribute__((used));
static int hud_confirm_draw_check(u32 dlg) {
    const u32 error = GetLastError();
    if (!enabled || !owned_thread() || !hud_words_live || !mnm_hud_actions_header(hud_words_live)) {
        SetLastError(error);
        return 0;
    }
    u32* p = hud_words_live;
    u32 host[11];
    u32 seq = __atomic_load_n(p + MNM_HACT_HOST_SEQ, __ATOMIC_ACQUIRE);
    if (!(seq & 1u)) {
        for (u32 i = 0u; i < 11u; ++i)
            host[i] = __atomic_load_n(p + MNM_HACT_ALIVE + i, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (seq == __atomic_load_n(p + MNM_HACT_HOST_SEQ, __ATOMIC_ACQUIRE) &&
            host[0] <= 1u && host[5] <= MNM_HUD_ACTION_MAX &&
            (host[9] & ~MNM_HUD_HOST_ALL_FLAGS) == 0u && host[10] == 0u) {
            u32 now = GetTickCount();
            if (host[1] != hud_heartbeat) {
                hud_heartbeat = host[1];
                hud_seen = now;
            }
            const int lease_ok = host[0] && host[1] && (now - hud_seen <= MNM_HUD_ACTIONS_LEASE_MS);
            hud_native_overlays_live = (lease_ok && (host[9] & MNM_HUD_HOST_FLAG_NATIVE_OVERLAYS_ACTIVE)) ? 1u : 0u;

            if (host[2] && host[2] > hud_ack && host[5] == MNM_HUD_ACTION_ANSWER_MODAL) {
                hud_ack = host[2];
                hud_outcome = MNM_HUD_OUTCOME_REFUSED;
                if (lease_ok && hud_modal_active && dlg == hud_modal_dlg &&
                    host[7] == hud_modal_seq && host[6] < hud_modal_btn_count &&
                    readable((void*)dlg, 0x34u) && get((void*)dlg) == 0x5c6d74u) {
                    u32 cb = get((void*)(dlg + 0x2du));
                    if (cb && readable((void*)cb, 12u)) {
                        u32 vt = get((void*)cb);
                        if (vt && readable((void*)vt, 4u)) {
                            u32 fn = get((void*)vt);
                            if (fn) {
                                typedef u32 (THIS *ConfirmCbFn)(void*, u32);
                                u32 answer = host[6];
                                hud_outcome = MNM_HUD_OUTCOME_APPLIED;
                                hud_modal_active = 0u;
                                hud_modal_dlg = 0u;
                                hud_modal_btn_count = 0u;
                                hud_modal_owner_screen = 0u;
                                hud_modal_prompt[0] = '\0';
                                hud_modal_btn0[0] = '\0';
                                hud_modal_btn1[0] = '\0';
                                hud_actions_publish_modal_only(p);
                                SetLastError(error);
                                ((ConfirmCbFn)fn)((void*)cb, answer);
                                return 1;
                            }
                        }
                    }
                }
            }
        }
    }
    hud_actions_publish_modal_only(p);
    if (hud_modal_active && dlg == hud_modal_dlg && hud_native_overlays_live && !hud_bypass_env_disabled()) {
        ++hud_bypass_overlay_count;
        SetLastError(error);
        return 1;
    }
    SetLastError(error);
    return 0;
}

static void __attribute__((naked)) hud_group1_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n call mnm_hud_group1_bypass_check\n"
        "testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n jmp *mnm_hud_group1_skip\n"
        "1: popal\n popfl\n movl 0x6a2dd4, %eax\n jmp *mnm_hud_group1_resume\n");
}

static void __attribute__((naked)) hud_tooltip_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ecx\n call mnm_hud_tooltip_bypass_check\n addl $4, %esp\n"
        "testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n ret\n"
        "1: popal\n popfl\n subl $0x0c, %esp\n pushl %esi\n pushl %edi\n movl %ecx, %esi\n"
        "jmp *mnm_hud_tooltip_resume\n");
}

static void __attribute__((naked)) hud_alert_draw_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ecx\n call mnm_hud_alert_draw_bypass_check\n addl $4, %esp\n"
        "testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n ret\n"
        "1: popal\n popfl\n pushl %ebx\n pushl %esi\n movl %ecx, %esi\n xorl %ebx, %ebx\n"
        "jmp *mnm_hud_alert_draw_resume\n");
}

static void __attribute__((naked)) hud_alert_add_entry(void) {
    /* Entry stack: [esp]=ret, [esp+4]=text, [esp+8]=line, [esp+12]=duration, ecx=this.
     * After pushfl (4) + pushal (32): args sit at +40, +44, +48. */
    __asm__ volatile(
        "pushfl\n pushal\n"
        "pushl 48(%esp)\n pushl 48(%esp)\n pushl 48(%esp)\n pushl %ecx\n"
        "call mnm_hud_alert_add_observe\n addl $16, %esp\n"
        "popal\n popfl\n"
        "subl $0x10, %esp\n movl $1, %eax\n"
        "jmp *mnm_hud_alert_add_resume\n");
}

static void __attribute__((naked)) hud_speech_draw_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ecx\n call mnm_hud_speech_draw_bypass_check\n addl $4, %esp\n"
        "testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n ret\n"
        "1: popal\n popfl\n movl 0x6d(%ecx), %eax\n testl %eax, %eax\n"
        "jmp *mnm_hud_speech_draw_resume\n");
}

static void __attribute__((naked)) hud_confirm_open_entry(void) {
    /* Entry stack: [esp]=ret, +4=cb, +8=prompt, +12=btn0, +16=btn1, ecx=this.
     * After pushfl (4) + pushal (32): args sit at +40, +44, +48, +52. */
    __asm__ volatile(
        "pushfl\n pushal\n"
        "pushl 52(%esp)\n pushl 52(%esp)\n pushl 52(%esp)\n pushl 52(%esp)\n pushl %ecx\n"
        "call mnm_hud_confirm_open_observe\n addl $20, %esp\n"
        "popal\n popfl\n"
        "pushl $-1\n pushl $0x5c1cc2\n"
        "jmp *mnm_hud_confirm_open_resume\n");
}

static void __attribute__((naked)) hud_confirm_destroy_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ecx\n call mnm_hud_confirm_destroy_observe\n addl $4, %esp\n"
        "popal\n popfl\n"
        "pushl $-1\n pushl $0x5c1c83\n"
        "jmp *mnm_hud_confirm_destroy_resume\n");
}

static void __attribute__((naked)) hud_confirm_draw_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ecx\n call mnm_hud_confirm_draw_check\n addl $4, %esp\n"
        "testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n ret\n"
        "1: popal\n popfl\n pushl %ecx\n pushl %ebx\n pushl %esi\n movl %ecx, %esi\n movl 0x5d(%esi), %eax\n"
        "jmp *mnm_hud_confirm_draw_resume\n");
}

static int hud_patch_jump(u32 site, const u8* expected, u32 len, void* target) {
    if (len < 5u || !same(site, expected, len)) return 0;
    u32 old = 0u, unused = 0u;
    if (!VirtualProtect((void*)site, len, 0x40u, &old)) return 0;
    *(u8*)site = 0xe9u;
    put((void*)(site + 1u), (u32)target - (site + 5u));
    for (u32 i = 5u; i < len; ++i) *(u8*)(site + i) = 0x90u;
    FlushInstructionCache(GetCurrentProcess(), (void*)site, len);
    VirtualProtect((void*)site, len, old, &unused);
    return 1;
}

static void hud_group1_bypass_install(void) {
    if (!hud_group1_installed && !hud_bypass_env_disabled()) {
        static const u8 expected_entry[5] = {0xa1, 0xd4, 0x2d, 0x6a, 0x00};
        static const u8 expected_skip[5]  = {0xa1, 0x7c, 0xdf, 0x6d, 0x00};
        static const u8 expected_bar[5]   = {0x51, 0x53, 0x56, 0x8b, 0xf1};
        if (same(0x46ed99u, expected_skip, 5u) && same(0x4d69e0u, expected_bar, 5u) &&
            hud_patch_jump(0x46ecf0u, expected_entry, 5u, (void*)&hud_group1_entry)) {
            hud_group1_installed = 1u;
        }
    }
    if (!hud_overlay_hooks_installed) {
        /* Always capture alerts (0x4d86e0) and ConfirmDialog lifecycle (0x4cf3b0/0x4cefa0/0x4cfa70);
         * bypass legacy 800x600 draws (0x4d84b0, 0x4db7e0, 0x5746b0, 0x4cfa70) only while the
         * matching native host flag is active and MNM_NATIVE_HUD_BYPASS != 0. */
        static const u8 expected_add[8]             = {0x83, 0xec, 0x10, 0xb8, 0x01, 0x00, 0x00, 0x00};
        static const u8 expected_draw[6]            = {0x53, 0x56, 0x8b, 0xf1, 0x33, 0xdb};
        static const u8 expected_tooltip[7]         = {0x83, 0xec, 0x0c, 0x56, 0x57, 0x8b, 0xf1};
        static const u8 expected_speech_draw[5]     = {0x8b, 0x41, 0x6d, 0x85, 0xc0};
        static const u8 expected_confirm_open[7]    = {0x6a, 0xff, 0x68, 0xc2, 0x1c, 0x5c, 0x00};
        static const u8 expected_confirm_destroy[7] = {0x6a, 0xff, 0x68, 0x83, 0x1c, 0x5c, 0x00};
        static const u8 expected_confirm_draw[8]    = {0x51, 0x53, 0x56, 0x8b, 0xf1, 0x8b, 0x46, 0x5d};
        hud_patch_jump(0x4d86e0u, expected_add, 8u, (void*)&hud_alert_add_entry);
        hud_patch_jump(0x4cf3b0u, expected_confirm_open, 7u, (void*)&hud_confirm_open_entry);
        hud_patch_jump(0x4cefa0u, expected_confirm_destroy, 7u, (void*)&hud_confirm_destroy_entry);
        hud_patch_jump(0x4cfa70u, expected_confirm_draw, 8u, (void*)&hud_confirm_draw_entry);
        if (!hud_bypass_env_disabled()) {
            hud_patch_jump(0x4d84b0u, expected_draw, 6u, (void*)&hud_alert_draw_entry);
            hud_patch_jump(0x4db7e0u, expected_tooltip, 7u, (void*)&hud_tooltip_entry);
            hud_patch_jump(0x5746b0u, expected_speech_draw, 5u, (void*)&hud_speech_draw_entry);
        }
        hud_overlay_hooks_installed = 1u;
    }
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

static int hud_focus_actor_slot(u32 slot);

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

static int hud_select_group(u32 group, int focus) {
    if (group >= MNM_HUD_MAX_GROUPS) return 0;
    for (u32 i = 0; i < 256; ++i) {
        result.selection[i] = 0;
        result.group_write[i] = 0;
        result.groups[i] = 0;
    }
    u32 chosen = 0u, first_slot = MNM_HUD_SLOT_NONE;
    for (u32 i = 0; i < snapshot.count; ++i) {
        const MnmRtsActor* a = snapshot.actors + i;
        if (a->active && a->health > 0 && a->owner == snapshot.owner && a->group == group) {
            result.selection[i] = 1;
            if (first_slot == MNM_HUD_SLOT_NONE) first_slot = i;
            ++chosen;
        }
    }
    if (!chosen) return 0;
    result.accepted = 1;
    result.selection_write = 1;
    result.focus_slot = focus ? first_slot : UINT32_MAX;
    if (!publish_result()) return 0;
    policy.cycle_valid = 0;
    policy.last_valid = 0;
    click_valid = click_released = 0;
    return 1;
}

static int hud_select_idle_creature(u32 now) {
    u32 pool = get((void*)0x6def58);
    u32 count = 0u;
    for (u32 i = 0; i < snapshot.count; ++i) {
        MnmRtsActor* a = snapshot.actors + i;
        a->idle = a->idle && a->type < 24u && !get((void*)(pool + i * 0xe4bu + 0xfcu));
        if (a->active && a->health > 0 && a->owner == snapshot.owner && !a->wizard && a->idle) {
            ++count;
        }
    }
    if (!count) return 0;
    copy(&candidate_policy, &policy, sizeof(policy));
    if (!mnm_rts_apply(&candidate_policy, &snapshot, MNM_RTS_IDLE, 0, 0, now,
                       RTS_DOUBLE_TAP_MS, 0, &result) ||
        !result.accepted || !result.selection_write) {
        return 0;
    }
    for (u32 i = 0; i < snapshot.count; ++i) {
        if (result.selection[i]) {
            result.focus_slot = i;
            break;
        }
    }
    if (!publish_result()) return 0;
    copy(&policy, &candidate_policy, sizeof(policy));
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

static u32 hud_unit_flags(u8* p, const MnmRtsActor* a) {
    u32 uflags = 0u;
    if (a->selected) uflags |= MNM_HUD_UNIT_FLAG_SELECTED;
    if (a->wizard) uflags |= MNM_HUD_UNIT_FLAG_WIZARD;
    if (get(p + 0xfcu) != 0u) uflags |= MNM_HUD_UNIT_FLAG_PRODUCING;
    if (get(p + 0x8d1u) != 0u) uflags |= MNM_HUD_UNIT_FLAG_HASTE;
    if (get(p + 0x8d5u) != 0u) uflags |= MNM_HUD_UNIT_FLAG_POISON;
    if (get(p + 0x744u) != 0u) uflags |= MNM_HUD_UNIT_FLAG_SHIELD;
    if (get(p + 0x798u) != 0u) uflags |= MNM_HUD_UNIT_FLAG_INVISIBLE;
    if (get(p + 0x108u) != 0u) uflags |= MNM_HUD_UNIT_FLAG_LEVITATE;
    return uflags;
}

static void hud_pack_unit(u32* dst, u32 slot, u8* p, const MnmRtsActor* a, u32 faction) {
    u32 uflags = hud_unit_flags(p, a);
    u32 hp = a->health > 0 ? (u32)a->health : 0u;
    u32 mh = hud_actor_max_health(p, hp);
    if (hp > 65535u) hp = 65535u;
    if (mh > 65535u) mh = 65535u;
    if (mh < hp) mh = hp;

    u32 cx = get(p + 8u) & 0x3ffu;
    u32 cy = get(p + 12u) & 0x3ffu;
    u32 cz = get(p + 16u) & 0x3ffu;
    u32 action = get(p + 0x5fcu) & 0xffu;
    u32 group_plus_one = (a->group < MNM_HUD_MAX_GROUPS) ? (a->group + 1u) : 0u;

    dst[0] = (slot & 0xffu) | ((a->type & 0xffu) << 8) | ((faction & 0x3u) << 16) | (uflags << 18);
    dst[1] = (hp & 0xffffu) | ((mh & 0xffffu) << 16);
    dst[2] = cx | (cy << 10) | (cz << 20);
    dst[3] = (a->owner & 0xffu) | (action << 8) | ((group_plus_one & 0xfu) << 16);
}

static void hud_actions_step(u32* p) {
    if (!mnm_hud_actions_header(p)) return;
    hud_words_live = p;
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
    const int lease_ok = host[0] && host[1] && (now - hud_seen <= MNM_HUD_ACTIONS_LEASE_MS);
    int ready = lease_ok && hud_any_world() && capture();
    hud_native_active_live = (ready && (host[9] & MNM_HUD_HOST_FLAG_NATIVE_HUD_ACTIVE)) ? 1u : 0u;
    hud_native_overlays_live = (lease_ok && (host[9] & MNM_HUD_HOST_FLAG_NATIVE_OVERLAYS_ACTIVE)) ? 1u : 0u;
    const u32 cursor_live = (hud_native_active_live && !hud_bypass_env_disabled() &&
                             (host[9] & MNM_HUD_HOST_FLAG_NATIVE_CURSOR_ACTIVE)) ? 1u : 0u;
    __atomic_store_n(&hud_native_cursor_live, cursor_live, __ATOMIC_RELEASE);

    if ((!ready && hud_was_ready) ||
        (ready && (snapshot.session != hud_session || snapshot.owner != hud_owner))) {
        hud_new_epoch();
        for (u32 i = 0u; i < MNM_HUD_MAX_ALERTS; ++i) hud_alerts[i].ttl = 0u;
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
                case MNM_HUD_ACTION_SELECT_GROUP:
                    ok = hud_select_group(host[6], host[7] != 0u);
                    break;
                case MNM_HUD_ACTION_SELECT_IDLE:
                    ok = hud_select_idle_creature(now);
                    break;
                case MNM_HUD_ACTION_ADVANCE_DIALOGUE: {
                    static const u8 advance_prologue[9] = {0x56, 0x8b, 0xf1, 0x57, 0x8b, 0x7e, 0x6d, 0x85, 0xff};
                    u8* speech = (u8*)0x6c4838u;
                    if (readable(speech, 0xc3u) && speech[0x21u] && !speech[0x22u] && speech[0x23u] &&
                        get(speech + 0x40u) == host[6] && same(0x574980u, advance_prologue, 9u)) {
                        typedef void (THIS *SpeechAdvanceFn)(void*);
                        ((SpeechAdvanceFn)0x574980u)(speech);
                        ok = 1;
                    }
                    break;
                }
                default:
                    ok = 0;
                    break;
            }
            hud_outcome = ok ? MNM_HUD_OUTCOME_APPLIED : MNM_HUD_OUTCOME_REFUSED;
            if (ok) capture();
        }
    }

    u32* out = hud_out_buf;
    for (u32 i = 0; i < MNM_HUD_ACTIONS_WORDS - MNM_HACT_READY; ++i) out[i] = 0u;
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
    out[MNM_HACT_BYPASS_CURSOR_OVERLAY - MNM_HACT_READY] =
        hud_bypass_overlay_count + hud_query_peer_u32("MnmDraw.dll", "NativeDrawCursorSkippedV1");

    if (ready) {
        u32 pool = get((void*)0x6def58);
        u32 hover_kind = get((void*)0x6a5134);
        out[MNM_HACT_INPUT_MODE - MNM_HACT_READY] = get((void*)0x6903e8);
        out[MNM_HACT_PAUSED - MNM_HACT_READY] = readable((void*)0x6cbb78, 0xfd5bu)
            ? (u32)(*((u8*)0x6cbb78 + 0xfd5au) != 0u) : 0u;
        out[MNM_HACT_HOVER_KIND - MNM_HACT_READY] = hover_kind;
        out[MNM_HACT_WORLD_TICK - MNM_HACT_READY] = get((void*)0x6c4830);

        u32 state_flags = 0u;
        if (*(u8*)0x6c4859u != 0u || *(u8*)0x6c485bu != 0u)
            state_flags |= MNM_HUD_STATE_FLAG_DIALOGUE_ACTIVE;
        if (readable((void*)0x6c528du, 4u) && get((void*)0x6c528du) != 0u)
            state_flags |= MNM_HUD_STATE_FLAG_BANNER_ACTIVE;
        out[MNM_HACT_STATE_FLAGS - MNM_HACT_READY] = state_flags;

        u32 selected_count = 0u, idle_count = 0u, rival_count = 0u;
        u32 wiz_slot = MNM_HUD_SLOT_NONE;
        u32 wiz_hp = 0u, wiz_max_hp = 0u, wiz_mana = 0u, wiz_max_mana = 0u;
        u32 control_used = 0u, control_limit = 0u, mana_producers = 0u;
        u32 enemy_wiz_hp = 0u, enemy_wiz_max_hp = 0u;
        u32 group_counts[MNM_HUD_MAX_GROUPS] = {0};

        for (u32 i = 0; i < snapshot.count; ++i) {
            const MnmRtsActor* a = snapshot.actors + i;
            if (!a->active) continue;
            u8* ap = (void*)(pool + i * 0xe4bu);
            if (a->health <= 0) {
                /* Still list fallen rival wizards if they were wizards of another player. */
                if (a->wizard && a->owner != snapshot.owner && rival_count < MNM_HUD_MAX_RIVALS) {
                    u32 fac = hud_actor_faction(a->owner, snapshot.owner);
                    u32 mh = hud_actor_max_health(ap, 1u);
                    if (mh > 65535u) mh = 65535u;
                    u32 rbase = (MNM_HACT_RIVALS_FIRST - MNM_HACT_READY) + rival_count * MNM_HUD_RIVAL_WORDS;
                    out[rbase + 0u] = (i & 0xffu) | ((a->owner & 0xffu) << 8) | ((fac & 0x3u) << 16);
                    out[rbase + 1u] = (mh & 0xffffu) << 16;
                    ++rival_count;
                }
                continue;
            }
            if (a->owner == snapshot.owner) {
                if (a->selected) ++selected_count;
                if (a->group < MNM_HUD_MAX_GROUPS) ++group_counts[a->group];
                u32 producing = get(ap + 0xfcu) != 0u;
                if (producing) ++mana_producers;
                if (!a->wizard && a->idle && a->type < 24u && !producing) ++idle_count;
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
            } else if (a->wizard) {
                u32 fac = hud_actor_faction(a->owner, snapshot.owner);
                u32 rhp = (u32)a->health;
                u32 rmh = hud_actor_max_health(ap, rhp);
                if (rhp > 65535u) rhp = 65535u;
                if (rmh > 65535u) rmh = 65535u;
                if (rmh < rhp) rmh = rhp;
                if (fac == MNM_HUD_FACTION_ENEMY && enemy_wiz_max_hp == 0u) {
                    enemy_wiz_hp = rhp;
                    enemy_wiz_max_hp = rmh;
                }
                if (rival_count < MNM_HUD_MAX_RIVALS) {
                    u32 rbase = (MNM_HACT_RIVALS_FIRST - MNM_HACT_READY) + rival_count * MNM_HUD_RIVAL_WORDS;
                    out[rbase + 0u] = (i & 0xffu) | ((a->owner & 0xffu) << 8) |
                                      ((fac & 0x3u) << 16) | (1u << 18);
                    out[rbase + 1u] = (rhp & 0xffffu) | ((rmh & 0xffffu) << 16);
                    ++rival_count;
                }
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
        for (u32 g = 0u; g < MNM_HUD_MAX_GROUPS; ++g) {
            out[(MNM_HACT_GROUP_COUNTS_FIRST - MNM_HACT_READY) + g] = group_counts[g];
        }
        out[MNM_HACT_IDLE_COUNT - MNM_HACT_READY] = idle_count;
        out[MNM_HACT_RIVAL_COUNT - MNM_HACT_READY] = rival_count;

        /* Rich hover target snapshot from 0x656600 (actor) / 0x6dbea4 (artifact). */
        if (hover_kind == 2u) {
            u32 hit = get((void*)0x656600);
            if (hit >= pool && (hit - pool) % 0xe4bu == 0u) {
                u32 hslot = (hit - pool) / 0xe4bu;
                if (hslot < snapshot.count) {
                    const MnmRtsActor* ha = snapshot.actors + hslot;
                    if (ha->active && ha->health > 0) {
                        u8* hp_ptr = (void*)hit;
                        u32 hfac = hud_actor_faction(ha->owner, snapshot.owner);
                        u32 huflags = hud_unit_flags(hp_ptr, ha);
                        u32 hhp = (u32)ha->health;
                        u32 hmh = hud_actor_max_health(hp_ptr, hhp);
                        if (hhp > 65535u) hhp = 65535u;
                        if (hmh > 65535u) hmh = 65535u;
                        if (hmh < hhp) hmh = hhp;
                        u32 hact = get(hp_ptr + 0x5fcu) & 0xffu;
                        u32 hgrp = (ha->group < MNM_HUD_MAX_GROUPS) ? (ha->group + 1u) : 0u;
                        out[MNM_HACT_HOVER_VALID - MNM_HACT_READY] = MNM_HUD_HOVER_TARGET_UNIT;
                        out[MNM_HACT_HOVER_ID - MNM_HACT_READY] =
                            (hslot & 0xffu) | ((ha->type & 0xffu) << 8) |
                            ((hfac & 0x3u) << 16) | (huflags << 18);
                        out[MNM_HACT_HOVER_VITALS - MNM_HACT_READY] =
                            (hhp & 0xffffu) | ((hmh & 0xffffu) << 16);
                        out[MNM_HACT_HOVER_META - MNM_HACT_READY] =
                            (ha->owner & 0xffu) | (hact << 8);
                        out[MNM_HACT_HOVER_EXTRA - MNM_HACT_READY] = hgrp;
                    }
                }
            }
        } else if (hover_kind == 3u) {
            u32 art = get((void*)0x6dbea4);
            if (art && readable((void*)art, 0x20u)) {
                u32 art_id = get((void*)(art + 0x10u));
                out[MNM_HACT_HOVER_VALID - MNM_HACT_READY] = MNM_HUD_HOVER_TARGET_ARTIFACT;
                out[MNM_HACT_HOVER_EXTRA - MNM_HACT_READY] = art_id;
            }
        }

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

            /* Read pending cooldown/expiry ticks per slot from bar + 0x17ec. */
            u32 slot_cd[MNM_HUD_MAX_SPELL_SLOTS];
            for (u32 s = 0u; s < MNM_HUD_MAX_SPELL_SLOTS; ++s) slot_cd[s] = 0u;
            u32 pending_cd = get(bar + 0x183cu);
            if (pending_cd > 10u) pending_cd = 10u;
            for (u32 i = 0u; i < pending_cd; ++i) {
                u32 cslot = get(bar + 0x17ecu + i * 8u);
                i32 cticks = (i32)get(bar + 0x17ecu + i * 8u + 4u);
                if (cslot < count && cticks > 0 && (u32)cticks > slot_cd[cslot]) {
                    slot_cd[cslot] = (u32)cticks;
                }
            }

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
                if (slot_cd[s] > 0u) flags |= MNM_HUD_SLOT_FLAG_COOLDOWN;
                out[base + 0u] = kind;
                out[base + 1u] = id;
                out[base + 2u] = flags;
                out[base + 3u] = mana_cost;
                out[base + 4u] = slot_count;
                out[base + 5u] = (icon_frame & 0xffffu) | ((tooltip_id & 0xffffu) << 16);
                out[(MNM_HACT_SLOT_COOLDOWNS_FIRST - MNM_HACT_READY) + s] = slot_cd[s];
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

        /* Pack up to 4 active recent alerts/chat lines. */
        out[MNM_HACT_ALERT_SEQ - MNM_HACT_READY] = hud_alert_seq;
        u32 acount = 0u;
        for (u32 i = 0u; i < MNM_HUD_MAX_ALERTS; ++i) {
            if (hud_alerts[i].ttl == 0u || hud_alerts[i].text[0] == '\0') continue;
            u32 abase = (MNM_HACT_ALERTS_FIRST - MNM_HACT_READY) + acount * MNM_HUD_ALERT_WORDS;
            out[abase + 0u] = (hud_alerts[i].seq & 0xffffu) | ((hud_alerts[i].ttl & 0xffffu) << 16);
            copy(&out[abase + 1u], hud_alerts[i].text, MNM_HUD_ALERT_TEXT_BYTES);
            ++acount;
        }
        out[MNM_HACT_ALERT_COUNT - MNM_HACT_READY] = acount;

        /* Pack active speech/dialogue card (0x6c4838) when ready and not closing. */
        u8* speech = (u8*)0x6c4838u;
        if (readable(speech, 0xc3u) && speech[0x21u] && !speech[0x22u] && speech[0x23u]) {
            u8* widget = (u8*)get(speech + 0x6du);
            if (widget && readable(widget, 0x34u) && get(widget + 8u)) {
                u32 dx = get(widget + 0x2cu), dy = get(widget + 0x30u);
                u32 dw = get(widget + 0x1cu), dh = get(widget + 0x20u);
                u32 mode = readable((void*)0x6de6d5u, 1u) ? (u32)(*(u8*)0x6de6d5u) : 1u;
                u32 cw = mode ? 800u : 640u, ch = mode ? 600u : 480u;
                if (mode <= 1u && dw > 0u && dh > 0u && dw <= cw && dh <= ch &&
                    dx <= cw - dw && dy <= ch - dh) {
                    static char d_head[MNM_HUD_DIALOGUE_HEADING_BYTES];
                    static char d_port[MNM_HUD_DIALOGUE_PORTRAIT_BYTES];
                    static char d_body[MNM_HUD_DIALOGUE_BODY_BYTES];
                    const char* raw_head = (const char*)get(speech + 0x44u);
                    const char* raw_body = (const char*)get(speech + 0x48u);
                    const char* raw_port = (const char*)get(speech + 0x4cu);
                    hud_copy_ascii(d_head, sizeof(d_head), raw_head, 0);
                    hud_copy_ascii(d_port, sizeof(d_port), raw_port, 0);
                    hud_copy_ascii(d_body, sizeof(d_body), raw_body, 1);
                    u32 style = speech[0x60u] ? get(speech + 0x3cu) : 0u;
                    if (style > 33u) style = 0u;
                    out[MNM_HACT_DIALOGUE_ACTIVE - MNM_HACT_READY] = 1u;
                    out[MNM_HACT_DIALOGUE_EVENT - MNM_HACT_READY] = get(speech + 0x40u);
                    out[MNM_HACT_DIALOGUE_STYLE - MNM_HACT_READY] = style;
                    out[MNM_HACT_DIALOGUE_X - MNM_HACT_READY] = dx;
                    out[MNM_HACT_DIALOGUE_Y - MNM_HACT_READY] = dy;
                    out[MNM_HACT_DIALOGUE_W - MNM_HACT_READY] = dw;
                    out[MNM_HACT_DIALOGUE_H - MNM_HACT_READY] = dh;
                    out[MNM_HACT_DIALOGUE_CANVAS_W - MNM_HACT_READY] = cw;
                    out[MNM_HACT_DIALOGUE_CANVAS_H - MNM_HACT_READY] = ch;
                    copy(&out[MNM_HACT_DIALOGUE_HEADING_FIRST - MNM_HACT_READY], d_head, sizeof(d_head));
                    copy(&out[MNM_HACT_DIALOGUE_PORTRAIT_FIRST - MNM_HACT_READY], d_port, sizeof(d_port));
                    copy(&out[MNM_HACT_DIALOGUE_BODY_FIRST - MNM_HACT_READY], d_body, sizeof(d_body));
                }
            }
        }
    }
    hud_pack_modal_fields(out);

    u32 eseq = __atomic_load_n(p + MNM_HACT_ENGINE_SEQ, __ATOMIC_RELAXED);
    __atomic_store_n(p + MNM_HACT_ENGINE_SEQ, eseq + 1u, __ATOMIC_SEQ_CST);
    for (u32 i = 0; i < MNM_HUD_ACTIONS_WORDS - MNM_HACT_READY; ++i)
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

__declspec(dllexport) u32 WIN RtsControlsNativeCursorActiveV1(void) {
    return __atomic_load_n(&hud_native_cursor_live, __ATOMIC_ACQUIRE);
}
