/* Shared deterministic test vectors and wire-identical binary report schema
 * for Paired Original-x86 (Chaos.exe 40209ca7) vs. Pure-Native ARM64 C++
 * differential equivalence verification.
 *
 * Pure C11/C++17 header (no libc/STL headers beyond <stdint.h>) so it compiles
 * identically inside freestanding i386-linux (-ffreestanding -nostdlib) and
 * native ARM64 C++17 targets. Every field uses 32-bit fixed-width types for
 * identical struct layout across ILP32 and LP64. */
#ifndef MNM_PE32_DIFFERENTIAL_VECTORS_H
#define MNM_PE32_DIFFERENTIAL_VECTORS_H

#include <stdint.h>

#define PE32_DIFF_MAGIC   0x50454431u /* "PED1" */
#define PE32_DIFF_VERSION 1u

#define PE32_DIFF_N_PROG_LEVEL    16u
#define PE32_DIFF_N_PROG_UPGRADE  18u /* 3 batches x 6 stats */
#define PE32_DIFF_N_MANA          16u
#define PE32_DIFF_N_SPELL_RESIST  24u
#define PE32_DIFF_N_EVT_COMPLETE  12u
#define PE32_DIFF_N_EVT_COND      20u
#define PE32_DIFF_N_AUDIO_3D      24u
#define PE32_DIFF_N_AI_COMBINE    18u
#define PE32_DIFF_N_AI_BIAS       14u

#define PE32_DIFF_TOTAL_VECTORS \
    (PE32_DIFF_N_PROG_LEVEL + PE32_DIFF_N_PROG_UPGRADE + PE32_DIFF_N_MANA + \
     PE32_DIFF_N_SPELL_RESIST + PE32_DIFF_N_EVT_COMPLETE + PE32_DIFF_N_EVT_COND + \
     PE32_DIFF_N_AUDIO_3D + PE32_DIFF_N_AI_COMBINE + PE32_DIFF_N_AI_BIAS)

/* Shim bitmask reported by the original-x86 Chaos.exe probe (0 for native). */
#define PE32_SHIM_HEAP_NEW_DEL  (1u << 0) /* 0x597850 / 0x597870 bump heap */
#define PE32_SHIM_AUDIO_CAM_PT  (1u << 1) /* 0x4f7d00 screen->tile listener stub */
#define PE32_SHIM_AI_WIZ_LOOKUP (1u << 2) /* 0x466870 owner->wizard lookup stub */

/* -------------------------------------------------------------------------
 * 1. Progression: Wizard Level (0x00593A90) & Upgrade Pricing (0x004B5D10)
 * ------------------------------------------------------------------------- */
typedef struct {
    int32_t initial_count;
    int32_t initial_level;
} Pe32DiffProgLevelVec;

typedef struct {
    int32_t new_count;
    int32_t new_level;
} Pe32DiffProgLevelOut;

static const Pe32DiffProgLevelVec kPe32DiffProgLevelVecs[PE32_DIFF_N_PROG_LEVEL] = {
    { 0, 1}, { 2, 1}, { 3, 1}, { 4, 2},
    { 6, 2}, { 7, 2}, { 8, 3}, {12, 3},
    {13, 3}, {14, 4}, {18, 4}, {19, 4},
    {20, 5}, {26, 5}, {27, 5}, {30, 6},
};

/* Upgrade price batches: 3 sets of (mana, health, control, law, neutral, chaos). */
typedef struct {
    int32_t mana;
    int32_t health;
    int32_t control;
    int32_t talisman_law;
    int32_t talisman_neutral;
    int32_t talisman_chaos;
} Pe32DiffUpgradeBatch;

typedef struct {
    int32_t price_current;
    int32_t price_next;
} Pe32DiffProgUpgradeOut;

static const Pe32DiffUpgradeBatch kPe32DiffUpgradeBatches[3] = {
    { 50, 200, 15, 0, 1, 2},
    {100, 400, 25, 3, 4, 5},
    {195, 780, 39, 6, 7, 1},
};

/* -------------------------------------------------------------------------
 * 2. Mana Economy: Wizard::AddMana 24.8 fp clamp (0x00507F00)
 * ------------------------------------------------------------------------- */
typedef struct {
    int32_t current_fp8;
    int32_t delta_fp8;
    uint32_t max_mana_whole;
} Pe32DiffManaVec;

