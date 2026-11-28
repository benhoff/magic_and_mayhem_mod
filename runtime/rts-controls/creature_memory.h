/* Decision and cache boundaries inside the pinned No-CD 0x4181d0. */
enum {
    MEMORY_CACHE_SITE = 0x4181f5, MEMORY_MARK_SITE = 0x4189a0,
    MEMORY_SIGHT_SITE = 0x41870b, MEMORY_MATCH_SITE = 0x4183bd,
    MEMORY_AGE_SITE = 0x418678,
    MEMORY_ROWS = 0x11c02, MEMORY_ROW_BYTES = 48, MEMORY_OWNERS = 8,
    MEMORY_TICK = 0x14, MEMORY_PREVIOUS = 0x11da2, MEMORY_OWNER = 0x11fee,
    MEMORY_CURSOR = 0x11ff2, MEMORY_MATCHED = 0x11ff6, MEMORY_SLOTS = 125,
    MEMORY_SEEN = 0x10, MEMORY_MARKED = 0x14, MEMORY_SNAPSHOT = 0x18,
};
static const u8 memory_cache_bytes[] = {0xc7, 0x44, 0x24, 0x1c, 8, 0, 0, 0};
static const u8 memory_mark_bytes[] = {0x8d, 0xbe, 0x06, 0x1c, 0x01, 0};
static const u8 memory_sight_bytes[] = {0x8b, 0x86, 0xee, 0x1f, 0x01, 0, 0x85, 0xc0};
static const u8 memory_match_bytes[] = {0xa1, 0x58, 0xef, 0x6d, 0};
static const u8 memory_age_bytes[] = {0x8b, 0x86, 0xf2, 0x1f, 0x01, 0};

static const u32 memory_cache_resume __asm__("mnm_memory_cache_resume") __attribute__((used)) = 0x4181fd;
static const u32 memory_dispatch __asm__("mnm_memory_dispatch") __attribute__((used)) = 0x418253;
static const u32 memory_mark_resume __asm__("mnm_memory_mark_resume") __attribute__((used)) = 0x4189a6;
static const u32 memory_exit __asm__("mnm_memory_exit") __attribute__((used)) = 0x4189e3;
static const u32 memory_sight_resume __asm__("mnm_memory_sight_resume") __attribute__((used)) = 0x418713;
static const u32 memory_sight_insert __asm__("mnm_memory_sight_insert") __attribute__((used)) = 0x41874c;
static const u32 memory_sight_next __asm__("mnm_memory_sight_next") __attribute__((used)) = 0x41896b;
static const u32 memory_match_resume __asm__("mnm_memory_match_resume") __attribute__((used)) = 0x4183c2;
static const u32 memory_match_refresh __asm__("mnm_memory_match_refresh") __attribute__((used)) = 0x418533;
static const u32 memory_age_resume __asm__("mnm_memory_age_resume") __attribute__((used)) = 0x41867e;
static const u32 memory_age_next __asm__("mnm_memory_age_next") __attribute__((used)) = 0x4186b9;

typedef void (THIS *MemoryDestroyGroup)(void*, u32);
typedef void (THIS *MemoryNext)(void*);
typedef void (THIS *MemoryErase)(void*, u32*, u32);
typedef const u8* (THIS *MemoryNextActor)(void*);
typedef int (WIN *MemoryDistance)(u32, u32, u32, u32, u32, u32);

static int creature_memory_enabled;
static char creature_memory_result_path[2048];
static u32 memory_invalidations, memory_destroyed, memory_mark_sweeps, memory_marked;
static u32 memory_sightings, memory_scans, memory_matches, memory_expired, memory_forwarded;

static int memory_invalidate(u8* brain) __asm__("mnm_memory_invalidate") __attribute__((used));
static int memory_invalidate(u8* brain) {
    if (!enabled) {
        ++memory_forwarded;
        return 0;
    }
    /* Each original snapshot row owns two vectors. The engine keeps the storage
     * and releases each cached group in slot order. */
    const MemoryDestroyGroup destroy = (MemoryDestroyGroup)0x417e60;
    for (u32 owner = 0; owner < MEMORY_OWNERS; ++owner) {
        u8* bank = brain + MEMORY_ROWS + owner * MEMORY_ROW_BYTES + 0x10;
        for (u32 index = 0; index < 2; ++index, bank += 0x10) {
            const u32 begin = get(bank + 4);
            for (u32 slot = begin; slot != get(bank + 8); slot += 4) {
                void* group = (void*)get((void*)slot);
                if (group) {
                    destroy(group, 1);
                    ++memory_destroyed;
                }
            }
            if (begin != get(bank + 8))
                put(bank + 8, get(bank + 4));
        }
    }
    ++memory_invalidations;
    return 1;
}

