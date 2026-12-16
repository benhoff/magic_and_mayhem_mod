/* Freestanding i386-linux differential equivalence probe for Chaos.exe (40209ca7).
 *
 * Maps the unmodified Chaos.exe PE32 image verbatim at 0x00400000 under
 * FEXInterpreter/muvm (zero Wine, zero GUI, zero rendering), invokes 11
 * compiled x86 game-logic entry points across 6 subsystems on the shared
 * deterministic vector suite (tests/pe32_differential_vectors.h), and writes
 * a Pe32DiffReport binary file for paired comparison against native ARM64 C++.
 *
 * Usage: pe32-differential-probe <path/to/Chaos.exe> <out-report.bin> */
#include "pe32_differential_vectors.h"
#include <stdint.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t  i32;

#define THIS __attribute__((thiscall))
#define FAST __attribute__((fastcall))
#define STDC __attribute__((stdcall))

/* Raw Linux i386 syscalls (freestanding -nostdlib) */
static i32 sys1(u32 nr, u32 a) {
    i32 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(nr), "b"(a) : "memory");
    return r;
}
static i32 sys3(u32 nr, u32 a, u32 b, u32 c) {
    i32 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(nr), "b"(a), "c"(b), "d"(c) : "memory");
    return r;
}
static i32 sys6(u32 nr, u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) {
    u32 regs[2] = {nr, f};
    i32 r;
    __asm__ volatile(
        "pushl %%ebp\n movl 4(%%eax), %%ebp\n movl 0(%%eax), %%eax\n int $0x80\n popl %%ebp\n"
        : "=a"(r)
        : "a"(regs), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e)
        : "memory");
    return r;
}

static void linux_exit(u32 code) {
    sys1(1u, code);
    for (;;) {}
}
static i32 linux_open(const char* p, u32 flags, u32 mode) { return sys3(5u, (u32)p, flags, mode); }
static i32 linux_close(i32 fd) { return sys1(6u, (u32)fd); }
static i32 linux_read(i32 fd, void* buf, u32 n) { return sys3(3u, (u32)fd, (u32)buf, n); }
static i32 linux_write(i32 fd, const void* buf, u32 n) { return sys3(4u, (u32)fd, (u32)buf, n); }
static i32 linux_lseek(i32 fd, i32 off, u32 whence) { return sys3(19u, (u32)fd, (u32)off, whence); }
static void* linux_mmap2(void* addr, u32 len, u32 prot, u32 flags, i32 fd, u32 pgoff) {
    return (void*)(u32)sys6(192u, (u32)addr, len, prot, flags, (u32)fd, pgoff);
}

static void dbg(const char* s) {
    u32 n = 0;
    while (s[n]) ++n;
    linux_write(2, s, n);
}

static void zmem(void* p, u32 n) {
    u8* b = (u8*)p;
    for (u32 i = 0; i < n; ++i) b[i] = 0u;
}
static void cmem(void* d, const void* s, u32 n) {
    u8* a = (u8*)d;
    const u8* b = (const u8*)s;
    for (u32 i = 0; i < n; ++i) a[i] = b[i];
}
static u32 r32(const void* p) {
    u32 v;
    cmem(&v, p, 4u);
    return v;
}
static void w32(void* p, u32 v) { cmem(p, &v, 4u); }
static void wf32(void* p, float v) { cmem(p, &v, 4u); }
static void w32a(u32 addr, u32 v) { w32((void*)addr, v); }
static void wf32a(u32 addr, float v) { wf32((void*)addr, v); }
static u32 r32a(u32 addr) { return r32((const void*)addr); }

/* Private Win32 FS:[0] SEH descriptor via SYS_set_thread_area (243). */
struct LinuxUserDesc {
    u32 entry_number;
    u32 base_addr;
    u32 limit;
    u32 flags;
};
static u32 g_fs_data[8];
static int setup_private_fs(void) {
    for (u32 i = 0; i < 8u; ++i) g_fs_data[i] = 0xa5a5a5a5u;
    g_fs_data[0] = 0xffffffffu;
    struct LinuxUserDesc desc;
    desc.entry_number = 0xffffffffu;
    desc.base_addr = (u32)g_fs_data;
    desc.limit = 31u;
    desc.flags = (1u << 0) | (1u << 6); /* seg_32bit | useable */
    if (sys1(243u, (u32)&desc) != 0) return 0;
    u16 sel = (u16)((desc.entry_number << 3) | 3u);
    __asm__ volatile("movw %0, %%fs" :: "rm"(sel) : "memory");
    return 1;
}

