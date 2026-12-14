#include "rts-controls-freestanding32.h"
#include "hostile-original-image.h"
#include <stdarg.h>

typedef unsigned u32;
typedef unsigned char u8;
typedef void* HANDLE;
#define THIS __attribute__((thiscall))
#define WIN __attribute__((stdcall))
static int selection_only, world_ready;
static u32 last_error;
static u32 GetLastError(void) { return last_error; }
static void SetLastError(u32 error) { last_error = error; }
static int world(void) { last_error = 13; return world_ready; }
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
static void copy(void* out, const void* in, u32 n) { memcpy(out, in, n); }
extern u32 GetEnvironmentVariableA(const char*, char*, u32);
extern HANDLE CreateFileA(const char*, u32, u32, void*, u32, u32, HANDLE);
extern int WriteFile(HANDLE, const void*, u32, u32*, void*);
extern int CloseHandle(HANDLE);
#include "../runtime/rts-controls/owner_task_hook.h"
#include "../runtime/rts-controls/hostile_candidate_hook.h"
#include "../runtime/rts-controls/hostile_preparation.h"
#include "../runtime/rts-controls/hostile_target_probes.h"
#include "../runtime/rts-controls/hostile_memory_grouping.h"
enum { MEMORY_MARKED = 0x14, MEMORY_OWNERS = 8 };
#include "../runtime/rts-controls/task_target_refresh.h"
#include "../runtime/rts-controls/kind13_candidate.h"

enum { EXAMPLES = 384, SLICES = 20, REGION_BYTES = 660, REGIONS = 16,
       SOURCE_BYTES = 0x8d, ACTOR_BYTES = 0xe4b, EFFECT_BYTES = 0x7e };
static struct Fixture {
    u8 task[0x1b4], previous[0x180], source[SOURCE_BYTES], leaves[2][SOURCE_BYTES];
    u8 actors[3][ACTOR_BYTES], config[3][0x5c9], effects[4][EFFECT_BYTES];
    u8 regions[REGIONS][REGION_BYTES];
    u32 links[2], assignments[3], draw[252], used, allocations, releases, events;
    u32 inference, prefixes, selected, target_desc[7], error;
    struct { u32 at, size, origin; } alloc[512];
    u32 arena[32768];
} fixture;
static struct Slice {
    u32 answer, budget[3], score, cursor[6], hot[8], state[6], descriptor[7], digest, random;
    unsigned short status, control;
} original[SLICES], native[SLICES];