typedef struct {
    uint32_t final_mana_fp8;
} Pe32DiffManaOut;

static const Pe32DiffManaVec kPe32DiffManaVecs[PE32_DIFF_N_MANA] = {
    {     0,      0,  50u},
    {     0,    256,  50u},
    {     0,   -256,  50u},
    {  1000,   -500,  50u},
    {  1000,  -1000,  50u},
    {  1000,  -1001,  50u},
    {  1000, -99999,  50u},
    { 12000,    800,  50u}, /* exact cap 50*256 = 12800 */
    { 12000,    801,  50u}, /* overflow cap */
    { 12800,   5000,  50u},
    {   128,     85,  50u}, /* fractional regen tick */
    { 51000,    500, 200u}, /* 200*256 = 51200 */
    { 51200,   -256, 200u},
    {     0,    128,   0u}, /* zero max mana */
    {   512,   -255,  10u},
    {  2559,      2,  10u},
};

/* -------------------------------------------------------------------------
 * 3. Spell Resistance & R250 PRNG (0x0048EC30, 0x0054E170, 0x0054E200)
 * ------------------------------------------------------------------------- */
#define PE32_DIFF_R250_SEED 0x13572468u

typedef struct {
    int32_t strength;
    int32_t resist;
    uint32_t do_mr;
    uint32_t do_it;
    uint32_t do_br;
} Pe32DiffSpellResistVec;

typedef struct {
    uint32_t landed;
    uint32_t prng_consumed;
    uint32_t prng_word; /* 0xFFFFFFFFu when bypassed without PRNG draw */
} Pe32DiffSpellResistOut;

static const Pe32DiffSpellResistVec kPe32DiffSpellResistVecs[PE32_DIFF_N_SPELL_RESIST] = {
    { 50,  50, 0u, 0u, 0u}, /* bypass: no flags */
    {  1, 999, 0u, 0u, 0u}, /* bypass: no flags */
    { 50,  50, 1u, 0u, 0u}, /* 50% */
    { 50,  50, 0u, 1u, 0u}, /* 50% via IT flag */
    { 50,  50, 0u, 0u, 1u}, /* 50% via BR flag */
    { 50,  50, 1u, 1u, 1u}, /* all 3 flags */
    {100,   0, 1u, 0u, 0u}, /* 100% (resist == 0) */
    {  0,  50, 1u, 0u, 0u}, /* 0% (strength == 0) */
    { 11,  45, 1u, 0u, 0u}, /* Disenchant vs 45 MR -> 19% */
    { 75,  45, 1u, 0u, 0u}, /* Judgement vs 45 MR -> 62% */
    { 75,  75, 1u, 0u, 0u}, /* 50% */
    { 30,  70, 1u, 0u, 0u}, /* 30% */
    { 80,  20, 1u, 0u, 0u}, /* 80% */
    { 99,   1, 1u, 0u, 0u}, /* 99% */
    {  1,  99, 1u, 0u, 0u}, /* 1% */
    { 40,  60, 1u, 0u, 0u}, /* 40% */
    { 60,  40, 1u, 0u, 0u}, /* 60% */
    { 25,  25, 1u, 0u, 0u}, /* 50% */
    { 15,  85, 1u, 0u, 0u}, /* 15% */
    { 90,  10, 1u, 0u, 0u}, /* 90% */
    { 55,  45, 1u, 0u, 0u}, /* 55% */
    { 33,  67, 1u, 0u, 0u}, /* 33% */
    { 67,  33, 1u, 0u, 0u}, /* 67% */
    { 10,  10, 0u, 0u, 0u}, /* bypass again after draws */
};

/* Pure-C R250 matching Chaos.exe 0x0054E170 / 0x0054E200 for paired verification. */
typedef struct {
    uint32_t idx_a;
    uint32_t idx_b;
    uint32_t buf[250];
} Pe32DiffR250;