/* Minimal CRT bump heap shim for 0x597850 (new) and 0x597870 (delete). */
static u8 g_heap[4u * 1024u * 1024u] __attribute__((aligned(16)));
static u32 g_heap_pos;
static void* __cdecl shim_new(u32 sz) {
    u32 n = (sz ? sz : 1u);
    n = (n + 15u) & ~15u;
    if (g_heap_pos + n > sizeof(g_heap)) linux_exit(99u);
    void* p = g_heap + g_heap_pos;
    g_heap_pos += n;
    return p;
}
static void __cdecl shim_del(void* p) { (void)p; }

/* Minimal 3D audio camera screen->tile shim for 0x4f7d00. */
static i32 g_audio_listener_x;
static i32 g_audio_listener_y;
static void THIS shim_screen_to_tile(void* cam, i32* screen_pt, i32* out_tile) {
    (void)cam;
    (void)screen_pt;
    out_tile[0] = g_audio_listener_x;
    out_tile[1] = g_audio_listener_y;
    out_tile[2] = 0;
}

/* Minimal owner->wizard lookup shim for 0x466870 (used by 0x40edb0). */
static u8 g_ai_wizard_buf[0x980] __attribute__((aligned(16)));
static void* THIS shim_get_wizard(void* owners, i32 wizard_id) {
    (void)owners;
    (void)wizard_id;
    return g_ai_wizard_buf;
}

static void patch_jmp(u32 site, u32 target) {
    u8 buf[5] = {0xe9, 0, 0, 0, 0};
    w32(buf + 1, target - site - 5u);
    cmem((void*)site, buf, 5u);
}

static int map_chaos_exe(const char* path) {
    i32 fd = linux_open(path, 0u /* O_RDONLY */, 0u);
    if (fd < 0) return 11;
    i32 fsz = linux_lseek(fd, 0, 2u /* SEEK_END */);
    linux_lseek(fd, 0, 0u /* SEEK_SET */);
    if (fsz <= 0 || fsz > 16 * 1024 * 1024) { linux_close(fd); return 12; }
    u8* raw = (u8*)linux_mmap2(0, (u32)fsz, 3u /* RW */, 0x22u /* PRIV|ANON */, -1, 0u);
    if ((u32)raw >= 0xfffff000u) { linux_close(fd); return 13; }
    i32 off = 0;
    while (off < fsz) {
        i32 n = linux_read(fd, raw + off, (u32)(fsz - off));
        if (n <= 0) { linux_close(fd); return 14; }
        off += n;
    }
    linux_close(fd);

    u32 pe = r32(raw + 0x3cu);
    u32 img_base = r32(raw + pe + 24u + 28u);
    u32 img_size = r32(raw + pe + 24u + 56u);
    if (img_base != 0x400000u) return 15;
    u8* base = (u8*)linux_mmap2((void*)0x400000u, img_size, 7u /* RWX */,
                                0x32u /* PRIV|ANON|FIXED */, -1, 0u);
    if (base != (u8*)0x400000u) return 16;

    u32 nsec = (u32)raw[pe + 6u] | ((u32)raw[pe + 7u] << 8);
    u32 opt_sz = (u32)raw[pe + 20u] | ((u32)raw[pe + 21u] << 8);
    for (u32 i = 0; i < nsec; ++i) {
        u32 so = pe + 24u + opt_sz + i * 40u;
        u32 va = r32(raw + so + 12u);
        u32 rsz = r32(raw + so + 16u);
        u32 ra = r32(raw + so + 20u);
        if (ra + rsz > (u32)fsz || va + rsz > img_size) return 17;
        cmem(base + va, raw + ra, rsz);
    }

    /* Verify exact Chaos.exe (40209ca7) entry-point opcode fingerprints. */
    if (*(u8*)0x593a90u != 0x8bu) return 21;
    if (*(u8*)0x4b5d10u != 0x51u) return 22;
    if (*(u8*)0x507f00u != 0x8bu) return 23;
    if (*(u8*)0x48ec30u != 0x8bu) return 24;
    if (*(u8*)0x54e170u != 0x55u) return 25;
    if (*(u8*)0x54e200u != 0x8bu) return 26;
    if (*(u8*)0x564d60u != 0x8bu) return 27;
    if (*(u8*)0x5654e0u != 0x83u) return 28;
    if (*(u8*)0x5715b0u != 0x53u) return 29;
    if (*(u8*)0x40ea00u != 0x51u) return 30;
    if (*(u8*)0x40edb0u != 0x8bu) return 31;

    patch_jmp(0x597850u, (u32)shim_new);
    patch_jmp(0x597870u, (u32)shim_del);
    patch_jmp(0x4f7d00u, (u32)shim_screen_to_tile);
    patch_jmp(0x466870u, (u32)shim_get_wizard);
    return 0;
}

