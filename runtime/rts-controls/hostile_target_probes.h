/* Kind 6 next-candidate dispatch. The regional search still uses the engine
 * containers and node expansion code between 0x431f69 and 0x43233f. */
#define HOSTILE_PROBES_SLOT 0x5c5974
#define HOSTILE_PROBES_ORIGINAL 0x431ce0
#define HOSTILE_PROBES_EXIT 0x43233f
static const u8 hostile_probes_slot_bytes[] = {0xe0, 0x1c, 0x43, 0};
static const u8 hostile_probes_exit_bytes[] = {0x8b, 0x44, 0x24, 0x28, 0x3b, 0xc8};
static const u32 hostile_probes_search __asm__("mnm_probes_search")
    __attribute__((used)) = 0x431f69;
static const u32 hostile_probes_resume __asm__("mnm_probes_resume")
    __attribute__((used)) = 0x432345;
static const u32 hostile_probes_complete_at __asm__("mnm_probes_complete_at")
    __attribute__((used)) = HOSTILE_CANDIDATE_SITE;

enum {
    PROBE_RESET_SEARCH = 0xec, PROBE_CLOSEST = 0xf5,
    PROBE_PATH_BEGIN = 0x135, PROBE_PATH_CURSOR = 0x141,
    PROBE_TARGET_AUX = 0x153, PROBE_MAX_RISK = 0x157,
    PROBE_MEMBER_CURSOR = 0x190, PROBE_ACTOR = 0x194,
    PROBE_AUX = 0x198, PROBE_PHASE = 0x1a8,
    PROBE_MEMBER_PHASE = 0x1ac, PROBE_REMAINING = 0x1b0,
};

typedef u32 (THIS *HostileNext)(u8*, float*, u8*, int);
typedef int (THIS *ProbeTravel)(const u8*, int);
typedef int (THIS *ProbeRisk)(const u8*, const void*, int);

static int hostile_probes_enabled;
static u32 hostile_probes_targets, hostile_probes_grants, hostile_probes_yields;
static u32 hostile_probes_candidates, hostile_probes_misses, hostile_probes_forwarded;
static char hostile_probes_result_path[2048];

static int __attribute__((naked)) hostile_probes_step(u8* task, int expansions) {
    /* Stand up the original evaluator frame for the search subroutine.
     * Its return address identifies this frame at the shared exit hook. */
    __asm__ volatile(
        "call 1f\n mnm_probes_step_return: ret\n"
        "1: subl $0x124, %esp\n pushl %ebx\n pushl %ebp\n pushl %esi\n pushl %edi\n"
        "movl 0x13c(%esp), %ebp\n movl 0x140(%esp), %ebx\n"
        "xorl %eax, %eax\n leal 0x84(%esp), %edi\n movl $21, %ecx\n rep stosl\n"
        "movl 0x194(%ebp), %eax\n movl %eax, 0x88(%esp)\n"
        "movl 0x27(%ebp), %eax\n movl %eax, 0xca(%esp)\n"
        "movzbl 0x152(%ebp), %eax\n movl %eax, 0xce(%esp)\n"
        "movl %ebx, %eax\n jmp *mnm_probes_search");
}

static void __attribute__((naked)) hostile_probes_exit(void) {
    __asm__ volatile(
        "cmpl $mnm_probes_step_return, 0x134(%esp)\n je 1f\n"
        "movl 0x28(%esp), %eax\n cmpl %eax, %ecx\n jmp *mnm_probes_resume\n"
        "1: movl 0x18(%esp), %eax\n popl %edi\n popl %esi\n popl %ebp\n popl %ebx\n"
        "addl $0x124, %esp\n ret");
}

static u32 THIS __attribute__((naked)) hostile_probes_complete(u8* task, float* score,
                                                              u8* budget, int tick) {
    /* The existing completion hook and original epilogue read this layout. */
    __asm__ volatile(
        "subl $0x124, %esp\n pushl %ebx\n pushl %ebp\n movl %ecx, %ebp\n"
        "pushl %esi\n pushl %edi\n jmp *mnm_probes_complete_at");
}

static u8* hostile_probes_next_target(u8* task) {
    u8* root = (u8*)get(task + PREPARATION_GROUPS);
    const u32 slot = get(task + PREPARATION_CURSOR);
    u8* cursor = root + 0x49 + slot * 4;
    const u32 end = get(root + 0x2d);
    const int activity = (int)get((void*)0x5d854c);
    for (u32 position = get(cursor); position != end; position += 4) {
        u8* child = (u8*)get((void*)position);
        put(cursor, position + 4);
        if (!child)
            break;
        if (!get(child + 0x35) || (int)get(child + 0x89) >= activity) {
            ++hostile_probes_targets;
            return child;
        }
    }
    root[0x41 + slot] = 1;
    return 0;
}

