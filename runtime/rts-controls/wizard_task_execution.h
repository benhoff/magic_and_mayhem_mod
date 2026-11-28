/* Cure (41) and Magic Sphere (73) active task entries in the pinned No-CD build. */
#define CURE_EXECUTION_SITE 0x4466f0
#define SPHERE_EXECUTION_SITE 0x44ae70

static const u8 cure_execution_bytes[] = {0x83, 0xec, 0x30, 0x56, 0x8b, 0xf1};
static const u8 sphere_execution_bytes[] = {0x83, 0xec, 0x30, 0x53, 0x56};
static const u32 cure_execution_resume __asm__("mnm_cure_execution_resume")
    __attribute__((used)) = CURE_EXECUTION_SITE + sizeof(cure_execution_bytes);
static const u32 sphere_execution_resume __asm__("mnm_sphere_execution_resume")
    __attribute__((used)) = SPHERE_EXECUTION_SITE + sizeof(sphere_execution_bytes);

enum {
    WIZARD_EXECUTION_CASTER = 0x14a,
    CURE_SPELL = 41, CURE_TARGET = 0x15e, CURE_ISSUED = 0x162,
    SPHERE_SPELL = 73, SPHERE_TARGET = 0x176, SPHERE_STAND = 0x17a,
    SPHERE_SAVED_ORDER = 0x18f, SPHERE_ISSUED = 0x1a3,
    WIZARD_EXECUTION_ACTION = 0x5fc,
};
enum {
    WIZARD_CURE_CALLS, WIZARD_SPHERE_CALLS, WIZARD_EXECUTION_FORWARDED,
    WIZARD_EXECUTION_FINISHED, WIZARD_EXECUTION_MANA_USED,
    WIZARD_CURE_CASTS, WIZARD_SPHERE_CASTS, WIZARD_SPHERE_ORDERS,
    WIZARD_EXECUTION_COUNTS,
};

typedef u8 (THIS *WizardExecutionBody)(u8*, u8*, u32, u8*);
typedef u32 (THIS *WizardExecutionMaximum)(const u8*);
typedef int (THIS *WizardExecutionWait)(u8*, u32, u32);
typedef void (THIS *WizardExecutionInventory)(u8*);
typedef int (__attribute__((fastcall)) *WizardExecutionPosition)(
    u8*, u32, u32, u32, u32, const u8*);
typedef void (THIS *WizardExecutionOrder)(u8*, u32, u32, u32, u32, u32);

typedef struct {
    u32 spell, reserved[6], caster, target, count, item, flags;
} WizardCastDescriptor;
typedef void (THIS *WizardExecutionEmit)(const WizardCastDescriptor*);

static int wizard_execution_enabled;
static char wizard_execution_result[2048];
static u32 wizard_execution_counts[WIZARD_EXECUTION_COUNTS];

static u8* wizard_execution_caster(const u8* task) {
    return (u8*)get(task + WIZARD_EXECUTION_CASTER);
}

static int wizard_execution_admitted(const u8* task, u32 target_offset, u32 issued_offset,
                                     u32 caster_extent) {
    const u32 error = GetLastError();
    /* The network command path may serialize reserved descriptor words. */
    const int admitted = world() && get((const void*)0x6e1f0c) <= 1 &&
        (int)get((const void*)0x6c5494) > 0 && (int)get((const void*)0x6c5498) > 0 &&
        readable(task, issued_offset + 1) &&
        readable((const void*)get(task + target_offset), READINESS_HEALTH + 4) &&
        readable(wizard_execution_caster(task), caster_extent);
    SetLastError(error);
    return admitted;
}

static int wizard_execution_ready(const u8* task, u32 spell) {
    /* Use the original entry so this composes with the independent readiness hook. */
    if (((WizardExecutionWait)SPELL_READINESS_SITE)(wizard_execution_caster(task), spell, 1))
        return 0;
    u8* caster = wizard_execution_caster(task);
    const u32 cost = get((const void*)(READINESS_COST_TABLE + spell * READINESS_SPELL_BYTES));
    if ((get(caster + READINESS_MANA) >> 8) >= cost)
        return 1;
    ((WizardExecutionInventory)0x51d570)(caster);
    ++wizard_execution_counts[WIZARD_EXECUTION_MANA_USED];
    return 0;
}

static int wizard_execution_position(const u8* task, u32 spell, const u8* target) {
    u8* caster = wizard_execution_caster(task);
    const u32 x = target_refresh_wrap(get(caster + 8), (int)get((const void*)0x6c5494));
    const u32 y = target_refresh_wrap(get(caster + 12), (int)get((const void*)0x6c5498));
    return ((WizardExecutionPosition)0x40ad00)(caster, spell, x, y, get(caster + 16), target);
}

static void wizard_execution_cast(const u8* task, u32 spell, u32 target_offset) {
    /* Positioning may update the task. The emitted command takes current IDs. */
    const WizardCastDescriptor cast = {
        .spell = spell, .caster = get(wizard_execution_caster(task)),
        .target = get((const void*)get(task + target_offset)), .count = 1, .item = ~0u,
    };
    ((WizardExecutionEmit)0x57c6e0)(&cast);
}