/* Original Chaos.exe entry-point function pointer types */
typedef void (THIS *FnWizardIncLevel)(void* wiz);
typedef void (THIS *FnCharScreenPrices)(void* cs);
typedef void (THIS *FnAddMana)(void* wiz, i32 delta_fp8);
typedef void (THIS *FnR250Seed)(void* rng, u32 seed);
typedef u32  (THIS *FnR250Next)(void* rng);
typedef i32  (THIS *FnCheckSpellResist)(void* effect, u32 strength, u32 resist);
typedef void (THIS *FnCompleteEvent)(void* mgr, void* ev);
typedef i32  (THIS *FnCheckEventConds)(void* mgr, void* ev, i32 a2, i32 a3,
                                       i32 a4, i32 a5, i32 a6, i32 a7);
typedef void (THIS *FnCalc3DVolPan)(void* smgr, i32 x, i32 y, i32 z, i32* vol, i32* pan);
typedef void (FAST *FnAiCombineFactor)(i32 signed_slot, i32 value, float weight,
                                       float* total_weight, float* acc);
typedef void (STDC *FnAiPersonalityBias)(i32 action_id, float* score, i32 wizard_id);

static Pe32DiffReport g_rep;

static void run_suite_progression(void) {
    /* Populate canonical SPUpgradeLevel[0..4] at 0x006c4764..0x006c4774 */
    static const i32 kLevels[5] = {4, 8, 14, 20, 28};
    for (u32 i = 0; i < 5u; ++i) w32a(0x6c4764u + i * 4u, (u32)kLevels[i]);

    u8 wiz[0x200];
    for (u32 i = 0; i < PE32_DIFF_N_PROG_LEVEL; ++i) {
        zmem(wiz, sizeof(wiz));
        w32(wiz + 0x100u, (u32)kPe32DiffProgLevelVecs[i].initial_count);
        w32(wiz + 0x0fcu, (u32)kPe32DiffProgLevelVecs[i].initial_level);
        ((FnWizardIncLevel)0x593a90u)(wiz);
        g_rep.prog_level[i].new_count = (i32)r32(wiz + 0x100u);
        g_rep.prog_level[i].new_level = (i32)r32(wiz + 0x0fcu);
    }

    /* CharacterScreen::UpdateUpgradePrices (0x004B5D10) */
    u8 cs[0x180];
    u8 cs_wiz[0x100];
    u8 spellbox[0x100];
    for (u32 b = 0; b < 3u; ++b) {
        zmem(cs, sizeof(cs));
        zmem(cs_wiz, sizeof(cs_wiz));
        zmem(spellbox, sizeof(spellbox));
        w32(cs + 0x7fu, (u32)cs_wiz);
        w32(cs + 0x83u, (u32)spellbox);

        /* Canonical screen (Character Screen).cfg curves */
        w32(cs + 0xabu, 5u);    wf32(cs + 0xafu, 0.0f); wf32(cs + 0xb3u, 0.6f);  wf32(cs + 0xb7u, 1.3f);
        w32(cs + 0xbbu, 20u);   wf32(cs + 0xbfu, 0.0f); wf32(cs + 0xc3u, 0.6f);  wf32(cs + 0xc7u, 1.3f);
        w32(cs + 0xcbu, 1u);    wf32(cs + 0xcfu, 0.0f); wf32(cs + 0xd3u, 0.5f);  wf32(cs + 0xd7u, 1.4f);
        w32(cs + 0xdbu, 1u);    wf32(cs + 0xdfu, 0.0f); wf32(cs + 0xe3u, 22.0f); wf32(cs + 0xe7u, 1.1f);

        w32(cs_wiz + 0x28u, (u32)kPe32DiffUpgradeBatches[b].mana);
        w32(cs_wiz + 0x54u, (u32)kPe32DiffUpgradeBatches[b].health);
        w32(cs_wiz + 0x80u, (u32)kPe32DiffUpgradeBatches[b].control);
        w32(spellbox + 0x1cu, (u32)kPe32DiffUpgradeBatches[b].talisman_law);
        w32(spellbox + 0x48u, (u32)kPe32DiffUpgradeBatches[b].talisman_neutral);
        w32(spellbox + 0x74u, (u32)kPe32DiffUpgradeBatches[b].talisman_chaos);

        ((FnCharScreenPrices)0x4b5d10u)(cs);

        u32 base = b * 6u;
        g_rep.prog_upgrade[base + 0u].price_current = (i32)r32(cs + 0xebu);
        g_rep.prog_upgrade[base + 0u].price_next    = (i32)r32(cs + 0xefu);
        g_rep.prog_upgrade[base + 1u].price_current = (i32)r32(cs + 0xf3u);
        g_rep.prog_upgrade[base + 1u].price_next    = (i32)r32(cs + 0xf7u);
        g_rep.prog_upgrade[base + 2u].price_current = (i32)r32(cs + 0xfbu);
        g_rep.prog_upgrade[base + 2u].price_next    = (i32)r32(cs + 0xffu);
        g_rep.prog_upgrade[base + 3u].price_current = (i32)r32(cs + 0x103u);
        g_rep.prog_upgrade[base + 3u].price_next    = (i32)r32(cs + 0x107u);
        g_rep.prog_upgrade[base + 4u].price_current = (i32)r32(cs + 0x10bu);
        g_rep.prog_upgrade[base + 4u].price_next    = (i32)r32(cs + 0x10fu);
        g_rep.prog_upgrade[base + 5u].price_current = (i32)r32(cs + 0x113u);
        g_rep.prog_upgrade[base + 5u].price_next    = (i32)r32(cs + 0x117u);
    }
}