static void hostile_probes_start_target(u8* task, u8* source, u8* target) {
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    put(task + PROBE_MEMBER_CURSOR, cursor);
    if (get(target + 0x19) == 0xffffffff)
        return;
    put(task + PROBE_TARGET_AUX, (u32)target);
    put(task + PROBE_AUX, 0);
    put(task + HOSTILE_TRAVEL, 0);
    put(task + HOSTILE_DANGER, 0);
    put(task + HOSTILE_RISK, 0);
    put(task + PROBE_MAX_RISK, 0);
    put(task + PROBE_ACTOR, (u32)((TaskSourceRead)0x4079f0)(source, cursor));
    put(task + PROBE_MEMBER_PHASE, 0);
}

static int hostile_probes_expand(int grant) {
    int expanded;
    __asm__ volatile(
        "fildl %1\n fdivs 0x5c5a68\n movl $0x59bee0, %%eax\n call *%%eax"
        : "=&a"(expanded) : "m"(grant) : "ecx", "edx", "cc", "memory", "st");
    return expanded;
}

static int hostile_probes_refund(int remaining) {
    if (remaining <= 0)
        return remaining;
    int refund;
    __asm__ volatile(
        "fildl %1\n fmuls 0x5c5a68\n fcoms 0x5c5388\n fnstsw %%ax\n testb $0x41, %%ah\n"
        "jz 1f\n fstp %%st(0)\n flds 0x5c5388\n"
        "1: movl $0x59bee0, %%eax\n call *%%eax"
        : "=&a"(refund) : "m"(remaining) : "ecx", "edx", "cc", "memory", "st");
    return refund;
}

static u32 hostile_probes_region(u32 index) {
    return index < get((void*)0x6eaf0c) ? get((void*)0x6eaf08) + index * 660 : 0;
}

static void hostile_probes_accumulate(u8* task, const u8* actor, const u8* target) {
    const u32 begin = get(task + PROBE_PATH_BEGIN);
    const u8* first = (const u8*)begin;
    const ProbeRisk risk = (ProbeRisk)0x523070;
    const int travel = ((ProbeTravel)0x5227a0)(actor, (int)get(first + 0x18));
    if (!task[PREPARATION_WIZARD]) {
        const u32 region = get(target + 0x19);
        u8* auxiliary = task + PROBE_AUX;
        __asm__ volatile(
            "pushl %[region]\n movl %[actor], %%ecx\n movl $0x52a0f0, %%eax\n call *%%eax\n"
            "fadds (%[auxiliary])\n fstps (%[auxiliary])"
            : : [actor] "r"(actor), [region] "r"(region), [auxiliary] "r"(auxiliary)
            : "eax", "ecx", "edx", "cc", "memory", "st");
    }
    if ((int)get(task + HOSTILE_TRAVEL) <= travel)
        put(task + HOSTILE_TRAVEL, travel);
    put(task + HOSTILE_DANGER, get(task + HOSTILE_DANGER) + get(first + 0x1c));
    put(task + HOSTILE_RISK, get(task + HOSTILE_RISK) + risk(actor, (void*)get(first), 0));
    for (u32 position = get(task + PROBE_PATH_CURSOR); position != begin;) {
        position -= 32;
        put(task + PROBE_PATH_CURSOR, position);
        const void* region = (const void*)get((void*)position);
        /* The original queries the danger again when it supplies the maximum. */
        if ((int)get(task + PROBE_MAX_RISK) <= risk(actor, region, 0))
            put(task + PROBE_MAX_RISK, risk(actor, region, 0));
    }
}

static void hostile_probes_next_member(u8* task, u8* source) {
    const u32 cursor = get(task + PROBE_MEMBER_CURSOR);
    put(task + PROBE_ACTOR, (u32)((TaskSourceRead)0x4079f0)(source, cursor));
}

static int hostile_probes_admitted(u8* task, u8* source) {
    if (!readable(source, 0x8d) || get(source + 0x39) ||
        !hostile_preparation_admitted(task, source) || !owner_task_float_mode())
        return 0;
    const u8* root = (const u8*)get(task + PREPARATION_GROUPS);
    const u32 slot = get(task + PREPARATION_CURSOR);
    if (slot >= 8 || !readable(root, 0x8d))
        return 0;
    const u32 begin = get(root + 0x29), end = get(root + 0x2d);
    const u32 position = get(root + 0x49 + slot * 4);
    if (position < begin || position > end || ((begin | position | end) & 3) ||
        get(task + PROBE_PHASE) > 1)
        return 0;
    if (task[HOSTILE_EMITTED] || !get(task + PROBE_PHASE))
        return 1;
    const u32 current = get(task + PROBE_ACTOR);
    return get(task + PROBE_MEMBER_CURSOR) < 8 && get(task + PROBE_MEMBER_PHASE) <= 1 &&
           (!current || current == get(source + 0x35));
}

