/* Active actor-target and Magic Sphere task entries in the pinned No-CD build. */
#define WIZARD_ACTOR_EXECUTION_SITES(X) \
    X(41, 0x4466f0) \
    X(42, 0x45d2b0) \
    X(74, 0x44f9d0) \
    X(78, 0x450780) \
    X(79, 0x44c560) \
    X(83, 0x4500c0) \
    X(84, 0x450ee0) \
    X(85, 0x45bb60)
#define SPHERE_EXECUTION_SITE 0x44ae70

static const u8 actor_execution_bytes[] = {0x83, 0xec, 0x30, 0x56, 0x8b, 0xf1};
static const u8 sphere_execution_bytes[] = {0x83, 0xec, 0x30, 0x53, 0x56};
static const u32 sphere_execution_resume __asm__("mnm_sphere_execution_resume")
    __attribute__((used)) = SPHERE_EXECUTION_SITE + sizeof(sphere_execution_bytes);

enum {
    WIZARD_EXECUTION_CASTER = 0x14a,
    CURE_SPELL = 41, ACTOR_TARGET = 0x15e, ACTOR_ISSUED = 0x162,
    WIZARD_TARGET_FORM = 0x108, WIZARD_TARGET_MOTION_STATUS = 0x7cd,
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
typedef void (THIS *WizardExecutionActorCall)(u8*);
typedef void (THIS *WizardExecutionTargetMove)(u8*, u8);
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
                                     u32 target_extent, u32 caster_extent) {
    const u32 error = GetLastError();
    /* The network command path may serialize reserved descriptor words. */
    const int admitted = world() && get((const void*)0x6e1f0c) <= 1 &&
        (int)get((const void*)0x6c5494) > 0 && (int)get((const void*)0x6c5498) > 0 &&
        readable(task, issued_offset + 1) &&
        readable((const void*)get(task + target_offset), target_extent) &&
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
    ((WizardExecutionActorCall)0x51d570)(caster);
    ++wizard_execution_counts[WIZARD_EXECUTION_MANA_USED];
    /* Spell 74 proceeds to positioning on the same visit after inventory use. */
    return spell == 74;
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

static int wizard_actor_uses_motion_status(u32 spell) {
    return spell == 78 || spell == 83 || spell == 84;
}

static int wizard_actor_blocked(const u8* target, u32 health, u32 spell) {
    switch (spell) {
    case CURE_SPELL:
        return health == ((WizardExecutionMaximum)0x5075f0)(target);
    case 42:
        return get(target + 0x94) != 0;
    case 74:
        return (int)get(target + 0x90) > 0;
    case 79:
        return get(target + 0x78c) != 0;
    case 85:
        return get(target + 0x8c) != 0;
    default:
        /* The remaining three entries call 0x51fef0, a read of this field. */
        return get(target + WIZARD_TARGET_MOTION_STATUS) != 0;
    }
}

static void wizard_actor_after_cast(const u8* task) {
    ((WizardExecutionActorCall)0x51f5b0)((u8*)get(task + ACTOR_TARGET));
    u8* target = (u8*)get(task + ACTOR_TARGET);
    ((WizardExecutionTargetMove)0x50fef0)(target, get(target + WIZARD_TARGET_FORM) == 1);
}

static u8 wizard_actor_execute(u8* task, u32 spell) {
    if (spell == CURE_SPELL)
        ++wizard_execution_counts[WIZARD_CURE_CALLS];
    const u8* target = (const u8*)get(task + ACTOR_TARGET);
    const u32 health = get(target + READINESS_HEALTH);
    if (!health || wizard_actor_blocked(target, health, spell)) {
        ++wizard_execution_counts[WIZARD_EXECUTION_FINISHED];
        return 0;
    }
    if (task[ACTOR_ISSUED] || !wizard_execution_ready(task, spell))
        return 1;

    target = (const u8*)get(task + ACTOR_TARGET);
    if ((spell == 79 || get(target + READINESS_HEALTH)) &&
        !wizard_execution_position(task, spell, target)) {
        wizard_execution_cast(task, spell, ACTOR_TARGET);
        if (spell == 79)
            wizard_actor_after_cast(task);
        task[ACTOR_ISSUED] = 1;
        if (spell == CURE_SPELL)
            ++wizard_execution_counts[WIZARD_CURE_CASTS];
    }
    return 1;
}

#define DEFINE_WIZARD_ACTOR_ENTRY(spell, site) \
    static const u32 actor_execution_resume_##spell __asm__("mnm_actor_execution_resume_" #spell) \
        __attribute__((used)) = site + sizeof(actor_execution_bytes); \
    static u8 THIS __attribute__((naked)) actor_execution_original_##spell( \
        u8* task, u8* rows, u32 tick, u8* budget) { \
        __asm__ volatile("subl $0x30, %esp\n pushl %esi\n movl %ecx, %esi\n" \
                         "jmp *mnm_actor_execution_resume_" #spell); \
    } \
    static u8 THIS actor_execution_entry_##spell(u8* task, u8* rows, u32 tick, u8* budget) { \
        const u32 target_extent = spell == 79 ? READINESS_ACTOR_BYTES : \
            wizard_actor_uses_motion_status(spell) ? WIZARD_TARGET_MOTION_STATUS + 4 : READINESS_HEALTH + 4; \
        if (!wizard_execution_admitted(task, ACTOR_TARGET, ACTOR_ISSUED, target_extent, READINESS_MANA + 4)) { \
            ++wizard_execution_counts[WIZARD_EXECUTION_FORWARDED]; \
            return actor_execution_original_##spell(task, rows, tick, budget); \
        } \
        return wizard_actor_execute(task, spell); \
    }
