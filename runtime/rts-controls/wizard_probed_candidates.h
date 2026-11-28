/* Count-mode selectors around the original regional search and model paths. */
#define KIND8_SELECT_SITE 0x43460e
#define KIND8_GRANT_SITE 0x434a86
#define KIND8_RESULT_SITE 0x434f42
#define KIND9_GRANT_SITE 0x436ac8
#define KIND9_RESULT_SITE 0x436f75

static const u8 kind8_select_bytes[] = {0x8b,0x95,0x86,0x01,0,0};
static const u8 kind8_grant_bytes[] = {0x39,0x9d,0xe8,0x01,0,0};
static const u8 kind8_result_bytes[] = {0x85,0xc0,0x7e,0x28,0xdb,0x44,0x24,0x28};
static const u8 kind9_grant_bytes[] = {0x8b,0x44,0x24,0x20,0x2b,0xc7};
static const u8 kind9_result_bytes[] = {0x85,0xc0,0x7e,0x28,0xdb,0x44,0x24,0x18};

#define WIZARD_CONTINUATION(symbol, address) \
    static const u32 symbol __asm__(#symbol) __attribute__((used)) = address
WIZARD_CONTINUATION(mnm_kind8_select_original, KIND8_SELECT_SITE + sizeof(kind8_select_bytes));
WIZARD_CONTINUATION(mnm_kind8_select_next, 0x4349e0);
WIZARD_CONTINUATION(mnm_kind8_skip, 0x4349ee);
WIZARD_CONTINUATION(mnm_kind8_grant_original, KIND8_GRANT_SITE + sizeof(kind8_grant_bytes));
WIZARD_CONTINUATION(mnm_kind8_search, 0x434b63);
WIZARD_CONTINUATION(mnm_kind8_build, 0x435124);
WIZARD_CONTINUATION(mnm_kind8_stop, 0x435115);
WIZARD_CONTINUATION(mnm_kind8_refund_original, KIND8_RESULT_SITE + sizeof(kind8_result_bytes));
WIZARD_CONTINUATION(mnm_kind8_refund_nonpositive, 0x434f6e);
WIZARD_CONTINUATION(mnm_kind8_next_member, 0x4350db);
WIZARD_CONTINUATION(mnm_kind9_grant_original, KIND9_GRANT_SITE + sizeof(kind9_grant_bytes));
WIZARD_CONTINUATION(mnm_kind9_search, 0x436b9f);
WIZARD_CONTINUATION(mnm_kind9_skip, 0x4371cf);
WIZARD_CONTINUATION(mnm_kind9_stop, 0x4371f2);
WIZARD_CONTINUATION(mnm_kind9_build, 0x4372e0);
WIZARD_CONTINUATION(mnm_kind9_refund_original, KIND9_RESULT_SITE + sizeof(kind9_result_bytes));
WIZARD_CONTINUATION(mnm_kind9_refund_nonpositive, 0x436fa1);
#undef WIZARD_CONTINUATION

enum {
    KIND8_CELLS = 0x14a, KIND8_INDEX = 0x186, KIND8_WIZARD_GROUP = 0x192,
    KIND8_CELL = 0x193, KIND8_X = 0x197, KIND8_Y = 0x19b, KIND8_Z = 0x19f,
    KIND8_RISK = 0x1a3, KIND8_CURSOR = 0x1e4, KIND8_ACTOR = 0x1e8, KIND8_REGION = 0x1ec,
    KIND8_AUX = 0x1f0, KIND8_TRAVEL = 0x1f4, KIND8_DANGER = 0x1f8, KIND8_START_RISK = 0x1fc,
    KIND8_PHASE = 0x200, KIND8_MEMBER_PHASE = 0x204, KIND8_REMAINING = 0x208,
    KIND9_SAVED_WORD = 0x152, KIND9_TARGET = 0x156, KIND9_RISK = 0x15a,
    KIND9_EFFECT = 0x197, KIND9_REGION = 0x19b, KIND9_PHASE = 0x19f, KIND9_REMAINING = 0x1a3,
    WIZARD_SEARCH_CAP = 150,
};
enum {
    WIZARD_TARGETS, WIZARD_PROBES, WIZARD_YIELDS, WIZARD_CANDIDATES, WIZARD_MISSES,
    WIZARD_FORWARDED, WIZARD_COUNTS,
};
enum { WIZARD_ORIGINAL, WIZARD_SKIP, WIZARD_STOP, WIZARD_CONTINUE };

typedef int (THIS *WizardCellRegion)(void*, u32);
typedef void (THIS *WizardCellPoint)(void*, u32, void*, void*, void*);
typedef int (THIS *WizardActorCheck)(const u8*);
typedef const u8* (THIS *WizardActorSource)(const u8*, u32);
typedef int (THIS *WizardCellBlocked)(const u8*, u32, u32);
typedef u8 (__attribute__((fastcall)) *WizardSpellWait)(const u8*, const u8*, u32, int*);

static int kind8_candidate_enabled, kind9_candidate_enabled;
static char kind8_candidate_result[2048], kind9_candidate_result[2048];
static u32 kind8_candidate_counts[WIZARD_COUNTS], kind9_candidate_counts[WIZARD_COUNTS];

static int wizard_candidate_allowed(const u8* task, u32 kind) {
    const u32 error = GetLastError();
    const int allowed = world() && !get((const void*)0x6e1f64) && owner_task_float_mode() &&
        get(task + HOSTILE_KIND) == kind && get(task + HOSTILE_OWNER) < 8 && get(task + HOSTILE_SOURCE);
    SetLastError(error);
    return allowed;
}

static const u8* wizard_begin_actor_pool(void) {
    put((void*)0x6def68, 0x412aa0);
    put((void*)0x6def6c, 0);
    put((void*)0x6def60, 0);
    put((void*)0x6def64, get((const void*)0x6def58));
    return ((Kind13NextEffect)0x52a710)((void*)0x6def58);
}

static int wizard_at_cell(const u8* actor, const u32* point) {
    return get(actor + 8) == point[0] && get(actor + 12) == point[1] &&
        get(actor + 16) == point[2] + 1;
}

static int kind8_cell_available(u8* task, u8* source, u32 cell, const u32* point, int* existing) {
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    const Kind13Task installed = (Kind13Task)0x522770;
    const WizardActorCheck stationed = (WizardActorCheck)0x522690;
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    for (const u8* actor = next(source, cursor); actor; actor = next(source, cursor)) {
        if (stationed(actor)) {
            if (!wizard_at_cell(actor, point)) {
                while (next(source, cursor)) {}
                return 0;
            }
            *existing = 1;
        }
        const u8* previous = installed(actor, 0);
        if (previous && get(previous + HOSTILE_KIND) == 8) {
            if (get(previous + 0x1bb) != cell) {
                while (next(source, cursor)) {}
                return 0;
            }
            *existing = 1;
        }
    }
    if (*existing)
        return 1;
    const u32 owner = get(task + HOSTILE_OWNER);
    const Kind13NextEffect advance = (Kind13NextEffect)0x52a710;
    for (const u8* actor = wizard_begin_actor_pool(); actor; actor = advance((void*)0x6def58)) {
        if (get(actor + 0x174) != owner)
            continue;
        const u8* group = ((WizardActorSource)0x5183f0)(actor, 0);
        const int free_wizard = kind13_actor_wizard(actor) && !get(actor + 0x7c) &&
            group && ((WizardActorCheck)0x4078f0)(group) == 1;
        if (!free_wizard && stationed(actor) && wizard_at_cell(actor, point))
            return 0;
        const u8* previous = installed(actor, 0);
        if (previous && get(previous + HOSTILE_KIND) == 8 && get(previous + 0x1bb) == cell)
            return 0;
    }
    return 1;
}

static int kind8_spell_available(u8* source, const u8* region) {
    const int restricted = ((Kind13RegionFeature)0x415550)(region, 5, 0, 0, 0, 0, 0, 0) != 0;
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const TaskSourceRead next = (TaskSourceRead)0x407a80;
    const WizardSpellWait wait_for = (WizardSpellWait)0x40a950;
    const u32 spells[] = {0x22, 0x48, 0x58, 0x3e};
    for (const u8* leaf = next(source, cursor); leaf; leaf = next(source, cursor)) {
        for (u32 i = restricted ? 3 : 0; i < sizeof(spells)/sizeof(*spells); ++i) {
            int wait;
            if (wait_for(leaf, leaf, spells[i], &wait) && wait != 0x7fffffff)
                return 1;
        }
    }
    return 0;
}

static int kind8_select(u8* task) __asm__("mnm_kind8_select") __attribute__((used));
static int kind8_select(u8* task) {
    if (!wizard_candidate_allowed(task, 8)) {
        ++kind8_candidate_counts[WIZARD_FORWARDED];
        return WIZARD_ORIGINAL;
    }
    u8* source = (u8*)get(task + HOSTILE_SOURCE);
    const u32 owner = get(task + HOSTILE_OWNER);
    const u32 cell = get(task + KIND8_CELLS + get(task + KIND8_INDEX) * 4);
    void* map = (void*)0x6c5490;
    const WizardCellPoint coordinates = (WizardCellPoint)0x4f3840;
    const int region_id = ((WizardCellRegion)0x4f38b0)(map, cell);
    put(task + KIND8_REGION, region_id);
    if (region_id == -1)
        return WIZARD_SKIP;
    u32 point[3];
    coordinates(map, cell, point, point + 1, point + 2);
    int existing = 0;
    if (!kind8_cell_available(task, source, cell, point, &existing) ||
        ((WizardCellBlocked)0x414eb0)(task, owner, cell))
        return WIZARD_SKIP;
    const u8* region = (const u8*)hostile_probes_region(region_id);
    if (region[0x218 + owner * 7] && !kind8_spell_available(source, region) && !existing)
        return WIZARD_SKIP;

    put(task + KIND8_CELL, cell);
    coordinates(map, cell, task + KIND8_X, task + KIND8_Y, task + KIND8_Z);
    put(task + KIND8_AUX, 0);
    put(task + KIND8_TRAVEL, 0);
    put(task + KIND8_DANGER, 0);
    put(task + KIND8_START_RISK, 0);
    put(task + KIND8_RISK, 0);
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    put(task + KIND8_CURSOR, cursor);
    put(task + KIND8_ACTOR, (u32)((TaskSourceRead)0x4079f0)(source, cursor));
    put(task + KIND8_MEMBER_PHASE, 0);
    ++kind8_candidate_counts[WIZARD_TARGETS];
    return WIZARD_CONTINUE;
}

static void wizard_begin_probe(u8* task, u32 remaining_offset) {
    task[0xec] = 1;
    put(task + remaining_offset, WIZARD_SEARCH_CAP);
}

static u32 wizard_grant(u8* task, u8* budget, u32 remaining_offset) {
    const int remaining = (int)get(task + remaining_offset);
    const int available = (int)get(budget + 8);
    const int grant = available < remaining ? available : remaining;
    put(budget + 8, (u32)available - grant);
    put(task + remaining_offset, (u32)remaining - grant);
    return hostile_probes_expand(grant);
}

static int wizard_restore_budget(u8* task, u8* budget, u32 remaining_offset, int unspent) {
    const int refund = hostile_probes_refund(unspent);
    const u32 available = get(budget + 8) + refund;
    put(budget + 8, available);
    put(task + remaining_offset, get(task + remaining_offset) + refund);
    return (int)available > 0;
}

static void wizard_collect_risk(u8* task, const u8* actor, u32 maximum_offset) {
    const ProbeRisk risk = (ProbeRisk)0x523070;
    const u32 begin = get(task + 0x135);
    for (u32 position = get(task + 0x141); position != begin;) {
        position -= 32;
        put(task + 0x141, position);
        if (!position)
            break;
        const void* region = (const void*)get((const void*)position);
        if ((int)get(task + maximum_offset) <= risk(actor, region, 0))
            put(task + maximum_offset, risk(actor, region, 0));
    }
}

static int kind8_before_search(u8* task, u8* frame) __asm__("mnm_kind8_before") __attribute__((used));
static int kind8_before_search(u8* task, u8* frame) {
    if (!wizard_candidate_allowed(task, 8) || get(task + KIND8_MEMBER_PHASE) > 1) {
        ++kind8_candidate_counts[WIZARD_FORWARDED];
        return WIZARD_ORIGINAL;
    }
    const u8* actor = (const u8*)get(task + KIND8_ACTOR);
    if (!actor) {
        ++kind8_candidate_counts[WIZARD_CANDIDATES];
        return WIZARD_SKIP; /* original feature construction */
    }
    if (!get(task + KIND8_MEMBER_PHASE))
        wizard_begin_probe(task, KIND8_REMAINING);
    if (get(actor + KIND13_ACTOR_REGION) == ~0u)
        return WIZARD_STOP;
    put(frame + 0x1c, 1);
    put(frame + 0xa0, 0);
    put(frame + 0xa4, (u32)actor);
    put(frame + 0xe6, get(task + HOSTILE_OWNER));
    put(frame + 0xea, task[KIND8_WIZARD_GROUP]);
    put(frame + 0x28, wizard_grant(task, (u8*)get(frame + 0x168), KIND8_REMAINING));
    ++kind8_candidate_counts[WIZARD_PROBES];
    return WIZARD_CONTINUE;
}

static int kind8_after_search(u8* task, u8* frame, u32 reached)
    __asm__("mnm_kind8_after") __attribute__((used));
static int kind8_after_search(u8* task, u8* frame, u32 reached) {
    if (!wizard_candidate_allowed(task, 8)) {
        ++kind8_candidate_counts[WIZARD_FORWARDED];
        return WIZARD_ORIGINAL;
    }
    if (!wizard_restore_budget(task, (u8*)get(frame + 0x168), KIND8_REMAINING, get(frame + 0x28))) {
        put(task + KIND8_PHASE, get(frame + 0x30));
        put(task + KIND8_MEMBER_PHASE, get(frame + 0x1c));
        ++kind8_candidate_counts[WIZARD_YIELDS];
        return WIZARD_STOP;
    }
    if (!reached) {
        ++kind8_candidate_counts[WIZARD_MISSES];
        return WIZARD_SKIP;
    }
    const u8* actor = (const u8*)get(task + KIND8_ACTOR);
    const u8* path = (const u8*)get(task + 0x135);
    const int travel = ((ProbeTravel)0x5227a0)(actor, get(path + 0x18));
    if (!task[KIND8_WIZARD_GROUP]) {
        const u32 region = get(task + KIND8_REGION);
        u8* auxiliary = task + KIND8_AUX;
        __asm__ volatile(
            "pushl %[region]\n movl %[actor], %%ecx\n movl $0x52a0f0, %%eax\n call *%%eax\n"
            "fadds (%[aux])\n fstps (%[aux])"
            : : [actor] "r"(actor), [region] "r"(region), [aux] "r"(auxiliary)
            : "eax", "ecx", "edx", "memory", "st");
    }
    if ((int)get(task + KIND8_TRAVEL) <= travel)
        put(task + KIND8_TRAVEL, travel);
    put(task + KIND8_DANGER, get(task + KIND8_DANGER) + get(path + 0x1c));
    put(task + KIND8_START_RISK, get(task + KIND8_START_RISK) +
        ((ProbeRisk)0x523070)(actor, (void*)get(path), 0));
    wizard_collect_risk(task, actor, KIND8_RISK);
    return WIZARD_CONTINUE;
}

static void __attribute__((naked)) kind8_select_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ebp\n call mnm_kind8_select\n addl $4, %esp\n"
        "testl %eax, %eax\n jz 1f\n cmpl $1, %eax\n je 2f\n"
        "popal\n popfl\n xorl %ebx, %ebx\n movl 0x30(%esp), %ecx\n jmp *mnm_kind8_select_next\n"
        "1: popal\n popfl\n movl 0x186(%ebp), %edx\n jmp *mnm_kind8_select_original\n"
        "2: popal\n popfl\n jmp *mnm_kind8_skip");
}

