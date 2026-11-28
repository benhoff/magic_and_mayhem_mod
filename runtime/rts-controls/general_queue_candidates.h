/* Candidate-generation blocks in the kind 5, 12 and 14 general queue callbacks. */
#define KIND5_INTERACTION_SITE 0x440a4c
#define KIND5_RESULT_SITE 0x441360
#define KIND5_PUBLISH_SITE 0x441436
#define KIND12_RANK_SITE 0x43a5e1
#define KIND12_RESULT_SITE 0x43ad12
#define KIND12_FEATURE_SITE 0x43aefc
#define KIND14_RESULT_SITE 0x43cdbb
#define KIND14_FEATURE_SITE 0x43cf75

static const u8 kind5_interaction_bytes[] = {0x8b, 0x85, 0x97, 1, 0, 0};
static const u8 kind5_result_bytes[] = {0x85, 0xc0, 0x7e, 0x28, 0xdb, 0x44, 0x24, 0x20};
static const u8 kind5_publish_bytes[] = {0x8b, 0x85, 0x35, 1, 0, 0};
static const u8 kind12_rank_bytes[] = {0x8b, 0x85, 0xa4, 1, 0, 0};
static const u8 kind12_result_bytes[] = {0x85, 0xc0, 0x7e, 0x28, 0xdb, 0x44, 0x24, 0x10};
static const u8 kind12_feature_bytes[] = {0x68, 0, 0, 0xa0, 0x41};
static const u8 kind14_result_bytes[] = {0x85, 0xc0, 0x7e, 0x28, 0xdb, 0x44, 0x24, 0x24};
static const u8 kind14_feature_bytes[] = {0x8b, 0x95, 0x54, 1, 0, 0};

#define GENERAL_CANDIDATE_CONTINUATION(name, address) \
    static const u32 name __asm__(#name) __attribute__((used)) = address
GENERAL_CANDIDATE_CONTINUATION(mnm_kind5_interaction_original, KIND5_INTERACTION_SITE + sizeof(kind5_interaction_bytes));
GENERAL_CANDIDATE_CONTINUATION(mnm_kind5_refund_original, KIND5_RESULT_SITE + sizeof(kind5_result_bytes));
GENERAL_CANDIDATE_CONTINUATION(mnm_kind5_refund_nonpositive, 0x44138c);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind5_publish, KIND5_PUBLISH_SITE);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind5_miss, 0x4413de);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind5_yield, 0x441534);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind5_publish_original, KIND5_PUBLISH_SITE + sizeof(kind5_publish_bytes));
GENERAL_CANDIDATE_CONTINUATION(mnm_kind5_goal, 0x440af1);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind5_reject, 0x4413ef);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind5_success, 0x441525);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind12_rank_original, KIND12_RANK_SITE + sizeof(kind12_rank_bytes));
GENERAL_CANDIDATE_CONTINUATION(mnm_kind12_refund_original, KIND12_RESULT_SITE + sizeof(kind12_result_bytes));
GENERAL_CANDIDATE_CONTINUATION(mnm_kind12_refund_nonpositive, 0x43ad3e);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind12_next_member, 0x43aec5);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind12_yield, 0x43b229);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind12_miss, 0x43b251);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind12_feature_original, KIND12_FEATURE_SITE + sizeof(kind12_feature_bytes));
GENERAL_CANDIDATE_CONTINUATION(mnm_kind12_coordinates, 0x43a744);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind12_inference, 0x43b1cf);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind14_refund_original, KIND14_RESULT_SITE + sizeof(kind14_result_bytes));
GENERAL_CANDIDATE_CONTINUATION(mnm_kind14_refund_nonpositive, 0x43cde7);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind14_next_member, 0x43cf32);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind14_yield, 0x43d129);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind14_miss, 0x43d133);
GENERAL_CANDIDATE_CONTINUATION(mnm_kind14_feature_original, KIND14_FEATURE_SITE + sizeof(kind14_feature_bytes));
GENERAL_CANDIDATE_CONTINUATION(mnm_kind14_inference, 0x43d3aa);
#undef GENERAL_CANDIDATE_CONTINUATION

