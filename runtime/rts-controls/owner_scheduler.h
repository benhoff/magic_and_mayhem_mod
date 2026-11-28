/* Count-mode scheduler after the original clock, perception and disable gates. */
#define OWNER_SCHEDULER_SITE 0x415c9c
static const u8 owner_scheduler_bytes[] = {0x53, 0x8b, 0x5d, 0x08, 0x8b, 0xc3};
static const u32 owner_scheduler_resume __asm__("mnm_scheduler_resume")
    __attribute__((used)) = 0x415ca2;
static const u32 owner_scheduler_return __asm__("mnm_scheduler_return")
    __attribute__((used)) = 0x41651c;

enum {
    SCHEDULER_CLOCK = 0x14, SCHEDULER_FORCED = 0x18, SCHEDULER_FRESH = 0x19,
    SCHEDULER_SOURCES = 0x1a, SCHEDULER_SPECIAL = 0x2a, SCHEDULER_QUEUE_BYTES = 0x30,
    SCHEDULER_ACTIVE = 0xba, SCHEDULER_ROWS = 0x11c02, SCHEDULER_RESET = 0x11daa,
    SCHEDULER_PHASE = 0x11dab, SCHEDULER_CURRENT = 0x11daf, SCHEDULER_ROOTS = 0x11db3,
    SCHEDULER_EXECUTION = 0x11dc3, SCHEDULER_GENERAL = 1, SCHEDULER_ROOT = 4,
    SCHEDULER_DEQUE_BLOCK = 0x14, SCHEDULER_DEQUE_END = 0x1c, SCHEDULER_DEQUE_COUNT = 0x2c,
    SCHEDULER_VECTOR_BEGIN = 4, SCHEDULER_VECTOR_END = 8, SCHEDULER_VECTOR_CAPACITY = 12,
    SCHEDULER_MAP_HEAD = 4, SCHEDULER_MAP_COUNT = 12,
};

typedef void (THIS *SchedulerBrain)(u8*);
typedef void (THIS *SchedulerObserve)(u8*, u32);
typedef void (THIS *SchedulerPlan)(u8*, u8*, u32*);
typedef u32 (THIS *SchedulerBody)(u8*, u8*, u32, u32*);
typedef void (THIS *SchedulerDequeMove)(u32*, int);
typedef void (THIS *SchedulerMapRange)(u8*, u32*, u32, u32);
typedef void (THIS *SchedulerMapCopy)(u8*, const u8*);
typedef void (THIS *SchedulerMapErase)(u8*, u32*, u32);

static int owner_scheduler_enabled;
static char owner_scheduler_result_path[2048];
static u32 scheduler_slices, scheduler_forwarded, scheduler_plans, scheduler_resumes;
static u32 scheduler_executed, scheduler_skipped, scheduler_refills, scheduler_retirements;

static void scheduler_retire(u8* brain) {
    ((SchedulerBrain)0x428b40)(brain);
    ++scheduler_retirements;
}

static void scheduler_refresh(u8* brain) {
    scheduler_retire(brain);
    const u8* sources = brain + SCHEDULER_SOURCES;
    for (u32 slot = get(sources + SCHEDULER_VECTOR_BEGIN);
         slot != get(sources + SCHEDULER_VECTOR_END); slot += 4) {
        u8* source = (u8*)get((const void*)slot);
        if (!get(source + 0x35))
            continue;
        const u32 activity = get(source + 0x89);
        if (activity == 1 || activity == 2)
            put(source + 0x89, activity == 1 ? 3 : 0);
    }
    ((SchedulerBrain)0x417580)(brain);
    ((SchedulerBrain)0x428e40)(brain);
    ((SchedulerObserve)0x4181d0)(brain, 2);
    brain[SCHEDULER_FRESH] = 1;
}

static void scheduler_refill_roots(u8* brain) {
    u8* pending = brain + SCHEDULER_ROOTS;
    const u8* manager = brain + SCHEDULER_SOURCES;
    u32 begin = get(pending + SCHEDULER_VECTOR_BEGIN);
    if (!brain[SCHEDULER_RESET] && begin && begin != get(pending + SCHEDULER_VECTOR_END))
        return;
    const u32 first = get(manager + SCHEDULER_VECTOR_BEGIN);
    const u32 size = first ? get(manager + SCHEDULER_VECTOR_END) - first : 0;
    if (size > get(pending + SCHEDULER_VECTOR_CAPACITY) - begin) {
        ((void (*)(void*))0x597870)((void*)begin);
        begin = (u32)((void* (*)(u32))0x597850)(size);
        put(pending + SCHEDULER_VECTOR_BEGIN, begin);
        put(pending + SCHEDULER_VECTOR_CAPACITY, begin + size);
    }
    if (size)
        copy((void*)begin, (const void*)first, size);
    put(pending + SCHEDULER_VECTOR_END, begin + size);
}