static void __attribute__((naked)) kind8_grant_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n pushl %eax\n pushl %ebp\n"
        "call mnm_kind8_before\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "cmpl $1, %eax\n je 2f\n cmpl $2, %eax\n je 3f\n"
        "popal\n popfl\n movl 0x28(%esp), %eax\n jmp *mnm_kind8_search\n"
        "1: popal\n popfl\n cmpl %ebx, 0x1e8(%ebp)\n jmp *mnm_kind8_grant_original\n"
        "2: popal\n popfl\n jmp *mnm_kind8_build\n"
        "3: popal\n popfl\n jmp *mnm_kind8_stop");
}

static void __attribute__((naked)) kind8_result_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %ecx\n movzbl %bl, %eax\n pushl %eax\n pushl %ecx\n"
        "pushl %ebp\n call mnm_kind8_after\n addl $12, %esp\n testl %eax, %eax\n jz 1f\n"
        "cmpl $1, %eax\n je 2f\n cmpl $2, %eax\n je 3f\n"
        "popal\n popfl\n jmp *mnm_kind8_next_member\n"
        "1: popal\n popfl\n testl %eax, %eax\n jle 4f\n fildl 0x28(%esp)\n jmp *mnm_kind8_refund_original\n"
        "2: popal\n popfl\n jmp *mnm_kind8_skip\n"
        "3: popal\n popfl\n jmp *mnm_kind8_stop\n"
        "4: jmp *mnm_kind8_refund_nonpositive");
}