enum {
    KIND5_ACTOR = 0x14a, KIND5_REMAINING = 0x193, KIND5_INTERACTION_INDEX = 0x197, KIND5_FRAME_INTERACTION = 0x48,
    KIND12_ACTOR = 0x19c, KIND12_REGION_TREE = 0x1a4, KIND12_REGION = 0x1b0,
    KIND12_TRAVEL = 0x1b8, KIND12_DANGER = 0x1bc, KIND12_START_RISK = 0x1c0,
    KIND12_LIFETIME = 0x163, KIND12_VECTOR = 0x167,
    KIND12_PATH_RISK = 0x15f, KIND12_INFLUENCE = 0x1b4, KIND12_REMAINING = 0x1d4,
    KIND14_TARGET = 0x14c, KIND14_OBSERVATIONS = 0x150, KIND14_CONTEXT = 0x154,
    KIND14_PATH_RISK = 0x158, KIND14_LIFETIME = 0x15c, KIND14_VECTOR = 0x160,
    KIND14_ACTOR = 0x191, KIND14_INFLUENCE = 0x195, KIND14_TRAVEL = 0x199,
    KIND14_DANGER = 0x19d, KIND14_START_RISK = 0x1a1, KIND14_REMAINING = 0x1ad,
};
enum {
    GENERAL_KIND5_CHECKED, GENERAL_KIND5_PUBLISHED, GENERAL_KIND12_RANKED, GENERAL_KIND12_BUILT,
    GENERAL_KIND14_PROBES, GENERAL_KIND14_YIELDED, GENERAL_KIND14_MISSED, GENERAL_KIND14_BUILT,
    GENERAL_CANDIDATE_FORWARDED, GENERAL_KIND5_REFUNDS, GENERAL_KIND12_PROBES,
    GENERAL_KIND12_YIELDED, GENERAL_KIND12_MISSED, GENERAL_CANDIDATE_COUNTS,
};

static int general_candidates_enabled;
static char general_candidates_result[2048];
static u32 general_candidates_counts[GENERAL_CANDIDATE_COUNTS];

static int general_candidate_admit(const u8* task, u32 kind, int state_valid) {
    if (state_valid && wizard_candidate_allowed(task, kind))
        return 1;
    ++general_candidates_counts[GENERAL_CANDIDATE_FORWARDED];
    return 0;
}

typedef int (THIS *GeneralInteractionCheck)(const void*, const void*, int, const u8*);
typedef int (THIS *GeneralInteractionMatch)(const void*, const void*, int, const u8*, u32, u32, u32, u32);
typedef void (THIS *GeneralRegionNext)(u32*);

static int kind5_check_interaction(const u8* task, u8* frame)
    __asm__("mnm_kind5_check_interaction") __attribute__((used));
static int kind5_check_interaction(const u8* task, u8* frame) {
    const u8* actor = (const u8*)get(task + KIND5_ACTOR);
    if (!general_candidate_admit(task, 5, actor != 0))
        return WIZARD_ORIGINAL;
    const int index = (int)get(task + KIND5_INTERACTION_INDEX);
    const void* table = (const void*)0x6f3a70;
    const u8* interaction = 0;
    if (index >= 0 && index < (int)get((const u8*)table + 4))
        interaction = (const u8*)get(table) + index * 0x47c;
    put(frame + KIND5_FRAME_INTERACTION, (u32)interaction);
    ++general_candidates_counts[GENERAL_KIND5_CHECKED];
    if (!((GeneralInteractionCheck)0x565180)(table, interaction, 4, actor) ||
        !get(interaction + 0x2f8) ||
        !((GeneralInteractionMatch)0x5654e0)(table, interaction, 4, actor, ~0u, 0, ~0u, ~0u))
        return WIZARD_SKIP;
    if (get(interaction + 0x2ec) &&
        (((WizardActorCheck)0x51e470)(actor) || get(actor + 0x80d)))
        return WIZARD_SKIP;
    return WIZARD_CONTINUE;
}

static int kind5_probe_refund(int unspent) {
    if (unspent <= 0)
        return unspent;
    int refund;
    __asm__ volatile(
        "fildl %1\n fmuls 0x5c5a98\n fcoms 0x5c5388\n fnstsw %%ax\n testb $0x41, %%ah\n"
        "jz 1f\n fstp %%st(0)\n flds 0x5c5388\n"
        "1: movl $0x59bee0, %%eax\n call *%%eax"
        : "=&a"(refund) : "m"(unspent) : "ecx", "edx", "cc", "memory", "st");
    return refund;
}

