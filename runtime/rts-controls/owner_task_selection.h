/* Zero-bias, count-mode projection of 0x4284e0. The original evaluator
 * methods own candidate generation and save. Source iterators and the shared
 * strategic RNG remain in the original World. */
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

static int task_offer(u8* brain, u32 cursor, float* score) {
    const float original_best = task_read_score(brain + TASK_BEST);
    /* The original adds the caller's +0 before selecting and storing. */
    const float value = *score + 0.0f;
    *score = value;
    const int weighted = brain[TASK_WEIGHTED] && value == value &&
                         original_best == original_best && value != 1.0f &&
                         original_best != 1.0f;
    if (weighted) {
        const float weight = value > -1.0f ? 1.0f : 0.0f;
        const float total = task_read_score(brain + TASK_WEIGHT) + weight;
        task_write_score(brain + TASK_WEIGHT, total);
        if (total != 0.0f &&
            !((double)task_draw() * 0x1p-31 < (double)weight / total))
            return 0;
    } else {
        if (!(value >= original_best))
            return 0;
        const u32 ties = value > original_best ? 1 : get(brain + TASK_TIES) + 1;
        put(brain + TASK_TIES, ties);
        if (task_draw() % ties)
            return 0;
        task_write_score(brain + TASK_BEST, value);
    }

    u8* evaluator = (u8*)get((void*)cursor);
    const u8* vtable = (const u8*)get(evaluator);
    ((TaskSave)get(vtable + 12))(evaluator);
    put(brain + TASK_WINNER, cursor);
    if (weighted && value > task_read_score(brain + TASK_BEST))
        task_write_score(brain + TASK_BEST, value);
    return 1;
}

static int task_select(u8* brain, u8* source, u8* budget, u32* candidates) {
    if (brain[TASK_RESET]) {
        brain[TASK_RESET] = 0;
        const u32 first = get(brain + TASK_EVALUATORS_BEGIN);
        put(brain + TASK_CURSOR, first);
        put(brain + TASK_WEIGHT, 0);
        if (first != get(brain + TASK_EVALUATORS_END))
            task_prepare(brain, source, (u8*)get((void*)first), 1);
        const u32 remaining = get(budget + 8) - 1;
        put(budget + 8, remaining);
        if ((int)remaining <= 0)
            return 0;
    }

    int saved = 0;
    for (u32 cursor = get(brain + TASK_CURSOR);
         cursor != get(brain + TASK_EVALUATORS_END); cursor += 4) {
        if (cursor != get(brain + TASK_CURSOR))
            task_prepare(brain, source, (u8*)get((void*)cursor), 0);

        float score;
        for (;;) {
            u8* evaluator = (u8*)get((void*)cursor);
            const u8* vtable = (const u8*)get(evaluator);
            if (!(((TaskNext)get(vtable + 8))(evaluator, &score, budget,
                                             get(brain + TASK_TICK)) & 255))
                break;
            ++*candidates;
            saved |= task_offer(brain, cursor, &score);
        }
        if ((int)get(budget + 8) <= 0) {
            put(brain + TASK_CURSOR, cursor);
            return saved;
        }
    }
    put(brain + TASK_CURSOR, 0);
    ((TaskSourceRewind)0x407b10)(source);
    brain[TASK_RESET] = 1;
    return saved;
}
