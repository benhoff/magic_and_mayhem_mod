/* Kind 15 enumeration after the No-CD callback constructs its temporary actor. */
#include "summon_score_guest.h"
#define SUMMON_CANDIDATE_SITE 0x4422df
static const u8 summon_candidate_bytes[] = {0x0f, 0x8d, 0x48, 0x03, 0, 0};
static const u32 summon_candidate_resume __asm__("mnm_summon_candidate_resume")
    __attribute__((used)) = SUMMON_CANDIDATE_SITE + sizeof(summon_candidate_bytes);
static const u32 summon_candidate_done __asm__("mnm_summon_candidate_done")
    __attribute__((used)) = 0x44262d;
static const u32 summon_candidate_next __asm__("mnm_summon_candidate_next")
    __attribute__((used)) = 0x442606;

enum {
    SUMMON_DEADLINE = 0x16, SUMMON_CASTER = 0x149, SUMMON_COUNT = 0x14d,
    SUMMON_OPTIONS = 0x151, SUMMON_CURSOR = 0x241, SUMMON_FRIENDLY = 0x245,
    SUMMON_HOSTILE = 0x249, SUMMON_GROUP = 0x24d, SUMMON_CONTEXT = 0x251,
    SUMMON_SPECIES = 0x255, SUMMON_WAIT = 0x259, SUMMON_OPTIONS_LIMIT = 30,
    SUMMON_USED_CAPACITY = 0x8f5, SUMMON_MAX_CAPACITY = 0x8f1,
    SUMMON_FRAME_SCORE_INPUT = 0x10, SUMMON_FRAME_ACTOR = 0x14, SUMMON_FRAME_SCORE = 0xe70,
    SUMMON_FRAME_BUDGET = 0xe74, SUMMON_FRAME_TICK = 0xe78,
};
enum { SUMMON_FORWARD, SUMMON_EXHAUSTED, SUMMON_EMITTED };
enum {
    SUMMON_CANDIDATE_CALLS, SUMMON_CANDIDATE_EXHAUSTED, SUMMON_CANDIDATE_FORWARDED,
    SUMMON_CANDIDATE_PENALTIES, SUMMON_CANDIDATE_COUNTS,
};

typedef void (THIS *SummonDescribe)(u8*, u32, u32, u32);
typedef int (THIS *SummonLoadProfile)(const void*, u32, u32);
typedef long double (THIS *SummonBaseScore)(u8*, u8*, u8*, u32, u32, u32, u32);
typedef void (THIS *SummonFinalScore)(u8*, u8*, u32, u8*, float*, u32);
typedef int (THIS *SummonHostile)(const u8*, const u8*);
typedef int (WIN *SummonMessage)(u32, const char*, const char*, u32);

static int summon_candidate_enabled;
static char summon_candidate_result[2048];
static u32 summon_candidate_counts[SUMMON_CANDIDATE_COUNTS];

static void summon_load_temporary(u8* task, u8* temporary) {
    ((SummonDescribe)0x522250)(temporary, get(task + SUMMON_SPECIES),
                              get((const u8*)get(task + SUMMON_CASTER) + READINESS_OWNER), 0);
    const u32 species = get(task + SUMMON_SPECIES);
    const u32 profiles = *(const u8*)0x6dbe9d ? 0x5c5b14 : 0x5c5aa4;
    if (!((SummonLoadProfile)0x5055a0)((const void*)(0x6a5f80 + species * 0x5c9), species,
                                     get((const void*)(profiles + 4 * species))))
        ((SummonMessage)get((const void*)0x5c520c))(0, (const char*)0x5d95a0,
                                                       (const char*)0x5d95c0, 0x42030);
}

/* The upper clamp compares the extended sum. The lower clamp reloads the
 * stored float and follows the original unordered comparison branch. */
#define SUMMON_LOWER_CLAMP \
    "flds (%[score])\n fcompl 0x5c53a0\n fnstsw %%ax\n" \
    "testb $1, %%ah\n jz 2f\n movl $0xbf800000, (%[score])\n 2:"
#define SUMMON_SCORE_CLAMP \
    "fsts (%[score])\n fcompl 0x5c5390\n fnstsw %%ax\n" \
    "testb $0x41, %%ah\n jnz 1f\n movl $0x3f800000, (%[score])\n 1:\n" \
    SUMMON_LOWER_CLAMP