static u32 scheduler_next_phase(const u8* brain) {
    const u32 held = get(brain + SCHEDULER_PHASE);
    for (u32 phase = SCHEDULER_GENERAL; phase < SCHEDULER_ROOT; ++phase) {
        const u8* queue = brain + SCHEDULER_SPECIAL + (phase - SCHEDULER_GENERAL) * SCHEDULER_QUEUE_BYTES;
        if (held <= phase && get(queue + SCHEDULER_DEQUE_COUNT))
            return phase;
    }
    const u8* roots = brain + SCHEDULER_ROOTS;
    const u32 begin = get(roots + SCHEDULER_VECTOR_BEGIN);
    return begin && begin != get(roots + SCHEDULER_VECTOR_END) ? SCHEDULER_ROOT : 0;
}

static u8* scheduler_deque_back(const u8* queue) {
    u32 iterator[4];
    copy(iterator, queue + SCHEDULER_DEQUE_BLOCK, sizeof(iterator));
    ((SchedulerDequeMove)0x42d830)(iterator, -1);
    return (u8*)get((const void*)iterator[2]);
}

static void scheduler_deque_pop(u8* queue) {
    const SchedulerBrain trim = (SchedulerBrain)0x42b170;
    if (get(queue + SCHEDULER_DEQUE_END) == get(queue + SCHEDULER_DEQUE_BLOCK))
        trim(queue);
    const u32 count = get(queue + SCHEDULER_DEQUE_COUNT);
    if (count)
        put(queue + SCHEDULER_DEQUE_END, get(queue + SCHEDULER_DEQUE_END) - 4);
    put(queue + SCHEDULER_DEQUE_COUNT, count - 1);
    if (count == 1)
        trim(queue);
}

static void scheduler_plan(u8* brain, u32* budget) {
    u8* roots = brain + SCHEDULER_ROOTS;
    scheduler_refill_roots(brain);
    for (u32 phase = scheduler_next_phase(brain); phase; phase = scheduler_next_phase(brain)) {
        u8* queue = brain + SCHEDULER_SPECIAL + (phase - SCHEDULER_GENERAL) * SCHEDULER_QUEUE_BYTES;
        const int root = phase == SCHEDULER_ROOT;
        u8* source = root ? (u8*)get((const void*)(get(roots + SCHEDULER_VECTOR_END) - 4))
                          : scheduler_deque_back(queue);
        put(brain + SCHEDULER_PHASE, phase);
        put(brain + SCHEDULER_CURRENT, (u32)source);
        if (phase != SCHEDULER_GENERAL || !get(source + 5)) {
            const SchedulerPlan plan = (SchedulerPlan)(phase == SCHEDULER_GENERAL ? 0x421f70 : 0x423590);
            ++scheduler_plans;
            plan(brain, source, budget);
            /* The same tail remains pending when the call uses its last unit. */
            if ((int)budget[2] <= 0)
                return;
        }
        if (root)
            put(roots + SCHEDULER_VECTOR_END, get(roots + SCHEDULER_VECTOR_END) - 4);
        else
            scheduler_deque_pop(queue);
        put(brain + SCHEDULER_PHASE, 0);
        put(brain + SCHEDULER_CURRENT, 0);
        if (!brain[SCHEDULER_FRESH]) {
            ((SchedulerBrain)0x428f80)(brain);
            scheduler_refresh(brain);
            ++scheduler_resumes;
        }
    }
}

static int scheduler_source_available(u8* source) {
    const u32 activity = get((const void*)0x5d854c);
    put((void*)0x5d854c, 3);
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    const int available = next(source, cursor) != 0;
    /* The original drains from the second read even when the first was empty. */
    while (next(source, cursor)) {}
    put((void*)0x5d854c, activity);
    return available;
}

static u32 scheduler_first_task(const u8* pending) {
    return get((const void*)get(pending + SCHEDULER_MAP_HEAD));
}