static int kind5_after_search(u8* task, const u8* frame, u32 reached)
    __asm__("mnm_kind5_after_search") __attribute__((used));
static int kind5_after_search(u8* task, const u8* frame, u32 reached) {
    u8* budget = (u8*)get(frame + 0x190);
    if (!general_candidate_admit(task, 5, budget != 0))
        return WIZARD_ORIGINAL;
    const int refund = kind5_probe_refund((int)get(frame + 0x20));
    const u32 available = get(budget + 8) + refund;
    put(budget + 8, available);
    put(task + KIND5_REMAINING, get(task + KIND5_REMAINING) + refund);
    ++general_candidates_counts[GENERAL_KIND5_REFUNDS];
    if ((int)available <= 0)
        return WIZARD_STOP;
    return reached ? WIZARD_CONTINUE : WIZARD_SKIP;
}

static int kind5_publish_candidate(u8* task, const u8* frame)
    __asm__("mnm_kind5_publish_candidate") __attribute__((used));
static int kind5_publish_candidate(u8* task, const u8* frame) {
    const u8* actor = (const u8*)get(task + KIND5_ACTOR);
    const u8* interaction = (const u8*)get(frame + KIND5_FRAME_INTERACTION);
    const u8* path = (const u8*)get(task + 0x135);
    void* score = (void*)get(frame + 0x18c);
    if (!general_candidate_admit(task, 5, actor && interaction && score && path &&
                                 ((get(task + 0x139) - (u32)path) & ~31u)))
        return 0;
    const u32 speed = get((const void*)(0x6a6509 + get(actor + 0xa8) * 0x5c9));
    if (!speed) {
        ++general_candidates_counts[GENERAL_CANDIDATE_FORWARDED];
        return 0;
    }
    const u32 path_length = get(path + 0x18);
    put(task + 0x15e, (((path_length >> 2) * 9 << 8) >> 1) / speed + 75);
    const u8* value = interaction + 0x2f4;
    const unsigned short status = replacement_compare(value, (const void*)0x5c53a0);
    put(score, (status & (REPLACEMENT_X87_LESS | REPLACEMENT_X87_EQUAL)) ? 0 : get(value));
    const u32 index = get(task + KIND5_INTERACTION_INDEX);
    put(task + 0x16a, (u32)interaction);
    put(task + 0x14e, index);
    put(task + 0x162, (u32)actor);
    put(task + 0x166, get(actor + 0x678));
    put(task + 0x152, get(frame + 0x14));
    put(task + 0x156, get(frame + 0x10));
    put(task + 0x15a, get(frame + 0x1c));
    put(task + KIND5_INTERACTION_INDEX, index + 1);
    put(task + 0x18a, 0);
    put(task + KIND5_REMAINING, 150);
    task[0xec] = 1;
    ++general_candidates_counts[GENERAL_KIND5_PUBLISHED];
    return 1;
}

static int kind12_region_blocked(const u8* task, const u8* region) {
    const WizardCellRegion locate = (WizardCellRegion)0x4f38b0;
    const WizardCellBlocked blocked = (WizardCellBlocked)0x414eb0;
    for (u32 cell = 0; (int)cell < (int)get((const void*)0x6c5c84); ++cell)
        if (hostile_probes_region(locate((void*)0x6c5490, cell)) == (u32)region &&
            blocked(task, get(task + HOSTILE_OWNER), cell))
            return 1;
    return 0;
}

static int kind12_rank_regions(u8* task, u8* frame)
    __asm__("mnm_kind12_rank_regions") __attribute__((used));
