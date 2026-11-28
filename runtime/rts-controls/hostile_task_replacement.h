/* Selected type-0 proposal in the direct-root tail of 0x423590. */
#define HOSTILE_REPLACEMENT_SITE 0x425a70
static const u8 hostile_replacement_bytes[] = {0x8b, 0x75, 0x05, 0x85, 0xf6};
static const u32 hostile_replacement_resume __asm__("mnm_replacement_resume")
    __attribute__((used)) = 0x425a75;
static const u32 hostile_replacement_install __asm__("mnm_replacement_install")
    __attribute__((used)) = 0x425b45;
static const u32 hostile_replacement_retain __asm__("mnm_replacement_retain")
    __attribute__((used)) = 0x425b9f;

enum {
    REPLACEMENT_FORWARDED = 0, REPLACEMENT_INSTALL = 1, REPLACEMENT_RETAIN = 2,
};

static int hostile_replacement_enabled;
static u32 replacement_completed, replacement_improved, replacement_expired;
static u32 replacement_retained, replacement_forwarded, replacement_no_previous;
static char hostile_replacement_result_path[2048];

static int replacement_unit_value(u32 bits) {
    return (bits & 0x7fffffff) <= 0x3f800000;
}

static int hostile_replacement_try(const u8* brain, const u8* source, u8* scratch)
    __asm__("mnm_replacement_try") __attribute__((used));
static int hostile_replacement_try(const u8* brain, const u8* source, u8* scratch) {
    const u32 error = GetLastError();
    const u8* previous = (const u8*)get(source + 5);
    if (!previous) {
        ++replacement_no_previous;
        return REPLACEMENT_FORWARDED;
    }

    const u8* actor = 0;
    if (world() && !get((void*)0x6e1f64) && !get(source + 0x39) &&
        get(source + 0x29) == get(source + 0x2d))
        actor = owner_task_hostile_actor(source);
    const u32 score = get(brain + TASK_BEST);
    if (!actor || !owner_task_float_mode() || !readable(previous, 0x37) ||
        get(previous + 8) != (u32)source || get(previous + 0x27) != get(actor + 0x174) ||
        !replacement_unit_value(score) || !replacement_unit_value(get(previous + 0x1b))) {
        ++replacement_forwarded;
        SetLastError(error);
        return REPLACEMENT_FORWARDED;
    }

    SetLastError(error);
    put(scratch, score);
    if (previous[0x15]) {
        ++replacement_completed;
        return REPLACEMENT_INSTALL;
    }
    if (!previous[0x1a] || (replacement_compare(scratch, (void*)0x5c5390) & REPLACEMENT_X87_EQUAL)) {
        const u8* previous_value = previous + 0x1b;
        if (replacement_improves(scratch, previous_value)) {
            ++replacement_improved;
            return REPLACEMENT_INSTALL;
        }
        if (replacement_compare(previous_value, (void*)0x5c5390) & REPLACEMENT_X87_LESS) {
            const u32 start = get(previous + 0xc);
            const u32 elapsed = get(brain + 0x14) - start;
            const u32 lifetime = get(previous + 0x10) - start;
            put(scratch + 0xc, lifetime);
            if (replacement_progress_below_limit(previous, (int)elapsed, (int)lifetime) &&
                !(replacement_compare(scratch, (void*)0x5c5380) &
                  (REPLACEMENT_X87_LESS | REPLACEMENT_X87_EQUAL))) {
                ++replacement_expired;
                return REPLACEMENT_INSTALL;
            }
        }
    }
    ++replacement_retained;
    return REPLACEMENT_RETAIN;
}

static void __attribute__((naked)) hostile_replacement_entry(void) {
    /* EBX is the brain, EBP is the selected source, and the score local is
     * ESP+0x14 at entry. Both continuations reload their own registers. */
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x38(%esp), %eax\n pushl %eax\n pushl %ebp\n pushl %ebx\n"
        "call mnm_replacement_try\n addl $12, %esp\n"
        "cmpl $1, %eax\n je 1f\n cmpl $2, %eax\n je 2f\n"
        "popal\n popfl\n movl 5(%ebp), %esi\n testl %esi, %esi\n jmp *mnm_replacement_resume\n"
        "1: popal\n popfl\n jmp *mnm_replacement_install\n"
        "2: popal\n popfl\n jmp *mnm_replacement_retain");
}

static void hostile_replacement_configure(void) {
    char active[2];
    hostile_replacement_enabled = 0;
    hostile_replacement_result_path[0] = 0;
    if (selection_only ||
        GetEnvironmentVariableA("MNM_HOSTILE_TASK_REPLACEMENT_ACTIVE", active, 2) != 1 ||
        active[0] != '1' ||
        !same(HOSTILE_REPLACEMENT_SITE, hostile_replacement_bytes, sizeof(hostile_replacement_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_HOSTILE_TASK_REPLACEMENT_RESULT",
            hostile_replacement_result_path, sizeof(hostile_replacement_result_path));
    if (length >= sizeof(hostile_replacement_result_path))
        hostile_replacement_result_path[0] = 0;
    hostile_replacement_enabled = 1;
}

static void hostile_replacement_close(void) {
    if (!hostile_replacement_enabled || !hostile_replacement_result_path[0])
        return;
    HANDLE file = CreateFileA(hostile_replacement_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u32 result[] = {0x414d4e4d, 0x31305254, /* MNMATR01 */
        replacement_completed, replacement_improved, replacement_expired,
        replacement_retained, replacement_forwarded, replacement_no_previous};
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