static u32 digest(const void* input, u32 size, u32 hash) {
    const u8* p = input;
    for (u32 i = 0; i < size; ++i)
        hash = (hash ^ p[i]) * 16777619u;
    return hash;
}
static void observe(u32 id, u32 a, u32 b) {
    const u32 data[] = {id, a, b};
    fixture.events = digest(data, sizeof(data), fixture.events);
}
static void* allocate(u32 bytes) {
    const u32 words = (bytes + 3) / 4;
    assert(words && fixture.used + words <= sizeof(fixture.arena) / 4);
    assert(fixture.allocations < sizeof(fixture.alloc) / sizeof(*fixture.alloc));
    const u32 j = fixture.allocations++;
    void* result = fixture.arena + fixture.used;
    fixture.alloc[j].at = fixture.used * 4;
    fixture.alloc[j].size = words * 4;
    fixture.alloc[j].origin = (u32)__builtin_return_address(0);
    fixture.used += words;
    return result;
}
static void release(void* p) {
    if (p) {
        assert((u32)p >= (u32)fixture.arena && (u32)p < (u32)(fixture.arena + fixture.used));
        ++fixture.releases;
    }
}
static int THIS maximum_health(const u8* actor) {
    observe(1, get(actor), 0);
    return 100;
}
static const u8* THIS active_task(const u8* actor, int family) {
    assert(!family && get(actor) < 3);
    observe(2, get(actor), family);
    return (const u8*)fixture.assignments[get(actor)];
}
static int THIS risk(const u8* actor, const u8* region, int style) {
    observe(3, get(actor), get(region + 4));
    assert(!style);
    return region[644];
}
static float THIS influence(const u8* actor, u32 region) {
    observe(4, get(actor), region);
    return .125f;
}
static void prefix(u8* source, void* context, int lifetime, u8* vector, int count, ...) {
    assert(source == (u8*)get(fixture.task + HOSTILE_SOURCE) && context == fixture.regions);
    assert(lifetime == (int)get(fixture.task + KIND13_LIFETIME) && count == 67);
    ++fixture.prefixes;
    put(vector + 8, get(vector + 4));
    va_list args;
    va_start(args, count);
    for (int i = 0; i < count; ++i) {
        const int value = va_arg(args, int);
        observe(5, i, (u32)value);
        ((HostileAppend)0x43de50)(vector, (void*)get(vector + 8), 1, &value);
    }
    va_end(args);
}
static u8 THIS region_feature(const u8* region, u32 kind, u32 first, u32 second,
                              u32 a, u32 b, u32 c, u32 d) {
    assert(region == fixture.regions[get(fixture.task + KIND13_REGION)]);
    assert(kind == 5 && !a && !b && !c && !d);
    /* The engine helper ignores its stack descriptor. The middle two
     * words come from an indeterminate origin path record. */
    (void)first;
    (void)second;
    const u32 descriptor[] = {kind, 0, 0, a, b, c, d};
    memcpy(fixture.target_desc, descriptor, sizeof(descriptor));
    observe(6, get(region + 4), kind);
    return get(region + 4) & 1;
}
static void THIS infer(void* model, u32 kind, const u8* features, int count, float* output) {
    assert(model == (void*)0x6c3898 && kind == 13 && count == 3);
    assert(get(features + 8) - get(features + 4) == 73 * 4);
    assert(get(fixture.task + KIND13_TARGET) == get(fixture.task + KIND13_EFFECT));
    ++fixture.inference;
    observe(7, digest((const void*)get(features + 4), 73 * 4, 12), kind);
    output[0] = .5f;
    output[1] = .25f;
    output[2] = .125f;
}
static float THIS score(u8* task, const float* values) {
    assert(task == fixture.task);
    observe(8, get(values), get(values + 2));
    return values[0] - values[2];
}
static void THIS weight(u8* task, u32 kind, float* value, u32 owner) {
    assert(task == fixture.task && kind == 13 && owner == get(task + HOSTILE_OWNER));
    observe(9, get(value), owner);
    *value *= .5f;
}
static void patch(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
}
static void fs_setup(void) {
    static u32 thread[1024];
    struct { u32 entry, base, limit, flags; } descriptor = {~0u,(u32)thread,0xfffff,0x51};
    int rc;
    __asm__ volatile("int $0x80" : "=a"(rc) : "0"(243), "b"(&descriptor) : "memory");
    assert(!rc);
    const unsigned short selector = (unsigned short)((descriptor.entry << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
}
static void initialize(u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    for (u32 address = 0x5faf3c; address <= 0x5faf48; address += 4)
        put((void*)address, 0);
    ((void (THIS *)(u8*))0x41b010)(fixture.task + KIND13_RESET);
    fixture.task[0x101] = fixture.task[0x102] = fixture.task[0x111] = fixture.task[0x112] = 0;
    fixture.task[0x121] = fixture.task[0x131] = 0;
    const u32 mode = n % 16, owner = n / 16 % 8;
    const int group = n & 0x10;
    const u32 region_count = 4 + n % (REGIONS - 3);
    put((void*)0x5d854c, 3);
    put((void*)0x6e1f64, mode == 13);
    put((void*)0x6a4910, 0);
    put((void*)0x6def58, (u32)fixture.actors);
    put((void*)0x6def5c, 3);
    put((void*)0x6df180, 3);
    put((void*)0x6eaf08, (u32)fixture.regions);
    put((void*)0x6eaf0c, region_count);
    put((void*)0x6b1248, (u32)fixture.effects);
    put((void*)0x6b1260, 4);
    memset((void*)0x6def60, 0, 16);
    memset((void*)0x6b1258, 0, 8);
    put((void*)0x6c5494, 32);
    put((void*)0x6c5498, 32);
    put((void*)0x6c549c, 8);
    put((void*)0x5e1780, 8);
    put((void*)0x6c5c84, 0);
    for (u32 i = 0; i < region_count; ++i) {
        u8* region = fixture.regions[i];
        put(region + 4, i);
        put(region + 8, n % 32);
        put(region + 12, 2 + i % 3);
        put(region + 524, 1);
        region[644] = (i * 7 + n) % 20;
        if (i + 2 < region_count) {
            u8* edge = region + 16;
            put(edge, 4 + (i * 13 + n) % 60);
            put(edge + 4, i + 1);
            memset(edge + 8, 8, 20);
        }
    }
    for (u32 i = 0; i < 3; ++i) {
        u8* actor = fixture.actors[i];
        put(actor, i);
        put(actor + 4, 1);
        put(actor + 8, i ? 15 : 2);
        put(actor + 12, 2);
        put(actor + 16, 2);
        put(actor + 0xe4, mode == 9 ? 100 : 40 + n % 50);
        put(actor + 0xf8, 1);
        put(actor + 0x7c, mode == 10);
        put(actor + 0xa8, 17 + i);
        put(actor + 0xac, (u32)fixture.config[i]);
        put(actor + 0x174, owner);
        put(actor + KIND13_ACTOR_REGION, mode == 7 ? ~0u : 0);
        put(actor + 0x678, n + i);
        put(fixture.config[i], mode == 8 ? 24 : 1);
        put(fixture.config[i] + 8, 1);
        put(fixture.config[i] + 12, 1);
        put(fixture.config[i] + 0x44, 3);
        put(fixture.config[i] + 0x589, 24);
        u8* data = (u8*)(0x6a5f80 + (17 + i) * 0x5c9);
        put(data, 1);
        data[0x580] = mode == 14 ? 0 : mode == 9 || mode == 8 ? 2 : 4;
    }
    for (u32 i = 0; i < 4; ++i) {
        u8* effect = fixture.effects[i];
        put(effect + 4, mode != 11 && i != 3);
        put(effect + 8, i == 2 ? 34 : 2 + i * 13);
        put(effect + 12, 2);
        put(effect + 16, 2);
        put(effect + 0x2a, i == 2 ? 7 : i == 1 ? 6 : 0);
        put(effect + KIND13_EFFECT_REGION, mode == 6 ? ~0u :
            mode == 5 ? region_count - 1 : (n + i) % (region_count - 1));
    }
    memset(fixture.source + 0x41, 1, 8);
    put(fixture.source + 0x89, 3);
    if (group) {
        for (u32 i = 0; i < 2; ++i) {
            u8* leaf = fixture.leaves[i];
            put(leaf + GROUP_ACTOR, (u32)fixture.actors[i]);
            put(leaf + 0x89, 3);
            memset(leaf + 0x41, 1, 8);
            fixture.links[i] = (u32)leaf;
        }
        put(fixture.source + GROUP_BEGIN, (u32)fixture.links);
        put(fixture.source + GROUP_END, (u32)(fixture.links + 2));
        put(fixture.source + GROUP_CAPACITY, (u32)(fixture.links + 2));
    } else {
        put(fixture.source + GROUP_ACTOR, (u32)fixture.actors[0]);
    }
    put(fixture.previous + HOSTILE_KIND, 13);
    put(fixture.previous + 0x177, (u32)fixture.effects[0]);
    if (mode == 3 || mode == 4)
        fixture.assignments[2] = (u32)fixture.previous;
    if (mode == 4)
        fixture.assignments[0] = (u32)fixture.previous;
    put(fixture.task + HOSTILE_KIND, 13);
    put(fixture.task + HOSTILE_SOURCE, (u32)fixture.source);
    put(fixture.task + HOSTILE_OWNER, owner);
    fixture.task[KIND13_ELIGIBLE] = mode != 12;
    fixture.task[KIND13_WIZARD_GROUP] = mode == 8;
    fixture.task[KIND13_FRESH] = 1;
    put(fixture.task + KIND13_DEADLINE, mode == 2 ? 5 : 60);
    put(fixture.task + KIND13_PREFIX_CONTEXT, (u32)fixture.regions);
    put(fixture.task + KIND13_SOURCE_CURSOR, ((TaskSourceBegin)0x407920)(fixture.source));
    fixture.draw[1] = 103;
    u32 seed = n + 19;
    for (u32 i = 2; i < 252; ++i) {
        seed = seed * 1664525u + 1013904223u;
        fixture.draw[i] = seed;
    }
    memcpy((void*)0x6a29d8, fixture.draw, sizeof(fixture.draw));
}
static u32 snapshot(void) {
    u32 value = digest(&fixture, (u8*)fixture.alloc - (u8*)&fixture, 2166136261u);
    for (u32 i = 0; i < fixture.allocations; ++i) {
        const u8* p = (const u8*)fixture.arena + fixture.alloc[i].at;
        const u32 size = fixture.alloc[i].size, origin = fixture.alloc[i].origin;
        value = digest(&size, 4, value);
        if (origin == 0x43e958 && size == 56) {
            value = digest(p, 28, value);
            value = digest(p + 36, 20, value);
        } else if (origin == 0x43e3d6) {
            assert(!(size % 32));
            for (u32 j = 0; j < size; j += 32) {
                value = digest(p+j, 8, value);
                value = digest(p+j+16, 16, value);
            }
        } else {
            value = digest(p, size, value);
        }
    }
    return value;
}
static void run(u32 n, struct Slice* trace) {
    initialize(n);
    const unsigned short control = n % 16 == 15 ? 0x037f : 0x027f;
    world_ready = n % 17 != 12;
    last_error = 42;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    for (u32 i = 0; i < SLICES; ++i) {
        struct Slice* t = trace + i;
        memset(t, 0, sizeof(*t));
        t->budget[0] = 60;
        t->budget[1] = 0xa5a5a5a5u;
        t->budget[2] = i ? 1 + (n + i) % 8 : 0;
        float value = -1.f;
        t->answer = ((HostileNext)get((const void*)KIND13_CANDIDATE_SLOT))(
            fixture.task, &value, (u8*)t->budget, i + 1) & 255;
        __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(t->status), "=m"(t->control));
        t->status &= 0x38ff;
        assert(t->control == control && last_error == 42);
        t->score = get(&value);
        memcpy(t->cursor, (const void*)0x6def60, 16);
        memcpy(t->cursor + 4, (const void*)0x6b1258, 8);
        for (u32 j = 0; j < 8; ++j)
            t->hot[j] = get(fixture.task + 0x194 + j * 4);
        t->state[0] = digest(fixture.task, sizeof(fixture.task), 3);
        t->state[1] = digest(fixture.source, sizeof(fixture.source), 3);
        t->state[2] = digest(fixture.leaves, sizeof(fixture.leaves), 3);
        t->state[3] = fixture.events;
        t->state[4] = fixture.allocations;
        t->state[5] = fixture.releases;
        memcpy(t->descriptor, fixture.target_desc, sizeof(t->descriptor));
        t->digest = snapshot();
        t->random = digest((const void*)0x6a29d8, sizeof(fixture.draw), 4);
    }
}
int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    fs_setup();
    assert(same(KIND13_CANDIDATE_SLOT, kind13_candidate_slot_bytes, 4));
    assert(same(KIND13_SEARCH_EXIT, kind13_search_exit_bytes, sizeof(kind13_search_exit_bytes)));
    assert(same(kind13_search_begin, kind13_search_bytes, sizeof(kind13_search_bytes)));
    patch(0x597850, &allocate);
    patch(0x597870, &release);
    patch(0x5075f0, &maximum_health);
    patch(0x522770, &active_task);
    patch(0x523070, &risk);
    patch(0x52a0f0, &influence);
    patch(0x40b420, &prefix);
    patch(0x415550, &region_feature);
    patch(0x4766b0, &infer);
    patch(0x414ff0, &score);
    patch(0x40edb0, &weight);
    u32 completed = 0;
    for (u32 n = 0; n < EXAMPLES; ++n) {
        copy((void*)KIND13_SEARCH_EXIT, kind13_search_exit_bytes, sizeof(kind13_search_exit_bytes));
        put((void*)KIND13_CANDIDATE_SLOT, KIND13_CANDIDATE_ORIGINAL);
        run(n, original);
        patch(KIND13_SEARCH_EXIT, &kind13_candidate_search_exit);
        put((void*)KIND13_CANDIDATE_SLOT, (u32)&kind13_candidate_entry);
        run(n, native);
        for (u32 i = 0; i < SLICES; ++i) {
            if (memcmp(original+i, native+i, sizeof(*original))) {
                printf("example %u ", n);
                printf("slice %u\n", i);
                const u32* a = (const u32*)(original+i);
                const u32* b = (const u32*)(native+i);
                for (u32 j = 0; j < sizeof(*original) / 4; ++j) {
                    if (a[j] == b[j])
                        continue;
                    printf("word %u ", j);
                    printf("original %u ", a[j]);
                    printf("native %u\n", b[j]);
                }
                assert(0);
            }
            completed += original[i].answer != 0;
        }
    }
    for (u32 i = 0; i < KIND13_COUNTS; ++i)
        assert(kind13_candidate_counts[i]);
    printf("{\"cases\":%u,", EXAMPLES);
    printf("\"calls\":%u,", EXAMPLES * SLICES);
    printf("\"completed\":%u,", completed);
    printf("\"native\":%u,", kind13_candidate_counts[KIND13_CALLS]);
    printf("\"forwarded\":%u,", kind13_candidate_counts[KIND13_FORWARDED]);
    printf("\"targets\":%u,", kind13_candidate_counts[KIND13_TARGETS]);
    printf("\"probes\":%u,", kind13_candidate_counts[KIND13_PROBES]);
    printf("\"yields\":%u,", kind13_candidate_counts[KIND13_YIELDS]);
    printf("\"candidates\":%u,", kind13_candidate_counts[KIND13_CANDIDATES]);
    printf("\"misses\":%u}\n", kind13_candidate_counts[KIND13_MISSES]);
    return 0;
}
