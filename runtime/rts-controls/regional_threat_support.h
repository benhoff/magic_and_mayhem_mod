/* Resume and publication blocks in the two brain-kind-1 regional producers. */
#define REGIONAL_THREAT_SITE 0x41a0ea
#define REGIONAL_SUPPORT_SITE 0x41d2be
static const u8 regional_threat_bytes[] = {0x8a, 0x85, 0x73, 0x20, 1, 0};
static const u8 regional_support_bytes[] = {0x8a, 0x87, 0x98, 0x20, 1, 0};

#define REGIONAL_CONTINUATION(name, address) \
    static const u32 name __asm__(#name) __attribute__((used)) = address
REGIONAL_CONTINUATION(mnm_regional_threat_original, REGIONAL_THREAT_SITE + sizeof(regional_threat_bytes));
REGIONAL_CONTINUATION(mnm_regional_threat_observers, 0x41a4aa);
REGIONAL_CONTINUATION(mnm_regional_threat_skip, 0x41aee0);
REGIONAL_CONTINUATION(mnm_regional_threat_item, 0x41a3f0);
REGIONAL_CONTINUATION(mnm_regional_threat_return, 0x41aeff);
REGIONAL_CONTINUATION(mnm_regional_support_original, REGIONAL_SUPPORT_SITE + sizeof(regional_support_bytes));
REGIONAL_CONTINUATION(mnm_regional_support_neighborhood, 0x41d567);
REGIONAL_CONTINUATION(mnm_regional_support_item, 0x41d505);
REGIONAL_CONTINUATION(mnm_regional_support_return, 0x41dc10);
#undef REGIONAL_CONTINUATION

enum {
    THREAT_RESET = 0x12073, THREAT_OWNER = 0x12074, THREAT_KEY = 0x12078,
    THREAT_REGION = 0x1207c, THREAT_COMMANDER = 0x12080, THREAT_TOTAL = 0x12084,
    SUPPORT_RESET = 0x12098, SUPPORT_OWNER = 0x12099, SUPPORT_SLOT = 0x1209d,
    SUPPORT_REGION = 0x120a1, SUPPORT_ACTOR = 0x120a5, SUPPORT_TOTAL = 0x120a9,
    REGIONAL_OWNER_TABLE = 0x643a80, REGIONAL_OWNER_BYTES = 340, REGIONAL_OWNERS = 8,
    REGIONAL_MAP_TABLE = 0x6eaf08, REGIONAL_REGION_COUNT = 0x6eaf10,
    REGIONAL_MEMORY_ROWS = 0x11c02, REGIONAL_MEMORY_ROW_BYTES = 48, REGIONAL_MEMORY_NIL = 0x5faf4c,
    REGIONAL_ACTOR_REGION = 0xde7, REGIONAL_ACTOR_VALUE = 0x91e, REGIONAL_ACTOR_ESTIMATE = 0xe2b,
    REGIONAL_ACTOR_LIMIT = 125, REGIONAL_SLICE_REGIONS = 32,
};
enum { REGIONAL_ORIGINAL, REGIONAL_DONE, REGIONAL_PREPARED, REGIONAL_ITEM, REGIONAL_SKIP };
enum {
    REGIONAL_MEMORY_RECORDS, REGIONAL_FRIENDLY_ACTORS, REGIONAL_DANGER_ROWS,
    REGIONAL_SUPPORT_ROWS, REGIONAL_BASE_ROWS, REGIONAL_REGION_YIELDS,
    REGIONAL_FORWARDED, REGIONAL_COUNTS,
};

typedef void (THIS *RegionalClear)(void*);
typedef void (THIS *RegionalPublish)(void*, u32);
typedef void (THIS *RegionalEffect)(u8*, u32, u32);
typedef void (THIS *RegionalHazard)(u8*, u32);
typedef u8* (THIS *RegionalCommander)(void*, u32);
typedef u32 (THIS *RegionalAvailableMana)(const u8*);

static int regional_threat_enabled;
static char regional_threat_result[2048];
static u32 regional_threat_counts[REGIONAL_COUNTS];

static const u8* regional_owner(u32 owner) {
    return (const u8*)(REGIONAL_OWNER_TABLE + owner * REGIONAL_OWNER_BYTES);
}

static int regional_owner_enabled(u32 owner) {
    if (owner >= REGIONAL_OWNERS)
        return 0;
    const u8* row = regional_owner(owner);
    return get(row) && get(row + 12) != ~0u && !get(row + 4);
}

static u8* regional_commander(u32 owner) {
    return ((RegionalCommander)0x466870)((void*)REGIONAL_OWNER_TABLE, owner);
}

static int regional_producer_admitted(const u8* brain, u32 owner, u32 cursor) {
    const u32 error = GetLastError();
    const int admitted = world() && readable(brain, SUPPORT_TOTAL + 4) &&
        owner < REGIONAL_OWNERS && (int)cursor >= 0;
    SetLastError(error);
    if (!admitted)
        ++regional_threat_counts[REGIONAL_FORWARDED];
    return admitted;
}

static const u8* regional_memory_row(const u8* brain, u32 owner) {
    return brain + REGIONAL_MEMORY_ROWS + owner * REGIONAL_MEMORY_ROW_BYTES;
}

static void regional_first_memory(u8* brain, u32 owner) {
    const u8* row = regional_memory_row(brain, owner);
    const u8* header = (const u8*)get(row + 4);
    put(brain + THREAT_KEY, get(row + 12) ? get((const u8*)get(header) + 12) : ~0u);
}

/* The original increments each missing key until it finds a record or
 * passes the rightmost key. Lower bound preserves the cursor in both cases. */
static const u8* regional_seek_memory(u8* brain, u32 owner) {
    const int key = (int)get(brain + THREAT_KEY);
    if (key == -1)
        return 0;
    const u8* row = regional_memory_row(brain, owner);
    if (!get(row + 12)) {
        put(brain + THREAT_KEY, ~0u);
        return 0;
    }

    const u8* header = (const u8*)get(row + 4);
    const u8* nil = (const u8*)get((const void*)REGIONAL_MEMORY_NIL);
    const u8* found = 0;
    for (const u8* node = (const u8*)get(header + 4); node != nil;) {
        const int node_key = (int)get(node + 12);
        if (node_key == key)
            return node;
        if (node_key > key) {
            found = node;
            node = (const u8*)get(node);
        } else {
            node = (const u8*)get(node + 8);
        }
    }
    if (found)
        put(brain + THREAT_KEY, get(found + 12));
    return found;
}

static int regional_effect_slice(u8* brain, u32 cursor_offset, u32 owner,
                                 RegionalEffect effect, RegionalHazard hazard) {
    u8* cursor = brain + cursor_offset;
    u32 processed = 0;
    while ((int)get(cursor) < (int)get((const void*)REGIONAL_REGION_COUNT)) {
        if (processed == REGIONAL_SLICE_REGIONS) {
            ++regional_threat_counts[REGIONAL_REGION_YIELDS];
            return 0;
        }
        const u32 region = get(cursor);
        if (effect)
            effect(brain, region, owner);
        else
            hazard(brain, region);
        put(cursor, get(cursor) + 1);
        ++processed;
    }
    put(cursor, 0);
    return 1;
}

static int regional_threat_record(const u8* actor, u32 owner, u8* frame) {
    ++regional_threat_counts[REGIONAL_MEMORY_RECORDS];
    const u32 index = get(actor + REGIONAL_ACTOR_REGION);
    if (!get(actor + READINESS_HEALTH) || index == ~0u)
        return REGIONAL_SKIP;
    const u32 region = hostile_probes_region(index);
    if (!region)
        return REGIONAL_ITEM;
    const u32 available = get(actor + READINESS_OWNER) == owner
        ? ((RegionalAvailableMana)0x51e500)(actor)
        : get(actor + REGIONAL_ACTOR_ESTIMATE + owner * 4);
    const u32 maximum = get(actor + READINESS_MAX_MANA) << 6;
    const u32 strength = (int)available < (int)maximum ? maximum : available;
    put(frame + 0x10, maximum);
    put(frame + 0x18, available);
    put(frame + 0x1c, (u32)actor);
    put(frame + 0x30, strength + get(actor + REGIONAL_ACTOR_VALUE));
    put(frame + 0x38, region);
    return REGIONAL_PREPARED;
}

static int regional_threat_step(u8* brain, u8* frame)
    __asm__("mnm_regional_threat_step") __attribute__((used));
static int regional_threat_step(u8* brain, u8* frame) {
    u32 owner = get(brain + THREAT_OWNER);
    if (!regional_producer_admitted(brain, brain[THREAT_RESET] ? 0 : owner,
                                    get(brain + THREAT_REGION)))
        return REGIONAL_ORIGINAL;

    for (;;) {
        if (!brain[THREAT_RESET]) {
            const u8* memory = regional_seek_memory(brain, owner);
            if (regional_owner_enabled(owner)) {
                if (memory)
                    return regional_threat_record(memory + 24, owner, frame);
                if (!regional_effect_slice(brain, THREAT_REGION, owner, (RegionalEffect)0x41f6a0, 0))
                    return REGIONAL_DONE;
                ((RegionalPublish)0x542b40)((void*)REGIONAL_MAP_TABLE, owner);
                put((u8*)get(brain + THREAT_COMMANDER) + 0x922, get(brain + THREAT_TOTAL));
                ((RegionalClear)0x542b00)((void*)REGIONAL_MAP_TABLE);
                put(brain + THREAT_TOTAL, 0);
                ++regional_threat_counts[REGIONAL_DANGER_ROWS];
            }
        }
        brain[THREAT_RESET] = 0;

        do {
            const u32 visited = get(frame + 0x3c);
            if (visited == REGIONAL_OWNERS)
                return REGIONAL_DONE;
            put(frame + 0x3c, visited + 1);
            if (++owner == REGIONAL_OWNERS) {
                put(brain + THREAT_OWNER, REGIONAL_OWNERS - 1);
                if (!regional_effect_slice(brain, THREAT_REGION, owner, 0, (RegionalHazard)0x420e20))
                    return REGIONAL_DONE;
                ((RegionalClear)0x542c70)((void*)REGIONAL_MAP_TABLE);
                ((RegionalClear)0x542c40)((void*)REGIONAL_MAP_TABLE);
                owner = 0;
                ++regional_threat_counts[REGIONAL_BASE_ROWS];
            }
            put(brain + THREAT_OWNER, owner);
            regional_first_memory(brain, owner);
        } while (!regional_owner_enabled(owner));
        put(brain + THREAT_COMMANDER, (u32)regional_commander(owner));
    }
}

static int regional_actor_qualifies(const u8* actor, u32 owner) {
    if (!get(actor + READINESS_ACTIVE) || !get(actor + READINESS_HEALTH))
        return 0;
    const u32 actor_owner = get(actor + READINESS_OWNER);
    if (actor_owner != owner && (actor_owner >= REGIONAL_OWNERS ||
        !regional_owner(actor_owner)[40 + owner] || !regional_owner(actor_owner)[24 + owner]))
        return 0;
    return get(actor + REGIONAL_ACTOR_REGION) != ~0u;
}

static int regional_support_input(const u8* actor, u8* frame) {
    ++regional_threat_counts[REGIONAL_FRIENDLY_ACTORS];
    const u32 region = hostile_probes_region(get(actor + REGIONAL_ACTOR_REGION));
    if (!region)
        return REGIONAL_ITEM;
    const u32 strength = (get(actor + READINESS_MANA) & ~255u) + get(actor + REGIONAL_ACTOR_VALUE);
    put(frame + 0x24, region);
    put(frame + 0x34, strength * 20u / 10000u);
    return REGIONAL_PREPARED;
}

static int regional_support_step(u8* brain, u8* frame)
    __asm__("mnm_regional_support_step") __attribute__((used));
static int regional_support_step(u8* brain, u8* frame) {
    u32 owner = get(brain + SUPPORT_OWNER);
    if (!regional_producer_admitted(brain, brain[SUPPORT_RESET] ? 0 : owner,
                                    get(brain + SUPPORT_REGION)))
        return REGIONAL_ORIGINAL;

    for (;;) {
        if (!brain[SUPPORT_RESET] && regional_owner_enabled(owner)) {
            u32 slot = get(brain + SUPPORT_SLOT);
            const u8* actor = (const u8*)get(brain + SUPPORT_ACTOR);
            while (slot < REGIONAL_ACTOR_LIMIT) {
                if (regional_actor_qualifies(actor, owner))
                    return regional_support_input(actor, frame);
                put(brain + SUPPORT_SLOT, ++slot);
                actor += READINESS_ACTOR_BYTES;
                put(brain + SUPPORT_ACTOR, (u32)actor);
            }

            if (!regional_effect_slice(brain, SUPPORT_REGION, owner, (RegionalEffect)0x4202e0, 0))
                return REGIONAL_DONE;
            ((RegionalPublish)0x542be0)((void*)REGIONAL_MAP_TABLE, owner);
            put(regional_commander(owner) + 0x926, get(brain + SUPPORT_TOTAL));
            ((RegionalClear)0x542ba0)((void*)REGIONAL_MAP_TABLE);
            put(brain + SUPPORT_TOTAL, 0);
            ++regional_threat_counts[REGIONAL_SUPPORT_ROWS];
        }
        brain[SUPPORT_RESET] = 0;

        do {
            const u32 visited = get(frame + 0x38);
            if (visited == REGIONAL_OWNERS)
                return REGIONAL_DONE;
            put(frame + 0x38, visited + 1);
            if (++owner == REGIONAL_OWNERS)
                owner = 0;
            put(brain + SUPPORT_OWNER, owner);
        } while (!regional_owner_enabled(owner));
        put(brain + SUPPORT_SLOT, 0);
        put(brain + SUPPORT_ACTOR, get((const void*)0x6def5c) ? get((const void*)0x6def58) : 0);
    }
}

/* The original single-record and single-actor continuations still own
 * neighborhood expansion, observation aging, and the four-item return gate. */
static void __attribute__((naked)) regional_threat_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n pushl %eax\n pushl %ebp\n"
        "call mnm_regional_threat_step\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "cmpl $1, %eax\n je 2f\n cmpl $3, %eax\n je 3f\n cmpl $4, %eax\n je 4f\n"
        "popal\n popfl\n movl 0x1c(%esp), %ebx\n movl 0x30(%esp), %esi\n movl 0x6c5c84, %eax\n jmp *mnm_regional_threat_observers\n"
        "1: popal\n popfl\n movb 0x12073(%ebp), %al\n jmp *mnm_regional_threat_original\n"
        "2: popal\n popfl\n jmp *mnm_regional_threat_return\n"
        "3: popal\n popfl\n jmp *mnm_regional_threat_item\n"
        "4: popal\n popfl\n jmp *mnm_regional_threat_skip");
}