static int kind9_pick_effect(u8* task, const u8* actor) {
    if (!kind13_actor_wizard(actor) || get(actor + 0x7c))
        return 0;
    const int width = (int)get((const void*)0x6c5494), height = (int)get((const void*)0x6c5498);
    const Kind13Distance distance = (Kind13Distance)0x40a6b0;
    const Kind13NextEffect next = (Kind13NextEffect)0x544d60;
    put((void*)0x6b1258, 0);
    put((void*)0x6b125c, get((const void*)0x6b1248));
    int best = 0x7fffffff;
    for (const u8* effect = next((void*)0x6b1248); effect; effect = next((void*)0x6b1248)) {
        if (get(effect + 0x2a) != 19)
            continue;
        const int squared = distance(target_refresh_wrap(get(actor + 8), width),
            target_refresh_wrap(get(actor + 12), height), get(actor + 16),
            target_refresh_wrap(get(effect + 8), width),
            target_refresh_wrap(get(effect + 12), height), get(effect + 16));
        if (squared < best) {
            best = squared;
            put(task + KIND9_EFFECT, (u32)effect);
        }
    }
    return best != 0x7fffffff;
}

static int kind9_claimed(const u8* actor, u32 effect) {
    const u8* previous = ((Kind13Task)0x522770)(actor, 0);
    return previous && get(previous + HOSTILE_KIND) == 9 && get(previous + 0x176) == effect;
}