static void pe32_diff_r250_seed(Pe32DiffR250* rng, uint32_t seed) {
    uint32_t state = seed;
    rng->idx_a = 0u;
    rng->idx_b = 103u;
    for (int32_t i = 249; i >= 0; --i) {
        uint64_t prod = (uint64_t)state * 0x41c64e6duLL;
        uint32_t lo = (uint32_t)prod;
        uint32_t hi = (uint32_t)(prod >> 32);
        uint32_t hi16 = hi << 16;
        uint32_t next_lo = lo + 0x3039u;
        uint32_t carry = (next_lo < lo) ? 1u : 0u;
        uint32_t next_hi = hi16 + 0xffffu + carry;
        state = next_lo;
        rng->buf[i] = (next_lo >> 16) | (next_hi & 0xffff0000u);
    }
    uint32_t mask = 0xffffffffu;
    uint32_t msb = 0x80000000u;
    uint32_t pos = 3u; /* +0x14 from struct base => buf[3] */
    while (msb != 0u) {
        rng->buf[pos] = (rng->buf[pos] & mask) | msb;
        pos += 7u; /* +0x1c bytes => +7 uint32_t slots */
        msb >>= 1;
        mask >>= 1;
    }
}

static uint32_t pe32_diff_r250_next(Pe32DiffR250* rng) {
    uint32_t a = rng->idx_a;
    uint32_t b = rng->idx_b;
    rng->idx_a = (a + 1u < 250u) ? (a + 1u) : 0u;
    rng->idx_b = (b + 1u < 250u) ? (b + 1u) : 0u;
    uint32_t v = rng->buf[a] ^ rng->buf[b];
    rng->buf[a] = v;
    return v;
}

/* -------------------------------------------------------------------------
 * 4. EVT Script VM: CompleteEvent (0x00564D60) & CheckEventConditions (0x005654E0)
 * ------------------------------------------------------------------------- */
typedef struct {
    int32_t remaining_actions;
    int32_t post_pause;
    int32_t sound_delay;
} Pe32DiffEvtCompleteVec;

typedef struct {
    int32_t next_state;
    int32_t next_remaining;
    uint32_t reloaded_timers;
} Pe32DiffEvtCompleteOut;

static const Pe32DiffEvtCompleteVec kPe32DiffEvtCompleteVecs[PE32_DIFF_N_EVT_COMPLETE] = {
    { 1,  0,  0}, /* -> Completed (2), rem 0 */
    { 2,  0,  0}, /* -> Idle (0), rem 1, reload */
    { 5,  0,  0}, /* -> Idle (0), rem 4, reload */
    { 0,  0,  0}, /* -> Completed (2), rem 0 */
    {-1,  0,  0}, /* infinite repeat -> Idle (0), rem -1, reload */
    { 1, 10,  0}, /* postPause > 0 -> PostPause (1), rem 1 */
    { 3,  0, 15}, /* soundDelay > 0 -> PostPause (1), rem 3 */
    {-1,  5,  5}, /* both > 0 -> PostPause (1), rem -1 */
    { 0,  1,  0}, /* postPause > 0 takes priority even if rem == 0 */
    { 0,  0,  1}, /* soundDelay > 0 takes priority even if rem == 0 */
    { 1,  0,  0}, /* repeat sanity */
    {10,  0,  0}, /* decrement 10 -> 9, Idle, reload */
};

typedef struct {
    uint32_t game_tick;
    uint32_t time_elapsed;
    uint32_t time_limit;
    int32_t difficulty;
    int32_t min_difficulty;
    int32_t max_difficulty;
    int32_t complete_ids[5];     /* 1-based into 4-slot peer table (0 = unused) */
    uint32_t all_complete;       /* 1 = AND, 0 = OR */
    int32_t incomplete_ids[5];
    uint32_t all_incomplete;     /* 1 = AND, 0 = OR */
    int32_t peer_states[4];      /* states for peer events 1..4 (2 = Completed) */
    int32_t flag_set;            /* -1 = unconstrained, else 0..59 */
    int32_t flag_clear;          /* -1 = unconstrained, else 0..59 */
    uint32_t active_flag_mask;   /* bit i sets flags[i] = 1 for i in 0..31 */
} Pe32DiffEvtCondVec;

typedef struct {
    uint32_t allowed;
} Pe32DiffEvtCondOut;