static void __attribute__((naked)) regional_support_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n pushl %eax\n pushl %edi\n"
        "call mnm_regional_support_step\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "cmpl $1, %eax\n je 2f\n cmpl $3, %eax\n je 3f\n"
        "popal\n popfl\n movl 0x120a5(%edi), %esi\n movl 0xac(%esi), %ecx\n jmp *mnm_regional_support_neighborhood\n"
        "1: popal\n popfl\n movb 0x12098(%edi), %al\n jmp *mnm_regional_support_original\n"
        "2: popal\n popfl\n jmp *mnm_regional_support_return\n"
        "3: popal\n popfl\n jmp *mnm_regional_support_item");
}

static const struct {
    u32 address, size;
    const u8* bytes;
    void (*entry)(void);
} regional_threat_sites[] = {
    {REGIONAL_THREAT_SITE, sizeof(regional_threat_bytes), regional_threat_bytes, regional_threat_entry},
    {REGIONAL_SUPPORT_SITE, sizeof(regional_support_bytes), regional_support_bytes, regional_support_entry},
};
enum { REGIONAL_THREAT_SITES = sizeof(regional_threat_sites) / sizeof(*regional_threat_sites) };

static void regional_threat_configure(void) {
    regional_threat_enabled = source_queue_configure_site(
        "MNM_REGIONAL_THREAT_SUPPORT_ACTIVE", "MNM_REGIONAL_THREAT_SUPPORT_RESULT",
        regional_threat_result, sizeof(regional_threat_result), REGIONAL_THREAT_SITE,
        regional_threat_bytes, sizeof(regional_threat_bytes)) &&
        same(REGIONAL_SUPPORT_SITE, regional_support_bytes, sizeof(regional_support_bytes));
}

static void regional_threat_close(void) {
    if (regional_threat_enabled)
        source_queue_write(regional_threat_result, "MNMRTS01", regional_threat_counts, REGIONAL_COUNTS);
}
