/* PE32 Differential Oracle Observer DLL v4 for Chaos.exe (40209ca7).
 *
 * Verifies exact original prologue bytes before installing register-preserving
 * trampolines on 8 sites:
 *   1. 0x0046afc0  World::Update         (tick, camera/dialogue state, active Effect trajectories,
 *                                         per-tick simulation snapshots, tick-1 struct/init dump,
 *                                         optional deterministic engine command-queue injection)
 *   2. 0x00494ab0  Effect::SetType       (all 89 PE32 effect types 0..88 + spellId + coords)
 *   3. 0x0056f000  SoundManager::PlaySoundId (final 2D/3D sound IDs + vol/pan)
 *   4. 0x00571180  PlaySpellCastSound    (spellId 1..102 + coords + global flag)
 *   5. 0x00571310  PlaySound3D           (3D soundId + coords + dedupe flag)
 *   6. 0x00464cb0  Animation::StartSequence (creature/wizard/Hermes/effect ANI block switches)
 *   7. 0x0054e170  R250::Seed            (PRNG seed logging + optional MNM_ORACLE_PRNG_SEED override)
 *   8. 0x0054e200  R250::Next            (post-call PRNG draw logging with exact return value + caller VA)
 *
 * Environment controls:
 *   MNM_ORACLE_LOG=<path>            Required to activate binary record logging ("MNMORCL1", v4, 32B)
 *   MNM_ORACLE_INIT_DUMP=1           Emit full Tick-1 struct/init tables (CreatureDef, HTH matrices,
 *                                    SpellDef, ObjectSpec, WorldObject, EVT, extended Creature[], header)
 *   MNM_ORACLE_INIT_DUMP_TICK=<N>    Tick at which to emit init dump (default: 1)
 *   MNM_ORACLE_PRNG_SEED=<uint>      Override R250::Seed argument on simulation PRNG instances
 *   MNM_ORACLE_LOG_PRNG=1            Log simulation PRNG draws (0x6e1ac8, 0x6574c8, 0x6a29d8)
 *   MNM_ORACLE_CMD_SCRIPT=<path>     Text command script (reseed/move/stop/attack/cast) injected
 *                                    directly into NetClient (0x6a2898) at World::Update entry
 *   MNM_ORACLE_STOP_TICK=<N>         Set Chaos.exe stop-tick cap (0x006e1f14) for deterministic exit
 */
#include <stdint.h>

typedef void *HANDLE;
typedef uint32_t DWORD;
typedef int BOOL;
typedef const char *LPCSTR;

#define DLL_PROCESS_ATTACH 1u
#define DLL_PROCESS_DETACH 0u
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 0x00000001u
#define CREATE_ALWAYS 2u
#define OPEN_EXISTING 3u
#define FILE_ATTRIBUTE_NORMAL 0x00000080u
#define INVALID_HANDLE_VALUE ((HANDLE)(uintptr_t)-1)
#define MEM_COMMIT 0x1000u
#define MEM_RESERVE 0x2000u
#define PAGE_READWRITE 0x04u
#define PAGE_EXECUTE_READWRITE 0x40u

__declspec(dllimport) DWORD __stdcall GetEnvironmentVariableA(LPCSTR name, char *buf, DWORD size);
__declspec(dllimport) HANDLE __stdcall CreateFileA(LPCSTR name, DWORD access, DWORD share,
                                                   void *sec, DWORD disp, DWORD flags, HANDLE tmpl);
__declspec(dllimport) BOOL __stdcall ReadFile(HANDLE file, void *buf, DWORD len,
                                              DWORD *read_out, void *ovl);
__declspec(dllimport) BOOL __stdcall WriteFile(HANDLE file, const void *buf, DWORD len,
                                               DWORD *written, void *ovl);
__declspec(dllimport) BOOL __stdcall FlushFileBuffers(HANDLE file);
__declspec(dllimport) BOOL __stdcall CloseHandle(HANDLE file);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *addr, DWORD size, DWORD type, DWORD prot);
__declspec(dllimport) BOOL __stdcall VirtualProtect(void *addr, DWORD size, DWORD newProt, DWORD *oldProt);
__declspec(dllimport) BOOL __stdcall FlushInstructionCache(HANDLE proc, const void *base, DWORD size);
__declspec(dllimport) HANDLE __stdcall GetCurrentProcess(void);
__declspec(dllimport) DWORD __stdcall GetTickCount(void);
__declspec(dllimport) void __stdcall Sleep(DWORD ms);

/* Assembly detour stubs */
extern void oracle_stub_world_update(void);
extern void oracle_stub_effect_set_type(void);
extern void oracle_stub_play_sound_2d(void);
extern void oracle_stub_play_spell_sound(void);
extern void oracle_stub_play_sound_3d(void);
extern void oracle_stub_anim_start_seq(void);
extern void oracle_stub_prng_seed(void);
extern void oracle_stub_prng_next(void);

/* Trampoline pointers jumped to by oracle_hooks.S */
void *g_tramp_world_update = 0;
void *g_tramp_effect_set_type = 0;
void *g_tramp_play_sound_2d = 0;
void *g_tramp_play_spell_sound = 0;
void *g_tramp_play_sound_3d = 0;
void *g_tramp_anim_start_seq = 0;
void *g_tramp_prng_seed = 0;
void *g_tramp_prng_next = 0;

/* Record kinds */
enum OracleRecordKind {
  ORACLE_REC_INIT = 1u,
  ORACLE_REC_WORLD_TICK = 2u,
  ORACLE_REC_EFFECT_SET_TYPE = 3u,
  ORACLE_REC_SOUND_2D = 4u,
  ORACLE_REC_SOUND_SPELL_CAST = 5u,
  ORACLE_REC_SOUND_3D = 6u,
  ORACLE_REC_ANIM_SEQ = 7u,
  ORACLE_REC_EFFECT_POS = 8u,
  ORACLE_REC_CAMERA_DIALOGUE = 9u,
  ORACLE_REC_SIM_WORLD = 10u,
  ORACLE_REC_SIM_WIZARD = 11u,
  ORACLE_REC_SIM_CREATURE = 12u,
  ORACLE_REC_SIM_STATUS = 13u,
  ORACLE_REC_PRNG_SEED = 14u,
  ORACLE_REC_PRNG_DRAW = 15u,
  ORACLE_REC_INIT_CREATURE_DEF = 16u,
  ORACLE_REC_INIT_HTH_MATRIX = 17u,
  ORACLE_REC_INIT_SPELL_DEF = 18u,
  ORACLE_REC_INIT_OBJECT_SPEC = 19u,
  ORACLE_REC_INIT_WORLD_OBJ = 20u,
  ORACLE_REC_INIT_EVT = 21u,
  ORACLE_REC_INIT_CREATURE_EXT = 22u,
  ORACLE_REC_INIT_HEADER = 23u,
  ORACLE_REC_CMD_INJECTED = 24u,
  ORACLE_REC_EVT_TRANSITION = 25u,
  ORACLE_REC_TERRAIN_DELTA = 26u,
  ORACLE_REC_WORLD_OBJ_DELTA = 27u,
  ORACLE_REC_MISSION_MILESTONE = 28u,
  ORACLE_REC_PLAYER_ITEM = 29u,
  ORACLE_REC_QB_PLAYER_STATE = 30u,
  ORACLE_REC_FOW_HASH = 31u,
  ORACLE_REC_TERRAIN_HASH = 32u,
  ORACLE_REC_WIZARD_STATE = 33u,
  ORACLE_REC_CAMPAIGN_STATE = 34u,
  ORACLE_REC_DIPLOMACY = 35u,
  ORACLE_REC_DANGER_HASH = 36u,
  ORACLE_REC_MAGIC_MIST_HASH = 37u,
  ORACLE_REC_POP_TIMERS_HASH = 38u,
  ORACLE_REC_EFFECT_POOL_HASH = 39u,
  ORACLE_REC_DOOR_TRAP_PORTAL = 40u,
  ORACLE_REC_ORDER_ROUTE_HASH = 41u,
  ORACLE_REC_OWNER_BRAIN_HASH = 42u,
};

/* Shared simulation status bitmask (matches native tools & Python decoders) */
enum OracleSimStatusBits {
  SIM_STATUS_INVIS = (1u << 0),
  SIM_STATUS_IRON_SKIN = (1u << 1),
  SIM_STATUS_BLOOD_LUST = (1u << 2),
  SIM_STATUS_EARTHBIND = (1u << 3),
  SIM_STATUS_PESTILENCE = (1u << 4),
  SIM_STATUS_ON_FIRE = (1u << 5),
  SIM_STATUS_HASTE = (1u << 6),
  SIM_STATUS_SLOW = (1u << 7),
  SIM_STATUS_FEAR = (1u << 8),
  SIM_STATUS_LUCIFER = (1u << 9),
  SIM_STATUS_LEVITATE = (1u << 10),
  SIM_STATUS_STONE = (1u << 11),
  SIM_STATUS_POISON = (1u << 12),
};

/* Scripted engine command kinds */
enum OracleCmdKind {
  ORACLE_CMD_NONE = 0u,
  ORACLE_CMD_RESEED = 1u,
  ORACLE_CMD_MOVE = 2u,
  ORACLE_CMD_STOP = 3u,
  ORACLE_CMD_ATTACK = 4u,
  ORACLE_CMD_CAST = 5u,
  ORACLE_CMD_USE_ITEM = 6u,
  ORACLE_CMD_SAVE = 7u,
  ORACLE_CMD_IFACE = 8u,
  ORACLE_CMD_MOVE_PORTAL = 9u,
  ORACLE_CMD_CAST_OWNER = 10u,
  ORACLE_CMD_ATTACK_OWNER = 11u,
  ORACLE_CMD_MOVE_OWNER = 12u,
  ORACLE_CMD_MOVE_ITEM = 13u,
  ORACLE_CMD_IFACE_EVT = 14u,
  ORACLE_CMD_CAMERA = 15u,
  ORACLE_CMD_CAPTURE = 16u,
  ORACLE_CMD_GIVE_ITEM = 17u,
  ORACLE_CMD_DAMAGE_OWNER = 18u,
  ORACLE_CMD_MOVE_NEAREST_ITEM = 19u,
  ORACLE_CMD_QB_EXPIRE_TIMER = 20u,
  ORACLE_CMD_GIVE_ITEM_OWNER = 21u,
};

struct OracleScriptCmd {
  uint32_t kind;
  uint32_t tick;
  uint32_t a0;
  uint32_t a1;
  uint32_t a2;
  uint32_t a3;
  uint32_t a4;
  uint32_t a5;
  uint32_t a6;
  uint32_t a7;
  uint32_t a8;
  uint32_t executed;
};

#define ORACLE_MAX_CMDS 32768u

struct OracleRecord {
  uint32_t kind;
  uint32_t tick;
  uint32_t a;
  uint32_t b;
  uint32_t c;
  uint32_t d;
  uint32_t e;
  uint32_t f;
};

static HANDLE g_log_handle = INVALID_HANDLE_VALUE;
static volatile long g_lock = 0;
static uint32_t g_installed_mask = 0;
static uint32_t g_world_ticks_seen = 0;
static uint32_t g_last_effect_pos_tick = 0xffffffffu;
static uint32_t g_effect_pos_written = 0;
static uint32_t g_anim_records_written = 0;
static uint32_t g_last_anim_this = 0;
static uint32_t g_last_anim_seq = 0xffffffffu;
static uint32_t g_last_anim_tick = 0xffffffffu;
static uint32_t g_cam_records_written = 0;
static uint32_t g_last_cam_col = 0xffffffffu;
static uint32_t g_last_cam_row = 0xffffffffu;
static uint32_t g_last_cam_meta = 0xffffffffu;
static uint32_t g_last_sp_flags = 0xffffffffu;
static uint32_t g_last_sp_event = 0xffffffffu;
static uint32_t g_last_sim_snap_tick = 0xffffffffu;
static uint32_t g_last_fow_hash_tick = 0xffffffffu;
static uint32_t g_last_wiz_state_tick = 0xffffffffu;
static uint32_t g_last_diplomacy_tick = 0xffffffffu;
static uint32_t g_last_danger_hash_tick = 0xffffffffu;
static uint32_t g_last_mist_hash_tick = 0xffffffffu;
static uint32_t g_last_pop_timers_tick = 0xffffffffu;
static uint32_t g_last_effect_pool_tick = 0xffffffffu;
static uint32_t g_last_door_trap_portal_tick = 0xffffffffu;
static uint32_t g_last_order_route_tick = 0xffffffffu;
static uint32_t g_last_owner_brain_tick = 0xffffffffu;
static uint32_t g_sim_records_written = 0;
static uint32_t g_last_evt_scan_tick = 0xffffffffu;
static uint32_t g_evt_last_state[256];
static uint32_t g_evt_last_rem[256];
static uint32_t g_evt_tracker_inited = 0;
static uint32_t g_milestone_inited = 0;
static uint32_t g_last_milestone_flags = 0xffffffffu;
static int32_t g_last_milestone_xp = -1;
static uint32_t g_last_exp_count = 0;
static uint32_t g_last_inv_count = 0xffffffffu;
static uint32_t g_last_portal_count = 0xffffffffu;
static uint32_t g_last_inv_obj[42];
static uint32_t g_last_inv_chg[42];
static uint32_t g_last_inv_charges[42];

/* Per-tick terrain (kind + gameplay flags10) & WorldObject delta tracker */
#define ORACLE_TRACKED_TERRAIN_FLAGS 0x41b4u
#define ORACLE_ANIM_TILE_FLAG 0x0008u
#define ORACLE_TERRAIN_PACK_MASK (ORACLE_TRACKED_TERRAIN_FLAGS | ORACLE_ANIM_TILE_FLAG)
#define ORACLE_MAX_WOBJ_TRACKED 512u

struct OraclePrevWorldObj {
  uint8_t active;
  uint8_t x;
  uint8_t y;
  uint8_t z;
  uint16_t object_id;
  uint16_t charges;
};

static uint32_t g_last_world_delta_tick = 0xffffffffu;
static uint32_t g_world_delta_records_written = 0u;
static uint32_t *g_terrain_prev = 0;
static uint32_t g_terrain_w = 0u;
static uint32_t g_terrain_h = 0u;
static uint32_t g_terrain_l = 0u;
static uint32_t g_terrain_total = 0u;
static struct OraclePrevWorldObj g_wobj_prev[ORACLE_MAX_WOBJ_TRACKED];
static uint32_t g_wobj_prev_inited = 0u;

/* v4 controls & state */
static uint32_t g_init_dump_enabled = 0;
static uint32_t g_init_dump_target_tick = 1u;
static uint32_t g_init_dump_done = 0;
static uint32_t g_prng_seed_override_enabled = 0;
static uint32_t g_prng_seed_override_val = 0;
static uint32_t g_mapgen_seed_attempt = 0;
static uint32_t g_log_prng_enabled = 0;
static uint32_t g_unbounded_log_enabled = 0;
static uint32_t g_prng_seed_seq = 0;
static uint32_t g_prng_draw_seq = 0;
static uint32_t g_stop_tick_cap = 0;
static uint32_t g_stop_tick_applied = 0;
static uint32_t g_mana_sprite_regen_override = 0;
static uint32_t g_mana_sprite_regen_applied = 0;
static uint32_t g_auto_dismiss_dialogue = 0;
static uint32_t g_qb_prev_valid[4] = {0, 0, 0, 0};
static uint32_t g_qb_prev_a[4] = {0, 0, 0, 0};
static uint32_t g_qb_prev_b[4] = {0, 0, 0, 0};
static uint32_t g_qb_prev_c[4] = {0, 0, 0, 0};
static uint32_t g_qb_prev_d[4] = {0, 0, 0, 0};
static uint32_t g_qb_prev_e[4] = {0, 0, 0, 0};
static uint32_t g_qb_prev_f[4] = {0, 0, 0, 0};
static struct OracleScriptCmd g_cmds[ORACLE_MAX_CMDS];
static uint32_t g_cmd_count = 0;
static char g_capture_dir[512];
static uint32_t g_capture_every_tick = 0u;
static uint32_t g_capture_start_tick = 1u;
static uint32_t g_capture_seq = 0u;
static uint32_t g_last_capture_tick = 0xffffffffu;
static int32_t g_pending_saved_slot = -1;
static uint32_t g_pending_saved_tick = 0u;

static void acquire_lock(void) {
  while (__sync_lock_test_and_set(&g_lock, 1) != 0) {
  }
}

static void release_lock(void) {
  __sync_lock_release(&g_lock);
}

static uint32_t read_u32_safe(uint32_t addr) {
  if (addr < 0x00010000u || addr > 0x7fff0000u)
    return 0;
  return *(const volatile uint32_t *)(uintptr_t)addr;
}

static uint16_t read_u16_safe(uint32_t addr) {
  if (addr < 0x00010000u || addr > 0x7fff0000u)
    return 0;
  return *(const volatile uint16_t *)(uintptr_t)addr;
}

static uint8_t read_u8_safe(uint32_t addr) {
  if (addr < 0x00010000u || addr > 0x7fff0000u)
    return 0;
  return *(const volatile uint8_t *)(uintptr_t)addr;
}

static uint32_t current_game_tick(void) {
  return read_u32_safe(0x006c4830u);
}

static struct OracleRecord g_write_buf[256];
static uint32_t g_write_buf_cnt = 0u;

static void flush_write_buf_locked(void) {
  if (g_log_handle == INVALID_HANDLE_VALUE || g_write_buf_cnt == 0u)
    return;
  DWORD written = 0;
  WriteFile(g_log_handle, g_write_buf, (DWORD)(g_write_buf_cnt * sizeof(g_write_buf[0])), &written, 0);
  g_write_buf_cnt = 0u;
}

static void write_record(const struct OracleRecord *rec) {
  if (g_log_handle == INVALID_HANDLE_VALUE)
    return;
  acquire_lock();
  g_write_buf[g_write_buf_cnt++] = *rec;
  int force_flush = (g_write_buf_cnt >= 256u ||
                     rec->kind == ORACLE_REC_INIT ||
                     rec->kind == ORACLE_REC_INIT_HEADER ||
                     rec->kind == ORACLE_REC_CAMERA_DIALOGUE ||
                     rec->kind == ORACLE_REC_MISSION_MILESTONE ||
                     rec->kind == ORACLE_REC_WORLD_TICK);
  if (force_flush)
    flush_write_buf_locked();
  release_lock();
}

static uint32_t parse_u32_str(const char *s, int *ok_out) {
  uint32_t val = 0;
  int any = 0;
  if (!s) {
    if (ok_out) *ok_out = 0;
    return 0;
  }
  while (*s == ' ' || *s == '\t')
    ++s;
  if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    s += 2;
    while (*s) {
      char c = *s;
      uint32_t d;
      if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
      else if (c >= 'a' && c <= 'f') d = 10u + (uint32_t)(c - 'a');
      else if (c >= 'A' && c <= 'F') d = 10u + (uint32_t)(c - 'A');
      else break;
      val = (val << 4) | d;
      any = 1;
      ++s;
    }
  } else {
    while (*s >= '0' && *s <= '9') {
      val = val * 10u + (uint32_t)(*s - '0');
      any = 1;
      ++s;
    }
  }
  if (ok_out) *ok_out = any;
  return val;
}

static int32_t parse_i32_token(const char **pp, int *ok_out) {
  const char *p = *pp;
  while (*p == ' ' || *p == '\t' || *p == ',')
    ++p;
  int neg = 0;
  if (*p == '-') {
    neg = 1;
    ++p;
  }
  uint32_t val = 0;
  int any = 0;
  while (*p >= '0' && *p <= '9') {
    val = val * 10u + (uint32_t)(*p - '0');
    any = 1;
    ++p;
  }
  *pp = p;
  if (ok_out) *ok_out = any;
  return neg ? -(int32_t)val : (int32_t)val;
}

static int token_eq(const char *s, uint32_t len, const char *lit) {
  uint32_t i = 0;
  while (i < len && lit[i]) {
    if (s[i] != lit[i])
      return 0;
    ++i;
  }
  return i == len && lit[i] == 0;
}

static char g_cmd_script_buf[2097152];

static void load_command_script(const char *path) {
  HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
  if (f == INVALID_HANDLE_VALUE)
    return;
  DWORD total = 0;
  if (!ReadFile(f, g_cmd_script_buf, (DWORD)(sizeof(g_cmd_script_buf) - 1u), &total, 0)) {
    CloseHandle(f);
    return;
  }
  CloseHandle(f);
  g_cmd_script_buf[total] = 0;

  const char *p = g_cmd_script_buf;
  while (*p && g_cmd_count < ORACLE_MAX_CMDS) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
      ++p;
    if (!*p)
      break;
    if (*p == '#') {
      while (*p && *p != '\n')
        ++p;
      continue;
    }
    const char *word = p;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
      ++p;
    uint32_t wlen = (uint32_t)(p - word);

    struct OracleScriptCmd cmd;
    uint8_t *raw = (uint8_t *)&cmd;
    for (uint32_t k = 0; k < sizeof(cmd); ++k)
      raw[k] = 0;

    int ok = 1, t_ok = 0;
    if (token_eq(word, wlen, "reseed")) {
      cmd.kind = ORACLE_CMD_RESEED;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
    } else if (token_eq(word, wlen, "move")) {
      cmd.kind = ORACLE_CMD_MOVE;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* slot */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* x */
      cmd.a2 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* y */
      cmd.a3 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* z */
    } else if (token_eq(word, wlen, "stop")) {
      cmd.kind = ORACLE_CMD_STOP;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* slot */
    } else if (token_eq(word, wlen, "attack")) {
      cmd.kind = ORACLE_CMD_ATTACK;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* attacker slot */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* target slot */
    } else if (token_eq(word, wlen, "cast")) {
      cmd.kind = ORACLE_CMD_CAST;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* spell_id */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* source_slot */
      cmd.a2 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* target_slot (-1 => 0xff) */
      cmd.a3 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* sx */
      cmd.a4 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* sy */
      cmd.a5 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* sz */
      cmd.a6 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* tx */
      cmd.a7 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* ty */
      cmd.a8 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* tz */
    } else if (token_eq(word, wlen, "use_item")) {
      cmd.kind = ORACLE_CMD_USE_ITEM;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* actor slot */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* inventory index */
    } else if (token_eq(word, wlen, "save")) {
      cmd.kind = ORACLE_CMD_SAVE;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* milestone slot_id -> Save\ms_<id>.sav */
      int wait_ok = 0;
      int32_t wait_val = parse_i32_token(&p, &wait_ok);
      cmd.a1 = (wait_ok && wait_val > 0) ? (uint32_t)wait_val : 0u; /* optional max quiet wait ticks */
      int norm_ok = 0;
      int32_t norm_val = parse_i32_token(&p, &norm_ok);
      cmd.a2 = (norm_ok && norm_val > 0) ? 1u : 0u; /* optional 1 => apply Anim::Load seek (0x00465370) */
      int seed_ok = 0;
      int32_t seed_val = parse_i32_token(&p, &seed_ok);
      cmd.a3 = (seed_ok && seed_val > 0) ? (uint32_t)seed_val : 0u; /* optional post-save PRNG reseed */
    } else if (token_eq(word, wlen, "iface")) {
      cmd.kind = ORACLE_CMD_IFACE;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* cmd_id 1..9 */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* arg1 (spellId or -1) */
      cmd.a2 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* arg2 (creatureType or -1) */
    } else if (token_eq(word, wlen, "move_portal")) {
      cmd.kind = ORACLE_CMD_MOVE_PORTAL;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* actor slot */
    } else if (token_eq(word, wlen, "cast_owner")) {
      cmd.kind = ORACLE_CMD_CAST_OWNER;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* spell_id */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* source_slot */
      cmd.a2 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* target_owner */
    } else if (token_eq(word, wlen, "attack_owner")) {
      cmd.kind = ORACLE_CMD_ATTACK_OWNER;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* attacker_slot */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* target_owner */
    } else if (token_eq(word, wlen, "move_owner")) {
      cmd.kind = ORACLE_CMD_MOVE_OWNER;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* actor_slot */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* target_owner */
    } else if (token_eq(word, wlen, "move_item")) {
      cmd.kind = ORACLE_CMD_MOVE_ITEM;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* actor_slot */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* object_id */
    } else if (token_eq(word, wlen, "move_nearest_item")) {
      cmd.kind = ORACLE_CMD_MOVE_NEAREST_ITEM;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* actor_slot */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* object_id */
    } else if (token_eq(word, wlen, "iface_evt")) {
      cmd.kind = ORACLE_CMD_IFACE_EVT;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* 1-based event_id */
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;   /* cmd_id 1..9 */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;   /* arg1 (spellId or -1) */
      cmd.a2 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;   /* arg2 (creatureType or -1) */
    } else if (token_eq(word, wlen, "cam")) {
      cmd.kind = ORACLE_CMD_CAMERA;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* col (-1 keep) */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* row (-1 keep) */
      cmd.a2 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* tileZ (-1 keep) */
      cmd.a3 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* view 0..3 (-1 keep) */
      cmd.a4 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* cutLevel (-1 keep) */
    } else if (token_eq(word, wlen, "capture")) {
      cmd.kind = ORACLE_CMD_CAPTURE;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* tag_id */
    } else if (token_eq(word, wlen, "give_item")) {
      cmd.kind = ORACLE_CMD_GIVE_ITEM;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* actor_slot */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* object_id */
    } else if (token_eq(word, wlen, "damage_owner")) {
      cmd.kind = ORACLE_CMD_DAMAGE_OWNER;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* victim_owner */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* killer_owner (-1 none) */
      cmd.a2 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* positive damage amount */
    } else if (token_eq(word, wlen, "qb_expire_timer")) {
      cmd.kind = ORACLE_CMD_QB_EXPIRE_TIMER;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
    } else if (token_eq(word, wlen, "give_item_owner")) {
      cmd.kind = ORACLE_CMD_GIVE_ITEM_OWNER;
      cmd.tick = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok;
      cmd.a0 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* owner */
      cmd.a1 = (uint32_t)parse_i32_token(&p, &t_ok); ok &= t_ok; /* object_id */
    } else {
      ok = 0;
    }

    if (ok && cmd.kind != ORACLE_CMD_NONE) {
      g_cmds[g_cmd_count++] = cmd;
    }
    while (*p && *p != '\n')
      ++p;
  }
}

static int is_sim_prng_instance(uint32_t ptr) {
  return ptr == 0x006e1ac8u || ptr == 0x006574c8u || ptr == 0x006a29d8u;
}

static int is_trajectory_effect_type(uint32_t etype) {
  switch (etype) {
  case 1u:  /* STRAIGHTTHROW */
  case 2u:  /* FIREBALL */
  case 3u:  /* MISSILE / MAGIC SPHERE */
  case 5u:  /* INDIRECTTHROW */
  case 6u:  /* THROWCAST */
  case 7u:  /* STRAIGHTCAST */
  case 8u:  /* CREATESPELL */
  case 11u: /* SPELLEFFECT */
  case 13u: /* EXPLODE */
  case 14u: /* FIRE */
  case 17u: /* PLACEOFPOWER */
  case 21u: /* LIGHTNING */
  case 22u: /* WIZARD_DIE */
  case 30u: /* AGENT3 / LOF_PARTICLE */
  case 35u: /* METEOR_FALL */
  case 36u: /* METEOR_EXPLODE */
  case 41u: /* SUMMON_CREATURE */
  case 47u: /* BURY */
  case 71u: /* FIREWORKS */
  case 77u: /* CURE */
    return 1;
  default:
    return 0;
  }
}