static void summon_initial_score(u8* task, u8* temporary, u8* score_input, float* score) {
    const long double raw = ((SummonBaseScore)0x40f1b0)(task, (u8*)get(task + SUMMON_CASTER),
        temporary, get(task + SUMMON_FRIENDLY), get(task + SUMMON_HOSTILE),
        get(task + SUMMON_GROUP), get(task + SUMMON_CONTEXT));
    put(score_input, 0x425c0000); /* Original final scorer input, 55.0f. */
    const u8* caster = (const u8*)get(task + SUMMON_CASTER);
    const u32 used = get(caster + SUMMON_USED_CAPACITY), maximum = get(caster + SUMMON_MAX_CAPACITY);
    /* Keep the base score in x87 across the intermediate float store. */
    __asm__ volatile(
        "fld %%st(0)\n fstps (%[score])\n"
        "fildl %[used]\n fmull 0x5c5b90\n fidivl %[maximum]\n fsubrl 0x5c5b90\n"
        "fxch %%st(1)\n fadd %%st(1), %%st\n fxch %%st(1)\n fstp %%st(0)\n"
        SUMMON_SCORE_CLAMP
        : : "t"(raw), [score] "r"(score), [used] "m"(used), [maximum] "m"(maximum)
        : "eax", "cc", "memory", "st");
}

static void summon_group_score(u8* task, const u8* temporary, float* score,
                               u32* member_count, u32* matching_count) {
    u8* source = (u8*)get(task + SUMMON_FRIENDLY);
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    u32 members = 0, matching = 0;
    for (const u8* actor = next(source, cursor); actor; actor = next(source, cursor)) {
        ++members;
        matching += get(actor + 0xa8) == get(temporary + 0xa8);
    }
    *member_count = members;
    *matching_count = matching;
    if ((int)members <= 0)
        return;

    const int ideal = (int)members / (int)get(task + SUMMON_COUNT);
    const int surplus = (int)matching > ideal;
    const int larger = surplus ? (int)matching : ideal;
    const u32 smaller = surplus ? (u32)ideal : matching;
    const int balance = (int)(100u - (larger ? (u32)((int)(smaller * 100) / larger) : 0));
    const void* scale = (const void*)(surplus ? 0x5c5ba0 : 0x5c5ba8);
    __asm__ volatile("fildl %[balance]\n fmull (%[scale])\n fadds (%[score])\n"
        SUMMON_SCORE_CLAMP
        : : [balance] "m"(balance), [scale] "r"(scale), [score] "r"(score)
        : "eax", "cc", "memory", "st");
}

static int summon_seen_enemy(const u8* task) {
    const u8* actor = (const u8*)get((const void*)READINESS_POOL);
    for (u32 slot = 0; (int)slot < (int)get((const void*)READINESS_POOL_SIZE);
         ++slot, actor += READINESS_ACTOR_BYTES) {
        if (!get(actor + READINESS_HEALTH) || !get(actor + READINESS_ACTIVE) ||
            get(actor + 0x124) != 2 || get(actor + 0xa8) != get(task + SUMMON_SPECIES))
            continue;
        const u8* caster = (const u8*)get(task + SUMMON_CASTER);
        if (!((SummonHostile)0x51e4a0)(actor, caster))
            continue;
        const u32 owner = get((const u8*)get(task + SUMMON_CASTER) + READINESS_OWNER);
        if (owner < 8 && get(actor + 0x24 + 4 * owner))
            return 1;
    }
    return 0;
}

static void summon_enemy_penalty(float* score) {
    __asm__ volatile("flds (%[score])\n fsubl 0x5c5b98\n fsts (%[score])\n"
        "fcompl 0x5c53a0\n fnstsw %%ax\n testb $1, %%ah\n jz 1f\n"
        "movl $0xbf800000, (%[score])\n 1:"
        : : [score] "r"(score) : "eax", "cc", "memory", "st");
}

#undef SUMMON_SCORE_CLAMP
#undef SUMMON_LOWER_CLAMP

static int summon_admitted(u8* task, const u8* frame) {
    if (!readable(task, SUMMON_WAIT + 4))
        return 0;
    const int quick = summon_score_wire && summon_quick_world() &&
        !get((const void*)0x6e1f64) && owner_task_float_mode() &&
        get(task + HOSTILE_KIND) == 15 && get(task + HOSTILE_OWNER) < 8 &&
        get(task + HOSTILE_SOURCE);
    if (!quick && !wizard_candidate_allowed(task, 15))
        return 0;
    const int index = (int)get(task + SUMMON_CURSOR), count = (int)get(task + SUMMON_COUNT);
    if (index >= count || (int)get(frame + SUMMON_FRAME_TICK) > (int)get(task + SUMMON_DEADLINE))
        return 1;
    if (index < 0 || count > SUMMON_OPTIONS_LIMIT)
        return 0;

    const u32 species = get(task + SUMMON_OPTIONS + 8 * (u32)index);
    const u8* caster = (const u8*)get(task + SUMMON_CASTER);
    const int slots = (int)get((const void*)READINESS_POOL_SIZE);
    const u32 capacity = get((const void*)0x6def5c);
    return (species - 1 < 21 || species == 23) &&
        readable(caster, SUMMON_USED_CAPACITY + 4) && get(caster + READINESS_OWNER) < 8 &&
        readable((const void*)get(task + SUMMON_FRIENDLY), TASK_SOURCE_BYTES) &&
        readable((const void*)get(frame + SUMMON_FRAME_SCORE), 4) &&
        readable((const void*)get(frame + SUMMON_FRAME_BUDGET), 12) &&
        (slots <= 0 || (slots <= 125 && (u32)slots <= capacity &&
            readable((const void*)get((const void*)READINESS_POOL), (u32)slots * READINESS_ACTOR_BYTES)));
}