static void run_suite_mana(void) {
    u32 non_wizard_species = 1u;
    u8 wiz[0x200];
    for (u32 i = 0; i < PE32_DIFF_N_MANA; ++i) {
        zmem(wiz, sizeof(wiz));
        w32(wiz + 0xacu, (u32)&non_wizard_species); /* skip HUD bar redraw */
        w32(wiz + 0xe8u, (u32)kPe32DiffManaVecs[i].current_fp8);
        w32(wiz + 0xecu, kPe32DiffManaVecs[i].max_mana_whole);
        ((FnAddMana)0x507f00u)(wiz, kPe32DiffManaVecs[i].delta_fp8);
        g_rep.mana[i].final_mana_fp8 = r32(wiz + 0xe8u);
    }
}

static void run_suite_spell_resist(void) {
    /* Seed Chaos.exe global R250 at 0x006e1ac8 and disable debug logging global. */
    w32a(0x6e1f30u, 0u);
    ((FnR250Seed)0x54e170u)((void*)0x6e1ac8u, PE32_DIFF_R250_SEED);

    u8 effect[0x100];
    u8 rng_backup[0x400];
    for (u32 i = 0; i < PE32_DIFF_N_SPELL_RESIST; ++i) {
        const Pe32DiffSpellResistVec* v = &kPe32DiffSpellResistVecs[i];
        u32 spell_id = 10u;
        zmem(effect, sizeof(effect));
        w32(effect + 0x4cu, spell_id);
        u32 sp_off = spell_id * 721u;
        w32a(0x6b13d5u + sp_off, v->do_mr);
        w32a(0x6b13d9u + sp_off, v->do_it);
        w32a(0x6b13ddu + sp_off, v->do_br);

        /* Snapshot R250, peek next word, restore R250, then call 0x0048EC30. */
        cmem(rng_backup, (const void*)0x6e1ac8u, sizeof(rng_backup));
        u32 idx_before = r32a(0x6e1ac8u);
        u32 peek_word = ((FnR250Next)0x54e200u)((void*)0x6e1ac8u);
        cmem((void*)0x6e1ac8u, rng_backup, sizeof(rng_backup));

        i32 landed = ((FnCheckSpellResist)0x48ec30u)(effect, (u32)v->strength, (u32)v->resist);
        u32 idx_after = r32a(0x6e1ac8u);
        u32 consumed = (idx_after != idx_before) ? 1u : 0u;

        g_rep.spell_resist[i].landed = landed ? 1u : 0u;
        g_rep.spell_resist[i].prng_consumed = consumed;
        g_rep.spell_resist[i].prng_word = consumed ? peek_word : 0xffffffffu;
    }
}