static int kind9_competing_assignment(u8* source, u32 owner, u32 effect) {
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    for (const u8* actor = next(source, cursor); actor; actor = next(source, cursor))
        if (kind9_claimed(actor, effect))
            return 0;
    const Kind13NextEffect advance = (Kind13NextEffect)0x52a710;
    for (const u8* actor = wizard_begin_actor_pool(); actor; actor = advance((void*)0x6def58))
        if (get(actor + 0x174) == owner && kind9_claimed(actor, effect))
            return 1;
    return 0;
}

static int kind9_before_search(u8* task, u8* frame) __asm__("mnm_kind9_before") __attribute__((used));
static int kind9_before_search(u8* task, u8* frame) {
    if (!wizard_candidate_allowed(task, 9) || get(frame + 0x20) > 2 ||
        (int)get((const void*)0x6c5494) <= 0 || (int)get((const void*)0x6c5498) <= 0) {
        ++kind9_candidate_counts[WIZARD_FORWARDED];
        return WIZARD_ORIGINAL;
    }
    const u8* actor = (const u8*)get(frame + 0x2c);
    const u32 phase = get(frame + 0x20);
    if (!phase) {
        if (!kind9_pick_effect(task, actor))
            return WIZARD_SKIP;
        ++kind9_candidate_counts[WIZARD_TARGETS];
    }
    const u32 owner = get(task + HOSTILE_OWNER);
    if (phase < 2) {
        const u32 effect = get(task + KIND9_EFFECT);
        const int competing = kind9_competing_assignment((u8*)get(task + HOSTILE_SOURCE), owner, effect);
        if (get(actor + KIND13_ACTOR_REGION) == ~0u)
            return WIZARD_STOP;
        const u32 region = get((const u8*)effect + KIND13_EFFECT_REGION);
        put(task + KIND9_REGION, region);
        if (region == ~0u)
            return WIZARD_SKIP;
        wizard_begin_probe(task, KIND9_REMAINING);
        if (competing)
            return WIZARD_SKIP;
    }
    if (get(actor + KIND13_ACTOR_REGION) == ~0u)
        return WIZARD_STOP;
    put(frame + 0x20, 2);
    put(frame + 0x90, 0);
    put(frame + 0x94, (u32)actor);
    put(frame + 0xd6, owner);
    put(frame + 0xda, kind13_actor_wizard(actor));
    put(frame + 0x18, wizard_grant(task, (u8*)get(frame + 0x13c), KIND9_REMAINING));
    ++kind9_candidate_counts[WIZARD_PROBES];
    return WIZARD_CONTINUE;
}