static const Pe32DiffEvtCondVec kPe32DiffEvtCondVecs[PE32_DIFF_N_EVT_COND] = {
    /* 0: unconstrained -> pass */
    {100u, 0u, 0u, 1, -1, -1, {0,0,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,0,0,0}, -1, -1, 0u},
    /* 1: time_elapsed exact match -> pass */
    {100u, 100u, 0u, 1, -1, -1, {0,0,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,0,0,0}, -1, -1, 0u},
    /* 2: time_elapsed not reached -> fail */
    {99u, 100u, 0u, 1, -1, -1, {0,0,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,0,0,0}, -1, -1, 0u},
    /* 3: time_limit exact match -> pass */
    {200u, 50u, 200u, 1, -1, -1, {0,0,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,0,0,0}, -1, -1, 0u},
    /* 4: time_limit exceeded -> fail */
    {201u, 50u, 200u, 1, -1, -1, {0,0,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,0,0,0}, -1, -1, 0u},
    /* 5: difficulty inside [1, 2] -> pass */
    {10u, 0u, 0u, 2, 1, 2, {0,0,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,0,0,0}, -1, -1, 0u},
    /* 6: difficulty below min -> fail */
    {10u, 0u, 0u, 0, 1, 2, {0,0,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,0,0,0}, -1, -1, 0u},
    /* 7: difficulty above max -> fail */
    {10u, 0u, 0u, 3, 1, 2, {0,0,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,0,0,0}, -1, -1, 0u},
    /* 8: Complete AND all completed -> pass */
    {10u, 0u, 0u, 1, -1, -1, {1,2,0,0,0}, 1u, {0,0,0,0,0}, 0u, {2,2,0,0}, -1, -1, 0u},
    /* 9: Complete AND one incomplete -> fail */
    {10u, 0u, 0u, 1, -1, -1, {1,2,0,0,0}, 1u, {0,0,0,0,0}, 0u, {2,0,0,0}, -1, -1, 0u},
    /* 10: Complete OR one completed -> pass */
    {10u, 0u, 0u, 1, -1, -1, {1,2,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,2,0,0}, -1, -1, 0u},
    /* 11: Complete OR none completed -> fail */
    {10u, 0u, 0u, 1, -1, -1, {1,2,0,0,0}, 0u, {0,0,0,0,0}, 0u, {1,3,0,0}, -1, -1, 0u},
    /* 12: InComplete AND all incomplete -> pass */
    {10u, 0u, 0u, 1, -1, -1, {0,0,0,0,0}, 0u, {1,2,3,0,0}, 1u, {0,1,3,2}, -1, -1, 0u},
    /* 13: InComplete AND one completed -> fail */
    {10u, 0u, 0u, 1, -1, -1, {0,0,0,0,0}, 0u, {1,2,3,0,0}, 1u, {0,2,3,0}, -1, -1, 0u},
    /* 14: InComplete OR one incomplete -> pass */
    {10u, 0u, 0u, 1, -1, -1, {0,0,0,0,0}, 0u, {1,2,0,0,0}, 0u, {2,0,0,0}, -1, -1, 0u},
    /* 15: InComplete OR all completed -> fail */
    {10u, 0u, 0u, 1, -1, -1, {0,0,0,0,0}, 0u, {1,2,0,0,0}, 0u, {2,2,0,0}, -1, -1, 0u},
    /* 16: FlagSet active -> pass */
    {10u, 0u, 0u, 1, -1, -1, {0,0,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,0,0,0}, 5, -1, (1u << 5)},
    /* 17: FlagSet inactive -> fail */
    {10u, 0u, 0u, 1, -1, -1, {0,0,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,0,0,0}, 5, -1, (1u << 4)},
    /* 18: FlagClear clear -> pass */
    {10u, 0u, 0u, 1, -1, -1, {0,0,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,0,0,0}, 3, 7, (1u << 3)},
    /* 19: FlagClear set -> fail */
    {10u, 0u, 0u, 1, -1, -1, {0,0,0,0,0}, 0u, {0,0,0,0,0}, 0u, {0,0,0,0}, 3, 7, (1u << 3) | (1u << 7)},
};

/* -------------------------------------------------------------------------
 * 5. 3D Audio Spatial Mix: SoundManager::Calc3DVolumeAndPan (0x005715B0)
 * ------------------------------------------------------------------------- */
typedef struct {
    int32_t dx;              /* emitter.x - listener.x */
    int32_t dy;              /* emitter.y - listener.y */
    int32_t max_range;
    int32_t pan_range;
    int32_t fow_threshold;
    uint32_t camera_rot;     /* 0..3 */
    uint32_t fow_enabled;    /* 0 or 1 */
    int32_t fow_visibility;  /* signed int8 in [-127, 127] */
} Pe32DiffAudio3dVec;