static void run_suite_evt_vm(void) {
    /* 4a: EventManager::CompleteEvent (0x00564D60) */
    static u8 ev[0x480];
    static u8 mgr[0x80];
    for (u32 i = 0; i < PE32_DIFF_N_EVT_COMPLETE; ++i) {
        const Pe32DiffEvtCompleteVec* v = &kPe32DiffEvtCompleteVecs[i];
        zmem(ev, sizeof(ev));
        zmem(mgr, sizeof(mgr));
        w32(ev + 0x08u, 1u); /* start non-Idle/non-Completed */
        w32(ev + 0x0cu, (u32)v->remaining_actions);
        w32(ev + 0x10u, 0u);     /* current prePause */
        w32(ev + 0x14u, 777u);   /* init prePause sentinel */
        w32(ev + 0x18u, (u32)v->post_pause);
        w32(ev + 0x1cu, 888u);   /* init postPause sentinel */
        w32(ev + 0x30u, (u32)v->sound_delay);
        w32(ev + 0x34u, 999u);   /* init soundDelay sentinel */
        w32(ev + 0x27cu, 0u);    /* interfaceCommand == 0 */

        ((FnCompleteEvent)0x564d60u)(mgr, ev);

        g_rep.evt_complete[i].next_state = (i32)r32(ev + 0x08u);
        g_rep.evt_complete[i].next_remaining = (i32)r32(ev + 0x0cu);
        g_rep.evt_complete[i].reloaded_timers = (r32(ev + 0x10u) == 777u) ? 1u : 0u;
    }

    /* 4b: EventManager::CheckEventConditions (0x005654E0) */
    static u8 peer_events[4u * 0x47cu];
    w32a(0x6f37fcu, 0u); /* character count = 0 */
    w32a(0x6f37f8u, 0u);
    *(u8*)0x5fc874u = 0u; /* empty string sentinel "" */

    for (u32 i = 0; i < PE32_DIFF_N_EVT_COND; ++i) {
        const Pe32DiffEvtCondVec* v = &kPe32DiffEvtCondVecs[i];
        zmem(ev, sizeof(ev));
        zmem(mgr, sizeof(mgr));
        zmem(peer_events, sizeof(peer_events));
        zmem((void*)0x6f3808u, 60u); /* flag table */
        zmem((void*)0x6f3844u, 44u); /* region table */

        for (u32 p = 0; p < 4u; ++p) {
            u8* pe = peer_events + p * 0x47cu;
            w32(pe + 0x00u, 1u); /* active slot */
            w32(pe + 0x08u, (u32)v->peer_states[p]);
        }
        w32(mgr + 0x00u, (u32)peer_events);
        w32(mgr + 0x04u, 4u);

        w32a(0x6c4830u, v->game_tick);
        w32a(0x689924u, (u32)v->difficulty);
        for (u32 bit = 0; bit < 32u; ++bit) {
            if (v->active_flag_mask & (1u << bit)) {
                ((u8*)0x6f3808u)[bit] = 1u;
            }
        }

        w32(ev + 0x38u, v->time_elapsed);
        w32(ev + 0x3cu, v->time_limit);
        for (u32 k = 0; k < 5u; ++k) {
            w32(ev + 0x40u + k * 4u, (u32)v->complete_ids[k]);
            w32(ev + 0x58u + k * 4u, (u32)v->incomplete_ids[k]);
        }
        w32(ev + 0x54u, v->all_complete);
        w32(ev + 0x6cu, v->all_incomplete);
        w32(ev + 0x70u, (u32)v->min_difficulty);
        w32(ev + 0x74u, (u32)v->max_difficulty);
        w32(ev + 0x78u, (u32)v->flag_set);
        w32(ev + 0x7cu, (u32)v->flag_clear);
        w32(ev + 0x80u, 0xffffffffu);  /* region_set = -1 */
        w32(ev + 0x84u, 0xffffffffu);  /* region_clear = -1 */
        w32(ev + 0x138u, 0xffffffffu); /* artefact_id = -1 */

        i32 ok = ((FnCheckEventConds)0x5654e0u)(mgr, ev, 0, 0, 0, 0, 0, 0);
        g_rep.evt_cond[i].allowed = ok ? 1u : 0u;
    }
}