static int kind9_after_search(u8* task, u8* frame, u32 reached)
    __asm__("mnm_kind9_after") __attribute__((used));
static int kind9_after_search(u8* task, u8* frame, u32 reached) {
    if (!wizard_candidate_allowed(task, 9)) {
        ++kind9_candidate_counts[WIZARD_FORWARDED];
        return WIZARD_ORIGINAL;
    }
    if (!wizard_restore_budget(task, (u8*)get(frame + 0x13c), KIND9_REMAINING, get(frame + 0x18))) {
        put(task + KIND9_PHASE, 2);
        ++kind9_candidate_counts[WIZARD_YIELDS];
        return WIZARD_STOP;
    }
    if (!reached) {
        ++kind9_candidate_counts[WIZARD_MISSES];
        return WIZARD_SKIP;
    }
    const u8* actor = (const u8*)get(frame + 0x2c);
    const u8* path = (const u8*)get(task + 0x135);
    put(task + KIND9_TARGET, get(task + KIND9_EFFECT));
    put(task + KIND9_SAVED_WORD, get(actor + 0x678));
    put(frame + 0x38, ((ProbeTravel)0x5227a0)(actor, get(path + 0x18)));
    put(frame + 0x48, get(path + 0x1c));
    put(frame + 0x44, ((ProbeRisk)0x523070)(actor, (void*)get(path), 0));
    put(task + KIND9_RISK, 0);
    wizard_collect_risk(task, actor, KIND9_RISK);
    ++kind9_candidate_counts[WIZARD_CANDIDATES];
    return WIZARD_CONTINUE;
}