static void sample_camera_and_dialogue(uint32_t tick, int force) {
  if (!g_unbounded_log_enabled && g_cam_records_written >= 12000u)
    return;
  uint32_t cam_col = read_u32_safe(0x00689969u);
  uint32_t cam_row = read_u32_safe(0x0068996du);
  uint32_t cam_view = (uint32_t)read_u8_safe(0x00689961u);
  uint32_t cut_lvl = read_u32_safe(0x00689991u);
  uint32_t game_mode = (uint32_t)read_u8_safe(0x006de6d5u);
  uint32_t sp_active = (uint32_t)read_u8_safe(0x006c4838u + 0x21u);
  uint32_t sp_closing = (uint32_t)read_u8_safe(0x006c4838u + 0x22u);
  uint32_t sp_card = (uint32_t)read_u8_safe(0x006c4838u + 0x23u);
  uint32_t sp_event = read_u32_safe(0x006c4838u + 0x40u);

  uint32_t cam_meta = (cam_view & 0xffu) | ((cut_lvl & 0xffu) << 8) | ((game_mode & 0xffu) << 16);
  uint32_t sp_flags = (sp_active ? 1u : 0u) | (sp_closing ? 2u : 0u) | (sp_card ? 4u : 0u);

  if (!force &&
      cam_col == g_last_cam_col &&
      cam_row == g_last_cam_row &&
      cam_meta == g_last_cam_meta &&
      sp_flags == g_last_sp_flags &&
      sp_event == g_last_sp_event) {
    return;
  }
  g_last_cam_col = cam_col;
  g_last_cam_row = cam_row;
  g_last_cam_meta = cam_meta;
  g_last_sp_flags = sp_flags;
  g_last_sp_event = sp_event;
  ++g_cam_records_written;

  struct OracleRecord rec;
  rec.kind = ORACLE_REC_CAMERA_DIALOGUE;
  rec.tick = tick;
  rec.a = cam_col;
  rec.b = cam_row;
  rec.c = cam_meta;
  rec.d = sp_flags;
  rec.e = sp_event;
  rec.f = GetTickCount();
  write_record(&rec);
}

static void sample_active_effect_trajectories(uint32_t tick) {
  if (tick == 0u || tick == g_last_effect_pos_tick ||
      (!g_unbounded_log_enabled && g_effect_pos_written >= 24000u))
    return;
  g_last_effect_pos_tick = tick;

  uint32_t effects_base = read_u32_safe(0x00689498u);
  uint32_t effect_cap = read_u32_safe(0x0068949cu);
  uint32_t effect_hi = read_u32_safe(0x006898dcu);
  if (effects_base < 0x00010000u || effect_cap == 0u || effect_cap > 8192u)
    return;
  uint32_t limit = effect_hi;
  if (limit > effect_cap)
    limit = effect_cap;
  if (limit > 2048u)
    limit = 2048u;

  uint32_t emitted_this_tick = 0u;
  uint32_t et14_emitted = 0u;
  for (uint32_t slot = 0u; slot < limit && emitted_this_tick < 24u; ++slot) {
    uint32_t eptr = effects_base + slot * 0x22eu;
    if (read_u32_safe(eptr + 4u) == 0u)
      continue;
    uint32_t etype = read_u32_safe(eptr + 0x28u);
    if (!is_trajectory_effect_type(etype))
      continue;
    /* Cap redundant ET 14 Fire-tile samples per tick so large Fire clusters never
       starve concurrent projectiles/meteors occupying higher EffectManager slots. */
    if (etype == 14u && et14_emitted >= 8u)
      continue;
    uint32_t spell_id = read_u32_safe(eptr + 0x4cu);
    uint32_t tx = read_u32_safe(eptr + 0x08u) & 0xffu;
    uint32_t ty = read_u32_safe(eptr + 0x0cu) & 0xffu;
    uint32_t tz = read_u32_safe(eptr + 0x10u) & 0xffu;
    uint32_t fx = read_u32_safe(eptr + 0x14u);
    uint32_t fy = read_u32_safe(eptr + 0x18u);
    uint32_t fz = read_u32_safe(eptr + 0x1cu);

    struct OracleRecord rec;
    rec.kind = ORACLE_REC_EFFECT_POS;
    rec.tick = tick;
    rec.a = (etype << 16) | (slot & 0xffffu);
    rec.b = spell_id;
    rec.c = fx;
    rec.d = fy;
    rec.e = fz;
    rec.f = tx | (ty << 8) | (tz << 16);
    write_record(&rec);
    if (etype == 14u)
      ++et14_emitted;
    ++emitted_this_tick;
    ++g_effect_pos_written;
  }
}

static uint32_t clamp_u16(uint32_t v) {
  return (v > 0xffffu) ? 0xffffu : v;
}

static uint32_t clamp_u8(uint32_t v) {
  return (v > 0xffu) ? 0xffu : v;
}

static uint32_t pack_i16_pair(int32_t lo, int32_t hi) {
  return ((uint32_t)(uint16_t)(int16_t)lo) | (((uint32_t)(uint16_t)(int16_t)hi) << 16);
}

/* Replicates Chaos.exe Creature::GetMaxHealth (0x005075f0) strictly read-only. */
static uint32_t read_creature_max_health(uint32_t cptr) {
  uint32_t spec_ptr = read_u32_safe(cptr + 0xacu);
  if (spec_ptr < 0x00010000u)
    return 0u;
  uint32_t sp = read_u32_safe(spec_ptr);
  if (sp == 0u || sp == 24u || sp == 25u || sp == 26u) {
    int32_t owner = (int32_t)read_u32_safe(cptr + 0x174u);
    if (owner >= 0 && owner < 16) {
      /* 0x00643a80 + owner * 85 * 4 */
      uint32_t team_rec = 0x00643a80u + (uint32_t)owner * 340u;
      int32_t wiz_idx = (int32_t)read_u32_safe(team_rec + 0x10u);
      if (wiz_idx >= 0 && wiz_idx < 64) {
        /* 0x0065b250 + wiz_idx * 2362 (verified from 0x507634..0x507642) */
        uint32_t wiz_rec = 0x0065b250u + (uint32_t)wiz_idx * 2362u;
        uint32_t wiz_max_hp = read_u32_safe(wiz_rec + 0x40u);
        if (wiz_max_hp > 0u)
          return wiz_max_hp;
      }
    }
  }
  uint32_t override_hp = read_u32_safe(cptr + 0x8c1u);
  if (override_hp != 0u)
    return override_hp;
  uint32_t base_hp = read_u32_safe(spec_ptr + 0x18u);
  /* Exact Chaos.exe Creature::GetMaxHealth (0x00507661..0x005076a5):
   * apply g_lordBooster (0x5e1910, +50%) when rank==1, g_kingBooster (0x5e1914, +100%) when rank==2. */
  uint32_t rank = read_u32_safe(cptr + 0x124u);
  if (rank == 1u) {
    uint32_t booster = read_u32_safe(0x005e1910u);
    return base_hp + (base_hp * booster) / 100u;
  }
  if (rank == 2u) {
    uint32_t booster = read_u32_safe(0x005e1914u);
    return base_hp + (base_hp * booster) / 100u;
  }
  return base_hp;
}

static uint32_t read_creature_status_mask(uint32_t cptr, uint32_t *primary_timer_out) {
  uint32_t invis = read_u32_safe(cptr + 0x8cu);
  uint32_t iron_skin = read_u32_safe(cptr + 0x90u);
  uint32_t blood_lust = read_u32_safe(cptr + 0x94u);
  uint32_t earthbind = read_u32_safe(cptr + 0x110u);
  uint32_t pestilence = read_u32_safe(cptr + 0x114u);
  uint32_t on_fire = read_u32_safe(cptr + 0x744u);
  uint32_t haste = read_u32_safe(cptr + 0x778u);
  uint32_t slow = read_u32_safe(cptr + 0x77cu);
  uint32_t fear = read_u32_safe(cptr + 0x780u);
  uint32_t lucifer = read_u32_safe(cptr + 0x78cu);
  uint32_t levitate = read_u32_safe(cptr + 0x798u);
  int32_t stone_s = (int32_t)read_u32_safe(cptr + 0x8cdu);
  uint32_t poison = read_u32_safe(cptr + 0x8d5u);

  uint32_t status_mask = 0u;
  uint32_t primary_timer = 0u;
  if (invis != 0u) { status_mask |= SIM_STATUS_INVIS; if (!primary_timer) primary_timer = invis; }
  if (iron_skin != 0u) { status_mask |= SIM_STATUS_IRON_SKIN; if (!primary_timer) primary_timer = iron_skin; }
  if (blood_lust != 0u) { status_mask |= SIM_STATUS_BLOOD_LUST; if (!primary_timer) primary_timer = blood_lust; }
  if (earthbind != 0u) { status_mask |= SIM_STATUS_EARTHBIND; if (!primary_timer) primary_timer = earthbind; }
  if (pestilence != 0u) { status_mask |= SIM_STATUS_PESTILENCE; if (!primary_timer) primary_timer = pestilence; }
  if (on_fire != 0u) { status_mask |= SIM_STATUS_ON_FIRE; if (!primary_timer) primary_timer = on_fire; }
  if (haste != 0u) { status_mask |= SIM_STATUS_HASTE; if (!primary_timer) primary_timer = haste; }
  if (slow != 0u) { status_mask |= SIM_STATUS_SLOW; if (!primary_timer) primary_timer = slow; }
  if (fear != 0u) { status_mask |= SIM_STATUS_FEAR; if (!primary_timer) primary_timer = fear; }
  if (lucifer != 0u) { status_mask |= SIM_STATUS_LUCIFER; if (!primary_timer) primary_timer = lucifer; }
  if (levitate != 0u) { status_mask |= SIM_STATUS_LEVITATE; if (!primary_timer) primary_timer = levitate; }
  if (stone_s != 0) {
    status_mask |= SIM_STATUS_STONE;
    if (!primary_timer) primary_timer = (stone_s < 0) ? 0xffffu : (uint32_t)stone_s;
  }
  if (poison != 0u) { status_mask |= SIM_STATUS_POISON; if (!primary_timer) primary_timer = poison; }
  if (primary_timer_out)
    *primary_timer_out = primary_timer;
  return status_mask;
}

static void emit_init_table_dump(uint32_t tick) {
  if (g_init_dump_done)
    return;
  g_init_dump_done = 1u;

  /* 1. CreatureDef[0..27] (base = 0x006a5f80, stride = 0x5c9 = 1481) + 8 HTH matrices */
  static const uint32_t kMatrixOffsets[8] = {
      0x1a0u, /* 0: HTH_Matrix */
      0x210u, /* 1: Stun_Matrix */
      0x280u, /* 2: LRC_Matrix */
      0x2f0u, /* 3: Taunt_Matrix */
      0x360u, /* 4: Assist_Matrix */
      0x3d0u, /* 5: FearHate_Matrix */
      0x440u, /* 6: ResponsetoLRC_Matrix */
      0x4b0u, /* 7: Evasion_Matrix */
  };
  for (uint32_t sp = 0u; sp < 28u; ++sp) {
    uint32_t base = 0x006a5f80u + sp * 0x5c9u;
    struct OracleRecord r0;
    r0.kind = ORACLE_REC_INIT_CREATURE_DEF;
    r0.tick = tick;
    r0.a = (sp & 0xffu) | (0u << 8) |
           ((read_u32_safe(base + 0x08u) & 0xffu) << 16) | /* TileSizeXY */
           ((read_u32_safe(base + 0x0cu) & 0xffu) << 24);  /* TileHeight */
    r0.b = read_u32_safe(base + 0x18u);                    /* Health */
    r0.c = read_u32_safe(base + 0x28u);                    /* MagicResist */
    r0.d = read_u32_safe(base + 0x5c5u);                   /* Bravery */
    r0.e = (read_u32_safe(base + 0x5a9u) & 0xffffu) |      /* BurnTime */
           ((read_u32_safe(base + 0x5adu) & 0xffffu) << 16); /* BurnDamage */
    r0.f = (read_u32_safe(base + 0x5b1u) & 0xffffu) |      /* Weight */
           ((read_u32_safe(base + 0x5bdu) & 0xffffu) << 16); /* GroundSpeed */
    write_record(&r0);

    struct OracleRecord r1;
    r1.kind = ORACLE_REC_INIT_CREATURE_DEF;
    r1.tick = tick;
    r1.a = (sp & 0xffu) | (1u << 8) |
           ((read_u32_safe(base + 0x5c1u) & 0xffu) << 16) | /* FlyingSpeed */
           ((read_u32_safe(base + 0x44u) & 0xffu) << 24);   /* SwimmingAbility */
    r1.b = (read_u32_safe(base + 0x34u) & 0xffffu) |        /* FireRange */
           ((read_u32_safe(base + 0x30u) & 0xffffu) << 16); /* FireRate */
    r1.c = (read_u32_safe(base + 0x38u) & 0xffffu) |        /* ViewRange */
           ((read_u32_safe(base + 0x14u) & 0xffffu) << 16); /* Intelligence */
    r1.d = (read_u32_safe(base + 0x2cu) & 0xffffu) |        /* ImmuneSystem */
           ((read_u32_safe(base + 0x20u) & 0xffffu) << 16); /* Defense */
    r1.e = (read_u32_safe(base + 0x1cu) & 0xffffu) |        /* Stamina */
           ((read_u32_safe(base + 0x10u) & 0xffffu) << 16); /* Acceleration */
    r1.f = read_u32_safe(base + 0x40u);                     /* FlyingHeight */
    write_record(&r1);

    /* Pack 8 signed i16 entries per record -> 4 chunks cover all 28 target species */
    for (uint32_t m = 0u; m < 8u; ++m) {
      uint32_t mbase = base + kMatrixOffsets[m];
      for (uint32_t chunk = 0u; chunk < 4u; ++chunk) {
        uint32_t k0 = chunk * 8u;
        int32_t v[8];
        for (uint32_t j = 0u; j < 8u; ++j) {
          uint32_t idx = k0 + j;
          v[j] = (idx < 28u) ? (int32_t)read_u32_safe(mbase + idx * 4u) : 0;
        }
        struct OracleRecord rm;
        rm.kind = ORACLE_REC_INIT_HTH_MATRIX;
        rm.tick = tick;
        rm.a = (sp & 0xffu) | ((m & 0xffu) << 8) | ((chunk & 0xffu) << 16);
        rm.b = pack_i16_pair(v[0], v[1]);
        rm.c = pack_i16_pair(v[2], v[3]);
        rm.d = pack_i16_pair(v[4], v[5]);
        rm.e = pack_i16_pair(v[6], v[7]);
        rm.f = 0u;
        write_record(&rm);
      }
    }
  }

  /* 2. SpellDef[0..102] (base = 0x006b1268, stride = 0x2d1 = 721) */
  for (uint32_t sid = 0u; sid < 103u; ++sid) {
    uint32_t sbase = 0x006b1268u + sid * 0x2d1u;
    struct OracleRecord s0;
    s0.kind = ORACLE_REC_INIT_SPELL_DEF;
    s0.tick = tick;
    s0.a = (sid & 0xffu) | (0u << 8) |
           ((read_u32_safe(sbase + 0x159u) & 0xffu) << 16) | /* LOF */
           ((read_u32_safe(sbase + 0x165u) & 0xffu) << 24);  /* Alignment */
    s0.b = read_u32_safe(sbase + 0x008u);                    /* ManaCost */
    s0.c = read_u32_safe(sbase + 0x00cu);                    /* SpellStrength */
    s0.d = read_u32_safe(sbase + 0x15du);                    /* Damage */
    s0.e = read_u32_safe(sbase + 0x161u);                    /* Duration */
    s0.f = (read_u32_safe(sbase + 0x155u) & 0xffffu) |       /* Speed */
           ((read_u32_safe(sbase + 0x050u) & 0xffffu) << 16);/* NoRequired */
    write_record(&s0);

    uint32_t check_flags =
        (read_u32_safe(sbase + 0x16du) != 0u ? 1u : 0u) |
        (read_u32_safe(sbase + 0x171u) != 0u ? 2u : 0u) |
        (read_u32_safe(sbase + 0x175u) != 0u ? 4u : 0u);
    struct OracleRecord s1;
    s1.kind = ORACLE_REC_INIT_SPELL_DEF;
    s1.tick = tick;
    s1.a = (sid & 0xffu) | (1u << 8) |
           ((read_u32_safe(sbase + 0x179u) & 0xffu) << 16);  /* Radius */
    s1.b = read_u32_safe(sbase + 0x169u);                    /* BalanceAmount */
    s1.c = check_flags;                                      /* DoMR/DoIT/DoBR */
    s1.d = read_u32_safe(sbase + 0x181u);                    /* Data1 */
    s1.e = read_u32_safe(sbase + 0x000u);                    /* Stored spellId */
    s1.f = 0u;
    write_record(&s1);
  }

  /* 3. ObjectSpec[0..numSpecs-1] from g_objects (0x006b1248) */
  uint32_t obj_specs_base = read_u32_safe(0x006b1250u);
  uint32_t obj_specs_cnt = read_u32_safe(0x006b1254u);
  if (obj_specs_base >= 0x00010000u && obj_specs_cnt > 0u && obj_specs_cnt <= 500u) {
    for (uint32_t oid = 0u; oid < obj_specs_cnt; ++oid) {
      uint32_t ob = obj_specs_base + oid * 0x20u;
      struct OracleRecord orec;
      orec.kind = ORACLE_REC_INIT_OBJECT_SPEC;
      orec.tick = tick;
      orec.a = (oid & 0xffffu) |
               ((read_u32_safe(ob + 0x14u) & 0xffu) << 16) | /* UsedBy */
               ((read_u32_safe(ob + 0x0cu) & 0xffu) << 24);  /* Data4 (charges) */
      orec.b = read_u32_safe(ob + 0x00u);                    /* Data1 */
      orec.c = read_u32_safe(ob + 0x04u);                    /* Data2 */
      orec.d = read_u32_safe(ob + 0x08u);                    /* Data3 */
      orec.e = (read_u32_safe(ob + 0x10u) & 0xffffu) |       /* Occurance */
               ((read_u32_safe(ob + 0x18u) & 0xffffu) << 16);/* AnimNum */
      orec.f = read_u32_safe(ob + 0x1cu);                    /* Weighting */
      write_record(&orec);
    }
  } else {
    obj_specs_cnt = 0u;
  }

  /* 4. Active WorldObjects from g_objects (0x006b1248, stride 0x7e) */
  uint32_t wobj_base = read_u32_safe(0x006b1248u);
  uint32_t wobj_cap = read_u32_safe(0x006b124cu);
  uint32_t active_wobjs = 0u;
  if (wobj_base >= 0x00010000u && wobj_cap > 0u && wobj_cap <= 4096u) {
    for (uint32_t slot = 0u; slot < wobj_cap; ++slot) {
      uint32_t wp = wobj_base + slot * 0x7eu;
      if (read_u32_safe(wp + 0x04u) == 0u)
        continue;
      ++active_wobjs;
      struct OracleRecord wr;
      wr.kind = ORACLE_REC_INIT_WORLD_OBJ;
      wr.tick = tick;
      wr.a = (slot & 0xffffu) | ((read_u32_safe(wp + 0x2au) & 0xffffu) << 16);
      wr.b = (read_u32_safe(wp + 0x08u) & 0xffu) |
             ((read_u32_safe(wp + 0x0cu) & 0xffu) << 8) |
             ((read_u32_safe(wp + 0x10u) & 0xffu) << 16);
      wr.c = read_u32_safe(wp + 0x6au); /* data1 */
      wr.d = read_u32_safe(wp + 0x6eu); /* data2 */
      wr.e = read_u32_safe(wp + 0x72u); /* data3 */
      wr.f = read_u32_safe(wp + 0x76u); /* charges */
      write_record(&wr);
    }
  }

  /* 5. EVT ScriptManager events from 0x006f3a70 (stride 0x47c) */
  uint32_t evt_base = read_u32_safe(0x006f3a70u);
  uint32_t evt_count = read_u32_safe(0x006f3a78u);
  if (evt_base >= 0x00010000u && evt_count > 0u && evt_count <= 512u) {
    for (uint32_t i = 0u; i < evt_count; ++i) {
      uint32_t ep = evt_base + i * 0x47cu;
      uint32_t valid = read_u32_safe(ep + 0x000u) != 0u ? 1u : 0u;
      uint32_t etype = read_u32_safe(ep + 0x004u) & 0x7fu;
      uint32_t state = read_u32_safe(ep + 0x008u) & 0xffu;
      int32_t min_d = (int32_t)read_u32_safe(ep + 0x070u);
      int32_t max_d = (int32_t)read_u32_safe(ep + 0x074u);

      struct OracleRecord e0;
      e0.kind = ORACLE_REC_INIT_EVT;
      e0.tick = tick;
      e0.a = ((i + 1u) & 0xffffu) | (0u << 16) | (valid << 24) | (etype << 25);
      e0.b = state | (((uint32_t)(uint8_t)(int8_t)min_d) << 8) |
             (((uint32_t)(uint8_t)(int8_t)max_d) << 16);
      e0.c = read_u32_safe(ep + 0x00cu); /* remainingActions */
      e0.d = (read_u32_safe(ep + 0x010u) & 0xffffu) |
             ((read_u32_safe(ep + 0x018u) & 0xffffu) << 16);
      e0.e = read_u32_safe(ep + 0x038u); /* timeElapsed */
      e0.f = read_u32_safe(ep + 0x03cu); /* timeLimit */
      write_record(&e0);

      struct OracleRecord e1;
      e1.kind = ORACLE_REC_INIT_EVT;
      e1.tick = tick;
      e1.a = ((i + 1u) & 0xffffu) | (1u << 16);
      e1.b = pack_i16_pair((int32_t)read_u32_safe(ep + 0x078u),
                           (int32_t)read_u32_safe(ep + 0x07cu)); /* flagSet / flagClear */
      e1.c = pack_i16_pair((int32_t)read_u32_safe(ep + 0x2ccu),
                           (int32_t)read_u32_safe(ep + 0x2d0u)); /* setFlag / clearFlag */
      e1.d = (read_u32_safe(ep + 0x0a8u) & 0xffffu) |            /* depCharStatus */
             ((read_u32_safe(ep + 0x13cu) & 0xffffu) << 16);     /* depArtStatus */
      e1.e = read_u32_safe(ep + 0x27cu);                         /* interfaceCommand */
      e1.f = 0u;
      write_record(&e1);
    }
  } else {
    evt_count = 0u;
  }

  /* 6. Extended Creature[] pool dump (all active slots, exact GetMaxHealth + stats) */
  uint32_t creatures_base = read_u32_safe(0x006def58u);
  uint32_t creature_cap = read_u32_safe(0x006def5cu);
  uint32_t creature_hi = read_u32_safe(0x006df180u);
  uint32_t active_creatures = 0u;
  if (creatures_base >= 0x00010000u && creature_cap > 0u && creature_cap <= 512u) {
    uint32_t limit = creature_hi;
    if (limit > creature_cap) limit = creature_cap;
    if (limit > 256u) limit = 256u;
    for (uint32_t slot = 0u; slot < limit; ++slot) {
      uint32_t cptr = creatures_base + slot * 0xe4bu;
      if (read_u32_safe(cptr + 0x04u) == 0u)
        continue;
      if (read_u32_safe(cptr + 0x00u) != slot)
        continue;
      ++active_creatures;
      uint32_t spec_ptr = read_u32_safe(cptr + 0xacu);
      uint32_t species = (spec_ptr >= 0x00010000u)
                             ? (read_u32_safe(spec_ptr) & 0xffu)
                             : (read_u32_safe(cptr + 0xa8u) & 0xffu);
      uint32_t owner_raw = read_u32_safe(cptr + 0x174u);
      uint32_t owner_packed = (owner_raw < 8u) ? owner_raw : 0xffu;
      int32_t hp_signed = (int32_t)read_u32_safe(cptr + 0xe4u);
      uint32_t hp = (hp_signed > 0) ? (uint32_t)hp_signed : 0u;
      uint32_t max_hp = read_creature_max_health(cptr);
      uint32_t mana_fp8 = read_u32_safe(cptr + 0xe8u);
      uint32_t max_mana = read_u32_safe(cptr + 0xecu);
      uint32_t mr = read_u32_safe(cptr + 0x84u);
      uint32_t bravery = (spec_ptr >= 0x00010000u) ? read_u32_safe(spec_ptr + 0x5c5u) : 0u;
      uint32_t on_pop = (read_u32_safe(cptr + 0xfcu) != 0u) ? 1u : 0u;
      uint32_t behavior = read_u32_safe(cptr + 0x5ecu) & 0xffu;
      uint32_t action = read_u32_safe(cptr + 0x5fcu) & 0xffu;
      uint32_t tx = read_u32_safe(cptr + 0x08u) & 0xffu;
      uint32_t ty = read_u32_safe(cptr + 0x0cu) & 0xffu;
      uint32_t tz = read_u32_safe(cptr + 0x10u) & 0xffu;
      uint32_t fx = read_u32_safe(cptr + 0x14u) & 0xffffu;
      uint32_t fy = read_u32_safe(cptr + 0x18u) & 0xffffu;
      uint32_t fz = read_u32_safe(cptr + 0x1cu) & 0xffffu;
      uint32_t target_raw = read_u32_safe(cptr + 0x64cu);
      uint32_t target_packed = (target_raw == 0xffffffffu || target_raw > 0xfffeu)
                                   ? 0xffffu
                                   : (target_raw & 0xffffu);
      uint32_t status_mask = read_creature_status_mask(cptr, 0);

      struct OracleRecord c0;
      c0.kind = ORACLE_REC_INIT_CREATURE_EXT;
      c0.tick = tick;
      c0.a = (slot & 0xffffu) | ((species & 0xffu) << 16) | ((owner_packed & 0xffu) << 24);
      c0.b = hp;
      c0.c = max_hp;
      c0.d = mana_fp8;
      c0.e = (clamp_u16(max_mana)) | (on_pop << 16) | (behavior << 17);
      c0.f = clamp_u16(mr) | (clamp_u16(bravery) << 16);
      write_record(&c0);

      struct OracleRecord c1;
      c1.kind = ORACLE_REC_INIT_CREATURE_EXT;
      c1.tick = tick;
      c1.a = (slot & 0xffffu) | (1u << 16) | (action << 24);
      c1.b = tx | (ty << 8) | (tz << 16);
      c1.c = fx | (fy << 16);
      c1.d = fz | (target_packed << 16);
      c1.e = read_u32_safe(cptr + 0x8c1u); /* maxHealthOverride */
      c1.f = status_mask;
      write_record(&c1);
    }
  }

  /* 7. Init header summary (PoP, difficulty, map dims, counts) */
  uint32_t map_ptr = read_u32_safe(0x00689955u);
  uint32_t mw = (map_ptr >= 0x00010000u) ? (read_u32_safe(map_ptr + 4u) & 0xffu) : 0u;
  uint32_t mh = (map_ptr >= 0x00010000u) ? (read_u32_safe(map_ptr + 8u) & 0xffu) : 0u;
  uint32_t ml = (map_ptr >= 0x00010000u) ? (read_u32_safe(map_ptr + 12u) & 0xffu) : 0u;

  struct OracleRecord hrec;
  hrec.kind = ORACLE_REC_INIT_HEADER;
  hrec.tick = tick;
  hrec.a = (read_u32_safe(0x006c5c84u) & 0xffffu) |            /* MaxRegionofPower */
           ((read_u32_safe(0x00689924u) & 0xffffu) << 16);     /* g_difficulty */
  hrec.b = read_u32_safe(0x006a2890u);                         /* MaxManaSprites */
  hrec.c = read_u32_safe(0x00657cdcu);                         /* ManaSpriteRegenRate */
  hrec.d = (active_creatures & 0xffffu) | ((active_wobjs & 0xffffu) << 16);
  hrec.e = (evt_count & 0xffffu) | ((obj_specs_cnt & 0xffffu) << 16);
  hrec.f = mw | (mh << 8) | (ml << 16);
  write_record(&hrec);
  FlushFileBuffers(g_log_handle);
}

