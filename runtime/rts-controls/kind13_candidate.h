/* Kind 13 next-candidate virtual. The bounded regional search stays in the engine. */
#define KIND13_CANDIDATE_SLOT 0x5c5a38
#define KIND13_CANDIDATE_ORIGINAL 0x43b4c0
#define KIND13_SEARCH_EXIT 0x43ba6d
static const u8 kind13_candidate_slot_bytes[] = {0xc0, 0xb4, 0x43, 0};
static const u8 kind13_search_exit_bytes[] = {0x8b, 0x44, 0x24, 0x10, 0x3b, 0xc8};
static const u8 kind13_search_bytes[] = {0x8b, 0x8d, 0x9c, 1, 0, 0};
static const u32 kind13_search_begin __asm__("mnm_kind13_search_begin")
    __attribute__((used)) = 0x43b6aa;
static const u32 kind13_search_resume __asm__("mnm_kind13_search_resume")
    __attribute__((used)) = KIND13_SEARCH_EXIT + sizeof(kind13_search_exit_bytes);

enum {
    KIND13_DEADLINE = 0x16, KIND13_RESET = 0xec, KIND13_CLOSEST = 0xf5,
    KIND13_PATH = 0x135, KIND13_PATH_CURSOR = 0x141, KIND13_ELIGIBLE = 0x149,
    KIND13_SOURCE_CURSOR = 0x14a, KIND13_PREFIX_CONTEXT = 0x14e,
    KIND13_WIZARD_GROUP = 0x152, KIND13_SAVED_WORD = 0x153, KIND13_TARGET = 0x157,
    KIND13_RISK = 0x15b, KIND13_LIFETIME = 0x15f, KIND13_FEATURES = 0x163,
    KIND13_FRESH = 0x193, KIND13_LEAF = 0x194, KIND13_EFFECT = 0x198,
    KIND13_REGION = 0x19c, KIND13_PHASE = 0x1a0, KIND13_REMAINING = 0x1a4,
    KIND13_SEEK = 0, KIND13_ASSIGN = 1, KIND13_ROUTE = 2, KIND13_DONE = 3,
};
enum {
    KIND13_CALLS, KIND13_FORWARDED, KIND13_TARGETS, KIND13_PROBES, KIND13_YIELDS,
    KIND13_CANDIDATES, KIND13_MISSES, KIND13_COUNTS,
};
enum { KIND13_ACTOR_REGION = 0xde7, KIND13_EFFECT_REGION = 0x7a };

typedef u8* (THIS *Kind13NextEffect)(void*);
typedef const u8* (THIS *Kind13Task)(const u8*, int);
typedef int (THIS *Kind13MaximumHealth)(const u8*);
typedef int (WIN *Kind13Distance)(u32, u32, u32, u32, u32, u32);
typedef float (THIS *Kind13Influence)(const u8*, u32);
typedef u8 (THIS *Kind13RegionFeature)(const void*, u32, u32, u32, u32, u32, u32, u32);
typedef float (THIS *Kind13Score)(u8*, const float*);
typedef void (THIS *Kind13Weight)(u8*, u32, float*, u32);

static int kind13_candidate_enabled;
static char kind13_candidate_result_path[2048];
static u32 kind13_candidate_counts[KIND13_COUNTS];

static int kind13_actor_wizard(const u8* actor) {
    const u32 kind = get((const void*)get(actor + 0xac));
    return !kind || (kind >= 24 && kind <= 26);
}

static int __attribute__((naked)) kind13_search(u8* task, const u8* actor, int expansions, int wizard) {
    /* Original 0x130-byte local frame plus the four nonvolatile registers.
     * The tagged return lets the exit hook distinguish this frame. */
    __asm__ volatile(
        "call 1f\n mnm_kind13_search_return: ret\n"
        "1: subl $0x130, %esp\n pushl %ebx\n pushl %ebp\n pushl %esi\n pushl %edi\n"
        "movl 0x148(%esp), %ebp\n movl 0x14c(%esp), %ebx\n"
        "xorl %eax, %eax\n leal 0x98(%esp), %edi\n movl $21, %ecx\n rep stosl\n"
        "movl %ebx, 0x9c(%esp)\n movl 0x27(%ebp), %eax\n movl %eax, 0xde(%esp)\n"
        "movl 0x154(%esp), %eax\n movl %eax, 0xe2(%esp)\n"
        "movl 0x150(%esp), %eax\n jmp *mnm_kind13_search_begin");
}

