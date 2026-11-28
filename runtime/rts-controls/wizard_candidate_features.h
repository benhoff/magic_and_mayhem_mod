/* Feature construction after a successful wizard candidate probe. */
#define KIND8_FEATURE_SITE 0x435124
#define KIND9_FEATURE_SITE 0x4372e0

static const u8 kind8_feature_bytes[] = {0x8b, 0x8d, 0x8e, 1, 0, 0};
static const u8 kind9_feature_bytes[] = {0x68, 0, 0, 0xc8, 0x42};

#define WIZARD_FEATURE_CONTINUATION(name, address) \
    static const u32 name __asm__(#name) __attribute__((used)) = address
WIZARD_FEATURE_CONTINUATION(mnm_kind8_feature_original, KIND8_FEATURE_SITE + sizeof(kind8_feature_bytes));
WIZARD_FEATURE_CONTINUATION(mnm_kind9_feature_original, KIND9_FEATURE_SITE + sizeof(kind9_feature_bytes));
WIZARD_FEATURE_CONTINUATION(mnm_kind8_inference, 0x435a33);
WIZARD_FEATURE_CONTINUATION(mnm_kind9_inference, 0x4375f5);
#undef WIZARD_FEATURE_CONTINUATION

enum {
    KIND8_OBSERVATIONS = 0x18a, KIND8_DEFAULT_CONTEXT = 0x18e,
    KIND8_LIFETIME = 0x1a7, KIND8_FEATURE_VECTOR = 0x1ab,
    KIND9_PREFIX_CONTEXT = 0x14e, KIND9_LIFETIME = 0x15e, KIND9_FEATURE_VECTOR = 0x162,
    KIND9_FRAME_TRAVEL = 0x38, KIND9_FRAME_START_RISK = 0x44, KIND9_FRAME_DANGER = 0x48,
    WIZARD_FEATURE_BUILT = 0, WIZARD_FEATURE_FORWARDED, WIZARD_FEATURE_COUNTS,
};

static int wizard_features_enabled[2];
static u32 wizard_features_counts[2][WIZARD_FEATURE_COUNTS];
static char wizard_features_result[2][2048];

static int kind8_feature_lifetime(int travel) {
    u32 extra;
    __asm__ volatile(
        "pushl $0x42c80000\n movl $0x40b3f0, %%eax\n call *%%eax\n"
        "movl $0x59bee0, %%eax\n call *%%eax"
        : "=a"(extra) : : "ecx", "edx", "cc", "memory", "st");
    const int minimum = (int)(extra + 400);
    return travel < minimum ? minimum : travel;
}

static void wizard_feature_prefix(u8* task, void* context, u32 lifetime_offset,
                                 u8* features, int lifetime) {
    put(task + lifetime_offset, (u32)lifetime);
    ((HostilePrefix)HOSTILE_PREFIX_ENTRY)((void*)get(task + HOSTILE_SOURCE), context,
        lifetime, features, HOSTILE_PREFIX_COUNT, HOSTILE_FEATURE_IDS);
}

static void wizard_feature_append(u8* features, int value) {
    ((HostileAppend)0x43de50)(features, (void*)get(features + 8), 1, &value);
}

static int wizard_feature_admitted(u8* task, u32 kind, const u8* features, u32 region) {
    if (!wizard_candidate_allowed(task, kind) ||
        !hostile_candidate_vector_valid(features) || !region) {
        ++wizard_features_counts[kind - 8][WIZARD_FEATURE_FORWARDED];
        return 0;
    }
    return 1;
}

static int kind8_build_features(u8* task)
    __asm__("mnm_kind8_build_features") __attribute__((used));
static int kind8_build_features(u8* task) {
    u8* features = task + KIND8_FEATURE_VECTOR;
    const u32 region = hostile_probes_region(get(task + KIND8_REGION));
    if (!wizard_feature_admitted(task, 8, features, region))
        return 0;

    u8* context = (u8*)get(task + KIND8_DEFAULT_CONTEXT);
    u8* observations = (u8*)get(task + KIND8_OBSERVATIONS);
    const u32 cursor = ((TaskSourceBegin)0x407920)(observations);
    const TaskSourceRead next = (TaskSourceRead)0x407990;
    const Kind13Distance distance = (Kind13Distance)0x40a6b0;
    int nearest = 100;
    for (u8* child = next(observations, cursor); child; child = next(observations, cursor)) {
        const int squared = distance(get(child + 0xd), get(child + 0x11), get(child + 0x15),
            get(task + KIND8_X), get(task + KIND8_Y), get(task + KIND8_Z));
        if (squared < nearest) {
            nearest = squared;
            context = child;
        }
    }
    const int lifetime = kind8_feature_lifetime((int)get(task + KIND8_TRAVEL));
    wizard_feature_prefix(task, context, KIND8_LIFETIME, features, lifetime);
    ((HostileOwnerActor)0x466870)((void*)0x643a80, get(task + HOSTILE_OWNER));
    const int members = ((HostileSourceCount)0x4078f0)((void*)get(task + HOSTILE_SOURCE));
    wizard_feature_append(features, hostile_candidate_radius(&nearest));
    wizard_feature_append(features, hostile_candidate_radius(context + 0x1d));
    wizard_feature_append(features, (int)get(task + KIND8_TRAVEL));
    wizard_feature_append(features, (int)get(task + KIND8_DANGER) / members);
    wizard_feature_append(features, (int)get(task + KIND8_START_RISK) / members);
    wizard_feature_append(features, ((Kind13RegionFeature)0x415550)(
        (const void*)region, 5, 0, 0, 0, 0, 0, 0) != 0);
    ++wizard_features_counts[0][WIZARD_FEATURE_BUILT];
    return 1;
}

static int kind9_build_features(u8* task, const u8* frame)
    __asm__("mnm_kind9_build_features") __attribute__((used));
static int kind9_build_features(u8* task, const u8* frame) {
    u8* features = task + KIND9_FEATURE_VECTOR;
    const u32 region = hostile_probes_region(get(task + KIND9_REGION));
    if (!wizard_feature_admitted(task, 9, features, region))
        return 0;

    const int travel = (int)get(frame + KIND9_FRAME_TRAVEL);
    wizard_feature_prefix(task, (void*)get(task + KIND9_PREFIX_CONTEXT), KIND9_LIFETIME,
                          features, kind13_lifetime(travel));
    wizard_feature_append(features, travel);
    wizard_feature_append(features, (int)get(frame + KIND9_FRAME_DANGER));
    wizard_feature_append(features, (int)get(frame + KIND9_FRAME_START_RISK));
    wizard_feature_append(features, ((Kind13RegionFeature)0x415550)(
        (const void*)region, 5, 0, 0, 0, 0, 0, 0) != 0);
    ++wizard_features_counts[1][WIZARD_FEATURE_BUILT];
    return 1;
}

/* Both inference continuations consume the packed feature vector in EBX
 * and retain their original score pointer, frame and success epilogue. */
static void __attribute__((naked)) kind8_feature_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ebp\n call mnm_kind8_build_features\n addl $4, %esp\n"
        "testl %eax, %eax\n jz 1f\n popal\n popfl\n leal 0x1ab(%ebp), %ebx\n jmp *mnm_kind8_inference\n"
        "1: popal\n popfl\n movl 0x18e(%ebp), %ecx\n jmp *mnm_kind8_feature_original");
}