static u32 THIS hostile_probes_entry(u8* task, float* score, u8* budget, int tick) {
    const u32 error = GetLastError();
    u8* source = (u8*)get(task + HOSTILE_SOURCE);
    if (!task[PREPARATION_ELIGIBLE] || !hostile_probes_admitted(task, source)) {
        ++hostile_probes_forwarded;
        SetLastError(error);
        return ((HostileNext)HOSTILE_PROBES_ORIGINAL)(task, score, budget, tick);
    }
    SetLastError(error);

    u8* target = (u8*)get(task + HOSTILE_TARGET);
    if (task[HOSTILE_EMITTED]) {
        task[HOSTILE_EMITTED] = 0;
        target = hostile_probes_next_target(task);
        put(task + HOSTILE_TARGET, (u32)target);
        put(task + PROBE_PHASE, 0);
    }
    while (target && tick <= (int)get(task + PREPARATION_DEADLINE)) {
        if (!get(task + PROBE_PHASE))
            hostile_probes_start_target(task, source, target);
        if (get(target + 0x19) != 0xffffffff || get(task + PROBE_PHASE)) {
            for (const u8* actor = (const u8*)get(task + PROBE_ACTOR);
                 actor; actor = (const u8*)get(task + PROBE_ACTOR)) {
                if (!get(task + PROBE_MEMBER_PHASE)) {
                    task[PROBE_RESET_SEARCH] = 1;
                    put(task + PROBE_REMAINING, 20);
                }
                if (get(actor + 0xde7) == 0xffffffff)
                    return 0;
                const int available = (int)get(budget + 8);
                const int remaining = (int)get(task + PROBE_REMAINING);
                const int grant = remaining < available ? remaining : available;
                put(budget + 8, (u32)available - grant);
                put(task + PROBE_REMAINING, (u32)remaining - grant);
                ++hostile_probes_grants;
                const int unused = hostile_probes_step(task, hostile_probes_expand(grant));
                const int refund = hostile_probes_refund(unused);
                put(budget + 8, get(budget + 8) + refund);
                put(task + PROBE_REMAINING, get(task + PROBE_REMAINING) + refund);
                /* Even a discovered route yields if the shared count budget
                 * reached zero. The stored search is consumed on resume. */
                if ((int)get(budget + 8) <= 0) {
                    put(task + PROBE_MEMBER_PHASE, 1);
                    put(task + PROBE_PHASE, 1);
                    ++hostile_probes_yields;
                    return 0;
                }
                if (unused <= 0 || get(task + PROBE_CLOSEST) != hostile_probes_region(get(target + 0x19)))
                    goto discard_target;
                hostile_probes_accumulate(task, actor, target);
                hostile_probes_next_member(task, source);
                put(task + PROBE_MEMBER_PHASE, 0);
            }
            ++hostile_probes_candidates;
            return hostile_probes_complete(task, score, budget, tick);
        }

discard_target:
        ++hostile_probes_misses;
        while (get(task + PROBE_ACTOR))
            hostile_probes_next_member(task, source);
        target = hostile_probes_next_target(task);
        put(task + HOSTILE_TARGET, (u32)target);
        put(task + PROBE_PHASE, 0);
    }
    return 0;
}

static void hostile_probes_configure(void) {
    char active[2];
    hostile_probes_enabled = 0;
    hostile_probes_result_path[0] = 0;
    if (selection_only ||
        GetEnvironmentVariableA("MNM_HOSTILE_TARGET_PROBES_ACTIVE", active, 2) != 1 ||
        active[0] != '1' || !same(HOSTILE_PROBES_SLOT, hostile_probes_slot_bytes, 4) ||
        !same(HOSTILE_PROBES_EXIT, hostile_probes_exit_bytes, sizeof(hostile_probes_exit_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_HOSTILE_TARGET_PROBES_RESULT",
            hostile_probes_result_path, sizeof(hostile_probes_result_path));
    if (length >= sizeof(hostile_probes_result_path))
        hostile_probes_result_path[0] = 0;
    hostile_probes_enabled = 1;
}

static void hostile_probes_close(void) {
    if (!hostile_probes_enabled || !hostile_probes_result_path[0])
        return;
    HANDLE file = CreateFileA(hostile_probes_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u32 result[] = {0x414d4e4d, 0x31305154, /* MNMATQ01 */
        hostile_probes_targets, hostile_probes_grants, hostile_probes_yields,
        hostile_probes_candidates, hostile_probes_misses, hostile_probes_forwarded};
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