static int kind12_rank_regions(u8* task, u8* frame) {
    const u32 header = get(task + KIND12_REGION_TREE);
    const u8* actor = (const u8*)get(task + KIND12_ACTOR);
    const int width = (int)get((const void*)0x6c5494), height = (int)get((const void*)0x6c5498);
    if (!general_candidate_admit(task, 12, header && actor && width > 0 && height > 0))
        return 0;
    const ProbeRisk risk = (ProbeRisk)0x523070;
    const Kind13Distance distance = (Kind13Distance)0x40a6b0;
    const GeneralRegionNext next = (GeneralRegionNext)0x42d7d0;
    int safest = 0x7fffffff;
    int farthest = (int)get(frame + 0x2c);
    for (u32 node = get((const void*)header); node != header; next(&node)) {
        const u8* region = (const u8*)get((const u8*)node + 0xc);
        if (kind12_region_blocked(task, region))
            continue;
        const int danger = risk(actor, region, 1);
        if (danger < safest) {
            safest = danger;
            farthest = (-2147483647 - 1);
            put(task + KIND12_REGION, (u32)region);
        } else if (danger == safest) {
            const int squared = distance(target_refresh_wrap(get(actor + 8), width),
                target_refresh_wrap(get(actor + 12), height), get(actor + 16),
                target_refresh_wrap(get(region + 4), width),
                target_refresh_wrap(get(region + 8), height), get(region + 12));
            if (squared > farthest) {
                farthest = squared;
                put(task + KIND12_REGION, (u32)region);
            }
        }
    }
    put(frame + 0x1c, header);
    put(frame + 0x2c, farthest);
    ++general_candidates_counts[GENERAL_KIND12_RANKED];
    return 1;
}

static void general_probe_influence(u8* influence, const u8* actor, u32 region) {
    __asm__ volatile(
        "pushl %[region]\n movl %[actor], %%ecx\n movl $0x52a0f0, %%eax\n call *%%eax\n"
        "fadds (%[influence])\n fstps (%[influence])"
        : : [actor] "r"(actor), [region] "r"(region), [influence] "r"(influence)
        : "eax", "ecx", "edx", "memory", "st");
}

static int kind12_after_search(u8* task, const u8* frame, u32 reached)
    __asm__("mnm_kind12_after_search") __attribute__((used));
static int kind12_after_search(u8* task, const u8* frame, u32 reached) {
    u8* budget = (u8*)get(frame + 0x180);
    const u8* actor = (const u8*)get(task + KIND12_ACTOR);
    const u8* path = (const u8*)get(task + 0x135);
    if (!general_candidate_admit(task, 12, budget && (!reached ||
                                 (actor && path && ((get(task + 0x139) - (u32)path) & ~31u)))))
        return WIZARD_ORIGINAL;
    if (!wizard_restore_budget(task, budget, KIND12_REMAINING, (int)get(frame + 0x10))) {
        ++general_candidates_counts[GENERAL_KIND12_YIELDED];
        return WIZARD_STOP;
    }
    if (!reached) {
        ++general_candidates_counts[GENERAL_KIND12_MISSED];
        return WIZARD_SKIP;
    }
    if (!task[0x152]) {
        const u32 base = (int)get((const void*)0x6eaf0c) > 0 ? get((const void*)0x6eaf08) : 0;
        const int region = (int)(get(task + KIND12_REGION) - base) / 660;
        general_probe_influence(task + KIND12_INFLUENCE, actor, region);
    }
    const ProbeTravel travel = (ProbeTravel)0x5227a0;
    const u32 length = get(path + 0x18);
    if ((int)get(task + KIND12_TRAVEL) <= travel(actor, length))
        put(task + KIND12_TRAVEL, travel(actor, length));
    put(task + KIND12_DANGER, get(task + KIND12_DANGER) + get(path + 0x1c));
    put(task + KIND12_START_RISK, get(task + KIND12_START_RISK) +
        ((ProbeRisk)0x523070)(actor, (void*)get(path), 0));
    wizard_collect_risk(task, actor, KIND12_PATH_RISK);
    ++general_candidates_counts[GENERAL_KIND12_PROBES];
    return WIZARD_CONTINUE;
}

static int kind12_build_features(u8* task)
    __asm__("mnm_kind12_build_features") __attribute__((used));
