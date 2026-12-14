#ifdef MNM_SOURCE_WINE
#pragma code_seg(".text$z")
#include "original-pe32-image.h"
int _fltused;
API HANDLE WIN LoadLibraryA(const char*);
API int WIN FreeLibrary(HANDLE);
#define assert(v) original_require((v), 2 + (__LINE__ % 200))
__asm__(".section .text$a,\"xr\"\n.globl _original_reservation\n_original_reservation:\n.space 8388608\n");
void* memcpy(void* out, const void* in, unsigned n) { original_copy(out, in, n); return out; }
void* memset(void* out, int value, unsigned n) {
    for (unsigned i = 0; i < n; ++i)
        ((unsigned char*)out)[i] = value;
    return out;
}
int memcmp(const void* a, const void* b, unsigned n) {
    for (unsigned i = 0; i < n; ++i)
        if (((const unsigned char*)a)[i] != ((const unsigned char*)b)[i])
            return 1;
    return 0;
}
#else
#include "rts-controls-freestanding32.h"
#include "hostile-original-image.h"
typedef unsigned u32;
typedef unsigned char u8;
typedef void* HANDLE;
#define WIN __attribute__((stdcall))
static u32 last_error;
static int world_ready;
static u32 GetLastError(void) { return last_error; }
static void SetLastError(u32 error) { last_error = error; }
extern u32 GetEnvironmentVariableA(const char*, char*, u32);
extern HANDLE CreateFileA(const char*, u32, u32, void*, u32, u32, HANDLE);
extern int WriteFile(HANDLE, const void*, u32, u32*, void*);
extern int CloseHandle(HANDLE);
#endif

#define THIS __attribute__((thiscall))
static int selection_only;
static int world(void) {
#ifdef MNM_SOURCE_WINE
    return 1;
#else
    last_error = 7;
    return world_ready;
#endif
}
static int readable(const void* p, u32 size) { return p && size; }
static int same(u32 address, const u8* expected, u32 size) {
    return !memcmp((const void*)address, expected, size);
}
static u32 get(const void* value) {
    const u8* p = value;
    return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}
static void put(void* value, u32 n) {
    u8* p = value;
    for (unsigned i = 0; i < 4; ++i)
        p[i] = n >> (8 * i);
}
static void copy(void* out, const void* in, u32 n) { memcpy(out, in, n); }
#include <stdarg.h>
#include "../runtime/rts-controls/owner_task_hook.h"
#include "../runtime/rts-controls/hostile_candidate_hook.h"
#include "../runtime/rts-controls/hostile_preparation.h"
#include "../runtime/rts-controls/hostile_target_probes.h"
#include "../runtime/rts-controls/hostile_memory_grouping.h"
enum { MEMORY_MARKED = 0x14, MEMORY_OWNERS = 8 };
#include "../runtime/rts-controls/task_target_refresh.h"
#include "../runtime/rts-controls/kind13_candidate.h"

#include "../runtime/rts-controls/source_queue.h"
#include "../runtime/rts-controls/wizard_probed_candidates.h"
#ifdef MNM_WIZARD_FEATURES_TEST
#include "../runtime/rts-controls/wizard_candidate_features.h"
enum { KIND8_MODEL_WORDS = HOSTILE_PREFIX_COUNT + 6, KIND9_MODEL_WORDS = HOSTILE_PREFIX_COUNT + 4 };
#endif

enum { EXAMPLES = 384, SLICES = 20, REGION_BYTES = 660, REGIONS = 16,
       SOURCE_BYTES = 0x8d, ACTOR_BYTES = 0xe4b, EFFECT_BYTES = 0x7e };