static void __attribute__((naked)) kind9_grant_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n pushl %eax\n pushl %ebp\n"
        "call mnm_kind9_before\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "cmpl $1, %eax\n je 2f\n cmpl $2, %eax\n je 3f\n"
        "popal\n popfl\n movl 0x18(%esp), %eax\n jmp *mnm_kind9_search\n"
        "1: popal\n popfl\n movl 0x20(%esp), %eax\n subl %edi, %eax\n jmp *mnm_kind9_grant_original\n"
        "2: popal\n popfl\n xorl %edi, %edi\n jmp *mnm_kind9_skip\n"
        "3: popal\n popfl\n jmp *mnm_kind9_stop");
}

static void __attribute__((naked)) kind9_result_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %ecx\n movzbl %bl, %eax\n pushl %eax\n pushl %ecx\n"
        "pushl %ebp\n call mnm_kind9_after\n addl $12, %esp\n testl %eax, %eax\n jz 1f\n"
        "cmpl $1, %eax\n je 2f\n cmpl $2, %eax\n je 3f\n"
        "popal\n popfl\n jmp *mnm_kind9_build\n"
        "1: popal\n popfl\n testl %eax, %eax\n jle 4f\n fildl 0x18(%esp)\n jmp *mnm_kind9_refund_original\n"
        "2: popal\n popfl\n xorl %edi, %edi\n jmp *mnm_kind9_skip\n"
        "3: popal\n popfl\n jmp *mnm_kind9_stop\n"
        "4: jmp *mnm_kind9_refund_nonpositive");
}