static void __attribute__((naked)) kind13_candidate_search_exit(void) {
    __asm__ volatile(
        "cmpl $mnm_kind13_search_return, 0x140(%esp)\n je 1f\n"
        "movl 0x10(%esp), %eax\n cmpl %eax, %ecx\n jmp *mnm_kind13_search_resume\n"
        "1: movl 0x18(%esp), %eax\n"
        "popl %edi\n popl %esi\n popl %ebp\n popl %ebx\n addl $0x130, %esp\n ret");
}

static int kind13_pick_target(u8* task, const u8* actor) {
    const u8 flags = *(const u8*)(0x6a5f80 + get(actor + 0xa8) * 0x5c9 + 0x580);
    if (!(flags & 4)) {
        const u32 health = get(actor + 0xe4);
        if (!(flags & 2) || health >= (u32)((Kind13MaximumHealth)0x5075f0)(actor))
            return 0;
    }
    if (get(actor + 0x7c))
        return 0;
    const int width = (int)get((const void*)0x6c5494), height = (int)get((const void*)0x6c5498);
    const Kind13Distance distance = (Kind13Distance)0x40a6b0;
    const Kind13NextEffect next = (Kind13NextEffect)0x544d60;
    put((void*)0x6b1258, 0);
    put((void*)0x6b125c, get((const void*)0x6b1248));
    int best = 0x7fffffff;
    for (u8* effect = next((void*)0x6b1248); effect; effect = next((void*)0x6b1248)) {
        const u32 kind = get(effect + 0x2a);
        if (kind > 4 && kind != 6)
            continue;
        const int squared = distance(target_refresh_wrap(get(actor + 8), width),
            target_refresh_wrap(get(actor + 12), height), get(actor + 16),
            target_refresh_wrap(get(effect + 8), width),
            target_refresh_wrap(get(effect + 12), height), get(effect + 16));
        if (squared < best) {
            best = squared;
            put(task + KIND13_EFFECT, (u32)effect);
        }
    }
    return best != 0x7fffffff;
}

static int kind13_already_targeted(const u8* actor, const u8* evaluator) {
    const u8* previous = ((Kind13Task)0x522770)(actor, 0);
    return previous && get(previous + HOSTILE_KIND) == 13 &&
           get(previous + 0x177) == get(evaluator + KIND13_EFFECT);
}

static int kind13_other_assignment(u8* task, u8* source) {
    const TaskSourceRead next_member = (TaskSourceRead)0x4079f0;
    const u32 member = ((TaskSourceBegin)0x407920)(source);
    for (const u8* actor = (const u8*)next_member(source, member); actor;
         actor = (const u8*)next_member(source, member)) {
        if (kind13_already_targeted(actor, task))
            return 0;
    }
    const Kind13NextEffect next_actor = (Kind13NextEffect)0x52a710;
    put((void*)0x6def68, 0x412aa0);
    put((void*)0x6def60, 0);
    put((void*)0x6def6c, 0);
    put((void*)0x6def64, get((const void*)0x6def58));
    for (const u8* actor = next_actor((void*)0x6def58); actor; actor = next_actor((void*)0x6def58)) {
        if (get(actor + 0x174) == get(task + HOSTILE_OWNER) && kind13_already_targeted(actor, task))
            return 1;
    }
    return 0;
}

static int kind13_lifetime(int travel) {
    int lifetime;
    __asm__ volatile(
        "pushl $0x42c80000\n movl $0x40b3f0, %%eax\n call *%%eax\n"
        "fiaddl %1\n fadds 0x5c5a7c\n movl $0x59bee0, %%eax\n call *%%eax"
        : "=a"(lifetime) : "m"(travel) : "ecx", "edx", "cc", "memory", "st");
    return lifetime;
}