static int kind12_build_features(u8* task) {
    u8* vector = task + KIND12_VECTOR;
    const void* region = (const void*)get(task + KIND12_REGION);
    if (!general_candidate_admit(task, 12, region && hostile_candidate_vector_valid(vector)))
        return 0;
    int lifetime;
    __asm__ volatile(
        "pushl $0x41a00000\n movl $0x40b3f0, %%eax\n call *%%eax\n"
        "fiaddl (%[travel])\n movl $0x59bee0, %%eax\n call *%%eax"
        : "=&a"(lifetime) : [travel] "r"(task + KIND12_TRAVEL)
        : "ecx", "edx", "cc", "memory", "st");
    wizard_feature_prefix(task, (void*)get(task + 0x14e), KIND12_LIFETIME, vector, lifetime);
    ((HostileOwnerActor)0x466870)((void*)0x643a80, get(task + HOSTILE_OWNER));
    const int members = ((HostileSourceCount)0x4078f0)((void*)get(task + HOSTILE_SOURCE));
    wizard_feature_append(vector, (int)get(task + KIND12_TRAVEL));
    wizard_feature_append(vector, (int)get(task + KIND12_DANGER) / members);
    wizard_feature_append(vector, (int)get(task + KIND12_START_RISK) / members);
    wizard_feature_append(vector, (u8)((Kind13RegionFeature)0x415550)(region, 5, 0, 0, 0, 0, 0, 0) != 0);
    ++general_candidates_counts[GENERAL_KIND12_BUILT];
    return 1;
}

static int kind14_after_search(u8* task, const u8* frame, u32 reached)
    __asm__("mnm_kind14_after_search") __attribute__((used));
static int kind14_after_search(u8* task, const u8* frame, u32 reached) {
    u8* budget = (u8*)get(frame + 0x128);
    const u8* actor = (const u8*)get(task + KIND14_ACTOR);
    const u8* target = (const u8*)get(task + KIND14_TARGET);
    const u8* path = (const u8*)get(task + 0x135);
    if (!general_candidate_admit(task, 14, budget && (!reached ||
                                 (actor && target && path && ((get(task + 0x139) - (u32)path) & ~31u)))))
        return WIZARD_ORIGINAL;
    if (!wizard_restore_budget(task, budget, KIND14_REMAINING, (int)get(frame + 0x24))) {
        ++general_candidates_counts[GENERAL_KIND14_YIELDED];
        return WIZARD_STOP;
    }
    if (!reached) {
        ++general_candidates_counts[GENERAL_KIND14_MISSED];
        return WIZARD_SKIP;
    }
    const int travel = ((ProbeTravel)0x5227a0)(actor, get(path + 0x18));
    const u32 region = get(target + KIND13_ACTOR_REGION);
    general_probe_influence(task + KIND14_INFLUENCE, actor, region);
    if ((int)get(task + KIND14_TRAVEL) <= travel)
        put(task + KIND14_TRAVEL, travel);
    put(task + KIND14_DANGER, get(task + KIND14_DANGER) + get(path + 0x1c));
    put(task + KIND14_START_RISK, get(task + KIND14_START_RISK) +
        ((ProbeRisk)0x523070)(actor, (void*)get(path), 0));
    wizard_collect_risk(task, actor, KIND14_PATH_RISK);
    ++general_candidates_counts[GENERAL_KIND14_PROBES];
    return WIZARD_CONTINUE;
}

static int kind14_build_features(u8* task)
    __asm__("mnm_kind14_build_features") __attribute__((used));