static void sphere_restore_order(const u8* task) {
    const u8* saved = task + SPHERE_SAVED_ORDER;
    const u32 x = target_refresh_wrap(get(saved + 4), (int)get((const void*)0x6c5494));
    const u32 y = target_refresh_wrap(get(saved + 8), (int)get((const void*)0x6c5498));
    ((WizardExecutionOrder)0x520b30)(wizard_execution_caster(task), get(saved), x, y,
                                      get(saved + 12), get(saved + 16));
    ++wizard_execution_counts[WIZARD_SPHERE_ORDERS];
}

static u8 THIS __attribute__((naked)) cure_execution_original(u8* task, u8* rows, u32 tick, u8* budget) {
    __asm__ volatile("subl $0x30, %esp\n pushl %esi\n movl %ecx, %esi\n jmp *mnm_cure_execution_resume");
}

static u8 THIS __attribute__((naked)) sphere_execution_original(u8* task, u8* rows, u32 tick, u8* budget) {
    __asm__ volatile("subl $0x30, %esp\n pushl %ebx\n pushl %esi\n jmp *mnm_sphere_execution_resume");
}

static u8 THIS cure_execution_entry(u8* task, u8* rows, u32 tick, u8* budget) {
    if (!wizard_execution_admitted(task, CURE_TARGET, CURE_ISSUED, READINESS_MANA + 4)) {
        ++wizard_execution_counts[WIZARD_EXECUTION_FORWARDED];
        return cure_execution_original(task, rows, tick, budget);
    }
    ++wizard_execution_counts[WIZARD_CURE_CALLS];
    const u8* target = (const u8*)get(task + CURE_TARGET);
    const u32 health = get(target + READINESS_HEALTH);
    if (!health || health == ((WizardExecutionMaximum)0x5075f0)(target)) {
        ++wizard_execution_counts[WIZARD_EXECUTION_FINISHED];
        return 0;
    }
    if (task[CURE_ISSUED] || !wizard_execution_ready(task, CURE_SPELL))
        return 1;

    target = (const u8*)get(task + CURE_TARGET);
    if (get(target + READINESS_HEALTH) && !wizard_execution_position(task, CURE_SPELL, target)) {
        wizard_execution_cast(task, CURE_SPELL, CURE_TARGET);
        task[CURE_ISSUED] = 1;
        ++wizard_execution_counts[WIZARD_CURE_CASTS];
    }
    return 1;
}

static u8 THIS sphere_execution_entry(u8* task, u8* rows, u32 tick, u8* budget) {
    if (!wizard_execution_admitted(task, SPHERE_TARGET, SPHERE_ISSUED, WIZARD_EXECUTION_ACTION + 4)) {
        ++wizard_execution_counts[WIZARD_EXECUTION_FORWARDED];
        return sphere_execution_original(task, rows, tick, budget);
    }
    ++wizard_execution_counts[WIZARD_SPHERE_CALLS];
    if (!get((const u8*)get(task + SPHERE_TARGET) + READINESS_HEALTH)) {
        sphere_restore_order(task);
        ++wizard_execution_counts[WIZARD_EXECUTION_FINISHED];
        return 0;
    }
    if (task[SPHERE_ISSUED] || !wizard_execution_ready(task, SPHERE_SPELL))
        return 1;

    const u8* caster = wizard_execution_caster(task);
    if (get(caster + 8) == get(task + SPHERE_STAND) &&
        get(caster + 12) == get(task + SPHERE_STAND + 4) &&
        get(caster + 16) == get(task + SPHERE_STAND + 8) &&
        get(caster + WIZARD_EXECUTION_ACTION) != 2 &&
        !wizard_execution_position(task, SPHERE_SPELL, (const u8*)get(task + SPHERE_TARGET))) {
        wizard_execution_cast(task, SPHERE_SPELL, SPHERE_TARGET);
        sphere_restore_order(task);
        task[SPHERE_ISSUED] = 1;
        ++wizard_execution_counts[WIZARD_SPHERE_CASTS];
    }
    return 1;
}

static const struct {
    u32 address, size;
    const u8* bytes;
    WizardExecutionBody entry;
} wizard_execution_sites[] = {
    {CURE_EXECUTION_SITE, sizeof(cure_execution_bytes), cure_execution_bytes, cure_execution_entry},
    {SPHERE_EXECUTION_SITE, sizeof(sphere_execution_bytes), sphere_execution_bytes, sphere_execution_entry},
};
enum { WIZARD_EXECUTION_SITES = sizeof(wizard_execution_sites) / sizeof(*wizard_execution_sites) };

static void wizard_execution_configure(void) {
    wizard_execution_enabled = source_queue_configure_site(
        "MNM_WIZARD_TASK_EXECUTION_ACTIVE", "MNM_WIZARD_TASK_EXECUTION_RESULT",
        wizard_execution_result, sizeof(wizard_execution_result), CURE_EXECUTION_SITE,
        cure_execution_bytes, sizeof(cure_execution_bytes)) &&
        same(SPHERE_EXECUTION_SITE, sphere_execution_bytes, sizeof(sphere_execution_bytes));
}

static void wizard_execution_close(void) {
    if (wizard_execution_enabled)
        source_queue_write(wizard_execution_result, "MNMWTE01", wizard_execution_counts,
                           WIZARD_EXECUTION_COUNTS);
}
