/* Count-mode projection of 0x4284e0. In a combined sweep a completed
 * kind-6 proposal can include the ranking draw. The World owns the
 * committed strategic RNG, source iterators and winner save callback. */
enum {
    TASK_EVALUATORS_BEGIN = 8,
    TASK_EVALUATORS_END = 12,
    TASK_TICK = 0x14,
    TASK_SNAPSHOT = 0x11c02,
    TASK_WEIGHTED = 0x11ddc,
    TASK_BEST = 0x11ddd,
    TASK_TIES = 0x11de1,
    TASK_RESET = 0x11fe0,
    TASK_CURSOR = 0x11fe1,
    TASK_WINNER = 0x11fe5,
    TASK_WEIGHT = 0x11fe9,
    TASK_SOURCE_BEGIN = 0x29,
    TASK_SOURCE_END = 0x2d,
    TASK_SOURCE_ACTOR = 0x35,
    TASK_SOURCE_PARENT = 0x39,
    TASK_SOURCE_FREE = 0x41,
    TASK_SOURCE_MODE = 0x89,
    TASK_SOURCE_BYTES = 0x8d,
    REPLACEMENT_X87_LESS = 0x0100,
    REPLACEMENT_X87_EQUAL = 0x4000,
};

typedef u32 (THIS *TaskSourceBegin)(void*);
typedef u8* (THIS *TaskSourceRead)(void*, u32);
typedef void (THIS *TaskSourceRewind)(void*);
typedef void (THIS *TaskPrepare)(void*, void*, void*, u32);
typedef u32 (THIS *TaskNext)(void*, float*, void*, u32);
typedef void (THIS *TaskSave)(void*);
typedef u32 (THIS *TaskRandom)(void*);

static float task_read_score(const void* value) {
    union { u32 bits; float score; } view = {get(value)};
    return view.score;
}

static void task_write_score(void* value, float score) {
    union { float score; u32 bits; } view = {score};
    put(value, view.bits);
}

static void task_prepare(u8* brain, u8* source, u8* evaluator, int first) {
    const TaskSourceBegin begin = (TaskSourceBegin)0x407920;
    const TaskSourceRead actor_at = (TaskSourceRead)0x4079f0;
    const TaskSourceRead child_at = (TaskSourceRead)0x407990;
    const TaskSourceRewind rewind = (TaskSourceRewind)0x407b10;
    const u32 tick = get(brain + TASK_TICK);
    put(evaluator + 8, (u32)source);
    u8* actor = actor_at(source, begin(source));
    put(evaluator + 0x27, get(actor + 0x174));

    if (first) {
        rewind(source);
    } else {
        void* threshold = (void*)0x5d854c;
        const u32 saved = get(threshold);
        put(threshold, 0);
        put(source + 0x41, 0x01010101);
        put(source + 0x45, 0x01010101);
        const u32 cursor = begin(source);
        for (u8* child; (child = child_at(source, cursor));)
            rewind(child);
        put(threshold, saved);
    }
    const u8* vtable = (const u8*)get(evaluator);
    ((TaskPrepare)get(vtable))(evaluator, source, brain + TASK_SNAPSHOT, tick);
}

/* Selection shares entropy with candidate generation and the owner driver. */
static u32 task_draw(void) {
    return ((TaskRandom)0x54e200)((void*)0x6a29d8) & 0x7fffffff;
}

static unsigned short replacement_compare(const void* value, const void* reference) {
    unsigned short status;
    __asm__ volatile("flds (%1)\n fcompl (%2)\n fnstsw %%ax"
                     : "=a"(status) : "r"(value), "r"(reference) : "memory", "st");
    return status;
}

static int replacement_improves(const u8* score, const u8* previous_value) {
    unsigned short status;
    __asm__ volatile(
        "flds (%1)\n fmuls (%2)\n fsubrs 0x5c5388\n fcoml 0x5c5380\n fnstsw %%ax\n"
        "testb $0x41, %%ah\n jnz 1f\n"
        "flds (%1)\n fsubs (%2)\n fdiv %%st(1), %%st\n fcomps 0x5d8654\n fnstsw %%ax\n"
        "1: fstp %%st(0)"
        : "=&a"(status) : "r"(score), "r"(previous_value) : "cc", "memory", "st", "st(1)");
    return !(status & (REPLACEMENT_X87_LESS | REPLACEMENT_X87_EQUAL));
}

