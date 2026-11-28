#include "rts-controls-freestanding32.h"
#include "hostile-original-image.h"

typedef unsigned u32;
typedef unsigned char u8;
typedef void* HANDLE;
#define THIS __attribute__((thiscall))
#define WIN __attribute__((stdcall))
static u32 enabled;
static int selection_only;
static u32 last_error;
static u32 GetLastError(void) { return last_error; }
static void SetLastError(u32 error) { last_error = error; }
static int world(void) { return 1; }
static int readable(const void* p, u32 size) { return p && size; }
static int same(u32 p, const u8* bytes, u32 size) {
    return !memcmp((const void*)p, bytes, size);
}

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

static void copy(void* destination, const void* source, u32 n) {
    memcpy(destination, source, n);
}

extern u32 GetEnvironmentVariableA(const char*, char*, u32);
extern HANDLE CreateFileA(const char*, u32, u32, void*, u32, u32, HANDLE);
extern int WriteFile(HANDLE, const void*, u32, u32*, void*);
extern int CloseHandle(HANDLE);
#include "../runtime/rts-controls/owner_task_hook.h"
#include "../runtime/rts-controls/creature_memory.h"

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

enum { EXAMPLES = 192, ACTORS = 6, ACTOR_BYTES = 0xe4b, NODE_BYTES = 0xe68,
       BLOCKS = 160, STEPS = 11, CALLS = 1 + STEPS * 2 };
typedef void (THIS *Update)(u8*, u32);
typedef void (THIS *ClearTree)(u8*);

static struct Fixture {
    u8 brain[0x12100], actors[ACTORS][ACTOR_BYTES], heads[MEMORY_OWNERS][NODE_BYTES], nil[NODE_BYTES];
    u8 arena[BLOCKS][NODE_BYTES];
    u32 cache[MEMORY_OWNERS][2][5], sizes[BLOCKS], live[BLOCKS];
    u32 step_digest[CALLS], used, heap_events, heap_digest;
} fixture, expected;

static u32 hash_bytes(u32 hash, const void* data, u32 size) {
    const u8* bytes = data;
    for (u32 i = 0; i < size; ++i)
        hash = (hash ^ bytes[i]) * 16777619;
    return hash;
}

static void heap_event(u32 allocation, u32 index, u32 size) {
    const u32 row[] = {allocation, index, size};
    fixture.heap_digest = hash_bytes(fixture.heap_digest, row, sizeof(row));
    ++fixture.heap_events;
}

static void* allocate(u32 bytes) {
    assert(bytes && bytes <= NODE_BYTES);
    assert(fixture.used < BLOCKS);
    const u32 index = fixture.used++;
    fixture.sizes[index] = bytes;
    fixture.live[index] = 1;
    memset(fixture.arena[index], 0xa5, NODE_BYTES);
    heap_event(1, index, bytes);
    return fixture.arena[index];
}

static void release(void* object) {
    if (!object) {
        heap_event(0, ~0u, 0);
        return;
    }
    const u32 offset = (u32)object - (u32)fixture.arena;
    assert(offset % NODE_BYTES == 0 && offset / NODE_BYTES < fixture.used);
    const u32 index = offset / NODE_BYTES;
    assert(fixture.live[index]);
    fixture.live[index] = 0;
    heap_event(0, index, fixture.sizes[index]);
}

static int out_of_memory(u32 bytes) {
    (void)bytes;
    assert(0);
    return 0;
}

static void patch(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
}

static void patch_sites(u32 stages) {
    for (u32 i = 0; i < CREATURE_MEMORY_SITES; ++i) {
        const u32 address = creature_memory_sites[i].address, size = creature_memory_sites[i].size;
        copy((void*)address, creature_memory_sites[i].bytes, size);
        if (i < stages) {
            patch(address, creature_memory_sites[i].entry);
            for (u32 j = 5; j < size; ++j)
                *(u8*)(address + j) = 0x90;
        }
    }
}

static u8* source(u8* parent, u8* actor, u32 rotation) {
    u8* group = allocate(0x8d);
    memset(group, 0, 0x8d);
    put(group + 0x35, (u32)actor);
    put(group + 0x39, (u32)parent);
    put(group + 0x3d, rotation);
    memset(group + 0x41, 1, 8);
    put(group + 0x89, 3);
    return group;
}