static int kind14_build_features(u8* task) {
    u8* vector = task + KIND14_VECTOR;
    u8* context = (u8*)get(task + KIND14_CONTEXT);
    u8* observations = (u8*)get(task + KIND14_OBSERVATIONS);
    const u8* target = (const u8*)get(task + KIND14_TARGET);
    const int width = (int)get((const void*)0x6c5494), height = (int)get((const void*)0x6c5498);
    if (!general_candidate_admit(task, 14, context && observations && target &&
                                 width > 0 && height > 0 && hostile_candidate_vector_valid(vector)))
        return 0;
    const void* region = (const void*)hostile_probes_region(get(target + KIND13_ACTOR_REGION));
    if (!region) {
        ++general_candidates_counts[GENERAL_CANDIDATE_FORWARDED];
        return 0;
    }

    const u32 cursor = ((TaskSourceBegin)0x407920)(observations);
    const TaskSourceRead next = (TaskSourceRead)0x407990;
    const Kind13Distance distance = (Kind13Distance)0x40a6b0;
    int nearest = 100;
    for (u8* child = next(observations, cursor); child; child = next(observations, cursor)) {
        const int squared = distance(target_refresh_wrap(get(child + 0xd), width),
            target_refresh_wrap(get(child + 0x11), height), get(child + 0x15),
            target_refresh_wrap(get(target + 8), width),
            target_refresh_wrap(get(target + 12), height), get(target + 16));
        if (squared < nearest) {
            nearest = squared;
            context = child;
        }
    }
    int lifetime;
    __asm__ volatile(
        "pushl $0x42c80000\n movl $0x40b3f0, %%eax\n call *%%eax\n"
        "fiaddl (%[travel])\n fadds 0x5c5a78\n movl $0x59bee0, %%eax\n call *%%eax"
        : "=&a"(lifetime) : [travel] "r"(task + KIND14_TRAVEL)
        : "ecx", "edx", "cc", "memory", "st");
    wizard_feature_prefix(task, context, KIND14_LIFETIME, vector, lifetime);
    const int members = ((HostileSourceCount)0x4078f0)((void*)get(task + HOSTILE_SOURCE));
    wizard_feature_append(vector, hostile_candidate_radius(&nearest));
    wizard_feature_append(vector, hostile_candidate_radius(context + 0x1d));
    wizard_feature_append(vector, (int)get(task + KIND14_TRAVEL));
    wizard_feature_append(vector, (int)get(task + KIND14_DANGER) / members);
    wizard_feature_append(vector, (int)get(task + KIND14_START_RISK) / members);
    wizard_feature_append(vector, (u8)((Kind13RegionFeature)0x415550)(region, 5, 0, 0, 0, 0, 0, 0) != 0);
    ++general_candidates_counts[GENERAL_KIND14_BUILT];
    return 1;
}

static void __attribute__((naked)) kind5_interaction_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n pushl %eax\n pushl %ebp\n"
        "call mnm_kind5_check_interaction\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "cmpl $1, %eax\n je 2f\n popal\n popfl\n movl 0x48(%esp), %esi\n jmp *mnm_kind5_goal\n"
        "1: popal\n popfl\n movl 0x197(%ebp), %eax\n jmp *mnm_kind5_interaction_original\n"
        "2: popal\n popfl\n jmp *mnm_kind5_reject");
}

static void __attribute__((naked)) kind5_result_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %ecx\n movl %esi, %eax\n pushl %eax\n pushl %ecx\n"
        "pushl %ebp\n call mnm_kind5_after_search\n addl $12, %esp\n testl %eax, %eax\n jz 1f\n"
        "cmpl $1, %eax\n je 2f\n cmpl $2, %eax\n je 3f\n"
        "popal\n popfl\n jmp *mnm_kind5_publish\n"
        "1: popal\n popfl\n testl %eax, %eax\n jle 4f\n fildl 0x20(%esp)\n jmp *mnm_kind5_refund_original\n"
        "2: popal\n popfl\n jmp *mnm_kind5_miss\n"
        "3: popal\n popfl\n jmp *mnm_kind5_yield\n"
        "4: jmp *mnm_kind5_refund_nonpositive");
}

static void __attribute__((naked)) kind5_publish_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n pushl %eax\n pushl %ebp\n"
        "call mnm_kind5_publish_candidate\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n jmp *mnm_kind5_success\n"
        "1: popal\n popfl\n movl 0x135(%ebp), %eax\n jmp *mnm_kind5_publish_original");
}

static void __attribute__((naked)) kind12_rank_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n pushl %eax\n pushl %ebp\n"
        "call mnm_kind12_rank_regions\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n jmp *mnm_kind12_coordinates\n"
        "1: popal\n popfl\n movl 0x1a4(%ebp), %eax\n jmp *mnm_kind12_rank_original");
}

static void __attribute__((naked)) kind12_result_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %ecx\n movzbl %bl, %eax\n pushl %eax\n pushl %ecx\n"
        "pushl %ebp\n call mnm_kind12_after_search\n addl $12, %esp\n testl %eax, %eax\n jz 1f\n"
        "cmpl $1, %eax\n je 2f\n cmpl $2, %eax\n je 3f\n"
        "popal\n popfl\n jmp *mnm_kind12_next_member\n"
        "1: popal\n popfl\n testl %eax, %eax\n jle 4f\n fildl 0x10(%esp)\n jmp *mnm_kind12_refund_original\n"
        "2: popal\n popfl\n jmp *mnm_kind12_miss\n"
        "3: popal\n popfl\n jmp *mnm_kind12_yield\n"
        "4: jmp *mnm_kind12_refund_nonpositive");
}

