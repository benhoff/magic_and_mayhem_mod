#include "rts-controls-freestanding32.h"
#include "hostile-original-image.h"

typedef unsigned u32;
typedef unsigned char u8;
#define THIS __attribute__((thiscall))

static u32 get(const void* value) {
    const u8* p = value;
    return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static void put(void* value, u32 n) {
    u8* p = value;
    p[0] = n;
    p[1] = n >> 8;
    p[2] = n >> 16;
    p[3] = n >> 24;
}

static u32 last_error;
static u32 GetLastError(void) { return last_error; }
static void SetLastError(u32 error) { last_error = error; }
static int readable(const void* p, u32 size) { return p && size; }
#include "../runtime/rts-controls/hostile_candidate.h"

enum { ACTORS = FEATURE_TARGET_LIMIT + 1 };
static struct Fixture {
    u8 pool[ACTORS][FEATURE_ACTOR_SIZE], profiles[ACTORS][0x5c9], regions[ACTORS][660];
    u8 source[FEATURE_NODE_SIZE], target[FEATURE_NODE_SIZE], nested[FEATURE_NODE_SIZE];
    u8 leaves[FEATURE_TARGET_LIMIT][FEATURE_NODE_SIZE], vector[16];
    u32 children[FEATURE_TARGET_LIMIT], nested_children[FEATURE_TARGET_LIMIT];
    int output[128], allocated[12][256];
    u32 sizes[12], allocation_count, releases[12], release_count;
    u32 salt, spells[2048], spell_count;
} fixture, expected;

static void* allocate(u32 bytes) {
    const u32 i = fixture.allocation_count++;
    assert(i < 12 && bytes <= sizeof(fixture.allocated[i]));
    fixture.sizes[i] = bytes;
    return memset(fixture.allocated[i], 0xa5, bytes);
}

static void release(void* address) {
    if (!address)
        return;
    if (address == fixture.output) {
        fixture.releases[fixture.release_count++] = 1;
        return;
    }
    const u32 offset = (u32)address - (u32)fixture.allocated;
    assert(!(offset % sizeof(fixture.allocated[0])) &&
           offset / sizeof(fixture.allocated[0]) < fixture.allocation_count);
    fixture.releases[fixture.release_count++] = 2 + offset / sizeof(fixture.allocated[0]);
}

static u8 __attribute__((fastcall)) spell_wait(u8* source, const u8* leaf, u32 spell, int* wait) {
    assert(source == fixture.source && spell < 104);
    const u8* actor = (const u8*)get(leaf + FEATURE_ACTOR);
    const u32 slot = get(actor);
    assert(slot < ACTORS && fixture.spell_count < sizeof(fixture.spells) / sizeof(*fixture.spells));
    fixture.spells[fixture.spell_count++] = slot * 128 + spell;
    *wait = (int)(fixture.salt * 17 + spell + slot * 73) % 1100;
    return (fixture.salt + slot + spell) % 3 != 0;
}

static void attach_exception_segment(void) {
    static u32 thread[1024];
    struct { u32 index, base, limit, flags; } descriptor = {
        ~0u, (u32)thread, 0xfffff, 0x51,
    };
    int result;
    __asm__ volatile("int $0x80" : "=a"(result) : "0"(243), "b"(&descriptor) : "memory");
    assert(!result);
    const unsigned short selector = (unsigned short)((descriptor.index << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
}

static void patch(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
}

static void init_leaf(u8* leaf, u8* parent, u8* actor, u32 active, int occupied) {
    put(leaf + FEATURE_ACTOR, (u32)actor);
    put(leaf + FEATURE_PARENT, (u32)parent);
    put(leaf + FEATURE_ACTIVITY, active);
    memset(leaf + 0x41, !occupied, 8);
}

static void init_children(u8* parent, const u32* children, u32 count) {
    memset(parent + 0x41, 1, 8);
    put(parent + FEATURE_CHILDREN, (u32)children);
    put(parent + FEATURE_CHILDREN_END, (u32)(children + count));
    put(parent + FEATURE_CHILDREN_CAPACITY, (u32)(children + count));
}

static void initialise(u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    fixture.salt = n;
    const u32 enemies = 1 + n % FEATURE_TARGET_LIMIT;
    const u32 width = n % 16 == 1 ? 1025 : 27 + n % 7, height = 32;
    put((void*)0x6c5494, width);
    put((void*)0x6c5498, height);
    put((void*)0x6c549c, 25);
    put((void*)0x6def58, (u32)fixture.pool);
    put((void*)0x6def5c, ACTORS);
    put((void*)0x6df180, ACTORS);
    put((void*)0x6eaf08, (u32)fixture.regions);
    put((void*)0x6eaf0c, ACTORS);
    put((void*)0x5d854c, 3);
    put((void*)0x6c5c84, n % 3);
    put((void*)0x5e1908, 17);
    put((void*)0x5e1904, 9);
    for (u32 row = 0; row < 2; ++row) {
        put((void*)(0x6c5820 + row * 32), n % 5 == 0 ? 0x7fffffff : 23);
        put((void*)(0x6c5640 + row * 32), (n + row) % 2);
    }
    for (u32 owner = 0; owner < 2; ++owner)
        put((void*)(0x643a80 + owner * 340 + 0x10), ~0u);
    for (u32 category = 0; category < 18; ++category) {
        put((void*)(0x6b14f1 + 4 * category), category + 1);
        put((void*)(0x6b14f1 + 4 * category + 37 * 0x2d1), n % 100);
        put((void*)(0x6b14f1 + 4 * category + 103 * 0x2d1), 18 - category);
    }
    for (u32 i = 0; i <= enemies; ++i) {
        u8* actor = fixture.pool[i];
        u8* profile = fixture.profiles[i];
        u8* table = (u8*)(0x6a5f80 + (i + 1) * 0x5c9);
        put(actor, i);
        put(actor + 4, 1);
        put(actor + 8, (n + i * 13) % width);
        put(actor + 12, (n + i * 17) % height);
        put(actor + 16, (n + i * 7) % 25);
        put(actor + FEATURE_TYPE, i + 1);
        put(actor + FEATURE_PROFILE, (u32)profile);
        put(actor + FEATURE_OWNER, i != 0);
        put(actor + FEATURE_BLOCK, (n + i) % 4 == 0);
        put(actor + 0x84, n * 4 + i);
        put(actor + 0x88, (n + i * 9) % 100);
        put(actor + 0xe4, 100);
        put(actor + 0xe8, (n + i) % 7 * 400);
        put(actor + 0xf8, (n + i) % 3);
        put(actor + 0x104, (n + i) % 5);
        put(actor + 0x17c, 19);
        put(actor + 0x180, (n + i) % 21);
        put(actor + 0x190, n % 3);
        put(actor + 0x778, (n + i) % 2);
        put(actor + 0x8c1, (n + i) % 9 ? 173 + i : 0);
        put(actor + 0x77c, (n + i) % 5 == 0);
        put(actor + 0xde7, i);
        put(actor + 0xe2b, (n * (i + 1)) % 9300);
        put(profile, (n + i) % 5 ? 1 : (n % 2 ? 0 : 24 + i % 3));
        put(profile + 0x589, (n + i * 3) % 97);
        put(table, 1);
        put(table + 0x5a9, (n + i * 2) % 300);
        put(table + 0x5ad, (n + i * 5) % 100);
        put(table + 0x5c5, (n + i * 19) % 183);
        for (u32 j = 0; j < 6; ++j)
            put(actor + 0x90a + j * 4, n * 103 + i * 79 + j * 91 - 5000);
        fixture.regions[i][0x284] = (u8)(n + i * 27);
    }

    init_leaf(fixture.source, 0, fixture.pool[0], 3, n % 7 == 0);
    if (enemies == 1) {
        init_leaf(fixture.target, 0, fixture.pool[1], 3, 0);
    } else {
        for (u32 i = 0; i < enemies; ++i) {
            const int in_nested = i > 0 && n % 2 == 0;
            u8* parent = in_nested ? fixture.nested : fixture.target;
            init_leaf(fixture.leaves[i], parent, fixture.pool[i + 1], i && i % 7 == 0 ? 2 : 3,
                      (n + i) % 17 == 0);
            if (in_nested)
                fixture.nested_children[i - 1] = (u32)fixture.leaves[i];
            else
                fixture.children[i] = (u32)fixture.leaves[i];
        }
        if (n % 2 == 0) {
            fixture.children[1] = (u32)fixture.nested;
            put(fixture.nested + FEATURE_PARENT, (u32)fixture.target);
            init_children(fixture.nested, fixture.nested_children, enemies - 1);
            init_children(fixture.target, fixture.children, 2);
        } else {
            init_children(fixture.target, fixture.children, enemies);
        }
    }

    static const u32 capacities[] = {0, 1, 8, 42, 66, 67, 128};
    const u32 capacity = capacities[(n / 7) % 7];
    if (capacity) {
        memset(fixture.output, 0xa5, sizeof(fixture.output));
        put(fixture.vector + 4, (u32)fixture.output);
        put(fixture.vector + 8, (u32)(fixture.output + n % (capacity + 1)));
        put(fixture.vector + 12, (u32)(fixture.output + capacity));
    }
}

static unsigned short run(u32 n, int native) {
    const unsigned short control = 0x023f;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    last_error = 123;
    const int lifetime = n % 5 ? (int)(123 + n * 11) : (int)(n * 997 - 123457);
    if (native)
        hostile_candidate_prefix(fixture.source, fixture.target, lifetime, fixture.vector);
    else
        ((HostilePrefix)HOSTILE_PREFIX_ENTRY)(fixture.source, fixture.target, lifetime, fixture.vector,
                                            HOSTILE_PREFIX_COUNT, HOSTILE_FEATURE_IDS);
    assert(last_error == 123 && get(fixture.vector + 8) - get(fixture.vector + 4) == 4 * HOSTILE_PREFIX_COUNT);
    unsigned short status;
    __asm__ volatile("fnstsw %0" : "=m"(status));
    return status & 0x383f;
}

int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    attach_exception_segment();
    patch(0x597850, &allocate);
    patch(0x597870, &release);
    patch(0x40a950, &spell_wait);
    hostile_features_enabled = 1;

    u32 allocated = 0, spells = 0;
    for (u32 n = 0; n < 2048; ++n) {
        initialise(n);
        const unsigned short status = run(n, 0);
        memcpy(&expected, &fixture, sizeof(fixture));
        int values[HOSTILE_PREFIX_COUNT];
        memcpy(values, (void*)get(fixture.vector + 4), sizeof(values));

        initialise(n);
        const u32 applied = hostile_features_applied;
        assert(run(n, 1) == status);
        const int* actual = (const int*)get(fixture.vector + 4);
        for (u32 i = 0; i < HOSTILE_PREFIX_COUNT; ++i)
            if (actual[i] != values[i]) {
                printf("case %u ", n);
                printf("index %u ", i);
                printf("expected %u ", (u32)values[i]);
                printf("got %u\n", (u32)actual[i]);
                assert(0);
            }
        if (memcmp(&fixture, &expected, sizeof(fixture))) {
            u32 i = 0;
            while (((const u8*)&fixture)[i] == ((const u8*)&expected)[i])
                ++i;
            printf("case %u ", n);
            printf("different packed byte %u\n", i);
            assert(0);
        }
        if (hostile_features_applied != applied) {
            allocated += fixture.allocation_count != 0;
            spells += fixture.spell_count;
        }
    }
    assert(hostile_features_applied == 1920 && hostile_features_refused[FEATURE_MAP] == 128 &&
           !hostile_features_refused[FEATURE_SOURCE] && !hostile_features_refused[FEATURE_TARGET]);
    assert(allocated && spells);
    printf("{\"cases\":2048,\"features_per_case\":67,\"applied\":%u,", hostile_features_applied);
    printf("\"forwarded\":%u,", hostile_features_refused[FEATURE_MAP]);
    printf("\"with_vector_growth\":%u,", allocated);
    printf("\"native_spell_wait_calls\":%u}\n", spells);
    return 0;
}
