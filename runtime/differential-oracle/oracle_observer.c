/* Passive PE32 Differential Oracle Observer DLL for Chaos.exe (40209ca7).
 *
 * Strictly read-only observation: verifies exact original prologue bytes before
 * installing register-preserving trampolines on 6 sites:
 *   1. 0x0046afc0  World::Update         (tick, camera/dialogue state, active Effect trajectories)
 *   2. 0x00494ab0  Effect::SetType       (all 89 PE32 effect types 0..88 + spellId + coords)
 *   3. 0x0056f000  SoundManager::PlaySoundId (final 2D/3D sound IDs + vol/pan)
 *   4. 0x00571180  PlaySpellCastSound    (spellId 1..102 + coords + global flag)
 *   5. 0x00571310  PlaySound3D           (3D soundId + coords + dedupe flag)
 *   6. 0x00464cb0  Animation::StartSequence (creature/wizard/Hermes/effect ANI block switches)
 *
 * Activates only when MNM_ORACLE_LOG environment variable is set.
 * Writes fixed 32-byte records after a 16-byte header ("MNMORCL1", version=2, recSize=32).
 */
#include <stdint.h>

typedef void *HANDLE;
typedef uint32_t DWORD;
typedef int BOOL;
typedef const char *LPCSTR;

#define DLL_PROCESS_ATTACH 1u
#define DLL_PROCESS_DETACH 0u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 0x00000001u
#define CREATE_ALWAYS 2u
#define FILE_ATTRIBUTE_NORMAL 0x00000080u
#define INVALID_HANDLE_VALUE ((HANDLE)(uintptr_t)-1)
#define MEM_COMMIT 0x1000u
#define MEM_RESERVE 0x2000u
#define PAGE_EXECUTE_READWRITE 0x40u

__declspec(dllimport) DWORD __stdcall GetEnvironmentVariableA(LPCSTR name, char *buf, DWORD size);
__declspec(dllimport) HANDLE __stdcall CreateFileA(LPCSTR name, DWORD access, DWORD share,
                                                   void *sec, DWORD disp, DWORD flags, HANDLE tmpl);
__declspec(dllimport) BOOL __stdcall WriteFile(HANDLE file, const void *buf, DWORD len,
                                               DWORD *written, void *ovl);
__declspec(dllimport) BOOL __stdcall FlushFileBuffers(HANDLE file);
__declspec(dllimport) BOOL __stdcall CloseHandle(HANDLE file);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *addr, DWORD size, DWORD type, DWORD prot);
__declspec(dllimport) BOOL __stdcall VirtualProtect(void *addr, DWORD size, DWORD newProt, DWORD *oldProt);
__declspec(dllimport) BOOL __stdcall FlushInstructionCache(HANDLE proc, const void *base, DWORD size);
__declspec(dllimport) HANDLE __stdcall GetCurrentProcess(void);
__declspec(dllimport) DWORD __stdcall GetTickCount(void);

/* Assembly detour stubs */
extern void oracle_stub_world_update(void);
extern void oracle_stub_effect_set_type(void);
extern void oracle_stub_play_sound_2d(void);
extern void oracle_stub_play_spell_sound(void);
extern void oracle_stub_play_sound_3d(void);
extern void oracle_stub_anim_start_seq(void);

/* Trampoline pointers jumped to by oracle_hooks.S */
void *g_tramp_world_update = 0;
void *g_tramp_effect_set_type = 0;
void *g_tramp_play_sound_2d = 0;
void *g_tramp_play_spell_sound = 0;
void *g_tramp_play_sound_3d = 0;
void *g_tramp_anim_start_seq = 0;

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
};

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

static uint8_t read_u8_safe(uint32_t addr) {
  if (addr < 0x00010000u || addr > 0x7fff0000u)
    return 0;
  return *(const volatile uint8_t *)(uintptr_t)addr;
}

static uint32_t current_game_tick(void) {
  return read_u32_safe(0x006c4830u);
}