static const struct {
    u32 address, size;
    const u8* bytes;
    void (*entry)(void);
} wizard_candidate_sites[] = {
    {KIND8_SELECT_SITE, sizeof(kind8_select_bytes), kind8_select_bytes, kind8_select_entry},
    {KIND8_GRANT_SITE, sizeof(kind8_grant_bytes), kind8_grant_bytes, kind8_grant_entry},
    {KIND8_RESULT_SITE, sizeof(kind8_result_bytes), kind8_result_bytes, kind8_result_entry},
    {KIND9_GRANT_SITE, sizeof(kind9_grant_bytes), kind9_grant_bytes, kind9_grant_entry},
    {KIND9_RESULT_SITE, sizeof(kind9_result_bytes), kind9_result_bytes, kind9_result_entry},
};
enum { WIZARD_KIND8_SITES = 3, WIZARD_CANDIDATE_SITES = 5 };

static int wizard_candidate_site_enabled(u32 i) {
    return i < WIZARD_KIND8_SITES ? kind8_candidate_enabled : kind9_candidate_enabled;
}

static int wizard_candidate_configure_range(const char* active, const char* result, char* path,
                                            u32 capacity, u32 first, u32 end) {
    const u32 site = wizard_candidate_sites[first].address;
    if (!source_queue_configure_site(active, result, path, capacity, site,
            wizard_candidate_sites[first].bytes, wizard_candidate_sites[first].size))
        return 0;
    for (u32 i = first + 1; i < end; ++i) {
        if (!same(wizard_candidate_sites[i].address, wizard_candidate_sites[i].bytes,
                  wizard_candidate_sites[i].size))
            return 0;
    }
    return 1;
}

static void wizard_candidates_configure(void) {
    kind8_candidate_enabled = wizard_candidate_configure_range(
        "MNM_KIND8_CANDIDATE_ACTIVE", "MNM_KIND8_CANDIDATE_RESULT", kind8_candidate_result,
        sizeof(kind8_candidate_result), 0, WIZARD_KIND8_SITES);
    kind9_candidate_enabled = wizard_candidate_configure_range(
        "MNM_KIND9_CANDIDATE_ACTIVE", "MNM_KIND9_CANDIDATE_RESULT", kind9_candidate_result,
        sizeof(kind9_candidate_result), WIZARD_KIND8_SITES, WIZARD_CANDIDATE_SITES);
}

static void wizard_candidates_close(void) {
    if (kind8_candidate_enabled)
        source_queue_write(kind8_candidate_result, "MNMA0801", kind8_candidate_counts, WIZARD_COUNTS);
    if (kind9_candidate_enabled)
        source_queue_write(kind9_candidate_result, "MNMA0901", kind9_candidate_counts, WIZARD_COUNTS);
}