WIZARD_ACTOR_EXECUTION_SITES(DEFINE_WIZARD_ACTOR_ENTRY)
#undef DEFINE_WIZARD_ACTOR_ENTRY

static u8 THIS __attribute__((naked)) sphere_execution_original(u8* task, u8* rows, u32 tick, u8* budget) {
    __asm__ volatile("subl $0x30, %esp\n pushl %ebx\n pushl %esi\n jmp *mnm_sphere_execution_resume");
}

static u8 THIS sphere_execution_entry(u8* task, u8* rows, u32 tick, u8* budget) {
    if (!wizard_execution_admitted(task, SPHERE_TARGET, SPHERE_ISSUED,
                                   READINESS_HEALTH + 4, WIZARD_EXECUTION_ACTION + 4)) {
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
#define WIZARD_ACTOR_SITE_ROW(spell, site) \
    {site, sizeof(actor_execution_bytes), actor_execution_bytes, actor_execution_entry_##spell},
    WIZARD_ACTOR_EXECUTION_SITES(WIZARD_ACTOR_SITE_ROW)
#undef WIZARD_ACTOR_SITE_ROW
    {SPHERE_EXECUTION_SITE, sizeof(sphere_execution_bytes), sphere_execution_bytes, sphere_execution_entry},
};
enum { WIZARD_EXECUTION_SITES = sizeof(wizard_execution_sites) / sizeof(*wizard_execution_sites) };

static void wizard_execution_configure(void) {
    wizard_execution_enabled = source_queue_configure_site(
        "MNM_WIZARD_TASK_EXECUTION_ACTIVE", "MNM_WIZARD_TASK_EXECUTION_RESULT",
        wizard_execution_result, sizeof(wizard_execution_result),
        SPHERE_EXECUTION_SITE, sphere_execution_bytes, sizeof(sphere_execution_bytes));
    for (u32 i = 0; wizard_execution_enabled && i < WIZARD_EXECUTION_SITES - 1; ++i)
        wizard_execution_enabled = same(wizard_execution_sites[i].address, wizard_execution_sites[i].bytes,
                                        wizard_execution_sites[i].size);
}

static void wizard_execution_close(void) {
    if (wizard_execution_enabled)
        source_queue_write(wizard_execution_result, "MNMWTE01", wizard_execution_counts,
                           WIZARD_EXECUTION_COUNTS);
}