static int replacement_progress_below_limit(const u8* previous, int elapsed, int lifetime) {
    unsigned short status;
    /* The original progress getter returns ST0. The original power helper
     * takes the exponent in ST0 and base in ST1, then spills both to binary64. */
    __asm__ volatile(
        "movl %1, %%ecx\n movl $0x40a3b0, %%eax\n call *%%eax\n"
        "fildl %2\n fidivl %3\n movl $0x59bcc0, %%eax\n call *%%eax\n"
        "fcomps 0x5d8658\n fnstsw %%ax"
        : "=&a"(status) : "r"(previous), "m"(elapsed), "m"(lifetime)
        : "ecx", "edx", "cc", "memory", "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
    return (status & REPLACEMENT_X87_LESS) != 0;
}

static int task_passes_previous(const u8* previous, const float* score, u32 tick) {
    if (!previous || previous[0x15])
        return 1;
    if (previous[0x1a] && !(replacement_compare(score, (void*)0x5c5390) & REPLACEMENT_X87_EQUAL))
        return 0;
    const u8* value = previous + 0x1b;
    if (replacement_improves((const u8*)score, value))
        return 1;
    if (!(replacement_compare(value, (void*)0x5c5390) & REPLACEMENT_X87_LESS))
        return 0;
    const u32 start = get(previous + 0xc);
    return replacement_progress_below_limit(previous, (int)(tick - start),
                                    (int)(get(previous + 0x10) - start)) &&
           !(replacement_compare(score, (void*)0x5c5380) & (REPLACEMENT_X87_LESS | REPLACEMENT_X87_EQUAL));
}


#include "../../protocols/include/mnm/owner_selector_v1.h"

#include "owner_selector_step.h"
#include "owner_selector_rank.h"

/* Publish only the final result. Weighted saves see the prior incumbent. */
static int task_publish(u8* brain, u32 cursor, float* score, MnmSelectorResult out, int weighted) {
    put(score, out.score);
    put(brain + TASK_TIES, out.ties);
    put(brain + TASK_WEIGHT, out.weight);
    if (!weighted)
        put(brain + TASK_BEST, out.best);
    if (!out.save)
        return 0;
    u8* evaluator = (u8*)get((void*)cursor);
    const u8* vtable = (const u8*)get(evaluator);
    ((TaskSave)get(vtable + 12))(evaluator);
    put(brain + TASK_WINNER, cursor);
    if (weighted && *score > task_read_score(brain + TASK_BEST))
        task_write_score(brain + TASK_BEST, *score);
    return 1;
}

static MnmSelectorInput task_offer_input(u8* brain, u32 cursor, float* score, float bias, int save, int reject_one) {
    const u32 begin = get(brain + TASK_EVALUATORS_BEGIN);
    return (MnmSelectorInput){
        SELECTOR_OFFER, (get(brain + TASK_EVALUATORS_END) - begin) / 4,
        (cursor - begin) / 4, 0, 0, 0, get(score), get(&bias),
        get(brain + TASK_BEST), get(brain + TASK_TIES), get(brain + TASK_WEIGHT),
        brain[TASK_WEIGHTED] != 0, save != 0, reject_one != 0, 0
    };
}

static int task_offer(u8* brain, u32 cursor, float* score, float bias, int save, int reject_one) {
    MnmSelectorInput input = task_offer_input(brain, cursor, score, bias, save, reject_one);
    int weighted;
    const MnmSelectorResult out = task_rank_step(input, score, bias, &weighted);
    return task_publish(brain, cursor, score, out, weighted);
}

#ifdef MNM_SELECTOR_NATIVE_TRANSITIONS
static int task_kind6(u8* brain, u8* task, u8* source, u8* budget, const u8* previous,
                      float* score, MnmSelectorInput offer, MnmSelectorResult* decision, int* weighted);
static void task_kind6_search_begin(u8* brain, u8* task, u32 count, u32 slot);
static void task_kind6_search_end(void);
#endif

#ifdef MNM_SELECTOR_GUEST
/* Convert the World winner pointer to an evaluator index before transport.
 * A proposal may enter with a winner outside the current bank. */
static void task_mirror(const u8* brain, u32 first, u32 count, int saved) {
    const u32 offset = get(brain + TASK_WINNER) - first;
    selector_mirror.best = get(brain + TASK_BEST);
    selector_mirror.ties = get(brain + TASK_TIES);
    selector_mirror.weight = get(brain + TASK_WEIGHT);
    selector_mirror.winner = !(offset % 4) && offset / 4 < count ? offset / 4 : MNM_SELECTOR_SLOTS;
    selector_mirror.saved = saved;
}
#endif

static int task_select(u8* brain, u8* source, u8* budget, float bias, const u8* previous,
                       int save, int reject_one, u32* candidates) {
    const u32 first = get(brain + TASK_EVALUATORS_BEGIN);
    const u32 count = (get(brain + TASK_EVALUATORS_END) - first) / 4;
    const u32 reset = brain[TASK_RESET] != 0;
    MnmSelectorInput input = {
        SELECTOR_BEGIN, count, reset ? 0 : (get(brain + TASK_CURSOR) - first) / 4,
        reset, !get(source + TASK_SOURCE_PARENT), get(budget + 8),
        0, 0, 0, 0, 0, 0, 0, 0, 0
    };
    int saved = 0;
#ifdef MNM_SELECTOR_GUEST
    const int sweep = selector_owns_sweep();
    if (sweep)
        task_mirror(brain, first, count, saved);
#endif
    float score;
    put(&score, (u32)source);
    for (;;) {
        const MnmSelectorResult out = task_transition_step(&input);
        const u32 cursor = first + 4 * out.slot;
        if (input.reset) {
            brain[TASK_RESET] = 0;
            put(brain + TASK_CURSOR, cursor);
            put(brain + TASK_WEIGHT, 0);
#ifdef MNM_SELECTOR_GUEST
            if (sweep)
                selector_mirror.weight = 0;
#endif
        }
        if (out.prepare)
            task_prepare(brain, source, (u8*)get((void*)cursor), input.reset);
        if (out.debit)
            put(budget + 8, input.budget - out.debit);
        if (out.action == SELECTOR_YIELD) {
            put(brain + TASK_CURSOR, cursor);
            return saved;
        }
        if (out.action == SELECTOR_FINISH)
            break;
        for (;;) {
            u8* evaluator = (u8*)get((void*)cursor);
            const u8* vtable = (const u8*)get(evaluator);
#ifdef MNM_SELECTOR_NATIVE_TRANSITIONS
            if (sweep && selector_mode == SELECTOR_SWEEP_KIND6 && !selector_stopped) {
                MnmSelectorResult decision;
                int weighted = 0;
                const MnmSelectorInput offer = task_offer_input(brain, cursor, &score, bias, save, reject_one);
                if (task_kind6(brain, evaluator, source, budget, previous, &score, offer, &decision, &weighted)) {
                    ++*candidates;
                    if (decision.action == SELECTOR_RANK) {
                        saved |= task_publish(brain, cursor, &score, decision, weighted);
                        task_mirror(brain, first, count, saved);
                    }
                    continue;
                }
            }
            if (sweep && selector_mode == SELECTOR_SWEEP_KIND6 && !selector_stopped)
                task_kind6_search_begin(brain, evaluator, count, out.slot);
#endif
            const u32 produced = ((TaskNext)get(vtable + 8))(evaluator, &score, budget,
                                                             get(brain + TASK_TICK)) & 255;
#ifdef MNM_SELECTOR_NATIVE_TRANSITIONS
            task_kind6_search_end();
#endif
            if (!produced)
                break;
            ++*candidates;
            if (task_passes_previous(previous, &score, get(brain + TASK_TICK))) {
                saved |= task_offer(brain, cursor, &score, bias, save, reject_one);
#ifdef MNM_SELECTOR_GUEST
                if (sweep)
                    task_mirror(brain, first, count, saved);
#endif
            }
        }
        input.event = SELECTOR_EXHAUSTED;
        input.reset = 0;
        input.slot = out.slot;
        input.budget = get(budget + 8);
    }
    put(brain + TASK_CURSOR, 0);
    ((TaskSourceRewind)0x407b10)(source);
    brain[TASK_RESET] = 1;
    return saved;
}