static struct Fixture {
    u8 task[0x210], previous[0x1c0], memories[SOURCE_BYTES], source[SOURCE_BYTES], leaves[2][SOURCE_BYTES];
    u8 actors[3][ACTOR_BYTES], config[3][0x5c9], effects[4][EFFECT_BYTES];
    u8 regions[REGIONS][REGION_BYTES];
    u32 links[2], assignments[3], draw[252], used, allocations, releases, events;
    u32 inference, prefixes, mode, cell_regions[3], target_desc[7];
#ifdef MNM_WIZARD_FEATURES_TEST
    u8 context[SOURCE_BYTES], observation_nodes[3][SOURCE_BYTES];
    u32 observation_links[3], feature_words[KIND8_MODEL_WORDS], used_observation, used_default;
    u32 initial_feature_storage, vector_growth, long_lifetimes;
#endif
    struct { u32 at, size, origin; } alloc[512];
    u32 arena[32768];
} fixture;
static struct Slice {
    u32 answer, budget[3], score, cursor[6], hot[8], state[6], descriptor[7], digest, random;
#ifdef MNM_WIZARD_FEATURES_TEST
    u32 feature_words[KIND8_MODEL_WORDS];
#endif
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
    const u32 kind = get(fixture.task + HOSTILE_KIND);
    assert(source == fixture.source);
#ifdef MNM_WIZARD_FEATURES_TEST
    if (kind == 8) {
        const int fallback = context == fixture.context;
        assert(fallback || context == fixture.observation_nodes[0] ||
               context == fixture.observation_nodes[1] || context == fixture.observation_nodes[2]);
        observe(18, get((const u8*)context + 0x1d), fallback);
        fixture.used_observation += !fallback;
        fixture.used_default += fallback;
        fixture.long_lifetimes += lifetime == (int)get(fixture.task + KIND8_TRAVEL);
    } else {
        assert(context == fixture.regions);
    }
#else
    assert(context == fixture.regions);
#endif
    assert(lifetime == (int)get(fixture.task + (kind == 8 ? 0x1a7 : 0x15e)) && count == 67);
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
    assert(region >= fixture.regions[0] && region < fixture.regions[REGIONS - 1] + REGION_BYTES);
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
    assert(model == (void*)0x6c3898 && kind == get(fixture.task + HOSTILE_KIND) && count == 3);
    const u32 size = get(features + 8) - get(features + 4);
    assert(size > 67 * 4 && size <= 90 * 4);
    if (kind == 9)
        assert(get(fixture.task + KIND9_TARGET) == get(fixture.task + KIND9_EFFECT));
    ++fixture.inference;
    observe(7, digest((const void*)get(features + 4), size, 12), kind);
#ifdef MNM_WIZARD_FEATURES_TEST
    assert(size == 4 * (kind == 8 ? KIND8_MODEL_WORDS : KIND9_MODEL_WORDS));
    const void* values = (const void*)get(features + 4);
    memcpy(fixture.feature_words, values, size);
    const u32 key = digest(values, size, 42);
    output[0] = (float)(key & 7) * .0625f + .125f;
    output[1] = .25f;
    output[2] = (float)((key >> 3) & 3) * .0625f;
    fixture.vector_growth += (u32)values != fixture.initial_feature_storage;
#else
    output[0] = .5f;
    output[1] = .25f;
    output[2] = .125f;
#endif
}
static float THIS score(u8* task, const float* values) {
    assert(task == fixture.task);
    observe(8, get(values), get(values + 2));
    return values[0] - values[2];
}
static void THIS weight(u8* task, u32 kind, float* value, u32 owner) {
    assert(task == fixture.task && kind == get(fixture.task + HOSTILE_KIND) && owner == get(task + HOSTILE_OWNER));
    observe(9, get(value), owner);
    *value *= .5f;
}
static void patch(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
}

static int THIS cell_region(void* map, u32 cell) {
    assert(map == (void*)0x6c5490 && cell < 3);
    observe(10, cell, 0);
    return (int)fixture.cell_regions[cell];
}

static void THIS cell_point(void* map, u32 cell, void* x, void* y, void* z) {
    assert(map == (void*)0x6c5490 && cell < 3);
    observe(11, cell, 0);
    put(x, 2 + cell * 13);
    put(y, 2);
    put(z, 1);
}

static int THIS stationed(const u8* actor) {
    observe(12, get(actor), 0);
    return (fixture.mode == 1 && !get(actor)) ||
        (fixture.mode == 6 && get(actor) == 2);
}

static const u8* THIS actor_source(const u8* actor, u32 family) {
    observe(13, get(actor), family);
    assert(!family);
    return fixture.mode == 6 ? fixture.source : 0;
}

static int THIS actor_count(const u8* group) {
    assert(group == fixture.source);
    observe(14, 0, 0);
    return get(group + GROUP_BEGIN) ? 2 : 1;
}