static int netclient_can_submit(uint32_t needed_bytes) {
  uint32_t mgr = 0x006a2898u;
  if (read_u32_safe(mgr + 0x34u) == 0u)
    return 0;
  uint32_t base = read_u32_safe(mgr + 0x24u);
  uint32_t cap = read_u32_safe(mgr + 0x28u);
  uint32_t cursor = read_u32_safe(mgr + 0x30u);
  if (base < 0x00010000u || cap == 0u || cap > 65536u || cursor > cap)
    return 0;
  uint32_t index = (cursor ? cursor : cap) - 1u;
  uint32_t node = base + index * 21u;
  uint32_t buf_cap = read_u32_safe(node + 4u);
  uint32_t buf_used = read_u32_safe(node + 12u);
  if (buf_used > buf_cap || (buf_cap - buf_used) < needed_bytes)
    return 0;
  return 1;
}

static void put_u32_le(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xffu);
  p[1] = (uint8_t)((v >> 8) & 0xffu);
  p[2] = (uint8_t)((v >> 16) & 0xffu);
  p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void put_u16_le(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xffu);
  p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static uint32_t count_in_flight_projectiles(void) {
  uint32_t effects_base = read_u32_safe(0x00689498u);
  uint32_t effect_cap = read_u32_safe(0x0068949cu);
  uint32_t effect_hi = read_u32_safe(0x006898dcu);
  if (effects_base < 0x00010000u || effect_cap == 0u || effect_cap > 8192u)
    return 0u;
  uint32_t limit = effect_hi;
  if (limit > effect_cap)
    limit = effect_cap;
  if (limit > 512u)
    limit = 512u;
  uint32_t count = 0u;
  for (uint32_t i = 0u; i < limit; ++i) {
    uint32_t eptr = effects_base + i * 0x22eu;
    if (read_u32_safe(eptr + 0x04u) == 0u)
      continue;
    uint32_t etype = read_u32_safe(eptr + 0x28u) & 0xffu;
    switch (etype) {
    case 1u:  /* STRAIGHTTHROW */
    case 2u:  /* FIREBALL */
    case 3u:  /* MISSILE / MAGIC SPHERE */
    case 5u:  /* INDIRECTTHROW */
    case 6u:  /* THROWCAST */
    case 7u:  /* STRAIGHTCAST */
    case 13u: /* EXPLODE */
    case 21u: /* LIGHTNING */
    case 30u: /* LOF_PARTICLE */
    case 35u: /* METEOR_FALL */
    case 36u: /* METEOR_EXPLODE */
    case 41u: /* SUMMON_CREATURE */
      ++count;
      break;
    default:
      break;
    }
  }
  return count;
}

static int find_living_slot_for_owner(uint32_t target_owner,
                                      uint32_t *slot_out,
                                      uint32_t *x_out,
                                      uint32_t *y_out,
                                      uint32_t *z_out) {
  uint32_t cbase = read_u32_safe(0x006def58u);
  uint32_t ccap = read_u32_safe(0x006def5cu);
  uint32_t chi = read_u32_safe(0x006df180u);
  if (cbase < 0x00010000u || ccap == 0u || ccap > 512u)
    return 0;
  uint32_t limit = (chi < ccap) ? chi : ccap;
  if (limit > 256u)
    limit = 256u;
  uint32_t fallback_slot = 0xffffffffu;
  uint32_t best_dist2 = 0xffffffffu;
  int32_t ref_x = 0, ref_y = 0;
  if (read_u32_safe(cbase + 0x04u) != 0u) {
    ref_x = (int32_t)(read_u32_safe(cbase + 0x08u) & 0xffu);
    ref_y = (int32_t)(read_u32_safe(cbase + 0x0cu) & 0xffu);
  }
  for (uint32_t s = 0u; s < limit; ++s) {
    uint32_t cp = cbase + s * 0xe4bu;
    if (read_u32_safe(cp + 0x04u) == 0u || read_u32_safe(cp + 0x00u) != s)
      continue;
    if ((int32_t)read_u32_safe(cp + 0xe4u) <= 0)
      continue;
    if (read_u32_safe(cp + 0x174u) != target_owner)
      continue;
    uint32_t spec_ptr = read_u32_safe(cp + 0xacu);
    uint32_t sp = (spec_ptr >= 0x00010000u)
                      ? (read_u32_safe(spec_ptr) & 0xffu)
                      : (read_u32_safe(cp + 0xa8u) & 0xffu);
    if (sp == 27u)
      continue;
    if (sp == 0u || sp == 24u || sp == 25u || sp == 26u) {
      *slot_out = s;
      *x_out = read_u32_safe(cp + 0x08u) & 0xffu;
      *y_out = read_u32_safe(cp + 0x0cu) & 0xffu;
      *z_out = read_u32_safe(cp + 0x10u) & 0xffu;
      return 1;
    }
    int32_t cx = (int32_t)(read_u32_safe(cp + 0x08u) & 0xffu);
    int32_t cy = (int32_t)(read_u32_safe(cp + 0x0cu) & 0xffu);
    uint32_t d2 = (uint32_t)((cx - ref_x) * (cx - ref_x) + (cy - ref_y) * (cy - ref_y));
    if (fallback_slot == 0xffffffffu || d2 < best_dist2) {
      best_dist2 = d2;
      fallback_slot = s;
    }
  }
  if (fallback_slot != 0xffffffffu) {
    uint32_t cp = cbase + fallback_slot * 0xe4bu;
    *slot_out = fallback_slot;
    *x_out = read_u32_safe(cp + 0x08u) & 0xffu;
    *y_out = read_u32_safe(cp + 0x0cu) & 0xffu;
    *z_out = read_u32_safe(cp + 0x10u) & 0xffu;
    return 1;
  }
  return 0;
}

static int is_portal_effect_type(uint32_t etype) {
  return etype == 62u || etype == 65u || etype == 78u;
}

static int find_open_portal_cell(uint32_t *x_out, uint32_t *y_out, uint32_t *z_out) {
  uint32_t ebase = read_u32_safe(0x00689498u);
  uint32_t ecap = read_u32_safe(0x0068949cu);
  uint32_t ehi = read_u32_safe(0x006898dcu);
  if (ebase < 0x00010000u || ecap == 0u || ecap > 8192u)
    return 0;
  uint32_t limit = (ehi < ecap) ? ehi : ecap;
  if (limit > 512u)
    limit = 512u;
  int have_fallback = 0;
  uint32_t fx = 0u, fy = 0u, fz = 0u;
  for (uint32_t s = 0u; s < limit; ++s) {
    uint32_t ep = ebase + s * 0x22eu;
    if (read_u32_safe(ep + 4u) == 0u)
      continue;
    uint32_t etype = read_u32_safe(ep + 0x28u);
    if (!is_portal_effect_type(etype))
      continue;
    /* Prefer ground portal body (62/65) over elevated halo/ring (78, z+3). */
    if (etype == 62u || etype == 65u) {
      *x_out = read_u32_safe(ep + 0x08u) & 0xffu;
      *y_out = read_u32_safe(ep + 0x0cu) & 0xffu;
      *z_out = read_u32_safe(ep + 0x10u) & 0xffu;
      return 1;
    }
    if (!have_fallback) {
      fx = read_u32_safe(ep + 0x08u) & 0xffu;
      fy = read_u32_safe(ep + 0x0cu) & 0xffu;
      fz = read_u32_safe(ep + 0x10u) & 0xffu;
      have_fallback = 1;
    }
  }
  if (have_fallback) {
    *x_out = fx;
    *y_out = fy;
    *z_out = fz;
    return 1;
  }
  return 0;
}

static int find_world_object_cell(uint32_t target_obj_id,
                                  uint32_t *x_out,
                                  uint32_t *y_out,
                                  uint32_t *z_out) {
  uint32_t wbase = read_u32_safe(0x006b1248u);
  uint32_t wcap = read_u32_safe(0x006b124cu);
  if (wbase < 0x00010000u || wcap == 0u || wcap > 4096u)
    return 0;
  for (uint32_t s = 0u; s < wcap; ++s) {
    uint32_t wp = wbase + s * 0x7eu;
    if (read_u32_safe(wp + 0x04u) == 0u)
      continue;
    if ((read_u32_safe(wp + 0x2au) & 0xffffu) == target_obj_id) {
      *x_out = read_u32_safe(wp + 0x08u) & 0xffu;
      *y_out = read_u32_safe(wp + 0x0cu) & 0xffu;
      *z_out = read_u32_safe(wp + 0x10u) & 0xffu;
      return 1;
    }
  }
  return 0;
}

static int find_nearest_world_object_cell(uint32_t actor_slot,
                                          uint32_t target_obj_id,
                                          uint32_t *x_out,
                                          uint32_t *y_out,
                                          uint32_t *z_out) {
  uint32_t cbase = read_u32_safe(0x006def58u);
  uint32_t ccap = read_u32_safe(0x006def5cu);
  if (cbase < 0x00010000u || actor_slot >= ccap || actor_slot >= 256u)
    return find_world_object_cell(target_obj_id, x_out, y_out, z_out);
  uint32_t cp = cbase + actor_slot * 0xe4bu;
  if (read_u32_safe(cp + 0x04u) == 0u)
    return find_world_object_cell(target_obj_id, x_out, y_out, z_out);
  int32_t ax = (int32_t)(read_u32_safe(cp + 0x08u) & 0xffu);
  int32_t ay = (int32_t)(read_u32_safe(cp + 0x0cu) & 0xffu);
  int32_t mw = (int32_t)read_u32_safe(0x006c5494u);
  int32_t mh = (int32_t)read_u32_safe(0x006c5498u);
  if (mw <= 0 || mw > 512) mw = 80;
  if (mh <= 0 || mh > 512) mh = 80;

  uint32_t wbase = read_u32_safe(0x006b1248u);
  uint32_t wcap = read_u32_safe(0x006b124cu);
  if (wbase < 0x00010000u || wcap == 0u || wcap > 4096u)
    return 0;
  int32_t best_dist = 0x7fffffff;
  uint32_t bx = 0u, by = 0u, bz = 0u;
  int found = 0;
  for (uint32_t s = 0u; s < wcap; ++s) {
    uint32_t wp = wbase + s * 0x7eu;
    if (read_u32_safe(wp + 0x04u) == 0u)
      continue;
    if ((read_u32_safe(wp + 0x2au) & 0xffffu) != target_obj_id)
      continue;
    int32_t ox = (int32_t)(read_u32_safe(wp + 0x08u) & 0xffu);
    int32_t oy = (int32_t)(read_u32_safe(wp + 0x0cu) & 0xffu);
    uint32_t oz = read_u32_safe(wp + 0x10u) & 0xffu;
    int32_t dx = ox - ax; if (dx < 0) dx = -dx;
    if (mw - dx < dx) dx = mw - dx;
    int32_t dy = oy - ay; if (dy < 0) dy = -dy;
    if (mh - dy < dy) dy = mh - dy;
    int32_t dist = dx + dy;
    if (!found || dist < best_dist) {
      found = 1;
      best_dist = dist;
      bx = (uint32_t)ox;
      by = (uint32_t)oy;
      bz = oz;
    }
  }
  if (!found)
    return 0;
  *x_out = bx;
  *y_out = by;
  *z_out = bz;
  return 1;
}