static int summon_candidate_step(u8* task, u8* frame)
    __asm__("mnm_summon_candidate_step") __attribute__((used));
static int summon_candidate_step(u8* task, u8* frame) {
    const u32 error = GetLastError();
    const int admitted = summon_admitted(task, frame);
    SetLastError(error);
    if (!admitted) {
        ++summon_candidate_counts[SUMMON_CANDIDATE_FORWARDED];
        return SUMMON_FORWARD;
    }

    const int index = (int)get(task + SUMMON_CURSOR), count = (int)get(task + SUMMON_COUNT);
    if (index >= count || (int)get(frame + SUMMON_FRAME_TICK) > (int)get(task + SUMMON_DEADLINE)) {
        ++summon_candidate_counts[SUMMON_CANDIDATE_EXHAUSTED];
        return SUMMON_EXHAUSTED;
    }
    float* score = (float*)get(frame + SUMMON_FRAME_SCORE);
    u8* budget = (u8*)get(frame + SUMMON_FRAME_BUDGET);
    u8* temporary = frame + SUMMON_FRAME_ACTOR;
    const u8* option = task + SUMMON_OPTIONS + 8 * (u32)index;
    put(task + SUMMON_SPECIES, get(option));
    put(task + SUMMON_WAIT, get(option + 4));
    summon_load_temporary(task, temporary);
    put(budget + 8, get(budget + 8) - 2);
    u8* score_input = frame + SUMMON_FRAME_SCORE_INPUT;
    summon_initial_score(task, temporary, score_input, score);
    const u32 initial_score = get(score);
    u32 members, matching;
    summon_group_score(task, temporary, score, &members, &matching);
    const int seen = summon_seen_enemy(task);
    if (seen) {
        summon_enemy_penalty(score);
        ++summon_candidate_counts[SUMMON_CANDIDATE_PENALTIES];
    }
    if (summon_score_wire) {
        const u32 last_error = GetLastError();
        summon_score_apply(get(task + SUMMON_SPECIES), get(task + SUMMON_WAIT), initial_score,
                           members, matching, (u32)count, (u32)seen, score);
        SetLastError(last_error);
    }
    ((SummonFinalScore)0x40ec70)(task, (u8*)get(task + SUMMON_CASTER),
                                get(task + SUMMON_SPECIES), score_input, score, 1);
    ++summon_candidate_counts[SUMMON_CANDIDATE_CALLS];
    return SUMMON_EMITTED;
}

/* The engine has already set up its exception frame. Both stock epilogues
 * destroy the temporary actor. The success epilogue advances the cursor. */
static void __attribute__((naked)) summon_candidate_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 36(%esp), %eax\n pushl %eax\n pushl %esi\n"
        "call mnm_summon_candidate_step\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "cmpl $1, %eax\n je 2f\n popal\n popfl\n pushl %ebx\n pushl %edi\n"
        "jmp *mnm_summon_candidate_next\n"
        "1: popal\n popfl\n jge 3f\n jmp *mnm_summon_candidate_resume\n"
        "2: popal\n popfl\n 3: jmp *mnm_summon_candidate_done");
}

static void summon_candidate_configure(void) {
    summon_candidate_enabled = source_queue_configure_site(
        "MNM_SUMMON_CANDIDATE_ACTIVE", "MNM_SUMMON_CANDIDATE_RESULT",
        summon_candidate_result, sizeof(summon_candidate_result), SUMMON_CANDIDATE_SITE,
        summon_candidate_bytes, sizeof(summon_candidate_bytes));
    if (summon_candidate_enabled)
        summon_score_open();
}

static void summon_candidate_close(void) {
    summon_score_close();
    if (summon_candidate_enabled)
        source_queue_write(summon_candidate_result, "MNMSMC01", summon_candidate_counts,
                           SUMMON_CANDIDATE_COUNTS);
}
