/* Count-mode general queue evaluation in the pinned No-CD image. */
#define GENERAL_EVALUATOR_SITE 0x421f70
#define GENERAL_EVALUATOR_CLEANUP 0x4222c1

static const u8 general_evaluator_bytes[] = {0x81, 0xec, 0x80, 0, 0, 0};
static const u8 general_cleanup_bytes[] = {0x8b, 0x85, 0xe5, 0x1f, 1, 0, 0x8b, 8, 0x83, 0x79, 4, 0x0e};
static const u32 general_evaluator_resume __asm__("mnm_general_evaluator_resume")
    __attribute__((used)) = GENERAL_EVALUATOR_SITE + sizeof(general_evaluator_bytes);
static const u32 general_evaluator_cleanup __asm__("mnm_general_evaluator_cleanup")
    __attribute__((used)) = GENERAL_EVALUATOR_CLEANUP;

enum { GENERAL_RESTART = 0x11dd3, GENERAL_STAGE = 0x11dd4, GENERAL_KEEP_SNAPSHOT = 0x19 };
enum { GENERAL_PRIMARY_KIND, GENERAL_PRIMARY_PREPARE, GENERAL_PRIMARY_NEXT,
       GENERAL_SECONDARY_KIND, GENERAL_SECONDARY_PREPARE, GENERAL_SECONDARY_NEXT };
enum { GENERAL_APPLIED, GENERAL_FORWARDED, GENERAL_KIND5, GENERAL_KIND12, GENERAL_KIND14,
       GENERAL_YIELDED, GENERAL_INSTALLED, GENERAL_COUNTS };

typedef u8* (THIS *GeneralOwnerActor)(void*, u32);
typedef int (THIS *GeneralOwnerEligible)(u8*);
typedef void (THIS *GeneralInstall)(u8*, u8*);

static int general_evaluator_enabled;
static char general_evaluator_result[2048];
static u32 general_evaluator_counts[GENERAL_COUNTS];

static int general_has_active_actor(u8* source) {
    const u32 mode = get((const void*)SOURCE_MODE);
    put((void*)SOURCE_MODE, 3);
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    const int active = next(source, cursor) != 0;
    while (next(source, cursor)) {}
    put((void*)SOURCE_MODE, mode);
    return active;
}

/* The owner test uses the first eligible traversal member's owner. The
 * readiness predicate runs on the retrieved owner actor, not on the idle leaf. */
static int general_owner_readiness(u8* source) {
    const TaskSourceBegin begin = (TaskSourceBegin)0x407920;
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    const u8* first = next(source, begin(source));
    u8* owner = ((GeneralOwnerActor)0x466870)((void*)0x643a80, get(first + 0x174));
    if (owner) {
        const u32 cursor = begin(source);
        for (const u8* actor = next(source, cursor); actor; actor = next(source, cursor)) {
            if (((SourceWizard)0x411e50)((const void*)get(actor + SOURCE_ACTOR_DEFINITION)) &&
                !get(actor + SOURCE_ACTOR_BUSY)) {
                while (next(source, cursor)) {}
                return ((GeneralOwnerEligible)0x52a3a0)(owner) != 0;
            }
        }
    }
    return -1;
}

static u8* general_selected(const u8* brain) {
    return (u8*)get((const void*)get(brain + TASK_WINNER));
}

static int general_prepare(u8* brain, u8* source, u32 kind) {
    u32 slot = get(brain + TASK_EVALUATORS_BEGIN);
    put(brain + TASK_WINNER, slot);
    for (; slot != get(brain + TASK_EVALUATORS_END);) {
        u8* evaluator = general_selected(brain);
        if (get(evaluator + 4) == kind) {
            if (kind == 14)
                evaluator[0x149] = 1;
            task_prepare(brain, source, evaluator, 1);
            ++general_evaluator_counts[kind == 5 ? GENERAL_KIND5 : kind == 12 ? GENERAL_KIND12 : GENERAL_KIND14];
            return 1;
        }
        slot += 4;
        put(brain + TASK_WINNER, slot);
    }
    return 0;
}

/* Enter the original post-install tail with its saved register frame. It
 * handles removal from both specialized deques and pending roots, including
 * the kind 14 exception, and sets the restart byte before returning. */
static void THIS __attribute__((naked)) general_cleanup(u8* brain, u8* source, u8* budget) {
    __asm__ volatile(
        "subl $0x80, %esp\n pushl %ebx\n pushl %ebp\n pushl %esi\n pushl %edi\n"
        "movl %ecx, %ebp\n movl 0x94(%esp), %esi\n jmp *mnm_general_evaluator_cleanup");
}