static void dispatch_scheduled_commands(uint32_t tick) {
  if (g_cmd_count == 0u)
    return;
  typedef void (__attribute__((thiscall)) *SubmitFn)(void *, const void *);
  typedef void (__attribute__((thiscall)) *SeedFn)(void *, uint32_t);
  typedef int (__attribute__((fastcall)) *WriteNamedSaveFn)(const char *, int);
  SubmitFn submit_cmd = (SubmitFn)0x00537bd0u;

  for (uint32_t i = 0u; i < g_cmd_count; ++i) {
    struct OracleScriptCmd *cmd = &g_cmds[i];
    if (cmd->executed)
      continue;
    /* In Chaos.exe World::Update, g_gameTick (0x6c4830) starts at 0 at tick-1 entry
     * and increments to 1 at 0x46b493. For `reseed 1 <seed>`, reseed on tick-0 entry
     * right before tick 1 runs (and re-seed if multiple paused tick-0 frames occur,
     * finalizing on tick 1 without re-running after tick 1 starts) so tick 1 draws
     * match native's pre-step tick-1 reseed bit-for-bit. */
    int pre_tick1_reseed = (cmd->kind == ORACLE_CMD_RESEED && cmd->tick == 1u && tick == 0u);
    uint32_t save_inflight = 0u;
    int iface_evt_match = 0;
    if (cmd->kind == ORACLE_CMD_SAVE) {
      if (tick < cmd->tick)
        continue;
      /* Chaos.exe does not serialize the transient SpeechBox (0x006c4838) in .sav
       * (retail disables saving during dialogue). Defer until any active SpeechBox
       * finishes closing so the .sav matches the live post-dialogue event state. */
      if (read_u8_safe(0x006c4838u + 0x21u) != 0u)
        continue;
      save_inflight = count_in_flight_projectiles();
      if (save_inflight > 0u && tick < cmd->tick + cmd->a1)
        continue; /* Defer until a quiet tick (no projectiles in flight) or wait deadline */
    } else if (cmd->kind == ORACLE_CMD_IFACE_EVT) {
      uint32_t sp_active = (uint32_t)read_u8_safe(0x006c4838u + 0x21u);
      uint32_t sp_closing = (uint32_t)read_u8_safe(0x006c4838u + 0x22u);
      uint32_t sp_card = (uint32_t)read_u8_safe(0x006c4838u + 0x23u);
      uint32_t sp_event = read_u32_safe(0x006c4838u + 0x40u);
      if (sp_active != 0u && sp_closing == 0u && sp_card != 0u &&
          cmd->tick >= 1u && sp_event == (cmd->tick - 1u)) {
        iface_evt_match = 1;
      } else {
        continue;
      }
    } else if (!pre_tick1_reseed && !iface_evt_match && cmd->tick != tick) {
      continue;
    }
    /* When a mid-run reseed lands on a SpeechBox-paused tick alongside a deferred
     * ORACLE_CMD_SAVE, defer the reseed until SpeechBox finishes closing too so
     * paused frames do not consume draws before save/tick+1. */
    if (cmd->kind == ORACLE_CMD_RESEED && !pre_tick1_reseed &&
        read_u8_safe(0x006c4838u + 0x21u) != 0u) {
      continue;
    }
    if (cmd->kind == ORACLE_CMD_RESEED && cmd->tick == 1u && tick == 1u) {
      cmd->executed = 1u;
      continue;
    }
    if (!pre_tick1_reseed)
      cmd->executed = 1u;
    uint32_t accepted = 0u;

    if (cmd->kind == ORACLE_CMD_RESEED) {
      if (g_tramp_prng_seed) {
        SeedFn seed_raw = (SeedFn)g_tramp_prng_seed;
        static const uint32_t kSimPrngs[3] = {0x006e1ac8u, 0x006574c8u, 0x006a29d8u};
        for (uint32_t k = 0u; k < 3u; ++k) {
          seed_raw((void *)(uintptr_t)kSimPrngs[k], cmd->a0);
          if (!pre_tick1_reseed || g_world_ticks_seen == 1u) {
            struct OracleRecord srec;
            srec.kind = ORACLE_REC_PRNG_SEED;
            srec.tick = cmd->tick;
            srec.a = kSimPrngs[k];
            srec.b = cmd->a0;
            srec.c = cmd->a0;
            srec.d = 0u;
            srec.e = 2u; /* flag: command-script reseed */
            srec.f = ++g_prng_seed_seq;
            write_record(&srec);
          }
        }
        accepted = 1u;
      }
      if (pre_tick1_reseed && g_world_ticks_seen > 1u)
        continue; /* Don't emit duplicate CMD_INJECTED records on paused tick-0 frames */
    } else if (cmd->kind == ORACLE_CMD_MOVE) {
      if (netclient_can_submit(21u)) {
        uint8_t pkt[21];
        for (uint32_t k = 0u; k < sizeof(pkt); ++k) pkt[k] = 0u;
        put_u32_le(pkt + 4u, 5u);
        put_u32_le(pkt + 8u, 21u);
        pkt[12] = (uint8_t)(cmd->a0 & 0xffu);
        put_u16_le(pkt + 13u, cmd->a1);
        put_u16_le(pkt + 15u, cmd->a2);
        put_u16_le(pkt + 17u, cmd->a3);
        submit_cmd((void *)0x006a2898u, pkt);
        accepted = 1u;
      }
    } else if (cmd->kind == ORACLE_CMD_STOP) {
      uint32_t cbase = read_u32_safe(0x006def58u);
      uint32_t ccap = read_u32_safe(0x006def5cu);
      if (cbase >= 0x00010000u && cmd->a0 < ccap && netclient_can_submit(21u)) {
        uint32_t cp = cbase + cmd->a0 * 0xe4bu;
        uint32_t cx = read_u32_safe(cp + 0x08u);
        uint32_t cy = read_u32_safe(cp + 0x0cu);
        uint32_t cz = read_u32_safe(cp + 0x10u);
        uint8_t pkt[21];
        for (uint32_t k = 0u; k < sizeof(pkt); ++k) pkt[k] = 0u;
        put_u32_le(pkt + 4u, 5u);
        put_u32_le(pkt + 8u, 21u);
        pkt[12] = (uint8_t)(cmd->a0 & 0xffu);
        put_u16_le(pkt + 13u, cx);
        put_u16_le(pkt + 15u, cy);
        put_u16_le(pkt + 17u, cz);
        submit_cmd((void *)0x006a2898u, pkt);
        accepted = 1u;
      }
    } else if (cmd->kind == ORACLE_CMD_ATTACK) {
      if (netclient_can_submit(14u)) {
        uint8_t pkt[14];
        for (uint32_t k = 0u; k < sizeof(pkt); ++k) pkt[k] = 0u;
        put_u32_le(pkt + 4u, 7u);
        put_u32_le(pkt + 8u, 14u);
        pkt[12] = (uint8_t)(cmd->a0 & 0xffu);
        pkt[13] = (uint8_t)(cmd->a1 & 0xffu);
        submit_cmd((void *)0x006a2898u, pkt);
        accepted = 1u;
      }
    } else if (cmd->kind == ORACLE_CMD_CAST) {
      if (netclient_can_submit(33u)) {
        uint8_t pkt[33];
        for (uint32_t k = 0u; k < sizeof(pkt); ++k) pkt[k] = 0u;
        put_u32_le(pkt + 4u, 4u);
        put_u32_le(pkt + 8u, 33u);
        uint32_t cbase = read_u32_safe(0x006def58u);
        uint32_t ccap = read_u32_safe(0x006def5cu);
        uint32_t chi = read_u32_safe(0x006df180u);
        uint32_t caster_owner = 0u;
        uint32_t sx = cmd->a3, sy = cmd->a4, sz = cmd->a5;
        if (cbase >= 0x00010000u && (int32_t)cmd->a1 >= 0 && cmd->a1 < ccap) {
          uint32_t cp = cbase + cmd->a1 * 0xe4bu;
          caster_owner = read_u32_safe(cp + 0x174u);
          if ((int32_t)cmd->a3 < 0) {
            sx = read_u32_safe(cp + 0x08u);
            sy = read_u32_safe(cp + 0x0cu);
            sz = read_u32_safe(cp + 0x10u);
          }
        }
        int32_t tgt_slot = (int32_t)cmd->a2;
        uint32_t tx = cmd->a6, ty = cmd->a7, tz = cmd->a8;
        if (tgt_slot == -2 && cbase >= 0x00010000u && ccap > 0u && ccap <= 512u) {
          /* Dynamically resolve nearest living non-Hermes enemy to caster */
          uint32_t lim = (chi < ccap) ? chi : ccap;
          if (lim > 256u) lim = 256u;
          uint32_t best_d = 0xffffffffu;
          int32_t best_slot = -1;
          for (uint32_t sl = 0u; sl < lim; ++sl) {
            uint32_t tp = cbase + sl * 0xe4bu;
            if (read_u32_safe(tp + 0x04u) == 0u || read_u32_safe(tp + 0x00u) != sl)
              continue;
            if ((int32_t)read_u32_safe(tp + 0xe4u) <= 0)
              continue;
            uint32_t towner = read_u32_safe(tp + 0x174u);
            if (towner == caster_owner)
              continue;
            uint32_t sp_ptr = read_u32_safe(tp + 0xacu);
            uint32_t sp = (sp_ptr >= 0x00010000u) ? (read_u32_safe(sp_ptr) & 0xffu) : 0u;
            if (sp == 27u)
              continue;
            uint32_t cx = read_u32_safe(tp + 0x08u);
            uint32_t cy = read_u32_safe(tp + 0x0cu);
            uint32_t dx = (cx > sx) ? (cx - sx) : (sx - cx);
            uint32_t dy = (cy > sy) ? (cy - sy) : (sy - cy);
            uint32_t d = (dx > dy) ? dx : dy;
            if (d < best_d) {
              best_d = d;
              best_slot = (int32_t)sl;
            }
          }
          tgt_slot = best_slot;
          if (tgt_slot >= 0) {
            uint32_t tp = cbase + (uint32_t)tgt_slot * 0xe4bu;
            tx = read_u32_safe(tp + 0x08u);
            ty = read_u32_safe(tp + 0x0cu);
            tz = read_u32_safe(tp + 0x10u);
          } else {
            tx = sx + 2u;
            ty = sy;
            tz = sz;
          }
        } else if ((int32_t)cmd->a6 < 0) {
          if (tgt_slot >= 0 && cbase >= 0x00010000u && (uint32_t)tgt_slot < ccap) {
            uint32_t tp = cbase + (uint32_t)tgt_slot * 0xe4bu;
            tx = read_u32_safe(tp + 0x08u);
            ty = read_u32_safe(tp + 0x0cu);
            tz = read_u32_safe(tp + 0x10u);
          } else {
            /* Relative offset from live caster position: (sx + a7, sy + a8, sz) */
            int32_t rx = (int32_t)sx + (int32_t)cmd->a7;
            int32_t ry = (int32_t)sy + (int32_t)cmd->a8;
            tx = (rx > 0) ? (uint32_t)rx : 1u;
            ty = (ry > 0) ? (uint32_t)ry : 1u;
            tz = sz;
          }
        }
        /* Chaos.exe CastSpell::Execute (0x57baea / 0x57bcb1) reads opcode-4 src/dst
         * coordinates in fine voxel units (tile*32+16 for X/Y, tile*16+8 for Z). */
        pkt[12] = (uint8_t)(cmd->a0 & 0xffu); /* spell_id */
        put_u16_le(pkt + 13u, sx * 32u + 16u);
        put_u16_le(pkt + 15u, sy * 32u + 16u);
        put_u16_le(pkt + 17u, sz * 16u + 8u);
        put_u16_le(pkt + 19u, tx * 32u + 16u);
        put_u16_le(pkt + 21u, ty * 32u + 16u);
        put_u16_le(pkt + 23u, tz * 16u + 8u);
        pkt[25] = ((int32_t)cmd->a1 < 0) ? 0xffu : (uint8_t)(cmd->a1 & 0xffu);
        pkt[26] = (tgt_slot < 0) ? 0xffu : (uint8_t)((uint32_t)tgt_slot & 0xffu);
        put_u32_le(pkt + 28u, caster_owner);
        pkt[32] = 0u;
        submit_cmd((void *)0x006a2898u, pkt);
        accepted = 1u;
      }
    } else if (cmd->kind == ORACLE_CMD_USE_ITEM) {
      /* NetClient opcode 8 (0x00539315 -> Creature::UseInventorySlot 0x00509ad0 -> UseItem 0x00468b10) */
      if (netclient_can_submit(14u)) {
        uint8_t pkt[14];
        for (uint32_t k = 0u; k < sizeof(pkt); ++k) pkt[k] = 0u;
        put_u32_le(pkt + 4u, 8u);
        put_u32_le(pkt + 8u, 14u);
        pkt[12] = (uint8_t)(cmd->a0 & 0xffu);
        pkt[13] = (uint8_t)(cmd->a1 & 0xffu);
        submit_cmd((void *)0x006a2898u, pkt);
        accepted = 1u;
      }
    } else if (cmd->kind == ORACLE_CMD_SAVE) {
      /* Chaos.exe SaveSystem::WriteNamedSave (0x004ea5a0, __fastcall: ecx=stem, edx=allowOverwrite).
       * Verify expected prologue bytes (6a ff 68 5b) before invoking. */
      if (read_u32_safe(0x004ea5a0u) == 0x5b68ff6au) {
        char stem[32];
        stem[0] = 'm'; stem[1] = 's'; stem[2] = '_';
        uint32_t v = cmd->a0;
        char rev[16];
        uint32_t rlen = 0u;
        if (v == 0u) {
          rev[rlen++] = '0';
        } else {
          while (v > 0u && rlen < 12u) {
            rev[rlen++] = (char)('0' + (v % 10u));
            v /= 10u;
          }
        }
        uint32_t pos = 3u;
        while (rlen > 0u && pos < 28u)
          stem[pos++] = rev[--rlen];
        stem[pos] = 0;
        WriteNamedSaveFn write_save = (WriteNamedSaveFn)0x004ea5a0u;
        int rc = write_save(stem, 1);
        accepted = (rc == 1) ? 1u : 0u;
        if (accepted) {
          g_pending_saved_slot = (int32_t)cmd->a0;
          g_pending_saved_tick = tick;
          /* If ORACLE_CMD_SAVE was deferred across SpeechBox-paused frames on this
           * tick, flush sample_evt_transitions on this tick so EVT completions already
           * baked into ms_<slot>.sav are stamped at the save tick rather than tick+1. */
          g_last_evt_scan_tick = 0xffffffffu;
          /* Optional sav-continue reload parity (cmd->a2 != 0): Anim::Save (0x00465180)
           * omits elapsed (+0x10) and decremented repeats (+0x14), and Anim::Load
           * (0x004652a0 -> 0x00465370) reconstructs every saved Creature Anim from
           * (animId, reverse, frameIndex) with elapsed = 0. Invoke 0x00465370 directly
           * on active Creature Anim slots so live Wine matches retail LoadGame state. */
          if (cmd->a2 != 0u && read_u32_safe(0x00465370u) == 0xf18b5655u) {
            typedef void (__attribute__((thiscall)) *AnimSeekFn)(void *, int32_t);
            AnimSeekFn anim_seek = (AnimSeekFn)0x00465370u;
            static const uint32_t kCreatureAnimOffs[7] = {
                0x00b0u, 0x012cu, 0x079cu, 0x07d5u, 0x0825u, 0x0859u, 0x088du};
            uint32_t cbase = read_u32_safe(0x006def58u);
            uint32_t ccap = read_u32_safe(0x006def5cu);
            uint32_t chi = read_u32_safe(0x006df180u);
            uint32_t lim = (chi < ccap) ? chi : ccap;
            if (lim > 512u) lim = 512u;
            if (cbase >= 0x00010000u) {
              for (uint32_t sl = 0u; sl < lim; ++sl) {
                uint32_t cp = cbase + sl * 0xe4bu;
                if (read_u32_safe(cp + 0x04u) == 0u)
                  continue;
                for (uint32_t ai = 0u; ai < 7u; ++ai) {
                  uint32_t ap = cp + kCreatureAnimOffs[ai];
                  uint32_t data_ptr = read_u32_safe(ap + 0x1cu);
                  uint32_t active = read_u32_safe(ap + 0x08u);
                  int32_t seq_id = (int32_t)read_u32_safe(ap + 0x00u);
                  uint32_t pc_ptr = read_u32_safe(ap + 0x18u);
                  if (data_ptr < 0x00010000u || active == 0u || seq_id < 0 ||
                      pc_ptr < 0x00010000u)
                    continue;
                  uint32_t starts_ptr = read_u32_safe(data_ptr + 0x04u);
                  uint32_t recs_ptr = read_u32_safe(data_ptr + 0x08u);
                  if (starts_ptr < 0x00010000u || recs_ptr < 0x00010000u)
                    continue;
                  uint32_t seq_start = read_u32_safe(starts_ptr + (uint32_t)seq_id * 4u);
                  uint32_t base = recs_ptr + seq_start * 44u;
                  if (pc_ptr < base)
                    continue;
                  uint32_t byte_off = pc_ptr - base;
                  if (byte_off > 44u * 4096u)
                    continue;
                  int32_t frame_idx = (int32_t)(byte_off / 44u);
                  anim_seek((void *)(uintptr_t)ap, frame_idx);
                }
              }
            }
          }
          /* Optional post-save deterministic PRNG reseed (cmd->a3 != 0) so live Wine
           * continuing past a deferred save shares the exact R250 stream with Native
           * after loading Save\ms_<slot>.sav and reseeding at actualSaveTick. */
          if (cmd->a3 != 0u && g_tramp_prng_seed) {
            SeedFn seed_raw = (SeedFn)g_tramp_prng_seed;
            static const uint32_t kSimPrngs[3] = {0x006e1ac8u, 0x006574c8u, 0x006a29d8u};
            for (uint32_t k = 0u; k < 3u; ++k) {
              seed_raw((void *)(uintptr_t)kSimPrngs[k], cmd->a3);
              struct OracleRecord srec;
              srec.kind = ORACLE_REC_PRNG_SEED;
              srec.tick = tick;
              srec.a = kSimPrngs[k];
              srec.b = cmd->a3;
              srec.c = cmd->a3;
              srec.d = 0u;
              srec.e = 2u; /* flag: command-script reseed */
              srec.f = ++g_prng_seed_seq;
              write_record(&srec);
            }
          }
        }
      }
    } else if (cmd->kind == ORACLE_CMD_IFACE || cmd->kind == ORACLE_CMD_IFACE_EVT) {
      /* Exact ScriptManager::OnInterfaceCommand(cmd, arg1, arg2) at 0x0056c060 */
      typedef void (__attribute__((thiscall)) *IfaceFn)(void *, int32_t, int32_t, int32_t);
      IfaceFn iface_fn = (IfaceFn)0x0056c060u;
      iface_fn((void *)0x006f3a70u, (int32_t)cmd->a0, (int32_t)cmd->a1, (int32_t)cmd->a2);
      accepted = 1u;
    } else if (cmd->kind == ORACLE_CMD_MOVE_PORTAL) {
      uint32_t px = 0u, py = 0u, pz = 0u;
      if (find_open_portal_cell(&px, &py, &pz) && netclient_can_submit(21u)) {
        uint8_t pkt[21];
        for (uint32_t k = 0u; k < sizeof(pkt); ++k) pkt[k] = 0u;
        put_u32_le(pkt + 4u, 5u);
        put_u32_le(pkt + 8u, 21u);
        pkt[12] = (uint8_t)(cmd->a0 & 0xffu);
        put_u16_le(pkt + 13u, px);
        put_u16_le(pkt + 15u, py);
        put_u16_le(pkt + 17u, pz);
        submit_cmd((void *)0x006a2898u, pkt);
        accepted = 1u;
      }
    } else if (cmd->kind == ORACLE_CMD_CAST_OWNER) {
      uint32_t tslot = 0u, tx = 0u, ty = 0u, tz = 0u;
      uint32_t cbase = read_u32_safe(0x006def58u);
      uint32_t ccap = read_u32_safe(0x006def5cu);
      if (cbase >= 0x00010000u && cmd->a1 < ccap &&
          find_living_slot_for_owner(cmd->a2, &tslot, &tx, &ty, &tz) &&
          netclient_can_submit(33u)) {
        uint32_t scp = cbase + cmd->a1 * 0xe4bu;
        uint32_t sx = read_u32_safe(scp + 0x08u) & 0xffu;
        uint32_t sy = read_u32_safe(scp + 0x0cu) & 0xffu;
        uint32_t sz = read_u32_safe(scp + 0x10u) & 0xffu;
        uint32_t caster_owner = read_u32_safe(scp + 0x174u);
        uint8_t pkt[33];
        for (uint32_t k = 0u; k < sizeof(pkt); ++k) pkt[k] = 0u;
        put_u32_le(pkt + 4u, 4u);
        put_u32_le(pkt + 8u, 33u);
        pkt[12] = (uint8_t)(cmd->a0 & 0xffu);
        put_u16_le(pkt + 13u, sx * 32u + 16u);
        put_u16_le(pkt + 15u, sy * 32u + 16u);
        put_u16_le(pkt + 17u, sz * 16u + 8u);
        put_u16_le(pkt + 19u, tx * 32u + 16u);
        put_u16_le(pkt + 21u, ty * 32u + 16u);
        put_u16_le(pkt + 23u, tz * 16u + 8u);
        pkt[25] = (uint8_t)(cmd->a1 & 0xffu);
        pkt[26] = (uint8_t)(tslot & 0xffu);
        put_u32_le(pkt + 28u, caster_owner);
        pkt[32] = 0u;
        submit_cmd((void *)0x006a2898u, pkt);
        accepted = 1u;
      }
    } else if (cmd->kind == ORACLE_CMD_ATTACK_OWNER) {
      uint32_t tslot = 0u, tx = 0u, ty = 0u, tz = 0u;
      if (find_living_slot_for_owner(cmd->a1, &tslot, &tx, &ty, &tz)) {
        if ((int32_t)cmd->a0 < 0) {
          /* -1 => command every living non-wizard creature owned by Cornelius (slot 0's owner) */
          uint32_t cbase = read_u32_safe(0x006def58u);
          uint32_t ccap = read_u32_safe(0x006def5cu);
          uint32_t chi = read_u32_safe(0x006df180u);
          uint32_t limit = (chi < ccap) ? chi : ccap;
          if (limit > 256u) limit = 256u;
          if (cbase >= 0x00010000u && limit > 0u) {
            uint32_t player_owner = read_u32_safe(cbase + 0x174u);
            for (uint32_t s = 1u; s < limit; ++s) {
              uint32_t cp = cbase + s * 0xe4bu;
              if (read_u32_safe(cp + 0x04u) == 0u) continue;
              if ((int32_t)read_u32_safe(cp + 0xe4u) <= 0) continue;
              if (read_u32_safe(cp + 0x174u) != player_owner) continue;
              uint32_t spec_ptr = read_u32_safe(cp + 0xacu);
              uint32_t sp = (spec_ptr >= 0x00010000u)
                                ? (read_u32_safe(spec_ptr) & 0xffu)
                                : (read_u32_safe(cp + 0xa8u) & 0xffu);
              if (sp == 0u || sp == 24u || sp == 25u || sp == 26u || sp == 27u) continue;
              if (!netclient_can_submit(14u)) break;
              uint8_t pkt[14];
              for (uint32_t k = 0u; k < sizeof(pkt); ++k) pkt[k] = 0u;
              put_u32_le(pkt + 4u, 7u);
              put_u32_le(pkt + 8u, 14u);
              pkt[12] = (uint8_t)(s & 0xffu);
              pkt[13] = (uint8_t)(tslot & 0xffu);
              submit_cmd((void *)0x006a2898u, pkt);
              accepted = 1u;
            }
          }
        } else if (netclient_can_submit(14u)) {
          uint8_t pkt[14];
          for (uint32_t k = 0u; k < sizeof(pkt); ++k) pkt[k] = 0u;
          put_u32_le(pkt + 4u, 7u);
          put_u32_le(pkt + 8u, 14u);
          pkt[12] = (uint8_t)(cmd->a0 & 0xffu);
          pkt[13] = (uint8_t)(tslot & 0xffu);
          submit_cmd((void *)0x006a2898u, pkt);
          accepted = 1u;
        }
      }
    } else if (cmd->kind == ORACLE_CMD_MOVE_OWNER) {
      uint32_t tslot = 0u, tx = 0u, ty = 0u, tz = 0u;
      if (find_living_slot_for_owner(cmd->a1, &tslot, &tx, &ty, &tz) &&
          netclient_can_submit(21u)) {
        uint32_t cbase = read_u32_safe(0x006def58u);
        uint32_t ccap = read_u32_safe(0x006def5cu);
        int skip_close = 0;
        if (cbase >= 0x00010000u && cmd->a0 < ccap) {
          uint32_t acp = cbase + cmd->a0 * 0xe4bu;
          int32_t ax = (int32_t)(read_u32_safe(acp + 0x08u) & 0xffu);
          int32_t ay = (int32_t)(read_u32_safe(acp + 0x0cu) & 0xffu);
          int32_t dx = (int32_t)tx - ax;
          int32_t dy = (int32_t)ty - ay;
          int32_t adx = dx < 0 ? -dx : dx;
          int32_t ady = dy < 0 ? -dy : dy;
          if (dx * dx + dy * dy <= 36) {
            skip_close = 1;
          } else if (adx <= 40 && ady <= 40) {
            int32_t cheb = adx > ady ? adx : ady;
            if (cheb > 5) {
              int32_t nx = (int32_t)tx - (dx * 5) / cheb;
              int32_t ny = (int32_t)ty - (dy * 5) / cheb;
              if (nx >= 0 && ny >= 0) {
                tx = (uint32_t)nx;
                ty = (uint32_t)ny;
              }
            }
          }
        }
        if (!skip_close) {
          uint8_t pkt[21];
          for (uint32_t k = 0u; k < sizeof(pkt); ++k) pkt[k] = 0u;
          put_u32_le(pkt + 4u, 5u);
          put_u32_le(pkt + 8u, 21u);
          pkt[12] = (uint8_t)(cmd->a0 & 0xffu);
          put_u16_le(pkt + 13u, tx);
          put_u16_le(pkt + 15u, ty);
          put_u16_le(pkt + 17u, tz);
          submit_cmd((void *)0x006a2898u, pkt);
          accepted = 1u;
        }
      }
    } else if (cmd->kind == ORACLE_CMD_MOVE_ITEM || cmd->kind == ORACLE_CMD_MOVE_NEAREST_ITEM) {
      uint32_t ox = 0u, oy = 0u, oz = 0u;
      int ok_obj = (cmd->kind == ORACLE_CMD_MOVE_NEAREST_ITEM)
                       ? find_nearest_world_object_cell(cmd->a0, cmd->a1, &ox, &oy, &oz)
                       : find_world_object_cell(cmd->a1, &ox, &oy, &oz);
      if (ok_obj && netclient_can_submit(21u)) {
        uint8_t pkt[21];
        for (uint32_t k = 0u; k < sizeof(pkt); ++k) pkt[k] = 0u;
        put_u32_le(pkt + 4u, 5u);
        put_u32_le(pkt + 8u, 21u);
        pkt[12] = (uint8_t)(cmd->a0 & 0xffu);
        put_u16_le(pkt + 13u, ox);
        put_u16_le(pkt + 15u, oy);
        put_u16_le(pkt + 17u, oz);
        submit_cmd((void *)0x006a2898u, pkt);
        accepted = 1u;
      }
    } else if (cmd->kind == ORACLE_CMD_CAMERA) {
      if ((int32_t)cmd->a0 >= 0) {
        *(volatile uint32_t *)(uintptr_t)0x00689969u = cmd->a0;
        *(volatile uint32_t *)(uintptr_t)0x00689975u = 0u;
      }
      if ((int32_t)cmd->a1 >= 0) {
        *(volatile uint32_t *)(uintptr_t)0x0068996du = cmd->a1;
        *(volatile uint32_t *)(uintptr_t)0x00689979u = 0u;
      }
      if ((int32_t)cmd->a2 >= 0) {
        *(volatile uint32_t *)(uintptr_t)0x00689971u = cmd->a2;
        *(volatile uint32_t *)(uintptr_t)0x0068997du = 0u;
      }
      if ((int32_t)cmd->a3 >= 0) {
        /* Exact Chaos.exe RotateView refresh (0x004fd620..0x004fd6b7): updating
         * TerrainView+0x31 alone leaves view-cache/orientation globals and active
         * creature/effect facing tables stale, corrupting terrain & sprites in views 1..3. */
        typedef void (__attribute__((thiscall)) *VoidThisFn)(void *);
        typedef void (__attribute__((thiscall)) *U32ThisFn)(void *, uint32_t);
        uint32_t new_view = (cmd->a3 & 3u);
        *(volatile uint32_t *)(uintptr_t)0x00689961u = new_view;             /* TerrainView+0x31 */
        *(volatile uint32_t *)(uintptr_t)(0x00689930u + 0x23du) = new_view;  /* TerrainView+0x23d */
        *(volatile uint32_t *)(uintptr_t)(0x00689930u + 0x35u) = 0u;         /* TerrainView+0x35 */
        *(volatile uint32_t *)(uintptr_t)(0x00689930u + 0x99u) = 3u;         /* TerrainView+0x99 rebuild */
        *(volatile uint32_t *)(uintptr_t)0x006e9850u = new_view;             /* creature view */
        {
          VoidThisFn refresh_creature = (VoidThisFn)0x00508a10u;
          uint32_t ccount = read_u32_safe(0x006df180u);
          uint32_t cbase = read_u32_safe(0x006def58u);
          if (cbase >= 0x00010000u && ccount <= 512u) {
            for (uint32_t ci = 0u; ci < ccount; ++ci) {
              uint32_t cp = cbase + ci * 0xe4bu;
              if (read_u32_safe(cp + 4u) != 0u)
                refresh_creature((void *)(uintptr_t)cp);
            }
          }
        }
        *(volatile uint32_t *)(uintptr_t)0x005fed78u = new_view;             /* effect view */
        {
          VoidThisFn refresh_effect = (VoidThisFn)0x004945f0u;
          uint32_t ecount = read_u32_safe(0x006898dcu);
          uint32_t ebase = read_u32_safe(0x00689498u);
          if (ebase >= 0x00010000u && ecount <= 4096u) {
            for (uint32_t ei = 0u; ei < ecount; ++ei) {
              uint32_t ep = ebase + ei * 0x22eu;
              if (read_u32_safe(ep + 4u) != 0u)
                refresh_effect((void *)(uintptr_t)ep);
            }
          }
        }
        ((U32ThisFn)0x00556330u)((void *)(uintptr_t)0x00689b80u, new_view);
      }
      if ((int32_t)cmd->a4 >= 0) {
        *(volatile uint32_t *)(uintptr_t)0x00689991u = cmd->a4;
        /* mode (+0x6d = 0x0068999d): 0 = roof cut active when cut < layers, 1 = full */
        *(volatile uint32_t *)(uintptr_t)0x0068999du = (cmd->a4 < 16u) ? 0u : 1u;
        *(volatile uint32_t *)(uintptr_t)(0x00689930u + 0x99u) = 3u;
      }
      accepted = 1u;
    } else if (cmd->kind == ORACLE_CMD_CAPTURE) {
      /* Handled pre-dispatch in handle_scheduled_captures(); keep no-op here. */
      accepted = 1u;
    } else if (cmd->kind == ORACLE_CMD_GIVE_ITEM) {
      /* Exact Creature::AddInventoryItem(objectId, Data1..Data4, notifyUi=1) at 0x005097b0 */
      uint32_t cbase = read_u32_safe(0x006def58u);
      uint32_t ccap = read_u32_safe(0x006def5cu);
      uint32_t obj_specs_base = read_u32_safe(0x006b1250u);
      uint32_t obj_specs_cnt = read_u32_safe(0x006b1254u);
      if (cbase >= 0x00010000u && cmd->a0 < ccap &&
          obj_specs_base >= 0x00010000u && cmd->a1 < obj_specs_cnt) {
        uint32_t cp = cbase + cmd->a0 * 0xe4bu;
        if (read_u32_safe(cp + 0x04u) != 0u) {
          uint32_t ob = obj_specs_base + cmd->a1 * 0x20u;
          int32_t d1 = (int32_t)read_u32_safe(ob + 0x00u);
          int32_t d2 = (int32_t)read_u32_safe(ob + 0x04u);
          int32_t d3 = (int32_t)read_u32_safe(ob + 0x08u);
          int32_t d4 = (int32_t)read_u32_safe(ob + 0x0cu);
          typedef int (__attribute__((thiscall)) *AddInvFn)(
              void *, uint32_t, int32_t, int32_t, int32_t, int32_t, uint32_t);
          AddInvFn add_inv = (AddInvFn)0x005097b0u;
          int rc = add_inv((void *)(uintptr_t)cp, cmd->a1, d1, d2, d3, d4, 1u);
          accepted = (rc != 0) ? 1u : 0u;
        }
      }
    } else if (cmd->kind == ORACLE_CMD_DAMAGE_OWNER) {
      /* Exact Creature::ModifyHealth(this, -amount, killerOwner, 0, 1) at 0x005076f0
       * applied to the living non-illusion wizard belonging to victim_owner (cmd->a0). */
      uint32_t cbase = read_u32_safe(0x006def58u);
      uint32_t ccap = read_u32_safe(0x006def5cu);
      uint32_t chi = read_u32_safe(0x006df180u);
      uint32_t limit = (chi < ccap) ? chi : ccap;
      if (limit > 256u)
        limit = 256u;
      if (cbase >= 0x00010000u && limit > 0u) {
        for (uint32_t s = 0u; s < limit; ++s) {
          uint32_t cp = cbase + s * 0xe4bu;
          if (read_u32_safe(cp + 0x04u) == 0u)
            continue;
          if ((int32_t)read_u32_safe(cp + 0xe4u) <= 0)
            continue;
          if (read_u32_safe(cp + 0x7cu) != 0u)
            continue; /* skip wizard illusions */
          if (read_u32_safe(cp + 0x174u) != cmd->a0)
            continue;
          uint32_t spec_ptr = read_u32_safe(cp + 0xacu);
          uint32_t sp = (spec_ptr >= 0x00010000u)
                            ? (read_u32_safe(spec_ptr) & 0xffu)
                            : (read_u32_safe(cp + 0xa8u) & 0xffu);
          if (sp == 0u || sp == 24u || sp == 25u || sp == 26u) {
            typedef void (__attribute__((thiscall)) *ModifyHealthFn)(
                void *, int32_t, int32_t, int32_t, int32_t);
            ModifyHealthFn mod_hp = (ModifyHealthFn)0x005076f0u;
            int32_t delta = -(int32_t)(cmd->a2 > 0u ? cmd->a2 : 100000u);
            mod_hp((void *)(uintptr_t)cp, delta, (int32_t)cmd->a1, 0, 1);
            accepted = 1u;
            break;
          }
        }
      }
    } else if (cmd->kind == ORACLE_CMD_QB_EXPIRE_TIMER) {
      /* Exact Chaos.exe 0x0046ba24..0x0046bb79: force g_qbGameTimeSeconds (0x005fc864)
       * to 0 while World+0x10317 (0x006dbe8f, hasGameTime) is 1 so World::Update executes
       * the authentic GameTime expiry path on this tick. */
      *(volatile uint32_t *)(uintptr_t)0x006dbe8fu = 1u;
      *(volatile uint32_t *)(uintptr_t)0x005fc864u = 0u;
      accepted = 1u;
    } else if (cmd->kind == ORACLE_CMD_GIVE_ITEM_OWNER) {
      /* Exact Creature::AddInventoryItem(objectId, Data1..Data4, notifyUi=1) at 0x005097b0
       * applied to the living non-illusion wizard of owner (cmd->a0). */
      uint32_t cbase = read_u32_safe(0x006def58u);
      uint32_t ccap = read_u32_safe(0x006def5cu);
      uint32_t chi = read_u32_safe(0x006df180u);
      uint32_t limit = (chi < ccap) ? chi : ccap;
      if (limit > 256u)
        limit = 256u;
      uint32_t obj_specs_base = read_u32_safe(0x006b1250u);
      uint32_t obj_specs_cnt = read_u32_safe(0x006b1254u);
      if (cbase >= 0x00010000u && limit > 0u &&
          obj_specs_base >= 0x00010000u && cmd->a1 < obj_specs_cnt) {
        for (uint32_t s = 0u; s < limit; ++s) {
          uint32_t cp = cbase + s * 0xe4bu;
          if (read_u32_safe(cp + 0x04u) == 0u)
            continue;
          if ((int32_t)read_u32_safe(cp + 0xe4u) <= 0)
            continue;
          if (read_u32_safe(cp + 0x7cu) != 0u)
            continue;
          if (read_u32_safe(cp + 0x174u) != cmd->a0)
            continue;
          uint32_t spec_ptr = read_u32_safe(cp + 0xacu);
          uint32_t sp = (spec_ptr >= 0x00010000u)
                            ? (read_u32_safe(spec_ptr) & 0xffu)
                            : (read_u32_safe(cp + 0xa8u) & 0xffu);
          if (sp == 0u || sp == 24u || sp == 25u || sp == 26u) {
            uint32_t ob = obj_specs_base + cmd->a1 * 0x20u;
            int32_t d1 = (int32_t)read_u32_safe(ob + 0x00u);
            int32_t d2 = (int32_t)read_u32_safe(ob + 0x04u);
            int32_t d3 = (int32_t)read_u32_safe(ob + 0x08u);
            int32_t d4 = (int32_t)read_u32_safe(ob + 0x0cu);
            typedef int (__attribute__((thiscall)) *AddInvFn)(
                void *, uint32_t, int32_t, int32_t, int32_t, int32_t, uint32_t);
            AddInvFn add_inv = (AddInvFn)0x005097b0u;
            int rc = add_inv((void *)(uintptr_t)cp, cmd->a1, d1, d2, d3, d4, 1u);
            accepted = (rc != 0) ? 1u : 0u;
            break;
          }
        }
      }
    }

    struct OracleRecord crec;
    crec.kind = ORACLE_REC_CMD_INJECTED;
    crec.tick = tick;
    crec.a = (i & 0xffffu) | ((cmd->kind & 0xffffu) << 16);
    crec.b = (cmd->kind == ORACLE_CMD_SAVE)
                 ? ((cmd->a0 & 0xffffu) | ((save_inflight & 0xffffu) << 16))
                 : ((cmd->a0 & 0xffffu) | ((cmd->a1 & 0xffffu) << 16));
    crec.c = cmd->a2;
    crec.d = cmd->a3 | (cmd->a4 << 16);
    crec.e = cmd->a6 | (cmd->a7 << 16);
    crec.f = accepted;
    write_record(&crec);
  }
}

static void sample_evt_transitions(uint32_t tick) {
  if (tick == 0u || tick == g_last_evt_scan_tick)
    return;
  g_last_evt_scan_tick = tick;

  uint32_t evt_base = read_u32_safe(0x006f3a70u);
  uint32_t evt_count = read_u32_safe(0x006f3a78u);
  if (evt_base < 0x00010000u || evt_count == 0u || evt_count > 512u)
    return;
  if (evt_count > 256u)
    evt_count = 256u;

  if (!g_evt_tracker_inited) {
    for (uint32_t i = 0u; i < 256u; ++i) {
      g_evt_last_state[i] = 0xffffffffu;
      g_evt_last_rem[i] = 0xffffffffu;
    }
    g_evt_tracker_inited = 1u;
  }

  uint32_t sp_event = read_u32_safe(0x006c4838u + 0x40u);
  for (uint32_t i = 0u; i < evt_count; ++i) {
    uint32_t ep = evt_base + i * 0x47cu;
    uint32_t valid = read_u32_safe(ep + 0x000u) != 0u ? 1u : 0u;
    if (!valid)
      continue;
    uint32_t etype = read_u32_safe(ep + 0x004u) & 0x7fu;
    uint32_t state = read_u32_safe(ep + 0x008u) & 0xffu;
    uint32_t rem = read_u32_safe(ep + 0x00cu);
    uint32_t prev_st = g_evt_last_state[i];
    uint32_t prev_rem = g_evt_last_rem[i];
    if (prev_st == 0xffffffffu) {
      g_evt_last_state[i] = state;
      g_evt_last_rem[i] = rem;
      /* Emit initial record if event already activated/completed on or before tick 1. */
      if (state == 0u)
        continue;
      prev_st = 0u;
    } else if (state == prev_st && rem == prev_rem) {
      continue;
    } else {
      g_evt_last_state[i] = state;
      g_evt_last_rem[i] = rem;
    }

    struct OracleRecord rec;
    rec.kind = ORACLE_REC_EVT_TRANSITION;
    rec.tick = tick;
    rec.a = ((i + 1u) & 0xffffu) | (valid << 16) | ((etype & 0xffu) << 24);
    rec.b = (state & 0xffu) | ((prev_st & 0xffu) << 8);
    rec.c = rem;
    rec.d = read_u32_safe(ep + 0x010u); /* prePause */
    rec.e = read_u32_safe(ep + 0x018u); /* postPause */
    rec.f = sp_event;
    write_record(&rec);
  }
}