static const u8* THIS owner_group(void* brain, u32 owner) {
    (void)brain;
    assert(owner == get(fixture.task + HOSTILE_OWNER));
#ifdef MNM_WIZARD_FEATURES_TEST
    return fixture.actors[0];
#else
    return fixture.source;
#endif
}

static int THIS cell_blocked(const u8* task, u32 owner, u32 cell) {
    assert(task == fixture.task && owner == get(task + HOSTILE_OWNER));
    observe(15, cell, owner);
    return fixture.mode == 14 && cell == 1;
}

static u8 __attribute__((fastcall)) spell_wait(const u8* leaf, const u8* source,
                                                u32 spell, int* wait) {
    assert(leaf == source);
    observe(16, get((const void*)get(leaf + GROUP_ACTOR)), spell);
    *wait = fixture.mode == 5 || spell == 0x22 ? 0x7fffffff : 7;
    return spell != 0x48;
}

static int THIS travel(const u8* actor, u32 length) {
    observe(17, get(actor), length);
#ifdef MNM_WIZARD_FEATURES_TEST
    if (fixture.mode == 6)
        return length + 900 + get(actor);
#endif
    return length + 6 + get(actor);
}

static void patch_bytes(u32 site, const u8* bytes, u32 size) {
    copy((void*)site, bytes, size);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)site, size));
#endif
}