static void general_install(u8* brain, u8* source, u8* budget) {
    u8* evaluator = general_selected(brain);
    ((TaskSave)get((const u8*)get(evaluator) + 12))(evaluator);
    brain[TASK_WEIGHTED] = 0;
    const SourceOperation refresh = (SourceOperation)0x428f80;
    if (!brain[GENERAL_KEEP_SNAPSHOT])
        refresh(brain);
    put((void*)SOURCE_MODE, 3);
    ((GeneralInstall)0x4289e0)(brain, source);
    if (get(general_selected(brain) + 4) != 5)
        ((u8*)get(source + SOURCE_RECIPIENT))[0x15] = 1;
    if (!brain[GENERAL_KEEP_SNAPSHOT])
        refresh(brain);
    put((void*)SOURCE_MODE, 2);
    ++general_evaluator_counts[GENERAL_INSTALLED];
    general_cleanup(brain, source, budget);
}

static void general_evaluate(u8* brain, u8* source, u8* budget) {
    if (!general_has_active_actor(source) || get(brain)) {
        brain[GENERAL_RESTART] = 1;
        return;
    }
    if (brain[GENERAL_RESTART]) {
        brain[GENERAL_RESTART] = 0;
        put(brain + GENERAL_STAGE, GENERAL_PRIMARY_KIND);
    }

    u32 kind = 5;
    for (u32 stage = get(brain + GENERAL_STAGE); stage <= GENERAL_SECONDARY_NEXT; ++stage) {
        switch (stage) {
        case GENERAL_PRIMARY_KIND:
            kind = general_owner_readiness(source) > 0 ? 12 : 5;
            break;
        case GENERAL_SECONDARY_KIND:
            if (general_owner_readiness(source) != 0) {
                brain[GENERAL_RESTART] = 1;
                return;
            }
            kind = 14;
            break;
        case GENERAL_PRIMARY_PREPARE:
        case GENERAL_SECONDARY_PREPARE:
            if (!general_prepare(brain, source, kind))
                return;
            break;
        case GENERAL_PRIMARY_NEXT:
        case GENERAL_SECONDARY_NEXT: {
            u8* evaluator = general_selected(brain);
            const u8* vtable = (const u8*)get(evaluator);
            if (((TaskNext)get(vtable + 8))(evaluator, (float*)(brain + TASK_BEST), budget,
                                             get(brain + TASK_TICK)) & 255) {
                general_install(brain, source, budget);
                return;
            }
            if ((int)get(budget + 8) <= 0) {
                put(brain + GENERAL_STAGE, stage);
                ++general_evaluator_counts[GENERAL_YIELDED];
                return;
            }
            ((SourceOperation)0x40a340)(general_selected(brain));
            break;
        }
        }
    }
    brain[GENERAL_RESTART] = 1;
}

static void THIS __attribute__((naked)) general_evaluator_original(u8* brain, u8* source, u8* budget) {
    __asm__ volatile("subl $0x80, %esp\n jmp *mnm_general_evaluator_resume");
}

static void THIS general_evaluator_entry(u8* brain, u8* source, u8* budget) {
    const u32 error = GetLastError();
    const int stage = (int)get(brain + GENERAL_STAGE);
    /* Prepare stages need a kind chosen earlier in the same invocation. */
    const int resumable = stage >= 0 && stage != GENERAL_PRIMARY_PREPARE && stage != GENERAL_SECONDARY_PREPARE;
    const int admitted = world() && !get((const void*)0x6e1f64) &&
                         (brain[GENERAL_RESTART] || resumable);
    SetLastError(error);
    if (!admitted) {
        ++general_evaluator_counts[GENERAL_FORWARDED];
        general_evaluator_original(brain, source, budget);
        return;
    }
    ++general_evaluator_counts[GENERAL_APPLIED];
    general_evaluate(brain, source, budget);
}

static void general_evaluator_configure(void) {
    general_evaluator_enabled = source_queue_configure_site(
        "MNM_GENERAL_QUEUE_EVALUATOR_ACTIVE", "MNM_GENERAL_QUEUE_EVALUATOR_RESULT",
        general_evaluator_result, sizeof(general_evaluator_result),
        GENERAL_EVALUATOR_SITE, general_evaluator_bytes, sizeof(general_evaluator_bytes)) &&
        same(GENERAL_EVALUATOR_CLEANUP, general_cleanup_bytes, sizeof(general_cleanup_bytes));
}

static void general_evaluator_close(void) {
    if (general_evaluator_enabled)
        source_queue_write(general_evaluator_result, "MNMGQE01", general_evaluator_counts, GENERAL_COUNTS);
}