static void __attribute__((naked)) memory_cache_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %esi\n call mnm_memory_invalidate\n addl $4, %esp\n"
        "testl %eax, %eax\n jz 1f\n popal\n popfl\n jmp *mnm_memory_dispatch\n"
        "1: popal\n popfl\n movl $8, 0x1c(%esp)\n jmp *mnm_memory_cache_resume");
}

/* Mode 1 marks surviving observations without modifying their seen tick. */
static int memory_mark(u8* brain) __asm__("mnm_memory_mark") __attribute__((used));
static int memory_mark(u8* brain) {
    if (!enabled) {
        ++memory_forwarded;
        return 0;
    }
    const u32 tick = get(brain + MEMORY_TICK);
    const int previous = (int)get(brain + MEMORY_PREVIOUS);
    for (u32 owner = 0; owner < MEMORY_OWNERS; ++owner) {
        const u8* row = brain + MEMORY_ROWS + owner * MEMORY_ROW_BYTES;
        const u32 head = get(row + 4);
        for (u32 node = get((void*)head); node != head; ((MemoryNext)0x42d0a0)(&node)) {
            u8* record = (u8*)node;
            if ((int)get(record + MEMORY_SEEN) >= previous) {
                put(record + MEMORY_MARKED, tick);
                ++memory_marked;
            }
        }
    }
    ++memory_mark_sweeps;
    return 1;
}

static void __attribute__((naked)) memory_mark_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %esi\n call mnm_memory_mark\n addl $4, %esp\n"
        "testl %eax, %eax\n jz 1f\n popal\n popfl\n jmp *mnm_memory_exit\n"
        "1: popal\n popfl\n leal 0x11c06(%esi), %edi\n jmp *mnm_memory_mark_resume");
}

/* The engine already supplied an active, nonzero-health pool actor. Keep the
 * insertion, key generation, snapshot lifetime and task credit on its path. */
static int memory_sighting(const u8* brain, const u8* actor, const u8* alliance)
    __asm__("mnm_memory_sighting") __attribute__((used));
static int memory_sighting(const u8* brain, const u8* actor, const u8* alliance) {
    const u32 owner = get(brain + MEMORY_OWNER);
    const u32 slot = get(actor);
    if (!enabled || slot >= MEMORY_SLOTS || get(actor + 0x174) >= MEMORY_OWNERS) {
        ++memory_forwarded;
        return 0;
    }
    if (owner >= MEMORY_OWNERS || !get(actor + 0x24 + owner * 4) ||
        alliance[get(actor + 0x174)] || brain[MEMORY_MATCHED + slot])
        return 1;
    ++memory_sightings;
    return 2;
}

static void __attribute__((naked)) memory_sight_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n movl 0x34(%esp), %eax\n addl $0x18, %eax\n"
        "pushl %eax\n pushl %edi\n pushl %esi\n call mnm_memory_sighting\n addl $12, %esp\n"
        "testl %eax, %eax\n jz 1f\n cmpl $2, %eax\n je 2f\n"
        "popal\n popfl\n jmp *mnm_memory_sight_next\n"
        "1: popal\n popfl\n movl 0x11fee(%esi), %eax\n testl %eax, %eax\n jmp *mnm_memory_sight_resume\n"
        "2: popal\n popfl\n movl 0x11fee(%esi), %eax\n jmp *mnm_memory_sight_insert");
}

static int memory_allowance(const u8* brain, const u8* record, u32 type) {
    const u32 speed = get((void*)(0x6a6509u + type * 0x5c9u));
    const u32 range = (get(brain + MEMORY_TICK) - get(record + MEMORY_SEEN)) * speed * 3;
    int allowance;
    __asm__ volatile(
        "fildl %1\n fld %%st(0)\n fmul %%st(1), %%st\n fmuls 0x5c53f0\n"
        "movl $0x59bee0, %%eax\n call *%%eax\n fstp %%st(0)"
        : "=a"(allowance) : "m"(range) : "ecx", "edx", "cc", "memory", "st", "st(1)");
    return allowance;
}

static int memory_match(const u8* brain, u8* frame)
    __asm__("mnm_memory_match") __attribute__((used));