static void sample_sim_state_snapshot(uint32_t tick) {
  if (tick == 0u || tick == g_last_sim_snap_tick ||
      (!g_unbounded_log_enabled && g_sim_records_written >= 250000u))
    return;
  if (!g_unbounded_log_enabled && g_sim_records_written >= 200000u && (tick & 1u) != 0u)
    return;
  g_last_sim_snap_tick = tick;

  uint32_t creatures_base = read_u32_safe(0x006def58u);
  uint32_t creature_cap = read_u32_safe(0x006def5cu);
  uint32_t creature_hi = read_u32_safe(0x006df180u);
  uint32_t max_pop = read_u32_safe(0x006c5c84u);
  if (creatures_base < 0x00010000u || creature_cap == 0u || creature_cap > 512u)
    return;

  uint32_t limit = creature_hi;
  if (limit > creature_cap)
    limit = creature_cap;
  if (limit > 256u)
    limit = 256u;

  uint32_t pop_owner[8];
  uint32_t liv_owner[8];
  for (uint32_t k = 0u; k < 8u; ++k) {
    pop_owner[k] = 0u;
    liv_owner[k] = 0u;
  }

  uint32_t active_count = 0u;
  uint32_t living_count = 0u;
  uint32_t wizard_count = 0u;
  uint32_t total_occupied_pop = 0u;
  uint32_t creatures_emitted = 0u;

  for (uint32_t slot = 0u; slot < limit; ++slot) {
    uint32_t cptr = creatures_base + slot * 0xe4bu;
    if (read_u32_safe(cptr + 0x04u) == 0u)
      continue;
    if (read_u32_safe(cptr + 0x00u) != slot)
      continue;

    uint32_t spec_ptr = read_u32_safe(cptr + 0xacu);
    uint32_t species = (spec_ptr >= 0x00010000u)
                           ? (read_u32_safe(spec_ptr) & 0xffu)
                           : (read_u32_safe(cptr + 0xa8u) & 0xffu);
    uint32_t owner_raw = read_u32_safe(cptr + 0x174u);
    uint32_t owner_packed = (owner_raw < 8u) ? owner_raw : 0xffu;
    int32_t hp_signed = (int32_t)read_u32_safe(cptr + 0xe4u);
    uint32_t hp = (hp_signed > 0) ? (uint32_t)hp_signed : 0u;
    uint32_t on_pop = (read_u32_safe(cptr + 0xfcu) != 0u) ? 1u : 0u;
    uint32_t airborne = (read_u32_safe(cptr + 0x108u) != 0u) ? 1u : 0u;
    uint32_t is_wiz = (species == 0u || species == 24u || species == 25u || species == 26u) ? 1u : 0u;

    uint32_t tx = read_u32_safe(cptr + 0x08u) & 0xffu;
    uint32_t ty = read_u32_safe(cptr + 0x0cu) & 0xffu;
    uint32_t tz = read_u32_safe(cptr + 0x10u) & 0xffu;
    uint32_t fx = read_u32_safe(cptr + 0x14u) & 0xffffu;
    uint32_t fy = read_u32_safe(cptr + 0x18u) & 0xffffu;
    uint32_t fz = read_u32_safe(cptr + 0x1cu) & 0xffffu;

    uint32_t behavior = read_u32_safe(cptr + 0x5ecu) & 0xffu;
    uint32_t action = read_u32_safe(cptr + 0x5fcu) & 0xffu;
    uint32_t target_raw = read_u32_safe(cptr + 0x64cu);
    uint32_t target_packed = (target_raw == 0xffffffffu || target_raw > 0xfffeu)
                                 ? 0xffffu
                                 : (target_raw & 0xffffu);

    uint32_t mr = read_u32_safe(cptr + 0x84u);
    uint32_t invis = read_u32_safe(cptr + 0x8cu);
    uint32_t iron_skin = read_u32_safe(cptr + 0x90u);
    uint32_t blood_lust = read_u32_safe(cptr + 0x94u);
    uint32_t earthbind = read_u32_safe(cptr + 0x110u);
    uint32_t pestilence = read_u32_safe(cptr + 0x114u);
    uint32_t on_fire = read_u32_safe(cptr + 0x744u);
    uint32_t haste = read_u32_safe(cptr + 0x778u);
    uint32_t slow = read_u32_safe(cptr + 0x77cu);
    uint32_t fear = read_u32_safe(cptr + 0x780u);
    uint32_t lucifer = read_u32_safe(cptr + 0x78cu);
    uint32_t levitate = read_u32_safe(cptr + 0x798u);
    int32_t stone_s = (int32_t)read_u32_safe(cptr + 0x8cdu);
    uint32_t poison = read_u32_safe(cptr + 0x8d5u);

    uint32_t primary_timer = 0u;
    uint32_t status_mask = read_creature_status_mask(cptr, &primary_timer);

    ++active_count;
    if (hp > 0u) {
      ++living_count;
      if (owner_raw < 8u && liv_owner[owner_raw] < 255u)
        ++liv_owner[owner_raw];
      if (on_pop != 0u) {
        ++total_occupied_pop;
        if (owner_raw < 8u && pop_owner[owner_raw] < 255u)
          ++pop_owner[owner_raw];
      }
    }

    if (is_wiz != 0u) {
      ++wizard_count;
      uint32_t mana_fp8 = read_u32_safe(cptr + 0xe8u);
      uint32_t max_mana = read_u32_safe(cptr + 0xecu);
      struct OracleRecord wrec;
      wrec.kind = ORACLE_REC_SIM_WIZARD;
      wrec.tick = tick;
      wrec.a = (slot & 0xffffu) | ((species & 0xffu) << 16) | ((owner_packed & 0xffu) << 24);
      wrec.b = hp;
      wrec.c = mana_fp8;
      wrec.d = clamp_u16(max_mana) | (behavior << 16) | (action << 24);
      wrec.e = tx | (ty << 8) | (tz << 16) | (on_pop << 24) | (((mr > 127u ? 127u : mr) & 0x7fu) << 25);
      wrec.f = (status_mask & 0xffffu) | (target_packed << 16);
      write_record(&wrec);
      ++g_sim_records_written;
    }

    if (creatures_emitted < 256u) {
      struct OracleRecord crec;
      crec.kind = ORACLE_REC_SIM_CREATURE;
      crec.tick = tick;
      crec.a = (slot & 0xffffu) | ((species & 0xffu) << 16) | ((owner_packed & 0xffu) << 24);
      crec.b = clamp_u16(hp) | (behavior << 16) | (action << 24);
      crec.c = tx | (ty << 8) | (tz << 16) | (on_pop << 24) | (airborne << 25) | (is_wiz << 26);
      crec.d = fx | (fy << 16);
      crec.e = fz | (target_packed << 16);
      crec.f = (status_mask & 0xffffu) | (clamp_u16(primary_timer) << 16);
      write_record(&crec);
      ++g_sim_records_written;
      ++creatures_emitted;

      if (status_mask != 0u || g_log_prng_enabled != 0u) {
        uint32_t stone_packed = (stone_s < 0) ? 0xffu : ((stone_s > 254) ? 254u : (uint32_t)stone_s);
        struct OracleRecord srec;
        srec.kind = ORACLE_REC_SIM_STATUS;
        srec.tick = tick;
        srec.a = (slot & 0xffffu) | (clamp_u8(mr) << 16) | (stone_packed << 24);
        srec.b = clamp_u16(invis) | (clamp_u16(iron_skin) << 16);
        srec.c = clamp_u16(blood_lust) | (clamp_u16(earthbind) << 16);
        srec.d = clamp_u16(on_fire) | (clamp_u16(haste) << 16);
        srec.e = clamp_u16(slow) | (clamp_u16(fear) << 16);
        srec.f = clamp_u16(levitate) | (clamp_u8(poison) << 16) |
                 ((pestilence != 0u ? 1u : 0u) << 24) | ((lucifer != 0u ? 1u : 0u) << 25);
        write_record(&srec);
        ++g_sim_records_written;
      }
    }
  }

  struct OracleRecord rec;
  rec.kind = ORACLE_REC_SIM_WORLD;
  rec.tick = tick;
  rec.a = clamp_u8(max_pop) | (clamp_u8(total_occupied_pop) << 8) | (clamp_u16(living_count) << 16);
  rec.b = pop_owner[0] | (pop_owner[1] << 8) | (pop_owner[2] << 16) | (pop_owner[3] << 24);
  rec.c = pop_owner[4] | (pop_owner[5] << 8) | (pop_owner[6] << 16) | (pop_owner[7] << 24);
  rec.d = liv_owner[0] | (liv_owner[1] << 8) | (liv_owner[2] << 16) | (liv_owner[3] << 24);
  rec.e = liv_owner[4] | (liv_owner[5] << 8) | (liv_owner[6] << 16) | (liv_owner[7] << 24);
  rec.f = clamp_u16(active_count) | (clamp_u16(wizard_count) << 16);
  write_record(&rec);
  ++g_sim_records_written;
}

static uint32_t fnv1a_32_byte(uint32_t h, uint8_t b) {
  h ^= (uint32_t)b;
  return h * 16777619u;
}

static uint32_t fnv1a_32_u32(uint32_t h, uint32_t v) {
  h = fnv1a_32_byte(h, (uint8_t)(v & 0xffu));
  h = fnv1a_32_byte(h, (uint8_t)((v >> 8) & 0xffu));
  h = fnv1a_32_byte(h, (uint8_t)((v >> 16) & 0xffu));
  h = fnv1a_32_byte(h, (uint8_t)((v >> 24) & 0xffu));
  return h;
}

static uint32_t fnv1a_32_fow_grid(uint32_t ptr, uint32_t byte_len, uint32_t *out_lit) {
  if (out_lit)
    *out_lit = 0u;
  if (ptr < 0x00010000u || ptr > 0x7fff0000u || byte_len == 0u || byte_len > 1048576u ||
      byte_len > (0x7fff0000u - ptr)) {
    return 0u;
  }
  const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)ptr;
  uint32_t h = 2166136261u;
  uint32_t lit = 0u;
  for (uint32_t i = 0u; i < byte_len; ++i) {
    uint8_t b = p[i];
    h ^= (uint32_t)b;
    h *= 16777619u;
    if ((int8_t)b > -127)
      ++lit;
  }
  if (out_lit)
    *out_lit = lit;
  return h;
}

static void sample_fow_hash(uint32_t tick) {
  if (tick == 0u || tick == g_last_fow_hash_tick)
    return;
  g_last_fow_hash_tick = tick;

  /* g_map (0x006c5490): +0x7cc displayGrid, +0x7d4 fowSnapshot, +0x7dc shroudGrid,
   * +0x7e0 gridByteSize = w*h*((d+1)/2), +0x642e fowDirectToDisplay. */
  uint32_t grid_bytes = read_u32_safe(0x006c5c70u);
  uint32_t shroud_ptr = read_u32_safe(0x006c5c6cu);
  uint8_t fow_direct = read_u8_safe(0x006cb8beu);
  uint32_t fow_ptr = read_u32_safe(fow_direct ? 0x006c5c5cu : 0x006c5c64u);
  uint32_t fow_subtick = read_u32_safe(0x006e8d90u) & 0x0fu;
  int32_t local_raw = (int32_t)read_u32_safe(0x00644520u);
  uint32_t local_packed = (local_raw >= 0 && local_raw < 8) ? (uint32_t)local_raw : 0x0fu;

  uint32_t shroud_explored = 0u;
  uint32_t shroud_hash = fnv1a_32_fow_grid(shroud_ptr, grid_bytes, &shroud_explored);
  uint32_t fow_lit = 0u;
  uint32_t fow_hash = fnv1a_32_fow_grid(fow_ptr, grid_bytes, &fow_lit);

  /* Per-owner tactical creature visibility counts ([creature + 0x24 + owner*4] != 0). */
  uint32_t vis_owner[8];
  for (uint32_t o = 0u; o < 8u; ++o)
    vis_owner[o] = 0u;
  uint32_t creatures_base = read_u32_safe(0x006def58u);
  uint32_t creature_cap = read_u32_safe(0x006def5cu);
  uint32_t creature_hi = read_u32_safe(0x006df180u);
  if (creatures_base >= 0x00010000u && creature_cap > 0u && creature_cap <= 512u) {
    uint32_t limit = creature_hi;
    if (limit > creature_cap)
      limit = creature_cap;
    if (limit > 256u)
      limit = 256u;
    for (uint32_t slot = 0u; slot < limit; ++slot) {
      uint32_t cptr = creatures_base + slot * 0xe4bu;
      if (read_u32_safe(cptr + 0x04u) == 0u)
        continue;
      if (read_u32_safe(cptr + 0x00u) != slot)
        continue;
      int32_t hp_signed = (int32_t)read_u32_safe(cptr + 0xe4u);
      if (hp_signed <= 0)
        continue;
      for (uint32_t o = 0u; o < 8u; ++o) {
        if (read_u32_safe(cptr + 0x24u + o * 4u) != 0u && vis_owner[o] < 255u)
          ++vis_owner[o];
      }
    }
  }

  struct OracleRecord frec;
  frec.kind = ORACLE_REC_FOW_HASH;
  frec.tick = tick;
  frec.a = shroud_hash;
  frec.b = fow_hash;
  frec.c = shroud_explored;
  frec.d = (fow_lit & 0x00ffffffu) | (fow_subtick << 24) | (local_packed << 28);
  frec.e = vis_owner[0] | (vis_owner[1] << 8) | (vis_owner[2] << 16) | (vis_owner[3] << 24);
  frec.f = vis_owner[4] | (vis_owner[5] << 8) | (vis_owner[6] << 16) | (vis_owner[7] << 24);
  write_record(&frec);
}

