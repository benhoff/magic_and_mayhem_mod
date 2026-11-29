/* Numeric contribution valuation in the pinned No-CD image. */
#define TASK_VALUATION_SITE 0x416d80
static const u8 task_valuation_bytes[] = {0x8d, 0x04, 0xc9, 0x83, 0xec, 0x08};
static const u32 task_valuation_resume __asm__("mnm_task_valuation_resume")
    __attribute__((used)) = TASK_VALUATION_SITE + sizeof(task_valuation_bytes);

enum {
    VALUATION_PROFILES = 0x6a5f80, VALUATION_PROFILE_BYTES = 0x5c9, VALUATION_PROFILE_COUNT = 28,
    VALUATION_CAPACITY = 0x18, VALUATION_FLAG = 0x58,
    VALUATION_FIRST = 0x280, VALUATION_SECOND = 0x1a0,
};
enum { VALUATION_CREATURE, VALUATION_WIZARD, VALUATION_FORWARDED, VALUATION_COUNTS };
static u32 task_valuation_counts[VALUATION_COUNTS];
static int task_valuation_enabled;
static char task_valuation_result[2048];

static const u8* valuation_profile(u32 type) {
    return (const u8*)(VALUATION_PROFILES + VALUATION_PROFILE_BYTES * type);
}

static int valuation_wizard(u32 kind) {
    return !kind || kind - 24 < 3;
}

static u32 valuation_creature_base(const u8* profile, u32 kind, u32 quantity) {
    u32 sum = 0;
    const u32 source_flag = get(profile + VALUATION_FLAG);
    const int fixed_first = kind == 8 || kind == 20;
    for (u32 target = 0; target < VALUATION_PROFILE_COUNT; ++target) {
        u32 first = get(profile + VALUATION_FIRST + 4 * target);
        u32 second = get(profile + VALUATION_SECOND + 4 * target);
        if (!source_flag && get(valuation_profile(target) + VALUATION_FLAG)) {
            first = (u32)((int)first / 3);
            second = (u32)((int)second / 3);
        }
        sum += (fixed_first ? 10 : first) + second;
    }
    const u32 capacity = get(profile + VALUATION_CAPACITY);
    return ((sum / VALUATION_PROFILE_COUNT) * quantity * 40 + capacity - 1) / capacity;
}

/* The stock conversion truncates through a signed 64-bit integer and returns its low word. */
#define VALUATION_TRUNCATE \
    "fstcw %[control]\n fwait\n movzwl %[control], %%eax\n orw $0xc00, %%ax\n" \
    "movw %%ax, %[chop]\n fldcw %[chop]\n fistpll %[integer]\n fldcw %[control]\n"

static u32 valuation_wizard_base(u32 level, u32 quantity) {
    const u32 before = level - quantity + 1, current = level + 1;
    const u32 capacity = get(valuation_profile(0) + VALUATION_CAPACITY) + 1;
    const u32 square = capacity * capacity;
    unsigned short control, chop;
    u32 integer[2];
    __asm__ volatile(
        "fildl %[before]\n fdivrs 0x5c5388\n fildl %[current]\n fdivrs 0x5c5388\n"
        "fsubrp %%st, %%st(1)\n fimull %[square]\n faddl 0x5c53e8\n"
        VALUATION_TRUNCATE
        : [control] "=m"(control), [chop] "=m"(chop), [integer] "=m"(integer)
        : [before] "m"(before), [current] "m"(current), [square] "m"(square)
        : "eax", "cc", "memory", "st");
    return integer[0];
}

static u32 valuation_resource_total(u32 base, u32 amount, u32 delta, u32 extra) {
    unsigned short control, chop;
    u32 integer[2];
    __asm__ volatile(
        "flds %[amount]\n fadds 0x5c53e4\n fld %%st(0)\n fsubs %[delta]\n"
        "fdivrs 0x5c5388\n flds 0x5c5388\n fdiv %%st(2), %%st\n"
        "fsubrp %%st, %%st(1)\n fmuls 0x5c53e0\n fiaddl %[base]\n"
        VALUATION_TRUNCATE
        "fstp %%st(0)\n fildl %[integer]\n flds %[extra]\n fmuls 0x5c53dc\n"
        "faddp %%st, %%st(1)\n"
        VALUATION_TRUNCATE
        : [control] "=m"(control), [chop] "=m"(chop), [integer] "=m"(integer)
        : [base] "m"(base), [amount] "m"(amount), [delta] "m"(delta), [extra] "m"(extra)
        : "eax", "cc", "memory", "st");
    return integer[0];
}

#undef VALUATION_TRUNCATE

static u32 __attribute__((fastcall, used))
task_valuation_native(u32 type, u32 level, u32 quantity, u32 amount, u32 delta, u32 extra)
    __asm__("mnm_task_valuation_native");
static u32 __attribute__((fastcall))
task_valuation_native(u32 type, u32 level, u32 quantity, u32 amount, u32 delta, u32 extra) {
    const u8* profile = valuation_profile(type);
    const u32 kind = get(profile);
    const int wizard = valuation_wizard(kind);
    const u32 base = wizard ? valuation_wizard_base(level, quantity) :
                             valuation_creature_base(profile, kind, quantity);
    ++task_valuation_counts[wizard ? VALUATION_WIZARD : VALUATION_CREATURE];
    return valuation_resource_total(base, amount, delta, extra);
}

static int task_valuation_admitted(u32 type)
    __asm__("mnm_task_valuation_admitted") __attribute__((used));
static int task_valuation_admitted(u32 type) {
    const u32 error = GetLastError();
    unsigned short control;
    __asm__ volatile("fnstcw %0" : "=m"(control));
    const int allowed = (control & 0x3f) == 0x3f && (control & 0x300) != 0x100 &&
        type < VALUATION_PROFILE_COUNT && world() &&
        (valuation_wizard(get(valuation_profile(type))) || get(valuation_profile(type) + VALUATION_CAPACITY));
    SetLastError(error);
    if (!allowed)
        ++task_valuation_counts[VALUATION_FORWARDED];
    return allowed;
}

/* ECX and EDX carry type and level. All four remaining words are callee-popped. */
static void __attribute__((naked)) task_valuation_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ecx\n call mnm_task_valuation_admitted\n addl $4, %esp\n"
        "testl %eax, %eax\n jz 1f\n popal\n popfl\n jmp mnm_task_valuation_native\n"
        "1: popal\n popfl\n leal (%ecx,%ecx,8), %eax\n subl $8, %esp\n"
        "jmp *mnm_task_valuation_resume");
}

static void task_valuation_configure(void) {
    task_valuation_enabled = source_queue_configure_site(
        "MNM_TASK_VALUATION_ACTIVE", "MNM_TASK_VALUATION_RESULT",
        task_valuation_result, sizeof(task_valuation_result), TASK_VALUATION_SITE,
        task_valuation_bytes, sizeof(task_valuation_bytes));
}

static void task_valuation_close(void) {
    if (task_valuation_enabled)
        source_queue_write(task_valuation_result, "MNMTVL01", task_valuation_counts, VALUATION_COUNTS);
}