static void __attribute__((naked)) kind9_feature_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n pushl %eax\n pushl %ebp\n"
        "call mnm_kind9_build_features\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n leal 0x162(%ebp), %ebx\n jmp *mnm_kind9_inference\n"
        "1: popal\n popfl\n pushl $0x42c80000\n jmp *mnm_kind9_feature_original");
}

static const struct {
    u32 address, size;
    const u8* bytes;
    void (*entry)(void);
    const char* active, *result, *magic;
} wizard_feature_sites[] = {
    {KIND8_FEATURE_SITE, sizeof(kind8_feature_bytes), kind8_feature_bytes, kind8_feature_entry,
     "MNM_KIND8_FEATURES_ACTIVE", "MNM_KIND8_FEATURES_RESULT", "MNMWF801"},
    {KIND9_FEATURE_SITE, sizeof(kind9_feature_bytes), kind9_feature_bytes, kind9_feature_entry,
     "MNM_KIND9_FEATURES_ACTIVE", "MNM_KIND9_FEATURES_RESULT", "MNMWF901"},
};
enum { WIZARD_FEATURE_SITES = sizeof(wizard_feature_sites) / sizeof(*wizard_feature_sites) };

static void wizard_features_configure(void) {
    for (u32 i = 0; i < WIZARD_FEATURE_SITES; ++i)
        wizard_features_enabled[i] = source_queue_configure_site(
            wizard_feature_sites[i].active, wizard_feature_sites[i].result, wizard_features_result[i],
            sizeof(wizard_features_result[i]), wizard_feature_sites[i].address,
            wizard_feature_sites[i].bytes, wizard_feature_sites[i].size);
}

static void wizard_features_close(void) {
    for (u32 i = 0; i < WIZARD_FEATURE_SITES; ++i)
        if (wizard_features_enabled[i])
            source_queue_write(wizard_features_result[i], wizard_feature_sites[i].magic,
                               wizard_features_counts[i], WIZARD_FEATURE_COUNTS);
}