static void cache_groups(u8* row, u32 owner, u32 number) {
    for (u32 bank = 0; bank < 2; ++bank) {
        u32* slots = fixture.cache[owner][bank];
        u8* header = row + 0x10 + bank * 0x10;
        const u32 mode = (number + 3 * owner + bank) % 5;
        if (!mode)
            continue;
        put(header + 4, (u32)slots);
        put(header + 12, (u32)(slots + 5));
        slots[4] = 0x89abcdef;
        if (mode == 1) {
            put(header + 8, (u32)slots);
            continue;
        }
        u8* root = source(0, mode == 2 ? fixture.actors[0] : 0, number % 8);
        slots[0] = (u32)root;
        slots[1] = 0;
        put(header + 8, (u32)(slots + 2));
        if (mode != 2) {
            u8* child = source(root, fixture.actors[1], number % 8);
            u32* vector = allocate(4);
            *vector = (u32)child;
            put(root + 0x29, (u32)vector);
            put(root + 0x2d, (u32)(vector + 1));
            put(root + 0x31, (u32)(vector + 1));
            slots[2] = (u32)child;
            put(header + 8, (u32)(slots + 3));
        }
    }
}

static void initialize(u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    fixture.heap_digest = 2166136261u;
    fixture.brain[0x11fed] = 1;
    put(fixture.brain + MEMORY_OWNER, ~0u);
    put(fixture.nil + 0xe64, 1);
    put((void*)0x5faf4c, (u32)fixture.nil);
    put((void*)0x6def58, (u32)fixture.actors);
    put((void*)0x6def5c, ACTORS);
    put((void*)0x6df180, ACTORS);
    for (u32 i = 8; i < 24; i += 4)
        put((u8*)0x6def58 + i, 0);
    put((void*)0x6c5494, 32);
    put((void*)0x6c5498, 32);
    put((void*)0x6c549c, 8);
    put((void*)0x5d854c, 2);
    for (u32 type = 17; type <= 19; ++type) {
        u8* config = (u8*)(0x6a5f80 + type * 0x5c9);
        put(config, 1);
        put(config + 0x589, 6 + n % 11);
    }
    for (u32 owner = 0; owner < MEMORY_OWNERS; ++owner) {
        u8* player = (u8*)(0x643a80 + 340 * owner);
        put(player, owner < n % 4 + 1);
        memset(player + 0x18, 0, 8);
        player[0x18 + owner] = 1;
        u8* head = fixture.heads[owner];
        u8* row = fixture.brain + MEMORY_ROWS + owner * MEMORY_ROW_BYTES;
        put(head, (u32)head);
        put(head + 4, (u32)fixture.nil);
        put(head + 8, (u32)head);
        put(row + 4, (u32)head);
        cache_groups(row, owner, n);
    }
}

static void update_actors(u32 n, u32 step) {
    for (u32 i = 0; i < ACTORS; ++i) {
        u8* actor = fixture.actors[i];
        const u32 owner = (i % 3 == 2) ? 2 : 1;
        const u32 type = 17 + (i / 3);
        /* Two same-type slots converge near a wrapped seam before separating. */
        const u32 x = (step == 3 ? 1 : (n + 1009 + 8*i + 4*step) % 1024);
        const u32 y = 160 + (i & 1) * (step == 3 ? 0 : 12);
        put(actor, i);
        put(actor + 4, step != 9 || i < 2);
        put(actor + 8, x / 32);
        put(actor + 12, y / 32);
        put(actor + 16, 2);
        put(actor + 0x14, x);
        put(actor + 0x18, y);
        put(actor + 0x1c, (i % 3) + 256);
        put(actor + 0xa8, type);
        put(actor + 0xac, 0x6a5f80 + type * 0x5c9);
        put(actor + 0x174, owner);
        put(actor + 0xe4, ((step == 2 || step == 4) && i == 1) ? 0 : 97 + i);
        put(actor + 0xb63, 24);
        put(actor + 0xde7, ~0u);
        for (u32 viewer = 0; viewer < MEMORY_OWNERS; ++viewer)
            put(actor + 0x24 + 4*viewer, (step < 4 || step >= 8) && (step + n + i + viewer) % 6);
    }
    /* Present alliance suppresses new sightings but permits existing matches. */
    *(u8*)(0x643a80 + 0x19) = step == 2 || step == 3;
}