#ifndef MNM_SOURCE_WINE
static void fs_setup(void) {
    static u32 thread[1024];
    struct { u32 entry, base, limit, flags; } descriptor = {~0u,(u32)thread,0xfffff,0x51};
    int rc;
    __asm__ volatile("int $0x80" : "=a"(rc) : "0"(243), "b"(&descriptor) : "memory");
    assert(!rc);
    const unsigned short selector = (unsigned short)((descriptor.entry << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
}
#endif
static void initialize(u32 n, u32 kind) {
    memset(&fixture, 0, sizeof(fixture));
    for (u32 address = 0x5faf3c; address <= 0x5faf48; address += 4)
        put((void*)address, 0);
    ((void (THIS *)(u8*))0x41b010)(fixture.task + KIND13_RESET);
    fixture.task[0x101] = fixture.task[0x102] = fixture.task[0x111] = fixture.task[0x112] = 0;
    fixture.task[0x121] = fixture.task[0x131] = 0;
    const u32 mode = n % 16, owner = n / 16 % 8;
    const int group = n & 0x10;
    fixture.mode = mode;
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
    put((void*)0x6c5c84, 3);
    for (u32 i = 0; i < region_count; ++i) {
        u8* region = fixture.regions[i];
        put(region + 4, i);
        region[0x218 + owner * 7] = mode == 5 || mode == 6;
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
        put(actor + 8, i == 1 ? 15 : 2);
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
        put(fixture.config[i], (mode == 8 && !i) ? 1 : i ? 24 + (n / 32) % 3 : 0);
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
        put(effect + 0x2a, i == 2 ? 7 : 19);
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
    if (mode == 13)
        put(fixture.actors[2] + 0x174, (owner + 1) % 8);
    put(fixture.previous + HOSTILE_KIND, kind);
    put(fixture.previous + 0x1bb, mode == 4 ? 0 : 1);
    put(fixture.previous + 0x176, (u32)fixture.effects[0]);
    if (mode == 3 || mode == 4 || mode == 13)
        fixture.assignments[2] = (u32)fixture.previous;
    if (mode == 4)
        fixture.assignments[0] = (u32)fixture.previous;
    put(fixture.task + HOSTILE_KIND, kind);
    put(fixture.task + HOSTILE_SOURCE, (u32)fixture.source);
    put(fixture.task + HOSTILE_OWNER, owner);
    fixture.task[0x149] = mode != 12;
    put(fixture.task + 0x16, mode == 2 ? 5 : 60);
    if (kind == 8) {
        for (u32 i = 0; i < 3; ++i) {
            put(fixture.task + KIND8_CELLS + i * 4, i);
            fixture.cell_regions[i] = (mode == 1 && !i) ? ~0u :
                i == 2 ? region_count - 1 : (n + 1 + i) % (region_count - 1);
        }
        put(fixture.task + KIND8_INDEX, ~0u);
        put(fixture.task + 0x18a, (u32)fixture.memories);
        put(fixture.task + 0x18e, (u32)fixture.regions);
        fixture.task[0x1e3] = 1;
        fixture.task[KIND8_WIZARD_GROUP] = !!(n & 0x40);
    } else {
        put(fixture.task + 0x14e, (u32)fixture.regions);
        put(fixture.task + 0x14a, ((TaskSourceBegin)0x407920)(fixture.source));
        fixture.task[0x192] = 1;
    }
#ifdef MNM_WIZARD_FEATURES_TEST
    put(fixture.actors[0] + 0x93e, n & 32 ? 75 : 150);
    put(fixture.actors[0] + 0x942, n & 16 ? 110 : 80);
    put((void*)(0x6c48fc + kind * 12), 0x3f800000);
    put((void*)(0x6c4904 + kind * 12), 0x3f000000);
    const u32 capacity = n / 16 % 8 + HOSTILE_PREFIX_COUNT;
    u8* vector = fixture.task + (kind == 8 ? KIND8_FEATURE_VECTOR : KIND9_FEATURE_VECTOR);
    const u32 storage = (u32)allocate(capacity * 4);
    fixture.initial_feature_storage = storage;
    put(vector + 4, storage);
    put(vector + 8, storage);
    put(vector + 12, storage + capacity * 4);
    if (kind == 8) {
        put(fixture.task + KIND8_DEFAULT_CONTEXT, (u32)fixture.context);
        put(fixture.context + 0x1d, 81);
        memset(fixture.memories + TASK_SOURCE_FREE, 1, 8);
        if (n & 32) {
            const u32 x = 2 + 13 * (n / 64 % 3);
            for (u32 i = 0; i < 3; ++i) {
                u8* node = fixture.observation_nodes[i];
                fixture.observation_links[i] = (u32)node;
                /* The first two have equal distance at the matching cell. */
                put(node + 0xd, i ? x - 1 : x + 1);
                put(node + 0x11, 2);
                put(node + 0x15, i == 2 ? 5 : 1);
                put(node + 0x1d, (i + 2) * (i + 2));
            }
            put(fixture.memories + TASK_SOURCE_BEGIN, (u32)fixture.observation_links);
            put(fixture.memories + TASK_SOURCE_END, (u32)(fixture.observation_links + 3));
        }
    }
#endif
#ifdef MNM_SOURCE_WINE
    put((void*)0x6f34e0, 0x6cbb78);
    put((void*)0x6cbb7c, n % 17 != 12 ? 2 : 1);
    put((void*)0x689920, 5);
    put((void*)0x68991c, 0);
    put((void*)0x6c4634, 0);
    *(u8*)0x6c4859 = 0;
#else
    world_ready = n % 17 != 12;
#endif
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
static void run(u32 n, u32 kind, struct Slice* trace) {
    initialize(n, kind);
    const unsigned short control = n % 16 == 15 ? 0x037f : 0x027f;
    SetLastError(42);
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    for (u32 i = 0; i < SLICES; ++i) {
        struct Slice* t = trace + i;
        memset(t, 0, sizeof(*t));
        t->budget[0] = 60;
        t->budget[1] = 0xa5a5a5a5u;
        t->budget[2] = i == 3 ? 180 : i ? 1 + (n + i) % 8 : 0;
        float value = -1.f;
        t->answer = ((HostileNext)(kind == 8 ? 0x434500 : 0x4369d0))(
            fixture.task, &value, (u8*)t->budget, i + 1) & 255;
        __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(t->status), "=m"(t->control));
        t->status &= 0x38ff;
        assert(t->control == control && GetLastError() == 42);
        t->score = get(&value);
#ifdef MNM_WIZARD_FEATURES_TEST
        if (t->answer)
            memcpy(t->feature_words, fixture.feature_words, sizeof(t->feature_words));
#endif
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

static void compare(u32 n, u32 kind) {
    for (u32 i = 0; i < SLICES; ++i) {
        const u32* expected = (const u32*)(original + i);
        const u32* actual = (const u32*)(native + i);
        for (u32 j = 0; j < sizeof(*original) / 4; ++j) {
            if (expected[j] == actual[j])
                continue;
#ifdef MNM_SOURCE_WINE
            const u32 mismatch[] = {kind, n, i, j, expected[j], actual[j]};
            HANDLE file = CreateFileA("difference.bin", 0x40000000, 1, 0, 2, 0, 0);
            u32 written;
            WriteFile(file, mismatch, sizeof(mismatch), &written, 0);
            CloseHandle(file);
#else
            printf("kind %u ", kind);
            printf("example %u ", n);
            printf("slice %u ", i);
            printf("word %u ", j);
            printf("expected %u ", expected[j]);
            printf("actual %u\n", actual[j]);
#endif
            assert(0);
        }
    }
}

#ifdef MNM_SOURCE_WINE
void start(void) {
    original_map();
#else
int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        copy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
             original_sections[i].size);
    fs_setup();
#endif
    u8 jumps[WIZARD_CANDIDATE_SITES][8];
#ifdef MNM_WIZARD_FEATURES_TEST
    u8 feature_jumps[WIZARD_FEATURE_SITES][8];
    for (u32 i = 0; i < WIZARD_FEATURE_SITES; ++i)
        assert(same(wizard_feature_sites[i].address, wizard_feature_sites[i].bytes,
                    wizard_feature_sites[i].size));
#endif
    for (u32 i = 0; i < WIZARD_CANDIDATE_SITES; ++i)
        assert(same(wizard_candidate_sites[i].address, wizard_candidate_sites[i].bytes,
                    wizard_candidate_sites[i].size));
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
#else
    for (u32 i = 0; i < WIZARD_CANDIDATE_SITES; ++i)
        patch(wizard_candidate_sites[i].address, wizard_candidate_sites[i].entry);
#endif
    for (u32 i = 0; i < WIZARD_CANDIDATE_SITES; ++i) {
        const u32 site = wizard_candidate_sites[i].address;
        copy(jumps[i], (const void*)site, wizard_candidate_sites[i].size);
        assert(jumps[i][0] == 0xe9);
#ifdef MNM_SOURCE_WINE
        assert(((site + 5 + get(jumps[i] + 1)) & ~0xfffffu) == ((u32)dll & ~0xfffffu));
#endif
    }
#ifdef MNM_WIZARD_FEATURES_TEST
    for (u32 i = 0; i < WIZARD_FEATURE_SITES; ++i) {
        const u32 site = wizard_feature_sites[i].address;
#ifndef MNM_SOURCE_WINE
        patch(site, wizard_feature_sites[i].entry);
#endif
        copy(feature_jumps[i], (const void*)site, wizard_feature_sites[i].size);
        assert(feature_jumps[i][0] == 0xe9);
#ifdef MNM_SOURCE_WINE
        assert(((site + 5 + get(feature_jumps[i] + 1)) & ~0xfffffu) == ((u32)dll & ~0xfffffu));
#endif
    }
#endif
    patch(0x597850, &allocate);
    patch(0x597870, &release);
    patch(0x5075f0, &maximum_health);
    patch(0x522770, &active_task);
    patch(0x523070, &risk);
    patch(0x52a0f0, &influence);
    patch(0x40b420, &prefix);
    patch(0x415550, &region_feature);
    patch(0x4766b0, &infer);
#ifndef MNM_WIZARD_FEATURES_TEST
    patch(0x414ff0, &score);
    patch(0x40edb0, &weight);
#endif
    patch(0x4f38b0, &cell_region);
    patch(0x4f3840, &cell_point);
    patch(0x522690, &stationed);
    patch(0x5183f0, &actor_source);
    patch(0x4078f0, &actor_count);
    patch(0x466870, &owner_group);
    patch(0x414eb0, &cell_blocked);
    patch(0x40a950, &spell_wait);
    patch(0x5227a0, &travel);

    u32 completed[2] = {0, 0};
#ifdef MNM_WIZARD_FEATURES_TEST
    u32 observations = 0, defaults = 0, grown = 0, long_lifetimes = 0, composed = 0;
#endif
    for (u32 kind = 8; kind <= 9; ++kind) {
        for (u32 n = 0; n < EXAMPLES; ++n) {
            for (u32 i = 0; i < WIZARD_CANDIDATE_SITES; ++i)
                patch_bytes(wizard_candidate_sites[i].address, wizard_candidate_sites[i].bytes,
                            wizard_candidate_sites[i].size);
#ifdef MNM_WIZARD_FEATURES_TEST
            const u32 feature = kind - 8;
            const u32 feature_site = wizard_feature_sites[feature].address;
            const u32 feature_size = wizard_feature_sites[feature].size;
            patch_bytes(feature_site, wizard_feature_sites[feature].bytes, feature_size);
#endif
            run(n, kind, original);
#ifdef MNM_WIZARD_FEATURES_TEST
            patch_bytes(feature_site, feature_jumps[feature], feature_size);
            composed += !!(n & 16);
            if (n & 16)
#endif
            for (u32 i = 0; i < WIZARD_CANDIDATE_SITES; ++i)
                patch_bytes(wizard_candidate_sites[i].address, jumps[i], wizard_candidate_sites[i].size);
            run(n, kind, native);
            compare(n, kind);
            completed[kind - 8] += fixture.inference;
#ifdef MNM_WIZARD_FEATURES_TEST
            observations += fixture.used_observation;
            defaults += fixture.used_default;
            grown += fixture.vector_growth;
            long_lifetimes += fixture.long_lifetimes;
#endif
        }
    }
    assert(completed[0] && completed[1]);
#ifdef MNM_WIZARD_FEATURES_TEST
    assert(observations && defaults && grown && long_lifetimes && composed == EXAMPLES);
#endif
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE report = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    const u32 counts[] = {EXAMPLES, SLICES, completed[0], completed[1],
#ifdef MNM_WIZARD_FEATURES_TEST
        observations, defaults, grown, long_lifetimes, composed,
#endif
    };
    u32 written;
    assert(report != (HANDLE)-1);
    assert(WriteFile(report, counts, sizeof(counts), &written, 0) && written == sizeof(counts));
    assert(CloseHandle(report));
    ExitProcess(0);
#else
    printf("{\"cases\":%u,", EXAMPLES);
    printf("\"slices\":%u,", SLICES);
    printf("\"kind8_completed\":%u,", completed[0]);
    printf("\"kind9_completed\":%u", completed[1]);
#ifdef MNM_WIZARD_FEATURES_TEST
    printf(",\"observations\":%u", observations);
    printf(",\"defaults\":%u", defaults);
    printf(",\"grown\":%u", grown);
    printf(",\"long_lifetimes\":%u", long_lifetimes);
    printf(",\"composed\":%u", composed);
    printf(",\"kind8_built\":%u", wizard_features_counts[0][WIZARD_FEATURE_BUILT]);
    printf(",\"kind8_feature_forwarded\":%u", wizard_features_counts[0][WIZARD_FEATURE_FORWARDED]);
    printf(",\"kind9_built\":%u", wizard_features_counts[1][WIZARD_FEATURE_BUILT]);
    printf(",\"kind9_feature_forwarded\":%u", wizard_features_counts[1][WIZARD_FEATURE_FORWARDED]);
#else
    for (u32 i = 0; i < WIZARD_COUNTS; ++i)
        assert(kind8_candidate_counts[i] && kind9_candidate_counts[i]);
#endif
    printf(",\"kind8_targets\":%u", kind8_candidate_counts[WIZARD_TARGETS]);
    printf(",\"kind8_probes\":%u", kind8_candidate_counts[WIZARD_PROBES]);
    printf(",\"kind8_yields\":%u", kind8_candidate_counts[WIZARD_YIELDS]);
    printf(",\"kind8_candidates\":%u", kind8_candidate_counts[WIZARD_CANDIDATES]);
    printf(",\"kind8_misses\":%u", kind8_candidate_counts[WIZARD_MISSES]);
    printf(",\"kind8_forwarded\":%u", kind8_candidate_counts[WIZARD_FORWARDED]);
    printf(",\"kind9_targets\":%u", kind9_candidate_counts[WIZARD_TARGETS]);
    printf(",\"kind9_probes\":%u", kind9_candidate_counts[WIZARD_PROBES]);
    printf(",\"kind9_yields\":%u", kind9_candidate_counts[WIZARD_YIELDS]);
    printf(",\"kind9_candidates\":%u", kind9_candidate_counts[WIZARD_CANDIDATES]);
    printf(",\"kind9_misses\":%u", kind9_candidate_counts[WIZARD_MISSES]);
    printf(",\"kind9_forwarded\":%u", kind9_candidate_counts[WIZARD_FORWARDED]);
    printf("}\n", 0);
    return 0;
#endif
}