static void kind13_candidate_build(u8* task, u8* source, const u8* actor, float* score) {
    const u8* path = (const u8*)get(task + KIND13_PATH);
    put(task + KIND13_TARGET, get(task + KIND13_EFFECT));
    put(task + KIND13_SAVED_WORD, get(actor + 0x678));
    if (!task[KIND13_WIZARD_GROUP]) {
        const TaskSourceRead next = (TaskSourceRead)0x4079f0;
        const u32 cursor = ((TaskSourceBegin)0x407920)(source);
        volatile float influence = 0.f;
        for (const u8* member = (const u8*)next(source, cursor); member;
             member = (const u8*)next(source, cursor)) {
            /* The original rounds this accumulator on every member. */
            influence += ((Kind13Influence)0x52a0f0)(member, get(task + KIND13_REGION));
        }
    }
    const int travel = ((ProbeTravel)0x5227a0)(actor, (int)get(path + 0x18));
    const int danger = (int)get(path + 0x1c);
    const ProbeRisk risk = (ProbeRisk)0x523070;
    const int initial = risk(actor, (const void*)get(path), 0);
    put(task + KIND13_RISK, 0);
    for (u32 pos = get(task + KIND13_PATH_CURSOR); pos != (u32)path;) {
        pos -= 32;
        put(task + KIND13_PATH_CURSOR, pos);
        const void* region = (const void*)get((const void*)pos);
        const int maximum = (int)get(task + KIND13_RISK);
        /* The original queries a new maximum again before writing it. */
        put(task + KIND13_RISK, maximum <= risk(actor, region, 0)
            ? risk(actor, region, 0) : maximum);
    }
    const int lifetime = kind13_lifetime(travel);
    put(task + KIND13_LIFETIME, lifetime);
    u8* features = task + KIND13_FEATURES;
    ((HostilePrefix)HOSTILE_PREFIX_ENTRY)(source, (void*)get(task + KIND13_PREFIX_CONTEXT),
        lifetime, features, 67,
        28, 29, 30, 31, 8, 13, 27, 3, 32, 33, 26, 34, 35,
        36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49,
        50, 51, 52, 53, 54, 55, 57, 58, 86, 87, 88, 89, 66, 71,
        85, 61, 90, 91, 84, 92, 93, 94, 95, 96, 97, 98, 99, 100,
        101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112);
    const u32 owner = get(task + HOSTILE_OWNER);
    ((HostileOwnerActor)0x466870)((void*)0x643a80, owner);
    const HostileAppend append = (HostileAppend)0x43de50;
    const int health = (int)get(actor + 0xe4);
    append(features, (void*)get(features + 8), 1, &health);
    const int maximum_health = ((Kind13MaximumHealth)0x5075f0)(actor);
    append(features, (void*)get(features + 8), 1, &maximum_health);
    append(features, (void*)get(features + 8), 1, &travel);
    append(features, (void*)get(features + 8), 1, &danger);
    append(features, (void*)get(features + 8), 1, &initial);
    /* The pinned destination check reads region fields through ECX. Its
     * seven stack words include two indeterminate path-record values. */
    const int blocked = ((Kind13RegionFeature)0x415550)(
        (const void*)hostile_probes_region(get(task + KIND13_REGION)), 5, 0, 0, 0, 0, 0, 0) != 0;
    append(features, (void*)get(features + 8), 1, &blocked);

    const u32 kind = get(task + HOSTILE_KIND);
    float probabilities[3];
    ((HostileInference)0x4766b0)((void*)0x6c3898, kind, features, 3, probabilities);
    *score = ((Kind13Score)0x414ff0)(task, probabilities);
    ((Kind13Weight)0x40edb0)(task, get(task + HOSTILE_KIND), score, get(task + HOSTILE_OWNER));
    put(task + KIND13_PHASE, KIND13_DONE);
}