static int memory_match(const u8* brain, u8* frame) {
    const u32 slots = get((void*)0x6df180);
    if (!enabled || slots > MEMORY_SLOTS || !owner_task_float_mode()) {
        ++memory_forwarded;
        return 0;
    }
    const u8* record = (const u8*)get(brain + MEMORY_CURSOR);
    const u8* snapshot = record + MEMORY_SNAPSHOT;
    const u32 owner = get(brain + MEMORY_OWNER);
    const u32 type = get(snapshot + 0xa8);
    const u32 actor_owner = get(snapshot + 0x174);
    const MemoryNextActor next = (MemoryNextActor)0x52a670;
    const MemoryDistance distance = (MemoryDistance)0x40a710;
    u8* pool = (u8*)0x6def58;
    int nearest = 2147483647;
    const u8* found = 0;
    put(pool + 8, 0);
    put(pool + 12, get(pool));
    for (const u8* actor = next(pool); actor; actor = next(pool)) {
        if (owner >= MEMORY_OWNERS || brain[MEMORY_MATCHED + get(actor)] ||
            !get(actor + 0x24 + owner * 4) || get(actor + 0x174) != actor_owner ||
            get(actor + 0xa8) != type)
            continue;
        const int allowance = memory_allowance(brain, record, type);
        const int squared = distance(get(snapshot + 0x14), get(snapshot + 0x18), get(snapshot + 0x1c),
            get(actor + 0x14), get(actor + 0x18), get(actor + 0x1c));
        if (squared <= allowance && squared < nearest) {
            nearest = squared;
            found = actor;
        }
    }
    put(frame + 0x1c, (u32)nearest);
    if (found) {
        put(frame + 0x34, (u32)found);
        put(frame + 0x38, (u32)(brain + MEMORY_MATCHED + get(found)));
        ++memory_matches;
    }
    ++memory_scans;
    return 1;
}

static void __attribute__((naked)) memory_match_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n pushl %eax\n pushl %esi\n"
        "call mnm_memory_match\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n xorl %edi, %edi\n jmp *mnm_memory_match_refresh\n"
        "1: popal\n popfl\n movl 0x6def58, %eax\n jmp *mnm_memory_match_resume");
}

static int memory_age(u8* brain, u8* row) __asm__("mnm_memory_age") __attribute__((used));
static int memory_age(u8* brain, u8* row) {
    if (!enabled) {
        ++memory_forwarded;
        return 0;
    }
    u8* cursor = brain + MEMORY_CURSOR;
    const u32 record = get(cursor);
    const u32 age = get(brain + MEMORY_TICK) - get((const u8*)record + MEMORY_SEEN);
    ((MemoryNext)0x42d0a0)(cursor);
    if ((int)age > 1024) {
        u32 erased;
        ((MemoryErase)0x42a6e0)(row, &erased, record);
        ++memory_expired;
    }
    return 1;
}

static void __attribute__((naked)) memory_age_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl 0x44(%esp)\n pushl %esi\n"
        "call mnm_memory_age\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n leal 0x11ff2(%esi), %edi\n jmp *mnm_memory_age_next\n"
        "1: popal\n popfl\n movl 0x11ff2(%esi), %eax\n jmp *mnm_memory_age_resume");
}

static const struct {
    u32 address, size;
    const u8* bytes;
    void (*entry)(void);
} creature_memory_sites[] = {
    {MEMORY_CACHE_SITE, sizeof(memory_cache_bytes), memory_cache_bytes, memory_cache_entry},
    {MEMORY_MARK_SITE, sizeof(memory_mark_bytes), memory_mark_bytes, memory_mark_entry},
    {MEMORY_SIGHT_SITE, sizeof(memory_sight_bytes), memory_sight_bytes, memory_sight_entry},
    {MEMORY_MATCH_SITE, sizeof(memory_match_bytes), memory_match_bytes, memory_match_entry},
    {MEMORY_AGE_SITE, sizeof(memory_age_bytes), memory_age_bytes, memory_age_entry},
};
enum { CREATURE_MEMORY_SITES = sizeof(creature_memory_sites) / sizeof(*creature_memory_sites) };

static void creature_memory_configure(void) {
    char active[2];
    creature_memory_enabled = 0;
    creature_memory_result_path[0] = 0;
    if (selection_only || GetEnvironmentVariableA("MNM_CREATURE_MEMORY_ACTIVE", active, 2) != 1 ||
        active[0] != '1')
        return;
    for (u32 i = 0; i < CREATURE_MEMORY_SITES; ++i)
        if (!same(creature_memory_sites[i].address, creature_memory_sites[i].bytes, creature_memory_sites[i].size))
            return;
    const u32 length = GetEnvironmentVariableA("MNM_CREATURE_MEMORY_RESULT",
        creature_memory_result_path, sizeof(creature_memory_result_path));
    if (length >= sizeof(creature_memory_result_path))
        creature_memory_result_path[0] = 0;
    creature_memory_enabled = 1;
}

static void creature_memory_close(void) {
    if (!creature_memory_enabled || !creature_memory_result_path[0])
        return;
    HANDLE file = CreateFileA(creature_memory_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u32 result[] = {0x414d4e4d, 0x31304d54, /* MNMATM01 */
        memory_invalidations, memory_destroyed, memory_mark_sweeps, memory_marked,
        memory_sightings, memory_scans, memory_matches, memory_expired, memory_forwarded};
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
