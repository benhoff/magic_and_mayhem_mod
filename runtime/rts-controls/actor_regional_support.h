/* Per-actor regional support shared by the friendly producer and movement scoring. */
#define ACTOR_SUPPORT_SITE 0x529e40
static const u8 actor_support_bytes[] = {0x83, 0xec, 0x58, 0x53, 0x55};
static const u32 actor_support_resume __asm__("mnm_actor_support_resume")
    __attribute__((used)) = ACTOR_SUPPORT_SITE + sizeof(actor_support_bytes);

enum { ACTOR_SUPPORT_FORWARD, ACTOR_SUPPORT_ZERO, ACTOR_SUPPORT_COMPUTE };
enum {
    ACTOR_SUPPORT_CALLS, ACTOR_SUPPORT_INELIGIBLE, ACTOR_SUPPORT_BROAD, ACTOR_SUPPORT_NARROW,
    ACTOR_SUPPORT_CONNECTED, ACTOR_SUPPORT_FORWARDED, ACTOR_SUPPORT_COUNTS,
};

typedef int (WIN *ActorSupportDistance)(u32, u32, u32, u32, u32, u32);

static int actor_support_enabled;
static char actor_support_result[2048];
static u32 actor_support_counts[ACTOR_SUPPORT_COUNTS];

static int actor_support_inputs(const u8* actor, u32 region, u32 owner,
                                const u8** commander, const u8** config) {
    if (!world() || owner >= REGIONAL_OWNERS || !readable(actor, REGIONAL_ACTOR_VALUE + 4))
        return ACTOR_SUPPORT_FORWARD;
    const u32 actor_owner = get(actor + READINESS_OWNER);
    if (actor_owner >= REGIONAL_OWNERS)
        return ACTOR_SUPPORT_FORWARD;
    if (!regional_owner(owner)[24 + actor_owner])
        return ACTOR_SUPPORT_ZERO;

    *commander = regional_commander(owner);
    if (!*commander || region == ~0u)
        return ACTOR_SUPPORT_ZERO;
    if (!readable(*commander, REGIONAL_ACTOR_REGION + 4))
        return ACTOR_SUPPORT_FORWARD;
    const u32 home = get(*commander + REGIONAL_ACTOR_REGION);
    if (home == ~0u)
        return ACTOR_SUPPORT_ZERO;

    const int capacity = (int)get((const void*)(REGIONAL_MAP_TABLE + 4));
    *config = (const u8*)get(actor + READINESS_DEFINITION);
    if (capacity <= 0 || region >= (u32)capacity || home >= (u32)capacity ||
        !get((const void*)REGIONAL_MAP_TABLE) || !readable(*config, 0x48) ||
        (int)get((const void*)0x6c5494) <= 0 || (int)get((const void*)0x6c5498) <= 0)
        return ACTOR_SUPPORT_FORWARD;
    return ACTOR_SUPPORT_COMPUTE;
}

static int actor_support_connects(const u8* actor, const u8* config, u32 region, u32 home) {
    u8 movement[22] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const u32 kind = get(config), species = get(actor + 0xa8);
    const int broad = !kind || kind - 24 < 3 ||
        ((species != 18 || !get(actor + 0x108)) && get(config + 0x34));
    if (!broad) {
        put(movement, get(config + 0xc));
        put(movement + 4, get(config + 8));
        put(movement + 8, get(actor + 0x104));
        put(movement + 12, get(config + 0x44));
        put(movement + 17, species);
        movement[21] = actor[0x723] || get(actor + 0x5ec) == 14;
    }
    ++actor_support_counts[broad ? ACTOR_SUPPORT_BROAD : ACTOR_SUPPORT_NARROW];
    int middle;
    return ((GroupRegional)0x542810)((void*)REGIONAL_MAP_TABLE, (int)region, (int)home, movement, &middle) != 0;
}

static int actor_support_square(u32 region, u32 home) {
    const u8* start = (const u8*)hostile_probes_region(region);
    const u8* end = (const u8*)hostile_probes_region(home);
    const int width = (int)get((const void*)0x6c5494), height = (int)get((const void*)0x6c5498);
    return ((ActorSupportDistance)0x40a6b0)(
        target_refresh_wrap(get(start + 4), width), target_refresh_wrap(get(start + 8), height), get(start + 12),
        target_refresh_wrap(get(end + 4), width), target_refresh_wrap(get(end + 8), height), get(end + 12));
}

static u32 actor_support_weight(const u8* actor, u32 region, u32 home) {
    const u32 strength = (get(actor + READINESS_MANA) & ~255u) + get(actor + REGIONAL_ACTOR_VALUE);
    const u32 wrapped[] = {strength * 20u, 0};
    double numerator;
    __asm__ volatile("fildll %[wrapped]\n fstpl %[numerator]"
        : [numerator] "=m"(numerator) : [wrapped] "m"(wrapped) : "st");
    const int squared = actor_support_square(region, home);
    int value;
    __asm__ volatile("fildl %[squared]\n fsqrt\n fmull 0x5c72a8\n faddl 0x5c72a0\n"
        "fdivrl %[numerator]\n movl $0x59bee0, %%eax\n call *%%eax"
        : "=a"(value) : [squared] "m"(squared), [numerator] "m"(numerator)
        : "ecx", "edx", "cc", "memory", "st");
    if (get(actor + 0x7c))
        value /= 2;
    return (u32)value * 10u;
}

static u32 THIS __attribute__((naked)) actor_support_original(const u8* actor, u32 region, u32 owner) {
    __asm__ volatile("subl $0x58, %esp\n pushl %ebx\n pushl %ebp\n jmp *mnm_actor_support_resume");
}

static u32 THIS actor_support_entry(const u8* actor, u32 region, u32 owner) {
    const u32 error = GetLastError();
    const u8 *commander, *config;
    const int route = actor_support_inputs(actor, region, owner, &commander, &config);
    SetLastError(error);
    if (route == ACTOR_SUPPORT_FORWARD) {
        ++actor_support_counts[ACTOR_SUPPORT_FORWARDED];
        return actor_support_original(actor, region, owner);
    }
    ++actor_support_counts[ACTOR_SUPPORT_CALLS];
    if (route == ACTOR_SUPPORT_ZERO) {
        ++actor_support_counts[ACTOR_SUPPORT_INELIGIBLE];
        return 0;
    }
    if (!actor_support_connects(actor, config, region, get(commander + REGIONAL_ACTOR_REGION)))
        return 0;

    ++actor_support_counts[ACTOR_SUPPORT_CONNECTED];
    return actor_support_weight(actor, region, get(commander + REGIONAL_ACTOR_REGION));
}

static void actor_support_configure(void) {
    actor_support_enabled = source_queue_configure_site(
        "MNM_ACTOR_REGIONAL_SUPPORT_ACTIVE", "MNM_ACTOR_REGIONAL_SUPPORT_RESULT",
        actor_support_result, sizeof(actor_support_result), ACTOR_SUPPORT_SITE,
        actor_support_bytes, sizeof(actor_support_bytes));
}

static void actor_support_close(void) {
    if (actor_support_enabled)
        source_queue_write(actor_support_result, "MNMARS01", actor_support_counts, ACTOR_SUPPORT_COUNTS);
}
