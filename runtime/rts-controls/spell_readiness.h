/* Mana readiness in the pinned No-CD World. */
#define SPELL_READINESS_SITE 0x51e530
static const u8 spell_readiness_bytes[] = {0x8b, 0x44, 0x24, 0x04, 0x53};
static const u32 spell_readiness_resume __asm__("mnm_spell_readiness_resume")
    __attribute__((used)) = SPELL_READINESS_SITE + sizeof(spell_readiness_bytes);

enum {
    READINESS_COST_TABLE = 0x6b1270, READINESS_SPELL_BYTES = 0x2d1,
    READINESS_PERIOD = 0x5e1904, READINESS_RATE = 0x5e1908,
    READINESS_POOL = 0x6def58, READINESS_POOL_SIZE = 0x6df180,
    READINESS_POOL_INDEX = 0x6def60, READINESS_POOL_CURSOR = 0x6def64,
    READINESS_POOL_PREDICATE = 0x6def68, READINESS_POOL_OFFSET = 0x6def6c,
    READINESS_LIVING = 0x412aa0, READINESS_ACTOR_BYTES = 0xe4b,
    READINESS_ACTIVE = 4, READINESS_DEFINITION = 0xac, READINESS_HEALTH = 0xe4,
    READINESS_MANA = 0xe8, READINESS_MAX_MANA = 0xec, READINESS_PRODUCING = 0xfc,
    READINESS_OWNER = 0x174, READINESS_INVENTORY = 0x17c, READINESS_ITEM_BYTES = 24,
    READINESS_ITEM_COUNT = 42, READINESS_ITEM_MAGNITUDE = 4, READINESS_ITEM_AVAILABLE = 0x14,
    READINESS_MANA_ITEM = 19, READINESS_NEVER = 0x7fffffff,
};
static const u8 spell_readiness_living_bytes[] = {
    0x8b, 0x91, 0xe4, 0, 0, 0, 0x33, 0xc0, 0x85, 0xd2, 0x0f, 0x95, 0xc0, 0xc3,
};

enum {
    READINESS_CALLS, READINESS_FORWARDED, READINESS_MAX_COST, READINESS_INVENTORY_SCANS,
    READINESS_READY, READINESS_PRODUCTION_SCANS, READINESS_CALCULATED_WAIT, READINESS_UNAVAILABLE,
    READINESS_COUNTS,
};

static int spell_readiness_enabled;
static u32 spell_readiness_counts[READINESS_COUNTS];
static char spell_readiness_result_path[2048];

static u32 spell_readiness_income(const u8* actor) {
    u32 cursor = get((const void*)READINESS_POOL);
    put((void*)READINESS_POOL_PREDICATE, READINESS_LIVING);
    put((void*)READINESS_POOL_INDEX, 0);
    put((void*)READINESS_POOL_OFFSET, 0);
    put((void*)READINESS_POOL_CURSOR, cursor);
    u32 income = 0;
    const u32 size = get((const void*)READINESS_POOL_SIZE);
    for (u32 index = 0; index < size; ++index) {
        const u8* producer = (const u8*)cursor;
        const int living = get(producer + READINESS_ACTIVE) && get(producer + READINESS_HEALTH);
        cursor += READINESS_ACTOR_BYTES;
        put((void*)READINESS_POOL_INDEX, index + 1);
        put((void*)READINESS_POOL_CURSOR, cursor);
        if (living && get(producer + READINESS_PRODUCING) &&
            get(producer + READINESS_OWNER) == get(actor + READINESS_OWNER))
            income += get((const void*)READINESS_RATE) << 8;
    }
    return income;
}

/* A positive deficit and positive signed income enter the original rounded
 * division. The numerator and the period product both wrap at 32 bits. */
static int spell_readiness_delay(u32 deficit, u32 income) {
    const int rounded = (int)(deficit + income - 1);
    return (int)((u32)(rounded / (int)income) * get((const void*)READINESS_PERIOD));
}

static int spell_readiness_wait(const u8* actor, u32 spell, u32 count) {
    const u32 cost = get((const void*)(READINESS_COST_TABLE + spell * READINESS_SPELL_BYTES));
    if (cost > get(actor + READINESS_MAX_MANA)) {
        ++spell_readiness_counts[READINESS_MAX_COST];
        return READINESS_NEVER;
    }

    const u32 required = (cost << 8) * count;
    u32 available = get(actor + READINESS_MANA);
    if ((int)available < (int)required) {
        ++spell_readiness_counts[READINESS_INVENTORY_SCANS];
        for (u32 i = 0; i < READINESS_ITEM_COUNT; ++i) {
            const u8* item = actor + READINESS_INVENTORY + i * READINESS_ITEM_BYTES;
            if (get(item + READINESS_ITEM_AVAILABLE) && get(item) == READINESS_MANA_ITEM)
                available += get(item + READINESS_ITEM_MAGNITUDE) << 8;
        }
    }
    const int deficit = (int)(required - available);
    if (deficit <= 0) {
        ++spell_readiness_counts[READINESS_READY];
        return 0;
    }

    const u32 kind = get((const void*)get(actor + READINESS_DEFINITION));
    if ((!kind || (kind >= 24 && kind <= 26)) && (int)get((const void*)READINESS_RATE) > 0) {
        ++spell_readiness_counts[READINESS_PRODUCTION_SCANS];
        const u32 income = spell_readiness_income(actor);
        if ((int)income > 0) {
            ++spell_readiness_counts[READINESS_CALCULATED_WAIT];
            return spell_readiness_delay(deficit, income);
        }
    }
    ++spell_readiness_counts[READINESS_UNAVAILABLE];
    return READINESS_NEVER;
}

static int THIS __attribute__((naked)) spell_readiness_original(const u8* actor, u32 spell, u32 count) {
    __asm__ volatile("movl 4(%esp), %eax\n pushl %ebx\n jmp *mnm_spell_readiness_resume");
}

static int THIS spell_readiness_entry(const u8* actor, u32 spell, u32 count) {
    const u32 error = GetLastError();
    const int admitted = world();
    SetLastError(error);
    if (!admitted) {
        ++spell_readiness_counts[READINESS_FORWARDED];
        return spell_readiness_original(actor, spell, count);
    }
    ++spell_readiness_counts[READINESS_CALLS];
    return spell_readiness_wait(actor, spell, count);
}

static void spell_readiness_configure(void) {
    char active[2];
    spell_readiness_enabled = 0;
    spell_readiness_result_path[0] = 0;
    if (selection_only || GetEnvironmentVariableA("MNM_SPELL_READINESS_ACTIVE", active, 2) != 1 ||
        active[0] != '1' || !same(SPELL_READINESS_SITE, spell_readiness_bytes, sizeof(spell_readiness_bytes)) ||
        !same(READINESS_LIVING, spell_readiness_living_bytes, sizeof(spell_readiness_living_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_SPELL_READINESS_RESULT",
        spell_readiness_result_path, sizeof(spell_readiness_result_path));
    if (length >= sizeof(spell_readiness_result_path))
        spell_readiness_result_path[0] = 0;
    spell_readiness_enabled = 1;
}

static void spell_readiness_close(void) {
    if (!spell_readiness_enabled || !spell_readiness_result_path[0])
        return;
    HANDLE file = CreateFileA(spell_readiness_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    u32 result[2 + READINESS_COUNTS] = {0x414d4e4d, 0x31305253}; /* MNMASR01 */
    for (u32 i = 0; i < READINESS_COUNTS; ++i)
        result[2 + i] = spell_readiness_counts[i];
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