static void write_record(const struct OracleRecord *rec) {
  if (g_log_handle == INVALID_HANDLE_VALUE)
    return;
  DWORD written = 0;
  acquire_lock();
  WriteFile(g_log_handle, rec, (DWORD)sizeof(*rec), &written, 0);
  release_lock();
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
  if (g_cam_records_written >= 4000u)
    return;
  uint32_t cam_col = read_u32_safe(0x00689969u);
  uint32_t cam_row = read_u32_safe(0x0068996du);
  uint32_t cam_view = (uint32_t)read_u8_safe(0x00689961u);
  uint32_t cut_lvl = read_u32_safe(0x00689995u);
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
  if (tick == 0u || tick == g_last_effect_pos_tick || g_effect_pos_written >= 12000u)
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
  if (limit > 256u)
    limit = 256u;

  uint32_t emitted_this_tick = 0u;
  for (uint32_t slot = 0u; slot < limit && emitted_this_tick < 12u; ++slot) {
    uint32_t eptr = effects_base + slot * 0x22eu;
    if (read_u32_safe(eptr + 4u) == 0u)
      continue;
    uint32_t etype = read_u32_safe(eptr + 0x28u);
    if (!is_trajectory_effect_type(etype))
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
    ++emitted_this_tick;
    ++g_effect_pos_written;
  }
}

void oracle_on_world_update(uint32_t ecx_this, const uint32_t *esp_entry) {
  (void)ecx_this;
  (void)esp_entry;
  ++g_world_ticks_seen;
  uint32_t tick = current_game_tick();

  /* Sample camera coordinates & dialogue pause state on every change (even while paused!). */
  sample_camera_and_dialogue(tick, (g_world_ticks_seen % 15u) == 1u);
  /* Sample active effect fine (x, y, z) trajectories once per simulation tick. */
  sample_active_effect_trajectories(tick);

  /* Log tick 1..120 every tick, then every 5th tick to stay compact on long runs */
  if (g_world_ticks_seen > 120u && (g_world_ticks_seen % 5u) != 0u)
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
  if (g_anim_records_written >= 20000u)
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

  FlushInstructionCache(GetCurrentProcess(), page, 512u);
}

__declspec(dllexport) void __cdecl OracleAnchor(void) {}

BOOL __stdcall DllMain(void *instance, DWORD reason, void *reserved) {
  (void)instance;
  (void)reserved;
  if (reason == DLL_PROCESS_ATTACH) {
    char log_path[512];
    DWORD n = GetEnvironmentVariableA("MNM_ORACLE_LOG", log_path, (DWORD)sizeof(log_path));
    if (n > 0u && n < (DWORD)sizeof(log_path)) {
      g_log_handle = CreateFileA(log_path, GENERIC_WRITE, FILE_SHARE_READ, 0,
                                 CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
      if (g_log_handle != INVALID_HANDLE_VALUE) {
        static const uint8_t kHeader[16] = {
            'M', 'N', 'M', 'O', 'R', 'C', 'L', '1',
            2, 0, 0, 0, 32, 0, 0, 0
        };
        DWORD written = 0;
        WriteFile(g_log_handle, kHeader, 16u, &written, 0);
        install_all_hooks();
        struct OracleRecord init_rec;
        init_rec.kind = ORACLE_REC_INIT;
        init_rec.tick = 0;
        init_rec.a = g_installed_mask;
        init_rec.b = 6u;
        init_rec.c = 0x40209ca7u;
        init_rec.d = GetTickCount();
        init_rec.e = 0;
        init_rec.f = 0;
        write_record(&init_rec);
        FlushFileBuffers(g_log_handle);
      }
    }
  } else if (reason == DLL_PROCESS_DETACH) {
    if (g_log_handle != INVALID_HANDLE_VALUE) {
      FlushFileBuffers(g_log_handle);
      CloseHandle(g_log_handle);
      g_log_handle = INVALID_HANDLE_VALUE;
    }
  }
  return 1;
}