typedef struct {
    int32_t volume_mb;
    int32_t pan_mb;
} Pe32DiffAudio3dOut;

static const Pe32DiffAudio3dVec kPe32DiffAudio3dVecs[PE32_DIFF_N_AUDIO_3D] = {
    /* Distance rolloff & cutoff (FOW off) */
    {  0,   0, 60, 20, -65, 0u, 0u,    0},
    { 10,   0, 60, 20, -65, 0u, 0u,    0},
    {-10,   0, 60, 20, -65, 0u, 0u,    0},
    {  0,  20, 60, 20, -65, 0u, 0u,    0},
    { 30,   0, 60, 20, -65, 0u, 0u,    0},
    { 60,   0, 60, 20, -65, 0u, 0u,    0}, /* exact maxRange -> -5000 mB cutoff */
    { 61,   0, 60, 20, -65, 0u, 0u,    0}, /* > maxRange -> -5000 mB */
    { 12,   8, 60, 20, -65, 0u, 0u,    0}, /* diagonal octagonal halfDist */
    {-16,  10, 60, 20, -65, 0u, 0u,    0},
    /* All 4 isometric camera rotations (rot 0..3) */
    { 14,   4, 60, 20, -65, 0u, 0u,    0},
    { 14,   4, 60, 20, -65, 1u, 0u,    0},
    { 14,   4, 60, 20, -65, 2u, 0u,    0},
    { 14,   4, 60, 20, -65, 3u, 0u,    0},
    /* Pan clamping (+/-3333 mB) */
    { 40, -20, 60, 20, -65, 0u, 0u,    0}, /* screenDx = +30 >= 20 -> +3333 */
    {-40,  20, 60, 20, -65, 0u, 0u,    0}, /* screenDx = -30 <= -20 -> -3333 */
    { 20, -20, 60, 20, -65, 0u, 0u,    0}, /* screenDx = +20 == 20 -> +3333 */
    {  8,  -8, 60, 20, -65, 0u, 0u,    0}, /* screenDx = +8 -> +1333 */
    /* FOW muffling enabled */
    { 10,   0, 60, 20, -65, 0u, 1u,    0}, /* above threshold -> unchanged */
    { 10,   0, 60, 20, -65, 0u, 1u,  -65}, /* exact threshold -> unchanged */
    { 10,   0, 60, 20, -65, 0u, 1u,  -80}, /* partial muffling */
    { 10,   0, 60, 20, -65, 0u, 1u,  -96}, /* half shroud */
    { 10,   0, 60, 20, -65, 0u, 1u, -120}, /* near dark */
    { 10,   0, 60, 20, -65, 0u, 1u, -127}, /* full dark -> -5000 mB */
    { 20,  10, 40, 15, -50, 2u, 1u,  -90}, /* combined rot + custom tuning + FOW */
};

/* -------------------------------------------------------------------------
 * 6. Empirical ai.cfg Utility Fusion (0x0040EA00) & Personality Bias (0x0040EDB0)
 * ------------------------------------------------------------------------- */
typedef struct {
    int32_t signed_slot; /* +/- 1..130 from canonical ai.cfg */
    int32_t value;
    float weight;
    float init_total_weight;
    float init_accumulator;
    uint32_t chain_from_prev; /* 1 => continue from previous vector's (total_weight, acc) */
} Pe32DiffAiCombineVec;

typedef struct {
    float total_weight;
    float accumulator;
} Pe32DiffAiCombineOut;