static void run_suite_audio_3d(void) {
    static u8 smgr[0x80];
    static u8 fow_grid[256];

    /* Skip static C++ atexit registrations inside 0x005715b0. */
    *(u8*)0x6f4334u = 0x0fu;
    /* Large map dimensions so wrap helpers pass coords in [0..255] linearly. */
    w32a(0x6c5494u, 256u);
    w32a(0x6c5498u, 256u);
    /* Zero row/slice offset tables so FOW lookup indexes fow_grid[x] directly. */
    zmem((void*)0x6cb8c2u, 32u * 4u);
    zmem((void*)0x6cb942u, 256u * 4u);
    w32a(0x6c5c5cu, (u32)fow_grid);

    static const i32 kCamOff[4][2] = {
        {-6, -6}, {6, -6}, {6, 6}, {-6, 6},
    };

    for (u32 i = 0; i < PE32_DIFF_N_AUDIO_3D; ++i) {
        const Pe32DiffAudio3dVec* v = &kPe32DiffAudio3dVecs[i];
        zmem(smgr, sizeof(smgr));
        w32(smgr + 0x10u, (u32)v->max_range);
        w32(smgr + 0x14u, (u32)v->pan_range);
        w32(smgr + 0x18u, (u32)v->fow_threshold);

        u32 rot = v->camera_rot & 3u;
        w32a(0x689961u, rot);
        w32a(0x5e1404u, v->fow_enabled);

        /* Center effective listener at (128, 128) after 0x5715b0 adds kCamOff[rot]. */
        g_audio_listener_x = 128 - kCamOff[rot][0];
        g_audio_listener_y = 128 - kCamOff[rot][1];
        i32 emit_x = 128 + v->dx;
        i32 emit_y = 128 + v->dy;
        fow_grid[(u32)emit_x & 255u] = (u8)(int8_t)v->fow_visibility;

        i32 out_vol = 0;
        i32 out_pan = 0;
        ((FnCalc3DVolPan)0x5715b0u)(smgr, emit_x, emit_y, 0, &out_vol, &out_pan);

        g_rep.audio_3d[i].volume_mb = out_vol;
        g_rep.audio_3d[i].pan_mb = out_pan;
    }
}