static void __attribute__((naked)) kind12_feature_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ebp\n call mnm_kind12_build_features\n addl $4, %esp\n"
        "testl %eax, %eax\n jz 1f\n popal\n popfl\n leal 0x167(%ebp), %ebx\n jmp *mnm_kind12_inference\n"
        "1: popal\n popfl\n pushl $0x41a00000\n jmp *mnm_kind12_feature_original");
}

static void __attribute__((naked)) kind14_result_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %ecx\n movzbl %bl, %eax\n pushl %eax\n pushl %ecx\n"
        "pushl %ebp\n call mnm_kind14_after_search\n addl $12, %esp\n testl %eax, %eax\n jz 1f\n"
        "cmpl $1, %eax\n je 2f\n cmpl $2, %eax\n je 3f\n"
        "popal\n popfl\n jmp *mnm_kind14_next_member\n"
        "1: popal\n popfl\n testl %eax, %eax\n jle 4f\n fildl 0x24(%esp)\n jmp *mnm_kind14_refund_original\n"
        "2: popal\n popfl\n jmp *mnm_kind14_miss\n"
        "3: popal\n popfl\n jmp *mnm_kind14_yield\n"
        "4: jmp *mnm_kind14_refund_nonpositive");
}

static void __attribute__((naked)) kind14_feature_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ebp\n call mnm_kind14_build_features\n addl $4, %esp\n"
        "testl %eax, %eax\n jz 1f\n popal\n popfl\n leal 0x160(%ebp), %ebx\n jmp *mnm_kind14_inference\n"
        "1: popal\n popfl\n movl 0x154(%ebp), %edx\n jmp *mnm_kind14_feature_original");
}

static const struct {
    u32 address, size;
    const u8* bytes;
    void (*entry)(void);
} general_candidate_sites[] = {
    {KIND5_INTERACTION_SITE, sizeof(kind5_interaction_bytes), kind5_interaction_bytes, kind5_interaction_entry},
    {KIND5_PUBLISH_SITE, sizeof(kind5_publish_bytes), kind5_publish_bytes, kind5_publish_entry},
    {KIND12_RANK_SITE, sizeof(kind12_rank_bytes), kind12_rank_bytes, kind12_rank_entry},
    {KIND12_FEATURE_SITE, sizeof(kind12_feature_bytes), kind12_feature_bytes, kind12_feature_entry},
    {KIND14_RESULT_SITE, sizeof(kind14_result_bytes), kind14_result_bytes, kind14_result_entry},
    {KIND14_FEATURE_SITE, sizeof(kind14_feature_bytes), kind14_feature_bytes, kind14_feature_entry},
    {KIND5_RESULT_SITE, sizeof(kind5_result_bytes), kind5_result_bytes, kind5_result_entry},
    {KIND12_RESULT_SITE, sizeof(kind12_result_bytes), kind12_result_bytes, kind12_result_entry},
};
enum { GENERAL_CANDIDATE_SITES = sizeof(general_candidate_sites) / sizeof(*general_candidate_sites) };

static void general_candidates_configure(void) {
    const u32 error = GetLastError();
    general_candidates_enabled = source_queue_configure_site(
        "MNM_GENERAL_QUEUE_CANDIDATES_ACTIVE", "MNM_GENERAL_QUEUE_CANDIDATES_RESULT",
        general_candidates_result, sizeof(general_candidates_result), KIND5_INTERACTION_SITE,
        kind5_interaction_bytes, sizeof(kind5_interaction_bytes));
    for (u32 i = 1; general_candidates_enabled && i < GENERAL_CANDIDATE_SITES; ++i)
        general_candidates_enabled = same(general_candidate_sites[i].address,
                                          general_candidate_sites[i].bytes, general_candidate_sites[i].size);
    SetLastError(error);
}

static void general_candidates_close(void) {
    if (general_candidates_enabled)
        source_queue_write(general_candidates_result, "MNMGQC01", general_candidates_counts,
                           GENERAL_CANDIDATE_COUNTS);
}