static const Pe32DiffAiCombineVec kPe32DiffAiCombineVecs[PE32_DIFF_N_AI_COMBINE] = {
    /* Slot 125: SC_MANA_REMAINING (center=50, spread=20) */
    { 125,  50, 1.0f, 0.0f,  0.0f,  0u}, /* value == center -> 0 */
    { 125,  90, 1.0f, 0.0f,  0.0f,  0u}, /* positive norm */
    { 125,  10, 1.0f, 0.0f,  0.0f,  0u}, /* negative norm */
    {-125,  90, 1.0f, 0.0f,  0.0f,  0u}, /* inverted slot */
    /* Slot 126: SC_MANA_DELAY (center=10, spread=10) */
    {-126,   8, 2.0f, 1.0f,  0.25f, 0u},
    {-126,  60, 1.5f, 1.0f,  0.25f, 0u},
    /* Slot 127: SC_SPELL_COST (center=10, spread=15) */
    {-127,  15, 0.5f, 2.0f, -0.3f,  0u},
    {-127,  40, 0.5f, 2.0f,  0.5f,  0u},
    /* Slot 9 (center=100, spread=40) & Slot 10 (center=50, spread=20) */
    {  -9,  30, 1.0f, 1.0f,  0.1f,  0u},
    {  10, 150, 1.0f, 1.0f, -0.2f,  0u},
    {  10, 150, 0.0f, 2.0f,  0.4f,  0u}, /* zero weight -> identity */
    {  10, 500, 4.0f, 2.0f,  0.4f,  0u}, /* heavy positive weight + high value */
    /* Multi-step chained spell-cast score sequence (mimics AiScoreSpellCast) */
    { 125, 100, 0.2f, 2.0f,  0.25f, 0u},
    {-126,   8, 2.2f, 0.0f,  0.0f,  1u},
    {-127,  15, 0.7333333f, 0.0f, 0.0f, 1u},
    /* Second multi-step chain starting from 0 weight */
    { 129,  80, 1.0f, 0.0f,  0.0f,  0u}, /* SC_DHEALTH (center=20, spread=30) */
    { 130,  75, 0.5f, 0.0f,  0.0f,  1u}, /* SC_CHANCE (center=75, spread=25) */
    {-128,  10, 0.75f, 0.0f, 0.0f,  1u}, /* SC_RANGE_USED (center=5, spread=2) */
};

typedef struct {
    int32_t action_id;       /* 6..14 covering all 9 personality switch cases */
    int32_t preference_pct;
    float initial_score;
} Pe32DiffAiBiasVec;

typedef struct {
    float biased_score;
} Pe32DiffAiBiasOut;

static const Pe32DiffAiBiasVec kPe32DiffAiBiasVecs[PE32_DIFF_N_AI_BIAS] = {
    { 6, 100,  0.50f}, /* AggressiveAttack, pref=100 identity */
    { 7,  50,  0.00f}, /* CautiousAttack */
    { 8, 120,  0.50f}, /* OccupyPowerPoint */
    { 9, 120,  0.80f}, /* CollectMana -> upper clamp 0.999f */
    {10,   0,  0.40f}, /* EvadeDetection -> -1.0f */
    {11,  90, -0.25f}, /* Scout */
    {12, 100, -0.75f}, /* Retreat, identity */
    {13,  90,  0.30f}, /* CollectFood */
    {14,  90,  0.95f}, /* ProtectWizard */
    { 6, 150,  0.80f}, /* upper clamp >= 1.0 -> 0.999f */
    { 6, 200,  0.00f}, /* exact 1.0 -> 0.999f */
    { 7, -50,  0.20f}, /* lower clamp < -1.0 -> -1.0f */
    { 8,  25, -0.80f}, /* near lower bound */
    {14, 110,  0.10f}, /* mild boost */
};

/* -------------------------------------------------------------------------
 * Aggregate binary report written by both original-x86 probe and native runner
 * ------------------------------------------------------------------------- */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t is_original_pe32; /* 1 = Chaos.exe i386 probe, 0 = native ARM64 C++ */
    uint32_t shim_mask;        /* bitmask of PE32_SHIM_* (0 for native) */
    uint32_t total_vectors;
    Pe32DiffProgLevelOut   prog_level[PE32_DIFF_N_PROG_LEVEL];
    Pe32DiffProgUpgradeOut prog_upgrade[PE32_DIFF_N_PROG_UPGRADE];
    Pe32DiffManaOut        mana[PE32_DIFF_N_MANA];
    Pe32DiffSpellResistOut spell_resist[PE32_DIFF_N_SPELL_RESIST];
    Pe32DiffEvtCompleteOut evt_complete[PE32_DIFF_N_EVT_COMPLETE];
    Pe32DiffEvtCondOut     evt_cond[PE32_DIFF_N_EVT_COND];
    Pe32DiffAudio3dOut     audio_3d[PE32_DIFF_N_AUDIO_3D];
    Pe32DiffAiCombineOut   ai_combine[PE32_DIFF_N_AI_COMBINE];
    Pe32DiffAiBiasOut      ai_bias[PE32_DIFF_N_AI_BIAS];
} Pe32DiffReport;

#endif /* MNM_PE32_DIFFERENTIAL_VECTORS_H */