static void call_update(u32 mode, u32 call) {
    ((Update)0x4181d0)(fixture.brain, mode);
    unsigned short status;
    __asm__ volatile("fnstsw %0" : "=am"(status));
    assert(get((void*)0x5d854c) == 2);
    const u32 extras[] = {get((void*)0x6def60), get((void*)0x6def64), get((void*)0x6def68),
                         get((void*)0x6def6c), status & 0x38ff, fixture.heap_digest};
    u32 hash = hash_bytes(2166136261u, fixture.brain, sizeof(fixture.brain));
    for (u32 block = 0; block < fixture.used; ++block)
        if (fixture.live[block])
            hash = hash_bytes(hash, fixture.arena[block], fixture.sizes[block]);
    fixture.step_digest[call] = hash_bytes(hash, extras, sizeof(extras));
}

static void run(u32 n) {
    initialize(n);
    enabled = n % 16 != 15;
    const unsigned short control = n % 16 == 14 ? 0x037f : 0x027f;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    last_error = 77;
    call_update(0, 0);
    for (u32 owner = 0; owner < MEMORY_OWNERS; ++owner) {
        const u8* row = fixture.brain + MEMORY_ROWS + owner * MEMORY_ROW_BYTES;
        for (u32 bank = 0; bank < 2; ++bank) {
            const u8* vector = row + 0x10 + bank * 0x10;
            assert(get(vector + 4) == get(vector + 8));
            if (get(vector + 4)) {
                assert(get(vector + 12) == get(vector + 4) + 20);
                assert(fixture.cache[owner][bank][4] == 0x89abcdef);
            }
        }
    }
    for (u32 i = 0; i < fixture.used; ++i)
        assert(!fixture.live[i]);

    const u32 clock[] = {0, 2, 4, 6, 100, 1029, 1030, 1031, 1040, 1042, 2100};
    for (u32 i = 0; i < STEPS; ++i) {
        put(fixture.brain + MEMORY_TICK, clock[i] + (n & 1 ? 0xfffffff0u : 40));
        update_actors(n, i);
        call_update(1, 1 + i * 2);
        call_update(2, 2 + i * 2);
    }
    assert(last_error == 77);
    for (u32 owner = 0; owner < MEMORY_OWNERS; ++owner)
        ((ClearTree)0x42f2e0)(fixture.brain + MEMORY_ROWS + owner * MEMORY_ROW_BYTES);
    for (u32 i = 0; i < fixture.used; ++i)
        assert(!fixture.live[i]);
}

int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    attach_exception_segment();
    for (u32 i = 0; i < CREATURE_MEMORY_SITES; ++i)
        assert(same(creature_memory_sites[i].address, creature_memory_sites[i].bytes, creature_memory_sites[i].size));
    patch(0x597850, &allocate);
    patch(0x597870, &release);
    patch(0x5979b0, &out_of_memory);
    for (u32 example = 0; example < EXAMPLES; ++example) {
        patch_sites(0);
        run(example);
        memcpy(&expected, &fixture, sizeof(fixture));
        for (u32 stages = 1; stages <= CREATURE_MEMORY_SITES; stages += CREATURE_MEMORY_SITES - 1) {
            patch_sites(stages);
            run(example);
            if (!memcmp(&expected, &fixture, sizeof(fixture)))
                continue;
            printf("case %u\n", example);
            printf("sites %u\n", stages);
            for (u32 i = 0; i < CALLS; ++i)
                if (expected.step_digest[i] != fixture.step_digest[i]) {
                    printf("first differing update %u\n", i);
                    break;
                }
            for (u32 i = 0; i < sizeof(fixture); ++i)
                if (((const u8*)&expected)[i] != ((const u8*)&fixture)[i]) {
                    printf("first differing byte %u\n", i);
                    break;
                }
            assert(0);
        }
    }
    assert(memory_destroyed && memory_marked && memory_sightings && memory_matches && memory_expired && memory_forwarded);
    printf("{\"episodes\":%u,", EXAMPLES);
    printf("\"calls_per_arm\":%u,", EXAMPLES * CALLS);
    printf("\"invalidations\":%u,", memory_invalidations);
    printf("\"destroyed\":%u,", memory_destroyed);
    printf("\"mark_sweeps\":%u,", memory_mark_sweeps);
    printf("\"marked\":%u,", memory_marked);
    printf("\"sightings\":%u,", memory_sightings);
    printf("\"scans\":%u,", memory_scans);
    printf("\"matches\":%u,", memory_matches);
    printf("\"expired\":%u,", memory_expired);
    printf("\"forwarded\":%u}\n", memory_forwarded);
    return 0;
}