static void run_suite_ai_utility(void) {
    /* Populate Chaos.exe BSS g_aiCenter (0x5f8260 + 4*slot) & g_aiSpread (0x5f87f0 + 4*slot)
     * with canonical ai.cfg entries used by the vector table. */
    struct { u32 slot; float c; float s; } kSlots[] = {
        {  9u, 100.0f, 40.0f},
        { 10u,  50.0f, 20.0f},
        {125u,  50.0f, 20.0f}, /* SC_MANA_REMAINING */
        {126u,  10.0f, 10.0f}, /* SC_MANA_DELAY */
        {127u,  10.0f, 15.0f}, /* SC_SPELL_COST */
        {128u,   5.0f,  2.0f}, /* SC_RANGE_USED */
        {129u,  20.0f, 30.0f}, /* SC_DHEALTH */
        {130u,  75.0f, 25.0f}, /* SC_CHANCE */
    };
    for (u32 i = 0; i < sizeof(kSlots) / sizeof(*kSlots); ++i) {
        wf32a(0x5f8260u + kSlots[i].slot * 4u, kSlots[i].c);
        wf32a(0x5f87f0u + kSlots[i].slot * 4u, kSlots[i].s);
    }

    float cur_w = 0.0f;
    float cur_acc = 0.0f;
    for (u32 i = 0; i < PE32_DIFF_N_AI_COMBINE; ++i) {
        const Pe32DiffAiCombineVec* v = &kPe32DiffAiCombineVecs[i];
        if (!v->chain_from_prev) {
            cur_w = v->init_total_weight;
            cur_acc = v->init_accumulator;
        }
        ((FnAiCombineFactor)0x40ea00u)(v->signed_slot, v->value, v->weight, &cur_w, &cur_acc);
        g_rep.ai_combine[i].total_weight = cur_w;
        g_rep.ai_combine[i].accumulator = cur_acc;
    }

    /* 0x0040EDB0 AiApplyWizardPersonalityBias across all 9 action IDs 6..14 */
    for (u32 i = 0; i < PE32_DIFF_N_AI_BIAS; ++i) {
        const Pe32DiffAiBiasVec* v = &kPe32DiffAiBiasVecs[i];
        zmem(g_ai_wizard_buf, sizeof(g_ai_wizard_buf));
        u32 pref_off = 0x936u + (u32)(v->action_id - 6) * 4u;
        w32(g_ai_wizard_buf + pref_off, (u32)v->preference_pct);
        float score = v->initial_score;
        ((FnAiPersonalityBias)0x40edb0u)(v->action_id, &score, 0);
        g_rep.ai_bias[i].biased_score = score;
    }
}

void probe_main(int argc, char** argv) __attribute__((used));
void probe_main(int argc, char** argv) {
    if (argc < 3) {
        dbg("usage: pe32-differential-probe <Chaos.exe> <out.bin>\n");
        linux_exit(2u);
    }
    if (!setup_private_fs()) {
        dbg("setup_private_fs failed\n");
        linux_exit(3u);
    }
    int rc = map_chaos_exe(argv[1]);
    if (rc != 0) {
        dbg("map_chaos_exe failed\n");
        linux_exit((u32)rc);
    }

    zmem(&g_rep, sizeof(g_rep));
    g_rep.magic = PE32_DIFF_MAGIC;
    g_rep.version = PE32_DIFF_VERSION;
    g_rep.is_original_pe32 = 1u;
    g_rep.shim_mask = PE32_SHIM_HEAP_NEW_DEL | PE32_SHIM_AUDIO_CAM_PT | PE32_SHIM_AI_WIZ_LOOKUP;
    g_rep.total_vectors = PE32_DIFF_TOTAL_VECTORS;

    run_suite_progression();
    run_suite_mana();
    run_suite_spell_resist();
    run_suite_evt_vm();
    run_suite_audio_3d();
    run_suite_ai_utility();

    /* O_WRONLY | O_CREAT | O_TRUNC = 0x241 */
    i32 fd = linux_open(argv[2], 0x241u, 0644u);
    if (fd < 0) {
        dbg("open output failed\n");
        linux_exit(40u);
    }
    const u8* p = (const u8*)&g_rep;
    u32 rem = (u32)sizeof(g_rep);
    while (rem > 0u) {
        i32 n = linux_write(fd, p, rem);
        if (n <= 0) {
            linux_close(fd);
            linux_exit(41u);
        }
        p += (u32)n;
        rem -= (u32)n;
    }
    linux_close(fd);
    linux_exit(0u);
}

void _start(void) __attribute__((naked, used));
void _start(void) {
    __asm__ volatile(
        "movl 0(%%esp), %%eax\n"
        "leal 4(%%esp), %%edx\n"
        "andl $-16, %%esp\n"
        "subl $8, %%esp\n"
        "pushl %%edx\n"
        "pushl %%eax\n"
        "call probe_main\n"
        "ud2\n"
        ::: "memory");
}