static void scheduler_execute(u8* brain, u32* budget) {
    u8* pending = brain + SCHEDULER_EXECUTION;
    const u8* active_map = brain + SCHEDULER_ACTIVE;
    if (brain[SCHEDULER_RESET] || !get(pending + SCHEDULER_MAP_COUNT)) {
        u32 erased;
        ((SchedulerMapRange)0x42b6f0)(pending, &erased, scheduler_first_task(pending),
            get(pending + SCHEDULER_MAP_HEAD));
        pending[1] = active_map[1];
        ((SchedulerMapCopy)0x42d8f0)(pending, active_map);
        ++scheduler_refills;
    }
    while (get(pending + SCHEDULER_MAP_COUNT) && (int)budget[2] > 0) {
        u8* task = (u8*)get((const u8*)scheduler_first_task(pending) + 0x10);
        const u32 tick = get(brain + SCHEDULER_CLOCK);
        if ((int)tick < (int)get(task + INSTALL_EXPIRY) && !task[INSTALL_RESULT] &&
            scheduler_source_available((u8*)get(task + INSTALL_SOURCE))) {
            const u8* table = (const u8*)get(task);
            const SchedulerBody execute = (SchedulerBody)get(table + 0x14);
            task[INSTALL_RESULT] = !(u8)execute(task, brain + SCHEDULER_ROWS,
                get(brain + SCHEDULER_CLOCK), budget);
            ++scheduler_executed;
        } else {
            ++scheduler_skipped;
        }
        u32 erased;
        ((SchedulerMapErase)0x42b320)(pending, &erased, scheduler_first_task(pending));
    }
}

static int owner_scheduler_try(u8* brain, int total, u32* budget)
    __asm__("mnm_scheduler_try") __attribute__((used));
static int owner_scheduler_try(u8* brain, int total, u32* budget) {
    const u32 error = GetLastError();
    const int admitted = world() && !get((const void*)0x6e1f64) && get(brain) <= 1 &&
        get(brain + SCHEDULER_PHASE) <= SCHEDULER_ROOT;
    SetLastError(error);
    if (!admitted) {
        ++scheduler_forwarded;
        return 0;
    }
    ++scheduler_slices;
    const int planning = total / 2;
    budget[0] = budget[2] = (u32)planning;
    put((void*)0x5d854c, 2);
    if (get(brain + SCHEDULER_PHASE)) {
        ((SchedulerBrain)0x428f80)(brain);
        brain[SCHEDULER_FRESH] = 0;
    } else {
        scheduler_refresh(brain);
    }
    if (brain[SCHEDULER_FORCED])
        scheduler_retire(brain);
    else
        scheduler_plan(brain, budget);

    budget[0] = budget[2] = (u32)(total - planning);
    if (!brain[SCHEDULER_FRESH])
        ((SchedulerBrain)0x428f80)(brain);
    put((void*)0x5d854c, 3);
    scheduler_execute(brain, budget);
    ((SchedulerBrain)0x417580)(brain);
    brain[SCHEDULER_RESET] = 0;
    return 1;
}

static void __attribute__((naked)) owner_scheduler_entry(void) {
    /* The original frame already holds the budget local and saved ESI. */
    __asm__ volatile(
        "pushfl\n pushal\n leal -0x1c(%ebp), %eax\n pushl %eax\n pushl 8(%ebp)\n pushl %esi\n"
        "call mnm_scheduler_try\n addl $12, %esp\n testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n jmp *mnm_scheduler_return\n"
        "1: popal\n popfl\n pushl %ebx\n movl 8(%ebp), %ebx\n movl %ebx, %eax\n jmp *mnm_scheduler_resume");
}

static void owner_scheduler_configure(void) {
    char active[2];
    owner_scheduler_enabled = 0;
    owner_scheduler_result_path[0] = 0;
    if (selection_only || GetEnvironmentVariableA("MNM_OWNER_SCHEDULER_ACTIVE", active, 2) != 1 ||
        active[0] != '1' || !same(OWNER_SCHEDULER_SITE, owner_scheduler_bytes, sizeof(owner_scheduler_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_OWNER_SCHEDULER_RESULT",
        owner_scheduler_result_path, sizeof(owner_scheduler_result_path));
    if (length >= sizeof(owner_scheduler_result_path))
        owner_scheduler_result_path[0] = 0;
    owner_scheduler_enabled = 1;
}

static void owner_scheduler_close(void) {
    if (!owner_scheduler_enabled || !owner_scheduler_result_path[0])
        return;
    HANDLE file = CreateFileA(owner_scheduler_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u32 result[] = {0x414d4e4d, 0x31305354, /* MNMATS01 */
        scheduler_slices, scheduler_forwarded, scheduler_plans, scheduler_resumes,
        scheduler_executed, scheduler_skipped, scheduler_refills, scheduler_retirements};
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