static u32 kind13_candidate_run(u8* task, u8* source, float* score, u8* budget, int tick) {
    if (!task[KIND13_ELIGIBLE])
        return 0;
    const GroupNext next = (GroupNext)0x407a80;
    const u32 cursor = get(task + KIND13_SOURCE_CURSOR);
    u8* leaf = (u8*)get(task + KIND13_LEAF);
    if (task[KIND13_FRESH]) {
        task[KIND13_FRESH] = 0;
        leaf = next(source, cursor);
        put(task + KIND13_LEAF, (u32)leaf);
        put(task + KIND13_PHASE, KIND13_SEEK);
    }
    while (leaf && tick <= (int)get(task + KIND13_DEADLINE)) {
        const u8* actor = (const u8*)get(leaf + GROUP_ACTOR);
        const u32 phase = get(task + KIND13_PHASE);
        if (phase != KIND13_DONE && (phase != KIND13_SEEK || kind13_pick_target(task, actor))) {
            kind13_candidate_counts[KIND13_TARGETS] += phase == KIND13_SEEK;
            int route_ready = 1;
            if (phase <= KIND13_ASSIGN) {
                const int assigned = kind13_other_assignment(task, source);
                if (get(actor + KIND13_ACTOR_REGION) == ~0u)
                    return 0;
                const u32 goal = get((const u8*)get(task + KIND13_EFFECT) + KIND13_EFFECT_REGION);
                put(task + KIND13_REGION, goal);
                route_ready = goal != ~0u && !assigned;
                if (goal != ~0u) {
                    task[KIND13_RESET] = 1;
                    put(task + KIND13_REMAINING, 20);
                }
            }
            if (route_ready) {
                if (get(actor + KIND13_ACTOR_REGION) == ~0u)
                    return 0;
                const int remaining = (int)get(task + KIND13_REMAINING), available = (int)get(budget + 8);
                const int grant = remaining < available ? remaining : available;
                put(budget + 8, (u32)available - grant);
                put(task + KIND13_REMAINING, (u32)remaining - grant);
                ++kind13_candidate_counts[KIND13_PROBES];
                const int unused = kind13_search(task, actor, hostile_probes_expand(grant),
                    kind13_actor_wizard(actor));
                const int reached = unused > 0 &&
                    get(task + KIND13_CLOSEST) == hostile_probes_region(get(task + KIND13_REGION));
                const int refund = hostile_probes_refund(unused);
                put(budget + 8, get(budget + 8) + refund);
                put(task + KIND13_REMAINING, get(task + KIND13_REMAINING) + refund);
                if ((int)get(budget + 8) <= 0) {
                    put(task + KIND13_PHASE, KIND13_ROUTE);
                    ++kind13_candidate_counts[KIND13_YIELDS];
                    return 0;
                }
                if (reached) {
                    kind13_candidate_build(task, source, actor, score);
                    ++kind13_candidate_counts[KIND13_CANDIDATES];
                    return 1;
                }
                ++kind13_candidate_counts[KIND13_MISSES];
            }
        }
        leaf = next(source, cursor);
        put(task + KIND13_LEAF, (u32)leaf);
        put(task + KIND13_PHASE, KIND13_SEEK);
    }
    return 0;
}

static u32 THIS kind13_candidate_entry(u8* task, float* score, u8* budget, int tick) {
    const u32 error = GetLastError();
    u8* source = (u8*)get(task + HOSTILE_SOURCE);
    const int admitted = world() && !get((const void*)0x6e1f64) && owner_task_float_mode() &&
        get(task + HOSTILE_KIND) == 13 && get(task + HOSTILE_OWNER) < 8 && source &&
        (int)get((const void*)0x6c5494) > 0 && (int)get((const void*)0x6c5498) > 0 &&
        get(task + KIND13_SOURCE_CURSOR) < 8 && get(task + KIND13_PHASE) <= KIND13_DONE &&
        hostile_candidate_vector_valid(task + KIND13_FEATURES);
    SetLastError(error);
    if (!admitted) {
        ++kind13_candidate_counts[KIND13_FORWARDED];
        return ((HostileNext)KIND13_CANDIDATE_ORIGINAL)(task, score, budget, tick);
    }
    ++kind13_candidate_counts[KIND13_CALLS];
    return kind13_candidate_run(task, source, score, budget, tick);
}

static void kind13_candidate_configure(void) {
    char active[2];
    kind13_candidate_enabled = 0;
    kind13_candidate_result_path[0] = 0;
    if (selection_only || GetEnvironmentVariableA("MNM_KIND13_CANDIDATE_ACTIVE", active, 2) != 1 ||
        active[0] != '1' || !same(KIND13_CANDIDATE_SLOT, kind13_candidate_slot_bytes,
                                  sizeof(kind13_candidate_slot_bytes)) ||
        !same((u32)kind13_search_begin, kind13_search_bytes, sizeof(kind13_search_bytes)) ||
        !same(KIND13_SEARCH_EXIT, kind13_search_exit_bytes, sizeof(kind13_search_exit_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_KIND13_CANDIDATE_RESULT",
        kind13_candidate_result_path, sizeof(kind13_candidate_result_path));
    if (length >= sizeof(kind13_candidate_result_path))
        kind13_candidate_result_path[0] = 0;
    kind13_candidate_enabled = 1;
}

static void kind13_candidate_close(void) {
    if (!kind13_candidate_enabled || !kind13_candidate_result_path[0])
        return;
    HANDLE file = CreateFileA(kind13_candidate_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    u32 result[2 + KIND13_COUNTS] = {0x414d4e4d, 0x31303331}; /* MNMA1301 */
    for (u32 i = 0; i < KIND13_COUNTS; ++i)
        result[2 + i] = kind13_candidate_counts[i];
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