static void sample_world_deltas(uint32_t tick) {
  if (tick == 0u || tick == g_last_world_delta_tick)
    return;
  g_last_world_delta_tick = tick;

  /* 1. Terrain cell mutations + per-tick full 3D terrain grid checksum (ORACLE_REC_TERRAIN_HASH).
   *    g_map (0x006c5490), dims at +4/+8/+12, cells at +0x4c (stride 12). */
  uint32_t mw = read_u32_safe(0x006c5494u);
  uint32_t mh = read_u32_safe(0x006c5498u);
  uint32_t ml = read_u32_safe(0x006c549cu);
  uint32_t cells_base = read_u32_safe(0x006c54dcu);
  if (cells_base >= 0x00010000u && mw > 0u && mw <= 256u && mh > 0u && mh <= 256u &&
      ml > 0u && ml <= 32u) {
    uint32_t total = mw * mh * ml;
    if (total > 0u && total <= 1048576u) {
      uint32_t tile_defs = read_u32_safe(0x0065660cu);
      uint32_t terrain_hash = 2166136261u;
      uint32_t raw_hash = 2166136261u;
      uint32_t non_empty_cells = 0u;
      uint32_t flagged_cells = 0u;
      uint32_t kind_sum = 0u;
      uint32_t mutated_this_tick = 0u;

      if (!g_terrain_prev) {
        g_terrain_prev = (uint32_t *)VirtualAlloc(
            0, total * 4u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (g_terrain_prev) {
          g_terrain_w = mw;
          g_terrain_h = mh;
          g_terrain_l = ml;
          g_terrain_total = total;
          for (uint32_t idx = 0u; idx < total; ++idx) {
            uint32_t cp = cells_base + idx * 12u;
            uint32_t kind = (uint32_t)read_u16_safe(cp);
            uint32_t flags10 = (uint32_t)read_u16_safe(cp + 10u);
            uint32_t cur =
                (kind & 0xffffu) | ((flags10 & ORACLE_TERRAIN_PACK_MASK) << 16);
            g_terrain_prev[idx] = cur;
            uint32_t tracked_flags = flags10 & ORACLE_TRACKED_TERRAIN_FLAGS;
            uint32_t canon_kind = kind;
            if (kind != 0u) {
              ++non_empty_cells;
              uint32_t cls94 = (kind < 4096u && tile_defs >= 0x00010000u)
                                   ? read_u32_safe(tile_defs + kind * 0x164u + 0x94u)
                                   : 0u;
              if ((flags10 & ORACLE_ANIM_TILE_FLAG) != 0u || cls94 == 16u) {
                canon_kind = 0x8000u | (cls94 & 0x7fffu);
              }
            }
            if (tracked_flags != 0u)
              ++flagged_cells;
            kind_sum += canon_kind;
            terrain_hash = fnv1a_32_u32(
                terrain_hash, (canon_kind & 0xffffu) | (tracked_flags << 16));
            raw_hash = fnv1a_32_u32(raw_hash, cur);
          }
        }
      } else if (total == g_terrain_total && mw == g_terrain_w && mh == g_terrain_h &&
                 ml == g_terrain_l) {
        uint32_t idx = 0u;
        for (uint32_t z = 0u; z < ml; ++z) {
          for (uint32_t y = 0u; y < mh; ++y) {
            for (uint32_t x = 0u; x < mw; ++x, ++idx) {
              uint32_t cp = cells_base + idx * 12u;
              uint32_t kind = (uint32_t)read_u16_safe(cp);
              uint32_t flags10 = (uint32_t)read_u16_safe(cp + 10u);
              uint32_t cur =
                  (kind & 0xffffu) | ((flags10 & ORACLE_TERRAIN_PACK_MASK) << 16);
              uint32_t tracked_flags = flags10 & ORACLE_TRACKED_TERRAIN_FLAGS;
              uint32_t canon_kind = kind;
              if (kind != 0u) {
                ++non_empty_cells;
                uint32_t cls94 = (kind < 4096u && tile_defs >= 0x00010000u)
                                     ? read_u32_safe(tile_defs + kind * 0x164u + 0x94u)
                                     : 0u;
                if ((flags10 & ORACLE_ANIM_TILE_FLAG) != 0u || cls94 == 16u) {
                  canon_kind = 0x8000u | (cls94 & 0x7fffu);
                }
              }
              if (tracked_flags != 0u)
                ++flagged_cells;
              kind_sum += canon_kind;
              terrain_hash = fnv1a_32_u32(
                  terrain_hash, (canon_kind & 0xffffu) | (tracked_flags << 16));
              raw_hash = fnv1a_32_u32(raw_hash, cur);

              uint32_t prev = g_terrain_prev[idx];
              if (cur == prev)
                continue;
              g_terrain_prev[idx] = cur;
              uint32_t prev_kind = prev & 0xffffu;
              uint32_t prev_flags = prev >> 16;
              uint32_t cur_flags = cur >> 16;
              /* Skip purely visual animated-tile frame cycling (0x004f2e20) or Place of Power
               * center glow frame cycling (Effect 17 cycling TileDef class 16 tiles 285..291)
               * when the tile stays non-empty and none of the tracked gameplay flags changed. */
              if (kind != 0u &&
                  (prev_flags & ORACLE_TRACKED_TERRAIN_FLAGS) ==
                      (cur_flags & ORACLE_TRACKED_TERRAIN_FLAGS)) {
                if ((prev_flags & ORACLE_ANIM_TILE_FLAG) != 0u &&
                    (cur_flags & ORACLE_ANIM_TILE_FLAG) != 0u) {
                  continue;
                }
                if (prev_kind != 0u && prev_kind < 4096u && kind < 4096u) {
                  if (tile_defs >= 0x00010000u &&
                      read_u32_safe(tile_defs + prev_kind * 0x164u + 0x94u) == 16u &&
                      read_u32_safe(tile_defs + kind * 0x164u + 0x94u) == 16u) {
                    continue;
                  }
                }
              }
              ++mutated_this_tick;
              if (g_unbounded_log_enabled || g_world_delta_records_written < 120000u) {
                struct OracleRecord trec;
                trec.kind = ORACLE_REC_TERRAIN_DELTA;
                trec.tick = tick;
                trec.a = (x & 0xffu) | ((y & 0xffu) << 8) | ((z & 0xffu) << 16);
                trec.b = (prev_kind & 0xffffu) | ((kind & 0xffffu) << 16);
                trec.c = (prev_flags & ORACLE_TRACKED_TERRAIN_FLAGS) |
                         ((cur_flags & ORACLE_TRACKED_TERRAIN_FLAGS) << 16);
                trec.d = (prev_flags & ORACLE_ANIM_TILE_FLAG) |
                         ((cur_flags & ORACLE_ANIM_TILE_FLAG) << 16);
                trec.e = 0u;
                trec.f = 0u;
                write_record(&trec);
                ++g_world_delta_records_written;
              }
            }
          }
        }
      }

      if (g_terrain_prev) {
        struct OracleRecord threc;
        threc.kind = ORACLE_REC_TERRAIN_HASH;
        threc.tick = tick;
        threc.a = terrain_hash;
        threc.b = raw_hash;
        threc.c = non_empty_cells;
        threc.d = flagged_cells;
        threc.e = kind_sum;
        threc.f = (mw & 0xffu) | ((mh & 0xffu) << 8) | ((ml & 0xffu) << 16) |
                  (clamp_u8(mutated_this_tick) << 24);
        write_record(&threc);
      }
    }
  }

  /* 2. Ground WorldObject / artifact spawn, despawn (pickup/eat/destroy), and move deltas. */
  uint32_t wobj_base = read_u32_safe(0x006b1248u);
  uint32_t wobj_cap = read_u32_safe(0x006b124cu);
  if (wobj_base < 0x00010000u || wobj_cap == 0u || wobj_cap > 4096u)
    return;
  uint32_t limit = wobj_cap;
  if (limit > ORACLE_MAX_WOBJ_TRACKED)
    limit = ORACLE_MAX_WOBJ_TRACKED;

  if (!g_wobj_prev_inited) {
    for (uint32_t slot = 0u; slot < ORACLE_MAX_WOBJ_TRACKED; ++slot) {
      g_wobj_prev[slot].active = 0u;
      g_wobj_prev[slot].x = 0u;
      g_wobj_prev[slot].y = 0u;
      g_wobj_prev[slot].z = 0u;
      g_wobj_prev[slot].object_id = 0u;
      g_wobj_prev[slot].charges = 0u;
    }
    for (uint32_t slot = 0u; slot < limit; ++slot) {
      uint32_t wp = wobj_base + slot * 0x7eu;
      if (read_u32_safe(wp + 0x04u) == 0u)
        continue;
      uint32_t oid = read_u32_safe(wp + 0x2au) & 0xffffu;
      uint32_t wx = read_u32_safe(wp + 0x08u) & 0xffu;
      uint32_t wy = read_u32_safe(wp + 0x0cu) & 0xffu;
      uint32_t wz = read_u32_safe(wp + 0x10u) & 0xffu;
      uint32_t charges = read_u32_safe(wp + 0x76u);
      g_wobj_prev[slot].active = 1u;
      g_wobj_prev[slot].x = (uint8_t)wx;
      g_wobj_prev[slot].y = (uint8_t)wy;
      g_wobj_prev[slot].z = (uint8_t)wz;
      g_wobj_prev[slot].object_id = (uint16_t)oid;
      g_wobj_prev[slot].charges = (uint16_t)clamp_u16(charges);
      if (g_unbounded_log_enabled || g_world_delta_records_written < 120000u) {
        struct OracleRecord wrec;
        wrec.kind = ORACLE_REC_WORLD_OBJ_DELTA;
        wrec.tick = tick;
        wrec.a = (slot & 0xffffu) | ((oid & 0xffffu) << 16);
        wrec.b = wx | (wy << 8) | (wz << 16) | (0u << 24); /* 0 = init */
        wrec.c = charges;
        wrec.d = 0u;
        wrec.e = 0u;
        wrec.f = 0u;
        write_record(&wrec);
        ++g_world_delta_records_written;
      }
    }
    g_wobj_prev_inited = 1u;
    return;
  }

  for (uint32_t slot = 0u; slot < limit; ++slot) {
    uint32_t wp = wobj_base + slot * 0x7eu;
    uint8_t active = (read_u32_safe(wp + 0x04u) != 0u) ? 1u : 0u;
    struct OraclePrevWorldObj prev = g_wobj_prev[slot];
    if (!active && !prev.active)
      continue;
    uint32_t oid = active ? (read_u32_safe(wp + 0x2au) & 0xffffu) : 0u;
    uint32_t wx = active ? (read_u32_safe(wp + 0x08u) & 0xffu) : 0u;
    uint32_t wy = active ? (read_u32_safe(wp + 0x0cu) & 0xffu) : 0u;
    uint32_t wz = active ? (read_u32_safe(wp + 0x10u) & 0xffu) : 0u;
    uint32_t charges = active ? read_u32_safe(wp + 0x76u) : 0u;

    if (!prev.active && active) {
      if (g_unbounded_log_enabled || g_world_delta_records_written < 120000u) {
        struct OracleRecord wrec;
        wrec.kind = ORACLE_REC_WORLD_OBJ_DELTA;
        wrec.tick = tick;
        wrec.a = (slot & 0xffffu) | ((oid & 0xffffu) << 16);
        wrec.b = wx | (wy << 8) | (wz << 16) | (1u << 24); /* 1 = spawn */
        wrec.c = charges;
        wrec.d = 0u;
        wrec.e = 0u;
        wrec.f = 0u;
        write_record(&wrec);
        ++g_world_delta_records_written;
      }
    } else if (prev.active && !active) {
      if (g_unbounded_log_enabled || g_world_delta_records_written < 120000u) {
        struct OracleRecord wrec;
        wrec.kind = ORACLE_REC_WORLD_OBJ_DELTA;
        wrec.tick = tick;
        wrec.a = (slot & 0xffffu) | (((uint32_t)prev.object_id & 0xffffu) << 16);
        wrec.b = (uint32_t)prev.x | ((uint32_t)prev.y << 8) | ((uint32_t)prev.z << 16) |
                 (2u << 24); /* 2 = despawn */
        wrec.c = (uint32_t)prev.charges;
        wrec.d = 0u;
        wrec.e = 0u;
        wrec.f = 0u;
        write_record(&wrec);
        ++g_world_delta_records_written;
      }
    } else if (prev.object_id != (uint16_t)oid) {
      if (g_unbounded_log_enabled || g_world_delta_records_written + 1u < 120000u) {
        struct OracleRecord drec;
        drec.kind = ORACLE_REC_WORLD_OBJ_DELTA;
        drec.tick = tick;
        drec.a = (slot & 0xffffu) | (((uint32_t)prev.object_id & 0xffffu) << 16);
        drec.b = (uint32_t)prev.x | ((uint32_t)prev.y << 8) | ((uint32_t)prev.z << 16) |
                 (2u << 24); /* 2 = despawn old */
        drec.c = (uint32_t)prev.charges;
        drec.d = 0u;
        drec.e = 0u;
        drec.f = 0u;
        write_record(&drec);
        struct OracleRecord srec;
        srec.kind = ORACLE_REC_WORLD_OBJ_DELTA;
        srec.tick = tick;
        srec.a = (slot & 0xffffu) | ((oid & 0xffffu) << 16);
        srec.b = wx | (wy << 8) | (wz << 16) | (1u << 24); /* 1 = spawn new */
        srec.c = charges;
        srec.d = 0u;
        srec.e = 0u;
        srec.f = 0u;
        write_record(&srec);
        g_world_delta_records_written += 2u;
      }
    } else if (prev.x != (uint8_t)wx || prev.y != (uint8_t)wy || prev.z != (uint8_t)wz) {
      if (g_unbounded_log_enabled || g_world_delta_records_written < 120000u) {
        struct OracleRecord mrec;
        mrec.kind = ORACLE_REC_WORLD_OBJ_DELTA;
        mrec.tick = tick;
        mrec.a = (slot & 0xffffu) | ((oid & 0xffffu) << 16);
        mrec.b = wx | (wy << 8) | (wz << 16) | (3u << 24); /* 3 = move */
        mrec.c = charges;
        mrec.d = (uint32_t)prev.x | ((uint32_t)prev.y << 8) | ((uint32_t)prev.z << 16);
        mrec.e = 0u;
        mrec.f = 0u;
        write_record(&mrec);
        ++g_world_delta_records_written;
      }
    }

    g_wobj_prev[slot].active = active;
    g_wobj_prev[slot].x = (uint8_t)wx;
    g_wobj_prev[slot].y = (uint8_t)wy;
    g_wobj_prev[slot].z = (uint8_t)wz;
    g_wobj_prev[slot].object_id = (uint16_t)oid;
    g_wobj_prev[slot].charges = (uint16_t)clamp_u16(charges);
  }
}

static void sample_mission_milestones(uint32_t tick) {
  if (!g_milestone_inited) {
    for (uint32_t k = 0u; k < 42u; ++k) {
      g_last_inv_obj[k] = 0xffffffffu;
      g_last_inv_chg[k] = 0u;
      g_last_inv_charges[k] = 0u;
    }
    g_milestone_inited = 1u;
  }

  uint32_t defeat = (tick >= 5u &&
                     (read_u8_safe(0x006dbc27u) != 0u ||
                      read_u32_safe(0x006deed0u) != 0u)) ? 1u : 0u;
  uint32_t victory = (tick >= 5u && !defeat &&
                      (read_u8_safe(0x006dbc25u) != 0u ||
                       read_u8_safe(0x006dbc28u) != 0u ||
                       read_u32_safe(0x006f2aa8u) != 0u)) ? 1u : 0u;
  uint32_t portal_active = (uint32_t)read_u8_safe(0x006dbc26u);
  uint32_t flags = (victory & 0xffu) | ((portal_active & 0xffu) << 8) | ((defeat & 0xffu) << 16);

  /* Sum ExperienceList ([0x00634754]: +0x0 base, +0x4 count, stride 0x108: +0x0 points, +0x104 itemGained) */
  int32_t total_xp = 0;
  uint32_t exp_cnt = 0u;
  int32_t last_exp_item = -1;
  uint32_t exp_list = read_u32_safe(0x00634754u);
  if (exp_list >= 0x00010000u) {
    uint32_t ebase = read_u32_safe(exp_list);
    uint32_t raw_cnt = read_u32_safe(exp_list + 4u);
    if (ebase >= 0x00010000u && raw_cnt <= 256u) {
      exp_cnt = raw_cnt;
      for (uint32_t i = 0u; i < exp_cnt; ++i) {
        int32_t pts = (int32_t)read_u32_safe(ebase + i * 0x108u);
        int32_t item = (int32_t)read_u32_safe(ebase + i * 0x108u + 0x104u);
        total_xp += pts;
        if (i >= g_last_exp_count) {
          last_exp_item = item;
          if (item != -1) {
            struct OracleRecord irec;
            irec.kind = ORACLE_REC_PLAYER_ITEM;
            irec.tick = tick;
            irec.a = 1u; /* sourceKind=1: ExperienceList ItemGained */
            irec.b = (uint32_t)item;
            irec.c = (uint32_t)pts;
            irec.d = i;
            irec.e = 0u;
            irec.f = 0u;
            write_record(&irec);
          }
        }
      }
      g_last_exp_count = exp_cnt;
    }
  }

  /* Track Cornelius (slot 0) 42-slot inventory (+0x178 count, +0x17c array stride 0x18: +0x00 objId, +0x14 charges) */
  uint32_t inv_cnt = 0u;
  uint32_t cbase = read_u32_safe(0x006def58u);
  uint32_t ccap = read_u32_safe(0x006def5cu);
  if (cbase >= 0x00010000u && ccap > 0u && ccap <= 512u && read_u32_safe(cbase + 0x04u) != 0u) {
    inv_cnt = read_u32_safe(cbase + 0x178u);
    if (inv_cnt > 42u)
      inv_cnt = 42u;
    for (uint32_t k = 0u; k < 42u; ++k) {
      uint32_t sp = cbase + 0x17cu + k * 0x18u;
      uint32_t oid = read_u32_safe(sp + 0x00u);
      uint32_t charges = read_u32_safe(sp + 0x10u);
      uint32_t avail = read_u32_safe(sp + 0x14u);
      if (avail != 0u &&
          (oid != g_last_inv_obj[k] || avail != g_last_inv_chg[k] ||
           charges != g_last_inv_charges[k])) {
        struct OracleRecord irec;
        irec.kind = ORACLE_REC_PLAYER_ITEM;
        irec.tick = tick;
        irec.a = 2u; /* sourceKind=2: Cornelius inventory slot */
        irec.b = oid;
        irec.c = avail;
        irec.d = k;
        irec.e = inv_cnt;
        irec.f = charges;
        write_record(&irec);
      } else if (avail == 0u && g_last_inv_chg[k] != 0u) {
        struct OracleRecord irec;
        irec.kind = ORACLE_REC_PLAYER_ITEM;
        irec.tick = tick;
        irec.a = 3u; /* sourceKind=3: Cornelius inventory slot cleared */
        irec.b = 0xffffffffu;
        irec.c = 0u;
        irec.d = k;
        irec.e = inv_cnt;
        irec.f = 0u;
        write_record(&irec);
      }
      g_last_inv_obj[k] = (avail != 0u) ? oid : 0xffffffffu;
      g_last_inv_chg[k] = avail;
      g_last_inv_charges[k] = (avail != 0u) ? charges : 0u;
    }
  }

  /* Count active PORTAL (effectType == 62) effects */
  uint32_t portal_cnt = 0u;
  uint32_t ebase = read_u32_safe(0x00689498u);
  uint32_t ecap = read_u32_safe(0x0068949cu);
  uint32_t ehi = read_u32_safe(0x006898dcu);
  if (ebase >= 0x00010000u && ecap > 0u && ecap <= 8192u) {
    uint32_t limit = (ehi < ecap) ? ehi : ecap;
    if (limit > 512u)
      limit = 512u;
    for (uint32_t s = 0u; s < limit; ++s) {
      uint32_t ep = ebase + s * 0x22eu;
      if (read_u32_safe(ep + 4u) != 0u && is_portal_effect_type(read_u32_safe(ep + 0x28u)))
        ++portal_cnt;
    }
  }

  if (flags != g_last_milestone_flags ||
      total_xp != g_last_milestone_xp ||
      inv_cnt != g_last_inv_count ||
      portal_cnt != g_last_portal_count) {
    g_last_milestone_flags = flags;
    g_last_milestone_xp = total_xp;
    g_last_inv_count = inv_cnt;
    g_last_portal_count = portal_cnt;
    struct OracleRecord mrec;
    mrec.kind = ORACLE_REC_MISSION_MILESTONE;
    mrec.tick = tick;
    mrec.a = flags;
    mrec.b = (uint32_t)total_xp;
    mrec.c = exp_cnt;
    mrec.d = inv_cnt;
    mrec.e = portal_cnt;
    mrec.f = (uint32_t)last_exp_item;
    write_record(&mrec);
    if (victory != 0u || defeat != 0u) {
      acquire_lock();
      flush_write_buf_locked();
      FlushFileBuffers(g_log_handle);
      release_lock();
    }
  }
}

static uint32_t append_cstr(char *dst, uint32_t pos, uint32_t cap, const char *s) {
  while (*s && pos + 1u < cap)
    dst[pos++] = *s++;
  dst[pos] = 0;
  return pos;
}

static uint32_t append_i32_str(char *dst, uint32_t pos, uint32_t cap, int32_t v) {
  uint32_t u = 0u;
  if (v < 0) {
    if (pos + 1u < cap)
      dst[pos++] = '-';
    u = (uint32_t)(-(int64_t)v);
  } else {
    u = (uint32_t)v;
  }
  char rev[16];
  uint32_t n = 0u;
  if (u == 0u) {
    rev[n++] = '0';
  } else {
    while (u > 0u && n < 12u) {
      rev[n++] = (char)('0' + (u % 10u));
      u /= 10u;
    }
  }
  while (n > 0u && pos + 1u < cap)
    dst[pos++] = rev[--n];
  dst[pos] = 0;
  return pos;
}

static uint32_t append_kv_i32(char *dst, uint32_t pos, uint32_t cap, const char *k, int32_t v) {
  pos = append_cstr(dst, pos, cap, k);
  pos = append_cstr(dst, pos, cap, "=");
  pos = append_i32_str(dst, pos, cap, v);
  pos = append_cstr(dst, pos, cap, "\n");
  return pos;
}

static void emit_capture_handshake(uint32_t tick, uint32_t tag, uint32_t fast_mode) {
  /* Flush trace log so host sees all records up to rendered tick. */
  if (g_log_handle != INVALID_HANDLE_VALUE &&
      (!fast_mode || (tag & 63u) == 0u || g_pending_saved_slot >= 0)) {
    acquire_lock();
    flush_write_buf_locked();
    FlushFileBuffers(g_log_handle);
    release_lock();
  }

  char ready_path[640];
  uint32_t rp = append_cstr(ready_path, 0u, (uint32_t)sizeof(ready_path), g_capture_dir);
  rp = append_cstr(ready_path, rp, (uint32_t)sizeof(ready_path), "\\ready_");
  rp = append_i32_str(ready_path, rp, (uint32_t)sizeof(ready_path), (int32_t)tag);
  rp = append_cstr(ready_path, rp, (uint32_t)sizeof(ready_path), ".txt");

  char ack_path[640];
  uint32_t ap = append_cstr(ack_path, 0u, (uint32_t)sizeof(ack_path), g_capture_dir);
  ap = append_cstr(ack_path, ap, (uint32_t)sizeof(ack_path), "\\ack_");
  ap = append_i32_str(ack_path, ap, (uint32_t)sizeof(ack_path), (int32_t)tag);
  ap = append_cstr(ack_path, ap, (uint32_t)sizeof(ack_path), ".txt");

  char body[1024];
  uint32_t bp = 0u;
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "tag", (int32_t)tag);
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "renderedTick", (int32_t)tick);
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "viewLeft", (int32_t)read_u32_safe(0x00689941u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "viewTop", (int32_t)read_u32_safe(0x00689945u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "viewRight", (int32_t)read_u32_safe(0x00689949u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "viewBottom", (int32_t)read_u32_safe(0x0068994du));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "view", (int32_t)(read_u32_safe(0x00689961u) & 3u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "column", (int32_t)read_u32_safe(0x00689969u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "row", (int32_t)read_u32_safe(0x0068996du));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "tileZ", (int32_t)read_u32_safe(0x00689971u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "offX", (int32_t)read_u32_safe(0x00689975u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "offY", (int32_t)read_u32_safe(0x00689979u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "offZ", (int32_t)read_u32_safe(0x0068997du));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "viewW", (int32_t)read_u32_safe(0x00689981u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "viewH", (int32_t)read_u32_safe(0x00689985u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "cutLevel", (int32_t)read_u32_safe(0x00689991u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "detailLevel", (int32_t)read_u32_safe(0x00689995u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "cutMode", (int32_t)read_u32_safe(0x0068999du));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "layerRamp", (int32_t)read_u32_safe(0x006899a1u));
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "screenMode", (int32_t)read_u8_safe(0x006de6d5u));
  {
    const int32_t sp_any =
        (read_u8_safe(0x006c4838u + 0x21u) != 0u ||
         read_u8_safe(0x006c4838u + 0x22u) != 0u ||
         read_u8_safe(0x006c4838u + 0x23u) != 0u)
            ? 1
            : 0;
    bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "speechActive", sp_any);
  }
  if (g_pending_saved_slot >= 0) {
    bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "savedSlot", g_pending_saved_slot);
    bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "savedTick", (int32_t)g_pending_saved_tick);
    g_pending_saved_slot = -1;
  }
  bp = append_kv_i32(body, bp, (uint32_t)sizeof(body), "end", 1);

  HANDLE rf = CreateFileA(ready_path, GENERIC_WRITE, FILE_SHARE_READ, 0,
                          CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
  if (rf != INVALID_HANDLE_VALUE) {
    DWORD wr = 0;
    WriteFile(rf, body, bp, &wr, 0);
    if (!fast_mode)
      FlushFileBuffers(rf);
    CloseHandle(rf);
  }

  /* Wait up to 15s for host harness to grab Xvfb screenshot and write ack_<tag>.txt. */
  DWORD t0 = GetTickCount();
  DWORD poll_ms = fast_mode ? 1u : 15u;
  while ((GetTickCount() - t0) < 15000u) {
    HANDLE af = CreateFileA(ack_path, GENERIC_READ, FILE_SHARE_READ, 0,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (af != INVALID_HANDLE_VALUE) {
      CloseHandle(af);
      break;
    }
    Sleep(poll_ms);
  }
}

static void handle_scheduled_captures(uint32_t tick) {
  if (g_capture_dir[0] == 0)
    return;
  if (g_capture_every_tick > 0u) {
    if (tick >= g_capture_start_tick && tick != g_last_capture_tick &&
        ((tick - g_capture_start_tick) % g_capture_every_tick) == 0u) {
      g_last_capture_tick = tick;
      ++g_capture_seq;
      emit_capture_handshake(tick, g_capture_seq, 1u);
    }
    return;
  }
  if (g_cmd_count == 0u)
    return;
  for (uint32_t i = 0u; i < g_cmd_count; ++i) {
    struct OracleScriptCmd *cmd = &g_cmds[i];
    if (cmd->executed || cmd->kind != ORACLE_CMD_CAPTURE || cmd->tick != tick)
      continue;
    cmd->executed = 1u;
    emit_capture_handshake(tick, cmd->a0, 0u);
  }
}

static void sample_qb_player_states(uint32_t tick) {
  uint32_t gmode = read_u32_safe(0x00689920u);
  if (gmode != 1u && gmode != 2u)
    return;
  uint32_t qb_ended = (uint32_t)read_u8_safe(0x006dbc1fu);
  uint32_t cbase = read_u32_safe(0x006def58u);
  uint32_t ccap = read_u32_safe(0x006def5cu);
  uint32_t chi = read_u32_safe(0x006df180u);
  uint32_t limit = (chi < ccap) ? chi : ccap;
  if (limit > 256u)
    limit = 256u;

  for (uint32_t o = 0u; o < 4u; ++o) {
    uint32_t pi = 0x00658f10u + o * 0x133u;
    uint32_t kills = read_u32_safe(pi + 0x22u);
    uint32_t score = read_u32_safe(pi + 0x26u);
    uint32_t deaths = read_u32_safe(pi + 0x2au);
    uint32_t rem_lives = read_u32_safe(pi + 0x2eu);
    uint32_t respawn_tick = read_u32_safe(0x006dbe6fu + o * 4u);

    uint32_t alive = 0u;
    uint32_t inv_sprites = 0u;
    uint32_t wiz_hp = 0u;
    if (cbase >= 0x00010000u && limit > 0u) {
      for (uint32_t s = 0u; s < limit; ++s) {
        uint32_t cp = cbase + s * 0xe4bu;
        if (read_u32_safe(cp + 0x04u) == 0u)
          continue;
        if (read_u32_safe(cp + 0x7cu) != 0u)
          continue;
        if (read_u32_safe(cp + 0x174u) != o)
          continue;
        uint32_t spec_ptr = read_u32_safe(cp + 0xacu);
        uint32_t sp = (spec_ptr >= 0x00010000u)
                          ? (read_u32_safe(spec_ptr) & 0xffu)
                          : (read_u32_safe(cp + 0xa8u) & 0xffu);
        if (sp == 0u || sp == 24u || sp == 25u || sp == 26u) {
          uint32_t hp = read_u32_safe(cp + 0xe4u);
          if ((int32_t)hp > 0) {
            alive = 1u;
            wiz_hp = hp;
            for (uint32_t k = 0u; k < 42u; ++k) {
              uint32_t ip = cp + 0x17cu + k * 0x18u;
              if (read_u32_safe(ip + 0x14u) != 0u && read_u32_safe(ip + 0x00u) == 19u) {
                uint32_t chg = read_u32_safe(ip + 0x10u);
                inv_sprites += (chg > 0u ? chg : 1u);
              }
            }
          }
          break;
        }
      }
    }

    uint32_t a = (o & 0xffu) | ((rem_lives & 0xffu) << 8) |
                 ((inv_sprites & 0xffu) << 16) | ((alive & 1u) << 24) |
                 ((qb_ended & 1u) << 25);
    uint32_t b = score;
    uint32_t c = (kills & 0xffffu) | ((deaths & 0xffffu) << 16);
    uint32_t d = respawn_tick;
    uint32_t e = wiz_hp;
    uint32_t f = read_u32_safe(0x006c5c88u); /* g_map + 0x7f8 activeManaSprites */

    if (!g_qb_prev_valid[o] || a != g_qb_prev_a[o] || b != g_qb_prev_b[o] ||
        c != g_qb_prev_c[o] || d != g_qb_prev_d[o] || e != g_qb_prev_e[o] ||
        f != g_qb_prev_f[o]) {
      g_qb_prev_valid[o] = 1u;
      g_qb_prev_a[o] = a;
      g_qb_prev_b[o] = b;
      g_qb_prev_c[o] = c;
      g_qb_prev_d[o] = d;
      g_qb_prev_e[o] = e;
      g_qb_prev_f[o] = f;
      struct OracleRecord qrec;
      qrec.kind = ORACLE_REC_QB_PLAYER_STATE;
      qrec.tick = tick;
      qrec.a = a;
      qrec.b = b;
      qrec.c = c;
      qrec.d = d;
      qrec.e = e;
      qrec.f = f;
      write_record(&qrec);
    }
  }
}

static void sample_wizard_and_campaign_state(uint32_t tick) {
  if (tick == 0u || tick == g_last_wiz_state_tick)
    return;
  g_last_wiz_state_tick = tick;

  int32_t local_player = (int32_t)read_u32_safe(0x00644520u);
  uint32_t cbase = read_u32_safe(0x006def58u);
  uint32_t ccap = read_u32_safe(0x006def5cu);

  /* SpellBox controller (0x006f2aa0): +0x84 talismanCounts[3], +0xb4 slots[63], +0x1b0 shelf[25]. */
  uint32_t sb_base = 0x006f2aa0u;
  uint32_t sb_tal[3];
  uint32_t sb_populated = 0u;
  uint32_t sb_ing_mask = 0u;
  uint32_t sb_slots_hash = 2166136261u;
  for (uint32_t a = 0u; a < 3u; ++a) {
    sb_tal[a] = read_u32_safe(sb_base + 0x84u + a * 4u);
    if (sb_tal[a] > 0u && sb_tal[a] <= 7u)
      sb_populated = 1u;
  }
  for (uint32_t i = 0u; i < 63u; ++i) {
    int32_t v = (int32_t)read_u32_safe(sb_base + 0xb4u + i * 4u);
    uint32_t norm = (v >= 0 && v < 21) ? (uint32_t)v : 0xffffffffu;
    if (norm < 21u) {
      sb_populated = 1u;
      sb_ing_mask |= (1u << norm);
    }
    sb_slots_hash = fnv1a_32_u32(sb_slots_hash, norm);
  }
  for (uint32_t i = 0u; i < 25u; ++i) {
    int32_t v = (int32_t)read_u32_safe(sb_base + 0x1b0u + i * 4u);
    if (v >= 0 && v < 21) {
      sb_populated = 1u;
      sb_ing_mask |= (1u << (uint32_t)v);
    }
  }

  for (uint32_t o = 0u; o < 8u; ++o) {
    uint32_t army = 0x00643a80u + o * 0x154u;
    if (read_u32_safe(army + 0x00u) == 0u)
      continue;
    int32_t wiz_cslot = (int32_t)read_u32_safe(army + 0x0cu);
    int32_t wiz_idx = (int32_t)read_u32_safe(army + 0x10u);
    if (wiz_cslot < 0 && (wiz_idx < 0 || wiz_idx >= 80))
      continue;

    uint32_t control_limit = 0u;
    uint32_t wizard_xp = 0u;
    uint32_t ing_mask = 0u;
    uint32_t tal_law = 0u, tal_neu = 0u, tal_cha = 0u;
    uint32_t unique_spells = 0u;
    uint8_t spell_bits[13];
    for (uint32_t bi = 0u; bi < 13u; ++bi)
      spell_bits[bi] = 0u;

    if (wiz_idx >= 0 && wiz_idx < 80) {
      uint32_t wrec = 0x0065b250u + (uint32_t)wiz_idx * 2362u;
      control_limit = read_u32_safe(wrec + 0x44u);
      wizard_xp = read_u32_safe(wrec + 0x58u);
      for (uint32_t s = 0u; s < 25u; ++s) {
        uint32_t id = read_u32_safe(wrec + 0x8cu + s * 4u);
        if (id < 21u)
          ing_mask |= (1u << id);
      }
      tal_law = read_u32_safe(wrec + 0xf0u);
      tal_neu = read_u32_safe(wrec + 0xf4u);
      tal_cha = read_u32_safe(wrec + 0xf8u);

      uint32_t unlocked_cnt = read_u32_safe(wrec + 0x92au);
      uint32_t allocated_cap = read_u32_safe(wrec + 0x92eu);
      uint32_t spells_ptr = read_u32_safe(wrec + 0x932u);
      uint32_t n = unlocked_cnt;
      if (n > allocated_cap)
        n = allocated_cap;
      if (n > 104u)
        n = 104u;
      if (n > 0u && spells_ptr >= 0x00010000u && spells_ptr <= 0x7fff0000u - n * 4u) {
        for (uint32_t k = 0u; k < n; ++k) {
          uint32_t sp = read_u32_safe(spells_ptr + k * 4u);
          if (sp < 104u) {
            uint8_t bit = (uint8_t)(1u << (sp & 7u));
            if ((spell_bits[sp >> 3] & bit) == 0u) {
              spell_bits[sp >> 3] |= bit;
              ++unique_spells;
            }
          }
        }
      }
    }

    uint32_t spells_hash = 2166136261u;
    for (uint32_t bi = 0u; bi < 13u; ++bi)
      spells_hash = fnv1a_32_byte(spells_hash, spell_bits[bi]);

    uint32_t has_spellbox = 0u;
    uint32_t talisman_slots_hash = 0u;
    if ((int32_t)o == local_player && sb_populated != 0u) {
      has_spellbox = 1u;
      talisman_slots_hash = sb_slots_hash;
      ing_mask |= sb_ing_mask;
      if (tal_law == 0u && tal_neu == 0u && tal_cha == 0u) {
        tal_law = sb_tal[0];
        tal_neu = sb_tal[1];
        tal_cha = sb_tal[2];
      }
    }

    uint32_t wiz_slot_packed = 0xffu;
    uint32_t ranged_cd_rem = 0u;
    uint32_t action_cd = 0u;
    uint32_t pain_cd = 0u;
    if (cbase >= 0x00010000u && wiz_cslot >= 0 && (uint32_t)wiz_cslot < ccap && wiz_cslot < 512) {
      uint32_t cp = cbase + (uint32_t)wiz_cslot * 0xe4bu;
      if (read_u32_safe(cp + 0x04u) != 0u) {
        wiz_slot_packed = (uint32_t)wiz_cslot & 0xffu;
        uint32_t rdead = read_u32_safe(cp + 0x160u);
        if (rdead > tick)
          ranged_cd_rem = rdead - tick;
        action_cd = read_u32_safe(cp + 0x66cu);
        pain_cd = read_u32_safe(cp + 0x660u);
        /* Rival AI wizards deployed via 0x00592780 from temporary .wzd structs outside
         * 0x0065b250[80] get Army[o]+0x10 = -1, while 0x00592780 copies controlLimit to
         * Creature+0x8f1 and registers knownSpells via Creature::AddSpell (0x00509b60)
         * into Creature+0x56c (count <= 30) / Creature+0x570..+0x5e4. */
        if (wiz_idx < 0 || wiz_idx >= 80) {
          control_limit = read_u32_safe(cp + 0x8f1u);
          uint32_t kcnt = read_u32_safe(cp + 0x56cu);
          if (kcnt > 30u)
            kcnt = 30u;
          for (uint32_t k = 0u; k < kcnt; ++k) {
            uint32_t sp = read_u32_safe(cp + 0x570u + k * 4u);
            if (sp < 104u) {
              uint8_t bit = (uint8_t)(1u << (sp & 7u));
              if ((spell_bits[sp >> 3] & bit) == 0u) {
                spell_bits[sp >> 3] |= bit;
                ++unique_spells;
              }
            }
          }
          spells_hash = 2166136261u;
          for (uint32_t bi = 0u; bi < 13u; ++bi)
            spells_hash = fnv1a_32_byte(spells_hash, spell_bits[bi]);
        }
      }
    }

    uint32_t tl = (tal_law > 7u) ? 7u : tal_law;
    uint32_t tn = (tal_neu > 7u) ? 7u : tal_neu;
    uint32_t tc = (tal_cha > 7u) ? 7u : tal_cha;

    struct OracleRecord wrec;
    wrec.kind = ORACLE_REC_WIZARD_STATE;
    wrec.tick = tick;
    wrec.a = (o & 0xffu) | ((wiz_slot_packed & 0xffu) << 8) |
             (clamp_u8(unique_spells) << 16) | (clamp_u8(control_limit) << 24);
    wrec.b = spells_hash;
    wrec.c = (ing_mask & 0x1fffffu) | (tl << 21) | (tn << 24) | (tc << 27) |
             ((has_spellbox & 1u) << 30);
    wrec.d = talisman_slots_hash;
    wrec.e = wizard_xp;
    wrec.f = clamp_u16(ranged_cd_rem) | (clamp_u8(action_cd) << 16) |
             (clamp_u8(pain_cd) << 24);
    write_record(&wrec);
  }

  /* Campaign carry-over state across regions:
   *  - 0x006e2034 g_campaignMaxPossibleXP_x4, 0x006e2038 g_campaignWeightedEarnedXP
   *  - 0x006f3808[0..59] campaign EVT boolean flags, 0x006f3844[0..43] region completion flags
   *  - 0x00657d44 g_worldBalance (Law -, Chaos +)
   *  - 0x00656620 regionId, 0x00689924 difficulty, 0x00689920 gameMode, 0x006dde58 realmShortName */
  uint32_t rating_max = read_u32_safe(0x006e2034u);
  uint32_t rating_earned = read_u32_safe(0x006e2038u);
  uint32_t flags_hash = 2166136261u;
  uint32_t flags_cnt = 0u;
  for (uint32_t i = 0u; i < 60u; ++i) {
    uint8_t fl = (read_u8_safe(0x006f3808u + i) != 0u) ? 1u : 0u;
    flags_hash = fnv1a_32_byte(flags_hash, fl);
    flags_cnt += fl;
  }
  uint32_t regions_hash = 2166136261u;
  uint32_t regions_cnt = 0u;
  for (uint32_t i = 0u; i < 44u; ++i) {
    uint8_t rf = (read_u8_safe(0x006f3844u + i) != 0u) ? 1u : 0u;
    regions_hash = fnv1a_32_byte(regions_hash, rf);
    regions_cnt += rf;
  }
  uint32_t world_balance = read_u32_safe(0x00657d44u);
  uint32_t region_id = read_u32_safe(0x00656620u) & 0xffu;
  uint32_t difficulty = read_u32_safe(0x00689924u) & 0x0fu;
  uint32_t game_mode = read_u32_safe(0x00689920u) & 0x0fu;
  uint8_t realm_ch = read_u8_safe(0x006dde58u);
  uint32_t realm_code = 3u;
  if (realm_ch == 'c' || realm_ch == 'C')
    realm_code = 0u;
  else if (realm_ch == 'g' || realm_ch == 'G')
    realm_code = 1u;
  else if (realm_ch == 'm' || realm_ch == 'M')
    realm_code = 2u;

  struct OracleRecord crec;
  crec.kind = ORACLE_REC_CAMPAIGN_STATE;
  crec.tick = tick;
  crec.a = rating_max;
  crec.b = rating_earned;
  crec.c = flags_hash;
  crec.d = regions_hash;
  crec.e = world_balance;
  crec.f = region_id | (difficulty << 8) | (game_mode << 12) |
           ((flags_cnt & 0x3fu) << 16) | ((regions_cnt & 0x3fu) << 22) |
           ((realm_code & 0x0fu) << 28);
  write_record(&crec);
}

static void sample_diplomacy_matrix(uint32_t tick) {
  if (tick == 0u || tick == g_last_diplomacy_tick)
    return;
  g_last_diplomacy_tick = tick;

  /* Army[0..7] at 0x00643a80 (stride 0x154):
   *   +0x00 active, +0x18 friendly[8], +0x20 canView[8], +0x28 allianceLocked[8],
   *   +0x30 friendlyFireDamage[8] (DWORD[8]). */
  uint32_t friendly_lo = 0u, friendly_hi = 0u;
  uint32_t view_lo = 0u, view_hi = 0u;
  uint32_t locked_hash = 2166136261u;
  uint32_t dmg_hash = 2166136261u;
  uint32_t active_mask = 0u;
  uint8_t active_arr[8];

  for (uint32_t o = 0u; o < 8u; ++o) {
    uint32_t army = 0x00643a80u + o * 0x154u;
    active_arr[o] = (read_u32_safe(army + 0x00u) != 0u) ? 1u : 0u;
    if (active_arr[o])
      active_mask |= (1u << o);
  }

  for (uint32_t o = 0u; o < 8u; ++o) {
    uint32_t army = 0x00643a80u + o * 0x154u;
    for (uint32_t k = 0u; k < 8u; ++k) {
      uint32_t both_active = (active_arr[o] && active_arr[k]) ? 1u : 0u;
      uint8_t fr = (both_active && read_u8_safe(army + 0x18u + k) != 0u) ? 1u : 0u;
      uint8_t vw = (both_active && read_u8_safe(army + 0x20u + k) != 0u) ? 1u : 0u;
      uint8_t lk = (both_active && read_u8_safe(army + 0x28u + k) != 0u) ? 1u : 0u;
      uint32_t dmg = both_active ? read_u32_safe(army + 0x30u + k * 4u) : 0u;
      if (fr) {
        if (o < 4u)
          friendly_lo |= (1u << (o * 8u + k));
        else
          friendly_hi |= (1u << ((o - 4u) * 8u + k));
      }
      if (vw) {
        if (o < 4u)
          view_lo |= (1u << (o * 8u + k));
        else
          view_hi |= (1u << ((o - 4u) * 8u + k));
      }
      locked_hash = fnv1a_32_byte(locked_hash, lk);
      dmg_hash = fnv1a_32_u32(dmg_hash, dmg);
    }
  }

  struct OracleRecord drec;
  drec.kind = ORACLE_REC_DIPLOMACY;
  drec.tick = tick;
  drec.a = friendly_lo;
  drec.b = friendly_hi;
  drec.c = view_lo;
  drec.d = view_hi;
  drec.e = locked_hash;
  drec.f = (active_mask & 0xffu) | ((dmg_hash & 0x00ffffffu) << 8);
  write_record(&drec);
}

static void sample_regional_danger_hash(uint32_t tick) {
  if (tick == 0u || tick == g_last_danger_hash_tick)
    return;
  g_last_danger_hash_tick = tick;

  /* RegionManager at 0x006eaf08: +0x00 regions ptr (stride 0x294), +0x08 regionCount.
   * Per NavigationRegion: +0x214 danger[8][7], +0x24c deductedDanger[8][7], +0x284 dangerBase.
   * Per commander Creature (Army[o]+0x0c): +0x922 dangerTotal, +0x926 deductionTotal. */
  uint32_t reg_base = read_u32_safe(0x006eaf08u);
  uint32_t reg_cnt = read_u32_safe(0x006eaf10u);
  uint32_t danger_hash = 0u;
  uint32_t deduct_hash = 0u;
  uint32_t nz_danger_regs = 0u;
  uint32_t nz_deduct_regs = 0u;
  uint32_t nz_base_regs = 0u;

  if (reg_base >= 0x00010000u && reg_base <= 0x7fff0000u &&
      reg_cnt > 0u && reg_cnt <= 4096u &&
      reg_cnt * 0x294u <= (0x7fff0000u - reg_base)) {
    danger_hash = 2166136261u;
    deduct_hash = 2166136261u;
    for (uint32_t r = 0u; r < reg_cnt; ++r) {
      uint32_t rp = reg_base + r * 0x294u;
      uint32_t any_d = 0u;
      uint32_t any_k = 0u;
      for (uint32_t o = 0u; o < 8u; ++o) {
        for (uint32_t j = 0u; j < 7u; ++j) {
          uint8_t dv = read_u8_safe(rp + 0x214u + o * 7u + j);
          danger_hash = fnv1a_32_byte(danger_hash, dv);
          if (dv != 0u)
            any_d = 1u;
          uint8_t kv = read_u8_safe(rp + 0x24cu + o * 7u + j);
          deduct_hash = fnv1a_32_byte(deduct_hash, kv);
          if (kv != 0u)
            any_k = 1u;
        }
      }
      uint8_t db = read_u8_safe(rp + 0x284u);
      danger_hash = fnv1a_32_byte(danger_hash, db);
      if (db != 0u) {
        any_d = 1u;
        ++nz_base_regs;
      }
      nz_danger_regs += any_d;
      nz_deduct_regs += any_k;
    }
  } else {
    reg_cnt = 0u;
  }

  uint32_t dt_hash = 2166136261u;
  uint32_t kt_hash = 2166136261u;
  uint32_t cbase = read_u32_safe(0x006def58u);
  uint32_t ccap = read_u32_safe(0x006def5cu);
  for (uint32_t o = 0u; o < 8u; ++o) {
    uint32_t d_tot = 0u;
    uint32_t k_tot = 0u;
    uint32_t army = 0x00643a80u + o * 0x154u;
    if (read_u32_safe(army + 0x00u) != 0u) {
      int32_t cid = (int32_t)read_u32_safe(army + 0x0cu);
      if (cbase >= 0x00010000u && cid >= 0 && (uint32_t)cid < ccap && cid < 512) {
        uint32_t cp = cbase + (uint32_t)cid * 0xe4bu;
        if (read_u32_safe(cp + 0x04u) != 0u) {
          d_tot = read_u32_safe(cp + 0x922u);
          k_tot = read_u32_safe(cp + 0x926u);
        }
      }
    }
    dt_hash = fnv1a_32_u32(dt_hash, d_tot);
    kt_hash = fnv1a_32_u32(kt_hash, k_tot);
  }

  struct OracleRecord hrec;
  hrec.kind = ORACLE_REC_DANGER_HASH;
  hrec.tick = tick;
  hrec.a = danger_hash;
  hrec.b = deduct_hash;
  hrec.c = dt_hash;
  hrec.d = kt_hash;
  hrec.e = clamp_u16(reg_cnt) | (clamp_u16(nz_danger_regs) << 16);
  hrec.f = clamp_u16(nz_deduct_regs) | (clamp_u16(nz_base_regs) << 16);
  write_record(&hrec);
}

static uint32_t fmix32(uint32_t h) {
  h ^= h >> 16;
  h *= 0x85ebca6bu;
  h ^= h >> 13;
  h *= 0xc2b2ae35u;
  h ^= h >> 16;
  return h;
}

static int is_core_sim_effect_type(uint32_t etype) {
  switch (etype) {
  case 1u:  /* STRAIGHTTHROW */
  case 2u:  /* FIREBALL */
  case 3u:  /* MISSILE / MAGIC SPHERE */
  case 5u:  /* INDIRECTTHROW */
  case 6u:  /* THROWCAST */
  case 7u:  /* STRAIGHTCAST */
  case 11u: /* SPELLEFFECT */
  case 13u: /* EXPLODE */
  case 14u: /* FIRE */
  case 21u: /* LIGHTNING */
  case 25u: /* GOOEY_START */
  case 26u: /* GOOEY_NORM */
  case 27u: /* GOOEY_SHRINK */
  case 30u: /* AGENT3 / LOF_PARTICLE */
  case 33u: /* TOTEM */
  case 35u: /* METEOR_FALL */
  case 36u: /* METEOR_EXPLODE */
  case 56u: /* TANGLE_VINE */
  case 62u: /* PORTAL */
  case 65u: /* PORTAL_CHAR */
  case 76u: /* BLOOD_LUST */
  case 77u: /* CURE */
    return 1;
  default:
    return 0;
  }
}

static int is_projectile_effect_type(uint32_t etype) {
  switch (etype) {
  case 1u:
  case 2u:
  case 3u:
  case 5u:
  case 6u:
  case 7u:
  case 30u:
  case 35u:
  case 36u:
    return 1;
  default:
    return 0;
  }
}

static void sample_magic_mist_hash(uint32_t tick) {
  if (tick == 0u || tick == g_last_mist_hash_tick)
    return;
  g_last_mist_hash_tick = tick;

  /* g_magicMist (0x006a49c0): +0x00 cells (stride 6: u16 ttl, s8 zMax, s8 zMin, s8 frame, s8 delay),
   * +0x04 cellCount (W*H), +0x08 phase (0/1), +0x0c activeFlag, +0x10 reportedActiveCount. */
  uint32_t cells_ptr = read_u32_safe(0x006a49c0u);
  uint32_t cell_count = read_u32_safe(0x006a49c4u);
  uint32_t phase = read_u32_safe(0x006a49c8u) & 1u;
  uint32_t active_flag = read_u32_safe(0x006a49ccu) != 0u ? 1u : 0u;
  uint32_t reported_active = read_u32_safe(0x006a49d0u);

  uint32_t geom_hash = 2166136261u;
  uint32_t full_hash = 2166136261u;
  uint32_t active_cols = 0u;
  uint32_t ttl_sum = 0u;

  if (cells_ptr >= 0x00010000u && cells_ptr <= 0x7fff0000u &&
      cell_count > 0u && cell_count <= 65536u &&
      cell_count * 6u <= (0x7fff0000u - cells_ptr)) {
    const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)cells_ptr;
    for (uint32_t idx = 0u; idx < cell_count; ++idx) {
      uint32_t off = idx * 6u;
      uint32_t ttl = (uint32_t)p[off] | ((uint32_t)p[off + 1u] << 8);
      if (ttl == 0u)
        continue;
      uint32_t zmax_b = (uint32_t)p[off + 2u];
      uint32_t zmin_b = (uint32_t)p[off + 3u];
      uint32_t packed = (idx & 0xffffu) | (zmin_b << 16) | (zmax_b << 24);
      geom_hash = fnv1a_32_u32(geom_hash, packed);
      full_hash = fnv1a_32_u32(full_hash, packed);
      full_hash = fnv1a_32_u32(full_hash, ttl);
      ++active_cols;
      ttl_sum += ttl;
    }
  } else {
    cell_count = 0u;
  }

  if (active_cols == 0u) {
    geom_hash = 0u;
    full_hash = 0u;
  }

  struct OracleRecord rec;
  rec.kind = ORACLE_REC_MAGIC_MIST_HASH;
  rec.tick = tick;
  rec.a = geom_hash;
  rec.b = full_hash;
  rec.c = active_cols;
  rec.d = ttl_sum;
  rec.e = (active_flag & 1u) | ((phase & 1u) << 1) | (clamp_u16(reported_active) << 16);
  rec.f = cell_count;
  write_record(&rec);
}

static void sample_pop_timers_hash(uint32_t tick) {
  if (tick == 0u || tick == g_last_pop_timers_tick)
    return;
  g_last_pop_timers_tick = tick;

  /* g_map (0x006c5490): +0x1b0 lastSeenHolder[15][8], +0x390 ticksSinceSeen[15][8],
   * +0x80 manaSpriteAnchorCount, +0x7f8 activeManaSprites.
   * 0x006e9864 scanCursor, g_world+0xfdea (0x006db962) nextManaSpriteTick,
   * 0x006a2890 maxManaSprites, 0x00657cdc manaSpriteRegenRate. */
  uint32_t timers_hash = 2166136261u;
  uint32_t holders_hash = 2166136261u;
  uint32_t seen_count = 0u;
  for (uint32_t p = 0u; p < 15u; ++p) {
    for (uint32_t o = 0u; o < 8u; ++o) {
      uint32_t idx = p * 8u + o;
      uint32_t age = read_u32_safe(0x006c5820u + idx * 4u);
      uint32_t holder = read_u32_safe(0x006c5640u + idx * 4u);
      timers_hash = fnv1a_32_u32(timers_hash, age);
      holders_hash = fnv1a_32_u32(holders_hash, holder);
      if (age < tick)
        ++seen_count;
    }
  }
  uint32_t next_ms_tick = read_u32_safe(0x006db962u);
  uint32_t active_ms = read_u32_safe(0x006c5c88u);
  uint32_t anchor_cnt = read_u32_safe(0x006c5510u);
  uint32_t scan_cursor = read_u32_safe(0x006e9864u) & 0xffu;
  uint32_t max_ms = read_u32_safe(0x006a2890u);
  uint32_t regen_rate = read_u32_safe(0x00657cdcu);

  struct OracleRecord rec;
  rec.kind = ORACLE_REC_POP_TIMERS_HASH;
  rec.tick = tick;
  rec.a = timers_hash;
  rec.b = holders_hash;
  rec.c = next_ms_tick;
  rec.d = clamp_u16(active_ms) | (clamp_u16(anchor_cnt) << 16);
  rec.e = clamp_u16(seen_count) | (scan_cursor << 16) | (clamp_u8(max_ms) << 24);
  rec.f = regen_rate;
  write_record(&rec);
}

static void sample_effect_pool_hash(uint32_t tick) {
  if (tick == 0u || tick == g_last_effect_pool_tick)
    return;
  g_last_effect_pool_tick = tick;

  uint32_t ebase = read_u32_safe(0x00689498u);
  uint32_t ecap = read_u32_safe(0x0068949cu);
  uint32_t ehi = read_u32_safe(0x006898dcu);

  uint16_t type_counts[89];
  for (uint32_t i = 0u; i < 89u; ++i)
    type_counts[i] = 0u;

  uint32_t all_hash = 0u;
  uint32_t core_hash = 0u;
  uint32_t all_count = 0u;
  uint32_t core_count = 0u;
  uint32_t fire_count = 0u;
  uint32_t proj_count = 0u;

  if (ebase >= 0x00010000u && ecap > 0u && ecap <= 8192u) {
    uint32_t limit = (ehi < ecap) ? ehi : ecap;
    if (limit > 4096u)
      limit = 4096u;
    for (uint32_t slot = 0u; slot < limit; ++slot) {
      uint32_t ep = ebase + slot * 0x22eu;
      if (read_u32_safe(ep + 0x04u) == 0u)
        continue;
      uint32_t etype = read_u32_safe(ep + 0x28u);
      uint32_t spell_id = read_u32_safe(ep + 0x4cu);
      uint32_t tx = read_u32_safe(ep + 0x08u) & 0xffu;
      uint32_t ty = read_u32_safe(ep + 0x0cu) & 0xffu;
      uint32_t tz = read_u32_safe(ep + 0x10u) & 0xffu;

      uint32_t h = fnv1a_32_u32(2166136261u, (etype & 0xffu) | ((spell_id & 0xffffu) << 16));
      h = fnv1a_32_u32(h, tx | (ty << 8) | (tz << 16));
      uint32_t mh = fmix32(h);
      all_hash += mh;
      ++all_count;
      if (etype < 89u && type_counts[etype] < 0xffffu)
        ++type_counts[etype];
      if (is_core_sim_effect_type(etype)) {
        core_hash += mh;
        ++core_count;
      }
      if (etype == 14u)
        ++fire_count;
      if (is_projectile_effect_type(etype))
        ++proj_count;
    }
  }

  uint32_t distinct_types = 0u;
  uint32_t hist_hash = 0u;
  if (all_count > 0u) {
    hist_hash = 2166136261u;
    for (uint32_t i = 0u; i < 89u; ++i) {
      if (type_counts[i] > 0u)
        ++distinct_types;
      hist_hash = fnv1a_32_u32(hist_hash, (uint32_t)type_counts[i]);
    }
  }

  struct OracleRecord rec;
  rec.kind = ORACLE_REC_EFFECT_POOL_HASH;
  rec.tick = tick;
  rec.a = all_hash;
  rec.b = hist_hash;
  rec.c = core_hash;
  rec.d = clamp_u16(all_count) | (clamp_u16(core_count) << 16);
  rec.e = clamp_u16(distinct_types) | (clamp_u16(ehi) << 16);
  rec.f = clamp_u16(fire_count) | (clamp_u16(proj_count) << 16);
  write_record(&rec);
}

static void sample_door_trap_portal(uint32_t tick) {
  if (tick == 0u || tick == g_last_door_trap_portal_tick)
    return;
  g_last_door_trap_portal_tick = tick;

  /* 1. Doors: map cell flags 0x0080 (unlocked closed door) & 0x0100 (locked closed door). */
  uint32_t mw = read_u32_safe(0x006c5494u);
  uint32_t mh = read_u32_safe(0x006c5498u);
  uint32_t ml = read_u32_safe(0x006c549cu);
  uint32_t cells_base = read_u32_safe(0x006c54dcu);
  uint32_t doors_hash = 2166136261u;
  uint32_t unlocked_door_cells = 0u;
  uint32_t locked_door_cells = 0u;
  if (cells_base >= 0x00010000u && mw > 0u && mw <= 256u && mh > 0u && mh <= 256u &&
      ml > 0u && ml <= 32u) {
    uint32_t total = mw * mh * ml;
    if (total > 0u && total <= 1048576u) {
      for (uint32_t idx = 0u; idx < total; ++idx) {
        uint32_t flags10 = (uint32_t)read_u16_safe(cells_base + idx * 12u + 10u);
        uint32_t df = flags10 & 0x0180u;
        if (df == 0u)
          continue;
        if ((df & 0x0080u) != 0u)
          ++unlocked_door_cells;
        if ((df & 0x0100u) != 0u)
          ++locked_door_cells;
        doors_hash = fnv1a_32_u32(doors_hash, (idx & 0xffffffu) | ((df >> 7) << 24));
      }
    }
  }
  if (unlocked_door_cells == 0u && locked_door_cells == 0u)
    doors_hash = 0u;

  /* 2. Traps: valid EVT events with eventType == 5 (TRAP). */
  uint32_t evt_base = read_u32_safe(0x006f3a70u);
  uint32_t evt_count = read_u32_safe(0x006f3a78u);
  uint32_t traps_hash = 2166136261u;
  uint32_t trap_total = 0u;
  uint32_t trap_active = 0u;
  uint32_t trap_completed = 0u;
  if (evt_base >= 0x00010000u && evt_count > 0u && evt_count <= 512u) {
    for (uint32_t i = 0u; i < evt_count; ++i) {
      uint32_t ep = evt_base + i * 0x47cu;
      if (read_u32_safe(ep + 0x000u) == 0u)
        continue;
      if ((read_u32_safe(ep + 0x004u) & 0x7fu) != 5u)
        continue;
      uint32_t st = read_u32_safe(ep + 0x008u) & 0xffu;
      uint32_t rem = (st == 2u) ? 0u : read_u32_safe(ep + 0x00cu);
      ++trap_total;
      if (st == 2u)
        ++trap_completed;
      else if (st == 1u)
        ++trap_active;
      traps_hash = fnv1a_32_u32(traps_hash, ((i + 1u) & 0xffffu) | (st << 16));
      traps_hash = fnv1a_32_u32(traps_hash, rem);
    }
  }
  if (trap_total == 0u)
    traps_hash = 0u;

  /* 3. Portals: active ground portal effects (ET 62 / ET 65) + aux (ET 63 / ET 78) + 0x006dbc26. */
  uint32_t portals_hash = 0u;
  uint32_t open_portals = 0u;
  uint32_t portal_aux = 0u;
  uint32_t ebase = read_u32_safe(0x00689498u);
  uint32_t ecap = read_u32_safe(0x0068949cu);
  uint32_t ehi = read_u32_safe(0x006898dcu);
  if (ebase >= 0x00010000u && ecap > 0u && ecap <= 8192u) {
    uint32_t limit = (ehi < ecap) ? ehi : ecap;
    if (limit > 4096u)
      limit = 4096u;
    for (uint32_t s = 0u; s < limit; ++s) {
      uint32_t ep = ebase + s * 0x22eu;
      if (read_u32_safe(ep + 0x04u) == 0u)
        continue;
      uint32_t etype = read_u32_safe(ep + 0x28u);
      if (etype == 62u || etype == 65u) {
        uint32_t tx = read_u32_safe(ep + 0x08u) & 0xffu;
        uint32_t ty = read_u32_safe(ep + 0x0cu) & 0xffu;
        uint32_t tz = read_u32_safe(ep + 0x10u) & 0xffu;
        portals_hash += fmix32(fnv1a_32_u32(2166136261u, tx | (ty << 8) | (tz << 16) | (etype << 24)));
        ++open_portals;
      } else if (etype == 63u || etype == 78u) {
        ++portal_aux;
      }
    }
  }
  uint32_t portal_active_flag = (read_u8_safe(0x006dbc26u) != 0u) ? 1u : 0u;

  struct OracleRecord rec;
  rec.kind = ORACLE_REC_DOOR_TRAP_PORTAL;
  rec.tick = tick;
  rec.a = doors_hash;
  rec.b = traps_hash;
  rec.c = portals_hash;
  rec.d = clamp_u16(unlocked_door_cells) | (clamp_u16(locked_door_cells) << 16);
  rec.e = clamp_u8(trap_total) | (clamp_u8(trap_active) << 8) |
          (clamp_u8(trap_completed) << 16) | (clamp_u8(open_portals) << 24);
  rec.f = (portal_active_flag & 1u) | (clamp_u16(portal_aux) << 16);
  write_record(&rec);
}

static void sample_order_route_hash(uint32_t tick) {
  if (tick == 0u || tick == g_last_order_route_tick)
    return;
  g_last_order_route_tick = tick;

  uint32_t cbase = read_u32_safe(0x006def58u);
  uint32_t ccap = read_u32_safe(0x006def5cu);
  uint32_t chi = read_u32_safe(0x006df180u);

  uint32_t facing_hash = 2166136261u;
  uint32_t route_hash = 2166136261u;
  uint32_t order_hash = 2166136261u;
  uint32_t living_count = 0u;
  uint32_t routing_count = 0u;
  uint32_t moving_count = 0u;
  uint32_t ordered_creatures = 0u;
  uint32_t total_orders = 0u;
  uint32_t following_count = 0u;

  if (cbase >= 0x00010000u && ccap > 0u && ccap <= 512u) {
    uint32_t limit = (chi < ccap) ? chi : ccap;
    if (limit > 256u)
      limit = 256u;
    for (uint32_t slot = 0u; slot < limit; ++slot) {
      uint32_t cp = cbase + slot * 0xe4bu;
      if (read_u32_safe(cp + 0x04u) == 0u)
        continue;
      if (read_u32_safe(cp + 0x00u) != slot)
        continue;
      if ((int32_t)read_u32_safe(cp + 0xe4u) <= 0)
        continue;
      ++living_count;

      uint32_t facing = read_u32_safe(cp + 0x608u) & 7u;
      uint32_t behavior = read_u32_safe(cp + 0x5ecu) & 0xffu;
      uint32_t substate = read_u32_safe(cp + 0x684u) & 0xffu;
      uint32_t motion_active = (read_u32_safe(cp + 0x618u) != 0u) ? 1u : 0u;
      uint32_t route_present = (read_u32_safe(cp + 0xb8bu) != 0u) ? 1u : 0u;
      uint32_t route_phase = read_u32_safe(cp + 0x688u) & 0xffu;
      int32_t follow_raw = (int32_t)read_u32_safe(cp + 0x906u);
      uint32_t follow_packed = (follow_raw >= 0 && follow_raw < 255) ? (uint32_t)follow_raw : 0xffu;

      facing_hash = fnv1a_32_u32(
          facing_hash,
          (slot & 0xffffu) | (facing << 16) | (motion_active << 20) |
              (route_present << 21) | (substate << 24));

      if (route_present != 0u)
        ++routing_count;
      if (motion_active != 0u)
        ++moving_count;
      if (follow_raw >= 0)
        ++following_count;

      if (route_present != 0u || behavior == 2u || follow_raw >= 0) {
        uint32_t rdx = read_u32_safe(cp + 0x96bu) & 0xffu;
        uint32_t rdy = read_u32_safe(cp + 0x96fu) & 0xffu;
        uint32_t rdz = read_u32_safe(cp + 0x973u) & 0xffu;
        route_hash = fnv1a_32_u32(
            route_hash, (slot & 0xffffu) | (route_phase << 16) | (route_present << 24));
        route_hash = fnv1a_32_u32(
            route_hash, rdx | (rdy << 8) | (rdz << 16) | (follow_packed << 24));
      }

      uint32_t list_ptr = read_u32_safe(cp + 0x8f9u);
      uint32_t ord_cnt = (list_ptr >= 0x00010000u) ? read_u32_safe(list_ptr + 8u) : 0u;
      if (ord_cnt > 32u)
        ord_cnt = 0u;
      if (ord_cnt > 0u) {
        uint32_t head = read_u32_safe(list_ptr + 4u);
        uint32_t cur = read_u32_safe(cp + 0x8fdu);
        if (cur < 0x00010000u || cur == head)
          cur = (head >= 0x00010000u) ? read_u32_safe(head) : 0u;
        uint32_t h_kind = 0u, h_dx = 0u, h_dy = 0u, h_dz = 0u, h_tgt = 0xffu;
        if (cur >= 0x00010000u && cur != head) {
          h_kind = read_u32_safe(cur + 8u) & 0xffu;
          h_dx = read_u32_safe(cur + 12u) & 0xffu;
          h_dy = read_u32_safe(cur + 16u) & 0xffu;
          h_dz = read_u32_safe(cur + 20u) & 0xffu;
          int32_t tr = (int32_t)read_u32_safe(cur + 24u);
          if (tr >= 0 && tr < 255)
            h_tgt = (uint32_t)tr;
        }
        ++ordered_creatures;
        total_orders += ord_cnt;
        order_hash = fnv1a_32_u32(
            order_hash, (slot & 0xffffu) | (clamp_u8(ord_cnt) << 16) | (h_kind << 24));
        order_hash = fnv1a_32_u32(
            order_hash, h_dx | (h_dy << 8) | (h_dz << 16) | (h_tgt << 24));
      }
    }
  }

  if (living_count == 0u)
    facing_hash = 0u;
  if (routing_count == 0u && following_count == 0u && route_hash == 2166136261u)
    route_hash = 0u;
  if (total_orders == 0u)
    order_hash = 0u;

  struct OracleRecord rec;
  rec.kind = ORACLE_REC_ORDER_ROUTE_HASH;
  rec.tick = tick;
  rec.a = facing_hash;
  rec.b = route_hash;
  rec.c = order_hash;
  rec.d = clamp_u16(living_count) | (clamp_u16(routing_count) << 16);
  rec.e = clamp_u16(moving_count) | (clamp_u16(ordered_creatures) << 16);
  rec.f = clamp_u16(total_orders) | (clamp_u16(following_count) << 16);
  write_record(&rec);
}

static void sample_owner_brain_hash(uint32_t tick) {
  if (tick == 0u || tick == g_last_owner_brain_tick)
    return;
  g_last_owner_brain_tick = tick;

  static const uint32_t kBrainBases[2] = {0x00690600u, 0x00644550u};
  for (uint32_t b = 0u; b < 2u; ++b) {
    uint32_t base = kBrainBases[b];
    uint32_t clock = read_u32_safe(base + 0x14u);
    uint32_t phase = read_u32_safe(base + 0x11dabu) & 0xffu;

    uint32_t src_beg = read_u32_safe(base + 0x1eu);
    uint32_t src_end = read_u32_safe(base + 0x22u);
    uint32_t src_cnt = 0u;
    if (src_beg >= 0x00010000u && src_end >= src_beg && (src_end - src_beg) <= 4096u)
      src_cnt = (src_end - src_beg) >> 2;

    uint32_t pr_beg = read_u32_safe(base + 0x11db7u);
    uint32_t pr_end = read_u32_safe(base + 0x11dbbu);
    uint32_t pending_roots = 0u;
    if (pr_beg >= 0x00010000u && pr_end >= pr_beg && (pr_end - pr_beg) <= 4096u)
      pending_roots = (pr_end - pr_beg) >> 2;

    uint32_t q0 = read_u32_safe(base + 0x56u);
    uint32_t q1 = read_u32_safe(base + 0x86u);
    uint32_t q2 = read_u32_safe(base + 0xb6u);
    uint32_t next_serial = read_u32_safe(base + 0xcau);

    uint32_t active_map = base + 0xbau;
    uint32_t active_tasks = read_u32_safe(active_map + 12u);
    if (active_tasks > 512u)
      active_tasks = 0u;
    uint32_t exec_pending = read_u32_safe(base + 0x11dc3u + 12u);
    if (exec_pending > 512u)
      exec_pending = 0u;

    uint8_t kind_hist[64];
    for (uint32_t k = 0u; k < 64u; ++k)
      kind_hist[k] = 0u;
    uint32_t tasks_hash = 0u;
    uint32_t visited = 0u;

    if (active_tasks > 0u) {
      uint32_t head = read_u32_safe(active_map + 4u);
      uint32_t root = (head >= 0x00010000u) ? read_u32_safe(head + 4u) : 0u;
      /* MSVC6 std::map (_Tree): head+0 is _Lmost, whose _Left (+0) is the _Nil sentinel. */
      uint32_t lmost = (head >= 0x00010000u) ? read_u32_safe(head + 0u) : 0u;
      uint32_t nil_node =
          (lmost >= 0x00010000u && lmost != head) ? read_u32_safe(lmost + 0u) : head;
      if (root >= 0x00010000u && root != head && root != nil_node) {
        uint32_t stack[64];
        uint32_t sp = 0u;
        stack[sp++] = root;
        while (sp > 0u && visited < active_tasks && visited < 128u) {
          uint32_t node = stack[--sp];
          if (node < 0x00010000u || node == head || node == nil_node)
            continue;
          ++visited;
          uint32_t tptr = read_u32_safe(node + 0x10u);
          if (tptr >= 0x00010000u) {
            uint32_t tkind = read_u32_safe(tptr + 0x04u) & 0xffu;
            uint32_t texpires = read_u32_safe(tptr + 0x10u);
            uint32_t tresult = read_u8_safe(tptr + 0x14u) ? 1u : 0u;
            uint32_t towner = read_u32_safe(tptr + 0x27u) & 0xffu;
            if (tkind < 64u && kind_hist[tkind] < 255u)
              ++kind_hist[tkind];
            uint32_t th = fnv1a_32_u32(2166136261u, tkind | (towner << 8) | (tresult << 16));
            th = fnv1a_32_u32(th, texpires);
            tasks_hash += fmix32(th);
          }
          uint32_t right = read_u32_safe(node + 8u);
          uint32_t left = read_u32_safe(node + 0u);
          if (right >= 0x00010000u && right != head && right != nil_node && sp < 64u)
            stack[sp++] = right;
          if (left >= 0x00010000u && left != head && left != nil_node && sp < 64u)
            stack[sp++] = left;
        }
      }
    }

    uint32_t kind_hist_hash = 0u;
    if (visited > 0u) {
      kind_hist_hash = 2166136261u;
      for (uint32_t k = 0u; k < 64u; ++k)
        kind_hist_hash = fnv1a_32_byte(kind_hist_hash, kind_hist[k]);
    }

    struct OracleRecord rec;
    rec.kind = ORACLE_REC_OWNER_BRAIN_HASH;
    rec.tick = tick;
    rec.a = (b & 0x0fu) | (1u << 4) | (phase << 8) | (clamp_u16(clock) << 16);
    rec.b = tasks_hash;
    rec.c = kind_hist_hash;
    rec.d = clamp_u16(src_cnt) | (clamp_u16(active_tasks) << 16);
    rec.e = clamp_u16(pending_roots) | (clamp_u16(exec_pending) << 16);
    rec.f = clamp_u8(q0) | (clamp_u8(q1) << 8) | (clamp_u8(q2) << 16) | ((next_serial & 0xffu) << 24);
    write_record(&rec);
  }
}

void oracle_on_world_update(uint32_t ecx_this, uint32_t *esp_entry) {
  (void)ecx_this;
  (void)esp_entry;
  ++g_world_ticks_seen;
  uint32_t tick = current_game_tick();

  if (g_stop_tick_cap > 0u && !g_stop_tick_applied && tick >= 1u) {
    *(volatile uint32_t *)(uintptr_t)0x006e1f14u = g_stop_tick_cap;
    g_stop_tick_applied = 1u;
  }
  if (g_mana_sprite_regen_override > 0u && !g_mana_sprite_regen_applied && tick >= 1u) {
    *(volatile uint32_t *)(uintptr_t)0x00657cdcu = g_mana_sprite_regen_override;
    *(volatile uint32_t *)(uintptr_t)0x006db962u = tick + g_mana_sprite_regen_override;
    g_mana_sprite_regen_applied = 1u;
  }

  /* Pause for host Xvfb screenshot capture right after tick rendered & flipped. */
  handle_scheduled_captures(tick);

  /* Optional deterministic dialogue auto-dismissal via exact Chaos.exe SpeechBox::Advance
   * (0x00574980, __thiscall on 0x006c4838; verified prologue 56 8b f1 57 8b 7e 6d 85 ff). */
  if (g_auto_dismiss_dialogue) {
    uint8_t sp_active = read_u8_safe(0x006c4838u + 0x21u);
    uint8_t sp_closing = read_u8_safe(0x006c4838u + 0x22u);
    uint8_t sp_card = read_u8_safe(0x006c4838u + 0x23u);
    if (sp_active && !sp_closing && sp_card &&
        read_u32_safe(0x00574980u) == 0x57f18b56u &&
        read_u32_safe(0x00574984u) == 0x856d7e8bu) {
      typedef void (__attribute__((thiscall)) *SpeechAdvanceFn)(void *);
      ((SpeechAdvanceFn)0x00574980u)((void *)0x006c4838u);
    }
  }

  /* Emit exhaustive Tick-1 struct/init dump once when target tick is reached. */
  if (g_init_dump_enabled && !g_init_dump_done && tick >= g_init_dump_target_tick) {
    emit_init_table_dump(tick);
  }

  /* Inject deterministic engine commands right before World::Update Phase 1 (ProcessFrame). */
  dispatch_scheduled_commands(tick);

  /* Sample camera coordinates & dialogue pause state on every change (even while paused!). */
  sample_camera_and_dialogue(tick, (g_world_ticks_seen % 15u) == 1u);
  /* Sample active effect fine (x, y, z) trajectories once per simulation tick. */
  sample_active_effect_trajectories(tick);
  /* Sample per-tick wizard/creature/PoP/status simulation snapshot once per simulation tick. */
  sample_sim_state_snapshot(tick);
  /* Sample per-tick FOW shroud/live grid FNV-1a hashes & per-owner visibility counts. */
  sample_fow_hash(tick);
  /* Sample per-tick terrain cell (kind/door/hazard flags), full 3D terrain checksum, and WorldObject/artifact deltas. */
  sample_world_deltas(tick);
  /* Sample per-tick full wizard spellbook / cooldown / ingredient / talisman / XP & campaign carry-over state. */
  sample_wizard_and_campaign_state(tick);
  /* Sample per-tick 8x8 diplomacy / alliance / shared-vision / friendly-fire matrix. */
  sample_diplomacy_matrix(tick);
  /* Sample per-tick regional danger & friendly-deduction threat-map checksums. */
  sample_regional_danger_hash(tick);
  /* Sample per-tick Magic Mist grid hash, PoP 15x8 timer/mana-sprite state,
   * full 89-type EffectManager pool hash, doors/traps/portals, creature order/route/facing,
   * and dual OwnerBrain (0x690600 / 0x644550) internal state hashes. */
  sample_magic_mist_hash(tick);
  sample_pop_timers_hash(tick);
  sample_effect_pool_hash(tick);
  sample_door_trap_portal(tick);
  sample_order_route_hash(tick);
  sample_owner_brain_hash(tick);
  /* Track every EVT event state / remainingActions transition across the mission. */
  sample_evt_transitions(tick);
  /* Track mission victory/defeat, XP awards, player inventory/items, and active portals. */
  sample_mission_milestones(tick);
  /* Track Quick Battle per-owner kills, deaths, score, lives, respawnTick, and Mana Sprites. */
  sample_qb_player_states(tick);

  /* Log tick 1..120 every tick, then every 5th tick to stay compact on long runs
   * (unless unbounded logging is enabled for full-mission SpeechBox/sim tracking). */
  if (!g_unbounded_log_enabled && g_world_ticks_seen > 120u && (g_world_ticks_seen % 5u) != 0u)
    return;

  uint32_t cam_rot = (uint32_t)read_u8_safe(0x00689961u);
  uint32_t effect_hi = read_u32_safe(0x006898dcu);
  uint32_t creature_cnt = read_u32_safe(0x006df180u);
  uint32_t creatures_base = read_u32_safe(0x006def58u);
  uint32_t player_hp = 0;
  uint32_t player_xyz = 0;
  if (creatures_base >= 0x00010000u && creature_cnt > 0u && creature_cnt <= 256u) {
    player_hp = read_u32_safe(creatures_base + 0xe4u);
    uint32_t px = read_u32_safe(creatures_base + 0x08u) & 0xffu;
    uint32_t py = read_u32_safe(creatures_base + 0x0cu) & 0xffu;
    uint32_t pz = read_u32_safe(creatures_base + 0x10u) & 0xffu;
    player_xyz = px | (py << 8) | (pz << 16);
  }

  struct OracleRecord rec;
  rec.kind = ORACLE_REC_WORLD_TICK;
  rec.tick = tick;
  rec.a = g_world_ticks_seen;
  rec.b = cam_rot;
  rec.c = effect_hi;
  rec.d = creature_cnt;
  rec.e = player_hp;
  rec.f = player_xyz;
  write_record(&rec);
}

void oracle_on_effect_set_type(uint32_t ecx_this, const uint32_t *esp_entry) {
  uint32_t effect_type = esp_entry[1];
  uint32_t spell_id = 0;
  uint32_t x = 0, y = 0, z = 0;
  uint32_t ani_ord = 0;
  if (ecx_this >= 0x00010000u && ecx_this < 0x7fff0000u) {
    spell_id = read_u32_safe(ecx_this + 0x4cu);
    x = read_u32_safe(ecx_this + 0x2cu);
    y = read_u32_safe(ecx_this + 0x30u);
    z = read_u32_safe(ecx_this + 0x34u);
    ani_ord = read_u32_safe(ecx_this + 0x24u);
  }
  struct OracleRecord rec;
  rec.kind = ORACLE_REC_EFFECT_SET_TYPE;
  rec.tick = current_game_tick();
  rec.a = effect_type;
  rec.b = spell_id;
  rec.c = x;
  rec.d = y;
  rec.e = z;
  rec.f = ani_ord;
  write_record(&rec);
}

void oracle_on_play_sound_2d(uint32_t ecx_this, const uint32_t *esp_entry) {
  (void)ecx_this;
  struct OracleRecord rec;
  rec.kind = ORACLE_REC_SOUND_2D;
  rec.tick = current_game_tick();
  rec.a = esp_entry[1]; /* soundId */
  rec.b = esp_entry[2]; /* channel/flags */
  rec.c = esp_entry[3]; /* volume */
  rec.d = esp_entry[4]; /* pan */
  rec.e = esp_entry[0]; /* caller return VA */
  rec.f = GetTickCount();
  write_record(&rec);
}

void oracle_on_play_spell_sound(uint32_t ecx_this, const uint32_t *esp_entry) {
  (void)ecx_this;
  struct OracleRecord rec;
  rec.kind = ORACLE_REC_SOUND_SPELL_CAST;
  rec.tick = current_game_tick();
  rec.a = esp_entry[1]; /* spellId */
  rec.b = esp_entry[2]; /* x */
  rec.c = esp_entry[3]; /* y */
  rec.d = esp_entry[4]; /* z */
  rec.e = esp_entry[5]; /* isGlobal */
  rec.f = esp_entry[0]; /* caller return VA */
  write_record(&rec);
}

void oracle_on_play_sound_3d(uint32_t ecx_this, const uint32_t *esp_entry) {
  (void)ecx_this;
  struct OracleRecord rec;
  rec.kind = ORACLE_REC_SOUND_3D;
  rec.tick = current_game_tick();
  rec.a = esp_entry[1]; /* soundId */
  rec.b = esp_entry[2]; /* x */
  rec.c = esp_entry[3]; /* y */
  rec.d = esp_entry[4]; /* z */
  rec.e = esp_entry[5]; /* dedupeFlag */
  rec.f = esp_entry[0]; /* caller return VA */
  write_record(&rec);
}

void oracle_on_anim_start_seq(uint32_t ecx_this, const uint32_t *esp_entry) {
  if (!g_unbounded_log_enabled && g_anim_records_written >= 20000u)
    return;
  uint32_t seq = esp_entry[1];
  uint32_t flags = esp_entry[2];
  uint32_t tick = current_game_tick();
  if (ecx_this == g_last_anim_this && seq == g_last_anim_seq && tick == g_last_anim_tick)
    return;
  g_last_anim_this = ecx_this;
  g_last_anim_seq = seq;
  g_last_anim_tick = tick;

  uint32_t owner_kind = 0u; /* 0=other/Hermes/UI, 1=creature, 2=effect */
  uint32_t species_or_type = 0xffu;
  uint32_t slot = 0u;
  uint32_t field_off = 0u;
  uint32_t action_or_spell = 0u;

  uint32_t creatures_base = read_u32_safe(0x006def58u);
  uint32_t creature_cap = read_u32_safe(0x006def5cu);
  if (creatures_base >= 0x00010000u && creature_cap > 0u && creature_cap <= 512u &&
      ecx_this >= creatures_base && ecx_this < creatures_base + creature_cap * 0xe4bu) {
    owner_kind = 1u;
    uint32_t rel = ecx_this - creatures_base;
    slot = rel / 0xe4bu;
    field_off = rel % 0xe4bu;
    uint32_t cptr = creatures_base + slot * 0xe4bu;
    uint32_t spec_ptr = read_u32_safe(cptr + 0xacu);
    species_or_type = (spec_ptr >= 0x00010000u) ? (read_u32_safe(spec_ptr) & 0xffu) : 0xffu;
    action_or_spell = read_u32_safe(cptr + 0x5fcu) & 0xffffu;
  } else {
    uint32_t effects_base = read_u32_safe(0x00689498u);
    uint32_t effect_cap = read_u32_safe(0x0068949cu);
    if (effects_base >= 0x00010000u && effect_cap > 0u && effect_cap <= 8192u &&
        ecx_this >= effects_base && ecx_this < effects_base + effect_cap * 0x22eu) {
      owner_kind = 2u;
      uint32_t rel = ecx_this - effects_base;
      slot = rel / 0x22eu;
      field_off = rel % 0x22eu;
      uint32_t eptr = effects_base + slot * 0x22eu;
      species_or_type = read_u32_safe(eptr + 0x28u) & 0xffu;
      action_or_spell = read_u32_safe(eptr + 0x4cu) & 0xffffu;
    }
  }

  ++g_anim_records_written;
  struct OracleRecord rec;
  rec.kind = ORACLE_REC_ANIM_SEQ;
  rec.tick = tick;
  rec.a = (owner_kind << 24) | ((species_or_type & 0xffu) << 16) | (slot & 0xffffu);
  rec.b = seq;
  rec.c = (action_or_spell << 16) | (flags & 0xffffu);
  rec.d = field_off;
  rec.e = esp_entry[0]; /* caller return VA */
  rec.f = ecx_this;
  write_record(&rec);
}

/* NoCD Chaos.exe (40209ca7) map-gen section-stitcher GetTickCount()->R250::Seed return VAs
 * (0x4e8705 and 0x4e8a6a). Note: 0x4a1c25/0x4a1c57 are encrypted .CFG decoders and MUST NOT
 * be overridden. Increment g_mapgen_seed_attempt per call so stitcher retries stay 100%
 * deterministic without looping on a single seed. */
static int is_mapgen_seed_caller(uint32_t caller_va) {
  return caller_va == 0x004e870au || caller_va == 0x004e8a6fu;
}

void oracle_on_prng_seed(uint32_t ecx_this, uint32_t *esp_entry) {
  uint32_t orig_seed = esp_entry[1];
  uint32_t eff_seed = orig_seed;
  uint32_t flags = 0u;
  uint32_t caller_va = esp_entry[0];
  if (g_prng_seed_override_enabled) {
    if (is_sim_prng_instance(ecx_this)) {
      eff_seed = g_prng_seed_override_val;
      esp_entry[1] = eff_seed;
      flags |= 1u;
      /* Chaos.exe 0x004709ae..0x004709be seeds mainRng from g_battleRandomSeed (0x00656624),
       * and 0x00470b53 passes 0x00656624 directly to Map::GenerateRegion (0x004eda90).
       * Synchronize 0x00656624 here so Wine stitches random sections with the exact seed. */
      if (caller_va == 0x004709beu) {
        *(volatile uint32_t *)(uintptr_t)0x00656624u = eff_seed;
      }
    } else if (is_mapgen_seed_caller(caller_va)) {
      eff_seed = g_prng_seed_override_val + g_mapgen_seed_attempt;
      ++g_mapgen_seed_attempt;
      esp_entry[1] = eff_seed;
      flags |= 1u;
    }
  }
  if (!g_log_prng_enabled && !g_prng_seed_override_enabled)
    return;
  if (!g_unbounded_log_enabled && g_prng_seed_seq >= 4096u)
    return;
  struct OracleRecord rec;
  rec.kind = ORACLE_REC_PRNG_SEED;
  rec.tick = current_game_tick();
  rec.a = ecx_this;
  rec.b = orig_seed;
  rec.c = eff_seed;
  rec.d = esp_entry[0]; /* caller return VA */
  rec.e = flags;
  rec.f = ++g_prng_seed_seq;
  write_record(&rec);
}

void oracle_on_prng_draw(uint32_t this_ptr, uint32_t caller_va, uint32_t value) {
  if (!g_log_prng_enabled || (!g_unbounded_log_enabled && g_prng_draw_seq >= 120000u))
    return;
  if (!is_sim_prng_instance(this_ptr))
    return;
  uint32_t tick = current_game_tick();
  if (tick == 0u)
    return;
  struct OracleRecord rec;
  rec.kind = ORACLE_REC_PRNG_DRAW;
  rec.tick = tick;
  rec.a = this_ptr;
  rec.b = caller_va;
  rec.c = value;
  rec.d = ++g_prng_draw_seq;
  rec.e = 0u;
  rec.f = 0u;
  write_record(&rec);
}

static int install_detour(uint32_t target_va, const uint8_t *expected, uint32_t len,
                          void *stub, uint8_t *tramp_slot, void **tramp_out) {
  uint8_t *dst = (uint8_t *)(uintptr_t)target_va;
  for (uint32_t i = 0; i < len; ++i) {
    if (dst[i] != expected[i])
      return 0;
  }
  /* Build trampoline: [original bytes (len)] + [E9 rel32 -> target_va + len] */
  for (uint32_t i = 0; i < len; ++i)
    tramp_slot[i] = expected[i];
  tramp_slot[len] = 0xE9u;
  int32_t back_rel = (int32_t)((target_va + len) - ((uint32_t)(uintptr_t)(tramp_slot + len + 5)));
  *(int32_t *)(tramp_slot + len + 1) = back_rel;
  *tramp_out = (void *)tramp_slot;

  DWORD old_prot = 0;
  if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &old_prot))
    return 0;
  dst[0] = 0xE9u;
  int32_t fwd_rel = (int32_t)((uint32_t)(uintptr_t)stub - (target_va + 5u));
  *(int32_t *)(dst + 1) = fwd_rel;
  for (uint32_t i = 5; i < len; ++i)
    dst[i] = 0x90u;
  VirtualProtect(dst, len, old_prot, &old_prot);
  FlushInstructionCache(GetCurrentProcess(), dst, len);
  return 1;
}

static void install_all_hooks(void) {
  static const uint8_t kWorldUpdate[6] = {0x83, 0xec, 0x74, 0x53, 0x55, 0x56};
  static const uint8_t kEffectSetType[10] = {0x8b, 0x44, 0x24, 0x04, 0x81, 0xec, 0x4c, 0x01, 0x00, 0x00};
  static const uint8_t kPlaySound2D[6] = {0x53, 0x55, 0x8b, 0xe9, 0x56, 0x57};
  static const uint8_t kPlaySpellSound[14] = {0x8b, 0x44, 0x24, 0x04, 0xc7, 0x05, 0x90, 0x3d, 0x6f, 0x00, 0x00, 0x00, 0x00, 0x00};
  static const uint8_t kPlaySound3D[6] = {0xa1, 0xb4, 0x01, 0x6b, 0x00, 0x53};
  static const uint8_t kAnimStartSeq[6] = {0x8b, 0x44, 0x24, 0x04, 0x53, 0x56};
  static const uint8_t kPrngSeed[6] = {0x55, 0x8b, 0xec, 0x8b, 0x45, 0x08};
  static const uint8_t kPrngNext[10] = {0x8b, 0x01, 0x56, 0x8b, 0x14, 0x85, 0x40, 0xb9, 0x5e, 0x00};

  uint8_t *page = (uint8_t *)VirtualAlloc(0, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
  if (!page)
    return;

  if (install_detour(0x0046afc0u, kWorldUpdate, 6u, (void *)&oracle_stub_world_update,
                     page + 0u, &g_tramp_world_update))
    g_installed_mask |= (1u << 0);
  if (install_detour(0x00494ab0u, kEffectSetType, 10u, (void *)&oracle_stub_effect_set_type,
                     page + 64u, &g_tramp_effect_set_type))
    g_installed_mask |= (1u << 1);
  if (install_detour(0x0056f000u, kPlaySound2D, 6u, (void *)&oracle_stub_play_sound_2d,
                     page + 128u, &g_tramp_play_sound_2d))
    g_installed_mask |= (1u << 2);
  if (install_detour(0x00571180u, kPlaySpellSound, 14u, (void *)&oracle_stub_play_spell_sound,
                     page + 192u, &g_tramp_play_spell_sound))
    g_installed_mask |= (1u << 3);
  if (install_detour(0x00571310u, kPlaySound3D, 6u, (void *)&oracle_stub_play_sound_3d,
                     page + 256u, &g_tramp_play_sound_3d))
    g_installed_mask |= (1u << 4);
  if (install_detour(0x00464cb0u, kAnimStartSeq, 6u, (void *)&oracle_stub_anim_start_seq,
                     page + 320u, &g_tramp_anim_start_seq))
    g_installed_mask |= (1u << 5);
  if (install_detour(0x0054e170u, kPrngSeed, 6u, (void *)&oracle_stub_prng_seed,
                     page + 384u, &g_tramp_prng_seed))
    g_installed_mask |= (1u << 6);
  if (install_detour(0x0054e200u, kPrngNext, 10u, (void *)&oracle_stub_prng_next,
                     page + 448u, &g_tramp_prng_next))
    g_installed_mask |= (1u << 7);

  FlushInstructionCache(GetCurrentProcess(), page, 512u);
}

static void read_v4_env_controls(void) {
  char buf[512];
  int ok = 0;

  if (GetEnvironmentVariableA("MNM_ORACLE_INIT_DUMP", buf, (DWORD)sizeof(buf)) > 0u) {
    uint32_t v = parse_u32_str(buf, &ok);
    if (ok && v != 0u)
      g_init_dump_enabled = 1u;
  }
  if (GetEnvironmentVariableA("MNM_ORACLE_INIT_DUMP_TICK", buf, (DWORD)sizeof(buf)) > 0u) {
    uint32_t v = parse_u32_str(buf, &ok);
    if (ok && v >= 1u)
      g_init_dump_target_tick = v;
  }
  if (GetEnvironmentVariableA("MNM_ORACLE_PRNG_SEED", buf, (DWORD)sizeof(buf)) > 0u) {
    uint32_t v = parse_u32_str(buf, &ok);
    if (ok) {
      g_prng_seed_override_enabled = 1u;
      g_prng_seed_override_val = v;
    }
  }
  if (GetEnvironmentVariableA("MNM_ORACLE_LOG_PRNG", buf, (DWORD)sizeof(buf)) > 0u) {
    uint32_t v = parse_u32_str(buf, &ok);
    if (ok && v != 0u)
      g_log_prng_enabled = 1u;
  }
  if (GetEnvironmentVariableA("MNM_ORACLE_UNBOUNDED_LOG", buf, (DWORD)sizeof(buf)) > 0u) {
    uint32_t v = parse_u32_str(buf, &ok);
    if (ok && v != 0u)
      g_unbounded_log_enabled = 1u;
  }
  if (GetEnvironmentVariableA("MNM_ORACLE_STOP_TICK", buf, (DWORD)sizeof(buf)) > 0u) {
    uint32_t v = parse_u32_str(buf, &ok);
    if (ok && v >= 1u)
      g_stop_tick_cap = v;
  }
  if (GetEnvironmentVariableA("MNM_ORACLE_MANASPRITE_REGEN_RATE", buf, (DWORD)sizeof(buf)) > 0u) {
    uint32_t v = parse_u32_str(buf, &ok);
    if (ok && v >= 1u)
      g_mana_sprite_regen_override = v;
  }
  if (GetEnvironmentVariableA("MNM_ORACLE_AUTO_DISMISS_DIALOGUE", buf, (DWORD)sizeof(buf)) > 0u) {
    uint32_t v = parse_u32_str(buf, &ok);
    if (ok && v != 0u)
      g_auto_dismiss_dialogue = 1u;
  }
  if (GetEnvironmentVariableA("MNM_ORACLE_CMD_SCRIPT", buf, (DWORD)sizeof(buf)) > 0u) {
    load_command_script(buf);
  }
  g_capture_dir[0] = 0;
  DWORD cdir_n = GetEnvironmentVariableA("MNM_ORACLE_CAPTURE_DIR", g_capture_dir,
                                         (DWORD)sizeof(g_capture_dir));
  if (cdir_n == 0u || cdir_n >= (DWORD)sizeof(g_capture_dir)) {
    g_capture_dir[0] = 0;
  }
  if (GetEnvironmentVariableA("MNM_ORACLE_CAPTURE_EVERY_TICK", buf, (DWORD)sizeof(buf)) > 0u) {
    uint32_t v = parse_u32_str(buf, &ok);
    if (ok && v >= 1u)
      g_capture_every_tick = v;
  }
  if (GetEnvironmentVariableA("MNM_ORACLE_CAPTURE_START_TICK", buf, (DWORD)sizeof(buf)) > 0u) {
    uint32_t v = parse_u32_str(buf, &ok);
    if (ok)
      g_capture_start_tick = v;
  }
}

__declspec(dllexport) void __cdecl OracleAnchor(void) {}

BOOL __stdcall DllMain(void *instance, DWORD reason, void *reserved) {
  (void)instance;
  (void)reserved;
  if (reason == DLL_PROCESS_ATTACH) {
    char log_path[512];
    DWORD n = GetEnvironmentVariableA("MNM_ORACLE_LOG", log_path, (DWORD)sizeof(log_path));
    if (n > 0u && n < (DWORD)sizeof(log_path)) {
      read_v4_env_controls();
      g_log_handle = CreateFileA(log_path, GENERIC_WRITE, FILE_SHARE_READ, 0,
                                 CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
      if (g_log_handle != INVALID_HANDLE_VALUE) {
        static const uint8_t kHeader[16] = {
            'M', 'N', 'M', 'O', 'R', 'C', 'L', '1',
            4, 0, 0, 0, 32, 0, 0, 0
        };
        DWORD written = 0;
        WriteFile(g_log_handle, kHeader, 16u, &written, 0);
        install_all_hooks();
        struct OracleRecord init_rec;
        init_rec.kind = ORACLE_REC_INIT;
        init_rec.tick = 0;
        init_rec.a = g_installed_mask;
        init_rec.b = 8u;
        init_rec.c = 0x40209ca7u;
        init_rec.d = GetTickCount();
        init_rec.e = (g_init_dump_enabled ? 1u : 0u) |
                     (g_prng_seed_override_enabled ? 2u : 0u) |
                     (g_log_prng_enabled ? 4u : 0u) |
                     ((g_cmd_count & 0xffu) << 8);
        init_rec.f = g_prng_seed_override_val;
        write_record(&init_rec);
        FlushFileBuffers(g_log_handle);
      }
    }
  } else if (reason == DLL_PROCESS_DETACH) {
    if (g_log_handle != INVALID_HANDLE_VALUE) {
      acquire_lock();
      flush_write_buf_locked();
      FlushFileBuffers(g_log_handle);
      CloseHandle(g_log_handle);
      g_log_handle = INVALID_HANDLE_VALUE;
      release_lock();
    }
  }
  return 1;
}
