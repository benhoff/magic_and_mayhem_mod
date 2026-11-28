/* Per-task decision in 0x428b40, before the original cleanup and map erase. */
#define HOSTILE_RETIREMENT_SITE 0x428b64
static const u8 hostile_retirement_bytes[] = {
    0x32, 0xdb, 0x8b, 0x46, 0x08, 0x8a, 0x48, 0x04, 0x84, 0xc9,
    0x0f, 0x84, 0xa3, 0, 0, 0,
};
static const u32 retirement_check_value __asm__("mnm_retirement_check_value")
    __attribute__((used)) = 0x428b74;
static const u32 retirement_check_expiry __asm__("mnm_retirement_check_expiry")
    __attribute__((used)) = 0x428c17;
static const u32 retirement_expiry_call __asm__("mnm_retirement_expiry_call")
    __attribute__((used)) = 0x428c31;
static const u32 retirement_cleanup __asm__("mnm_retirement_cleanup")
    __attribute__((used)) = 0x428c41;
static const u32 retirement_next __asm__("mnm_retirement_next")
    __attribute__((used)) = 0x428c43;

enum {
    RETIRE_FORWARD, RETIRE_KEEP, RETIRE_PROGRESS, RETIRE_EXPIRY,
    RETIRE_COMPLETE, RETIRE_FORCED, RETIRE_DECISIONS,
};

static int hostile_retirement_enabled;
static u32 retirement_counts[RETIRE_DECISIONS];
static char hostile_retirement_result_path[2048];

static int retirement_low_progress(const u8* task, u32 tick) {
    const u32 start = get(task + INSTALL_START);
    const u32 elapsed = tick - start, lifetime = get(task + INSTALL_EXPIRY) - start;
    unsigned short status;
    float scratch;
    /* Keep the original single-precision store for its x87 exception effects.
     * The power helper still receives the unrounded base in ST1. */
    __asm__ volatile(
        "movl %2, %%ecx\n movl $0x40a3b0, %%eax\n call *%%eax\n"
        "fsts %1\n fildl %3\n fidivl %4\n movl $0x59bcc0, %%eax\n call *%%eax\n"
        "fcomps 0x5d8658\n fnstsw %%ax"
        : "=&a"(status), "=m"(scratch) : "r"(task), "m"(elapsed), "m"(lifetime)
        : "ecx", "edx", "cc", "memory", "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
    return (status & REPLACEMENT_X87_LESS) != 0;
}

static int retirement_decision(const u8* brain, const u8* task, const u8* source) {
    const u32 tick = get(brain + TASK_TICK);
    if (source[4] && (replacement_compare(task + INSTALL_VALUE, (const void*)0x5c5390) &
                      REPLACEMENT_X87_LESS) && retirement_low_progress(task, tick))
        return RETIRE_PROGRESS;
    if (brain[0x18] && !get((const void*)0x6e1f0c))
        return RETIRE_FORCED;
    if ((int)tick >= (int)get(task + INSTALL_EXPIRY))
        return RETIRE_EXPIRY;
    return task[INSTALL_RESULT] ? RETIRE_COMPLETE : RETIRE_KEEP;
}

static int hostile_retirement_try(const u8* brain, const u8* task)
    __asm__("mnm_retirement_try") __attribute__((used));
static int hostile_retirement_try(const u8* brain, const u8* task) {
    const u32 error = GetLastError();
    const u8* source = 0;
    if (world() && !get((const void*)0x6e1f64) && owner_task_float_mode() &&
        readable(task, INSTALL_ATTEMPTS + 4)) {
        const u32 owner = get(task + INSTALL_OWNER);
        if (owner < 8 || owner == ~0u) {
            const u8* candidate = (const u8*)get(task + INSTALL_SOURCE);
            if (readable(candidate, 5))
                source = candidate;
        }
    }
    SetLastError(error);
    const int decision = source ? retirement_decision(brain, task, source) : RETIRE_FORWARD;
    ++retirement_counts[decision];
    return decision;
}

static void __attribute__((naked)) hostile_retirement_entry(void) {
    /* EBP is the brain and ESI the current task. Clear BL as the displaced
     * instructions do. The original continuations advance the map iterator,
     * and only the expiry continuation calls the task's expiry virtual. */
    __asm__ volatile(
        "pushfl\n pushal\n pushl %esi\n pushl %ebp\n"
        "call mnm_retirement_try\n addl $8, %esp\n"
        "testl %eax, %eax\n jz 1f\n cmpl $1, %eax\n je 2f\n cmpl $3, %eax\n je 3f\n"
        "popal\n popfl\n xorb %bl, %bl\n jmp *mnm_retirement_cleanup\n"
        "1: popal\n popfl\n xorb %bl, %bl\n movl 8(%esi), %eax\n"
        "movb 4(%eax), %cl\n testb %cl, %cl\n jz 4f\n jmp *mnm_retirement_check_value\n"
        "2: popal\n popfl\n xorb %bl, %bl\n jmp *mnm_retirement_next\n"
        "3: popal\n popfl\n xorb %bl, %bl\n jmp *mnm_retirement_expiry_call\n"
        "4: jmp *mnm_retirement_check_expiry");
}

static void hostile_retirement_configure(void) {
    char active[2];
    hostile_retirement_enabled = 0;
    hostile_retirement_result_path[0] = 0;
    if (selection_only || GetEnvironmentVariableA("MNM_HOSTILE_TASK_RETIREMENT_ACTIVE", active, 2) != 1 ||
        active[0] != '1' || !same(HOSTILE_RETIREMENT_SITE, hostile_retirement_bytes, sizeof(hostile_retirement_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_HOSTILE_TASK_RETIREMENT_RESULT",
        hostile_retirement_result_path, sizeof(hostile_retirement_result_path));
    if (length >= sizeof(hostile_retirement_result_path))
        hostile_retirement_result_path[0] = 0;
    hostile_retirement_enabled = 1;
}

static void hostile_retirement_close(void) {
    if (!hostile_retirement_enabled || !hostile_retirement_result_path[0])
        return;
    HANDLE file = CreateFileA(hostile_retirement_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    u32 result[2 + RETIRE_DECISIONS] = {0x414d4e4d, 0x31304454}; /* MNMATD01 */
    for (u32 i = 0; i < RETIRE_DECISIONS; ++i)
        result[2 + i] = retirement_counts[i];
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
