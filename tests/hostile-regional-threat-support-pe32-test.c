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
#include "../runtime/rts-controls/owner_task_hook.h"
#include "../runtime/rts-controls/hostile_candidate_hook.h"
#include "../runtime/rts-controls/hostile_preparation.h"
#include "../runtime/rts-controls/hostile_target_probes.h"
#include "../runtime/rts-controls/hostile_memory_grouping.h"
enum { MEMORY_MARKED = 0x14, MEMORY_OWNERS = 8 };
#include "../runtime/rts-controls/task_target_refresh.h"
#include "../runtime/rts-controls/spell_readiness.h"
#include "../runtime/rts-controls/source_queue.h"
#include "../runtime/rts-controls/regional_threat_support.h"

#ifndef MNM_SOURCE_WINE
static void attach_exception_segment(void) {
    static u32 thread[1024];
    struct { u32 index, base, limit, flags; } descriptor = {~0u, (u32)thread, 0xfffff, 0x51};
    int result;
    __asm__ volatile("int $0x80" : "=a"(result) : "0"(243), "b"(&descriptor) : "memory");
    assert(!result);
    const unsigned short selector = (unsigned short)((descriptor.index << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
}
#endif

enum {
    SCENARIOS = 12, TICKS = 64, MAX_REGIONS = 68, REGION_BYTES = 660,
    MEMORY_NODES = 9, MEMORY_BYTES = 0xe68, EFFECTS = 8, ALLOCATIONS = 96, ALLOC_BYTES = 8192,
};
static struct Fixture {
    u8 brain[0x12100], actors[125][READINESS_ACTOR_BYTES], configs[22][0x5c9];
    u8 regions[MAX_REGIONS][REGION_BYTES], memory[8][MEMORY_NODES][MEMORY_BYTES],
        memory_header[8][MEMORY_BYTES], memory_nil[MEMORY_BYTES];
    u8 region_header[20], region_nil[20], effect_headers[4][12],
        effect_nodes[EFFECTS][12], effects[EFFECTS][0x216], animation[32];
    u32 taken[ALLOCATIONS], heap[ALLOCATIONS][ALLOC_BYTES/4];
    u32 allocations, frees, count;
} fixture;
static struct Slice {
    u32 cursor[15], regions, actors, memory, allocations, frees;
    unsigned short fpu_status, fpu_control;
    u32 error;
} reference[TICKS][2];

static u32 hash(const void* bytes, u32 length) {
    const u8* p = bytes;
    u32 value = 2166136261u;
    for (u32 i = 0; i < length; ++i)
        value = (value ^ p[i])*16777619u;
    return value;
}

static void* allocate(u32 length) {
    assert(length <= ALLOC_BYTES);
    for (u32 i = 0; i < ALLOCATIONS; ++i)
        if (!fixture.taken[i]) {
            fixture.taken[i] = 1;
            ++fixture.allocations;
            return memset(fixture.heap[i], 0, length);
        }
    assert(0);
    return 0;
}

static void release(void* memory) {
    if (!memory)
        return;
    const u32 offset = (u32)memory - (u32)fixture.heap;
    assert(offset/ALLOC_BYTES < ALLOCATIONS && offset % ALLOC_BYTES == 0);
    assert(fixture.taken[offset / ALLOC_BYTES]);
    fixture.taken[offset / ALLOC_BYTES] = 0;
    ++fixture.frees;
}

static void put_body(u32 site, const void* bytes, u32 count) {
    copy((void*)site, bytes, count);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)site, count));
#endif
}
static void jump_bytes(u32 site, const void* entry, u8* bytes, u32 count) {
    memset(bytes, 0x90, count);
    bytes[0] = 0xe9;
    put(bytes+1, (u32)entry-site-5);
}
static void patch(u32 site, const void* entry) {
    u8 bytes[5];
    jump_bytes(site, entry, bytes, sizeof(bytes));
    put_body(site, bytes, sizeof(bytes));
}

static const u8* memory_tree(u8 (*nodes)[MEMORY_BYTES], u32 first, u32 end, const u8* parent) {
    if (first == end)
        return fixture.memory_nil;
    const u32 middle = (first+end)/2;
    u8* node = nodes[middle];
    put(node, (u32)memory_tree(nodes, first, middle, node));
    put(node+4, (u32)parent);
    put(node+8, (u32)memory_tree(nodes, middle+1, end, node));
    return node;
}

static void memory_setup(u32 owner, u32 size, u32 first_key, u32 spacing) {
    u8* header = fixture.memory_header[owner];
    u8 (*nodes)[MEMORY_BYTES] = fixture.memory[owner];
    for (u32 i = 0; i < size; ++i)
        put(nodes[i]+12, first_key+i*spacing);
    put(header, size ? (u32)nodes[0] : (u32)header);
    put(header+4, (u32)memory_tree(nodes, 0, size, header));
    put(header+8, size ? (u32)nodes[size-1] : (u32)header);
    u8* row = fixture.brain + REGIONAL_MEMORY_ROWS + owner*REGIONAL_MEMORY_ROW_BYTES;
    put(row+4, (u32)header);
    put(row+12, size);
}

static void include_effect(u32 list, u32 index, u32 kind, u32 owner) {
    u8* head = fixture.effect_headers[list];
    u8* node = fixture.effect_nodes[index];
    u8* object = fixture.effects[index];
    u8* tail = (u8*)get(head+4);
    put(tail, (u32)node);
    put(node, (u32)head);
    put(node+4, (u32)tail);
    put(head+4, (u32)node);
    put(node+8, (u32)object);
    put(object+8, 3+index);
    put(object+12, 5);
    put(object+16, 3);
    put(object+0x4c, kind);
    put(object+0x212, owner);
    if (!list)
        put((void*)(0x6b13c9+721*kind), 10);
}

static void reset_effect_lists(void) {
    const u32 list_globals[] = {0x6898e4, 0x689908, 0x6898fc, 0x6898f0};
    for (u32 list = 0; list < 4; ++list) {
        u8* head = fixture.effect_headers[list];
        put(head, (u32)head);
        put(head+4, (u32)head);
        put((void*)list_globals[list], (u32)head);
    }
}

static void initialize(u32 scenario) {
    memset(&fixture, 0, sizeof(fixture));
    fixture.count = scenario % 3 == 0 ? 16 : scenario % 3 == 1 ? 43 : MAX_REGIONS;
    put((void*)REGIONAL_MAP_TABLE, (u32)fixture.regions);
    put((void*)0x6eaf0c, MAX_REGIONS);
    put((void*)REGIONAL_REGION_COUNT, fixture.count);
    put((void*)0x6c5494, 32);
    put((void*)0x6c5498, 32);
    put((void*)0x6c549c, 20);
    put((void*)0x6def58, (u32)fixture.actors);
    put((void*)0x6def5c, 125);
    put((void*)0x6df180, 125);
    put((void*)REGIONAL_MEMORY_NIL, (u32)fixture.memory_nil);
    put(fixture.memory_nil+0xe64, 1);
    put((void*)0x5faf20, (u32)fixture.region_nil);
    put(fixture.region_nil+16, 1);
    put(fixture.region_header, (u32)fixture.region_header);
    put(fixture.region_header+4, (u32)fixture.region_nil);
    put(fixture.region_header+8, (u32)fixture.region_header);
    put(fixture.brain+0x1208c, (u32)fixture.region_header);
    fixture.brain[THREAT_RESET] = fixture.brain[SUPPORT_RESET] = 1;
    put((void*)0x6bcad6, 19);
    put((void*)0x6bcada, 10);
    put((void*)0x6bef73, 11);
    put((void*)0x6c5c84, scenario%2 ? 2 : 0);
    put((void*)0x6c5514, 3);
    put((void*)0x6c5518, 5);
    put((void*)0x6c551c, 3);
    put((void*)0x6c5528, 19);
    put((void*)0x6c552c, 9);
    put((void*)0x6c5530, 3);

    for (u32 i = 0; i < fixture.count; ++i) {
        u8* region = fixture.regions[i];
        put(region+4, i%16*2);
        put(region+8, i/16*2+3);
        put(region+12, 3+i%3);
        put(region+524, i%2);
        for (u32 j = 0; j < 4; ++j) {
            u8* edge = region+16+j*28;
            put(edge, j+1);
            put(edge+4, (i+fixture.count+(j < 2 ? j+1 : -j+1))%fixture.count);
            memset(edge+8, 5, 20);
        }
        memset(region+532, scenario%4, 112);
        region[644] = 2;
    }
    /* Slots 0..7 are the associated actors. Ordinary supporters are split
     * between the beginning and far end of the full scanned pool. */
    for (u32 i = 0; i < 22; ++i) {
        const u32 slot = i < 14 ? i : 124-(i-14)*3;
        u8* actor = fixture.actors[slot];
        u8* config = fixture.configs[i];
        const u32 region = i*5%fixture.count, owner = i%8;
        put(actor, slot);
        put(actor+READINESS_ACTIVE, i<8 || (i+scenario)%6 != 1);
        for (u32 axis = 1; axis <= 3; ++axis)
            put(actor+4+4*axis, get(fixture.regions[region]+4*axis));
        put(actor+0x7c, i%7==0);
        put(actor+0xa8, i);
        put(actor+0xac, (u32)config);
        put(actor+READINESS_HEALTH, i<8 || i%7!=0 ? 100+i : 0);
        put(actor+READINESS_MANA, 10240+i*409);
        put(actor+READINESS_MAX_MANA, 60+i*10);
        put(actor+0x104, i%3==1);
        put(actor+0x108, i==18 && scenario%2);
        put(actor+0x114, i%3==0);
        put(actor+READINESS_OWNER, owner);
        put(actor+READINESS_INVENTORY, READINESS_MANA_ITEM);
        put(actor+READINESS_INVENTORY+READINESS_ITEM_MAGNITUDE, i*2);
        put(actor+READINESS_INVENTORY+READINESS_ITEM_AVAILABLE, i%2);
        put(actor+0x5ec, i%5 ? 1 : 14);
        actor[0x723] = i%7==3;
        put(actor+0x7cd, i%5==1 ? 2 : 0);
        put(actor+REGIONAL_ACTOR_VALUE, 1200+i*419);
        put(actor+REGIONAL_ACTOR_REGION, i>=8 && i%11==0 ? ~0u : region);
        for (u32 j = 0; j < 8; ++j)
            put(actor+REGIONAL_ACTOR_ESTIMATE+j*4, (i+j)*960);
        put(config, i%4==0 ? 24 : 1);
        put(config+8, 1+i%2);
        put(config+12, 1+i%3);
        put(config+0x34, i%4==1 ? 5+i%4 : 0);
        put(config+0x44, i%4);
        put(config+0x589, 5+i%5);
        put((void*)(0x6a5fb4+i*0x5c9), get(config+0x34));
    }
    for (u32 owner = 0; owner < 8; ++owner) {
        u8* row = (u8*)regional_owner(owner);
        memset(row, 0, REGIONAL_OWNER_BYTES);
        const int enabled = scenario != 0 && (owner < 1+scenario%4 || (owner == 7 && scenario%4==2));
        put(row, enabled);
        put(row+12, enabled ? owner : ~0u);
        for (u32 j = 0; j < 8; ++j) {
            row[24+j] = owner==j || (scenario%2 && owner%2==j%2);
            row[40+j] = owner==j || (scenario%3 && owner%2==j%2);
        }
        for (u32 i = 0; i < MEMORY_NODES; ++i) {
            u8* node = fixture.memory[owner][i];
            const u32 source = (owner+i+3)%14;
            put(node+16, 91-i*2);
            copy(node+24, fixture.actors[source], READINESS_ACTOR_BYTES);
            put(node+0xe64, 1);
            if (i==2) put(node+24+READINESS_HEALTH, 0);
            if (i==4) put(node+24+REGIONAL_ACTOR_REGION, ~0u);
            if (i==7) put(node+24+READINESS_ACTIVE, 0);
        }
        memory_setup(owner, scenario%4==3 ? 0 : MEMORY_NODES, 2, 2+scenario);
    }
    reset_effect_lists();
    if (scenario%4 != 3) {
        const u32 kinds[] = {0x41, 0x45, 0x46, 0x5b, 0x5c};
        for (u32 i = 0; i < 5; ++i)
            include_effect(0, i, kinds[i], i%3);
        for (u32 list = 1; list < 4; ++list)
            include_effect(list, 4+list, 0, 0);
    }
    put((void*)0x6be5af, 6);
    put((void*)0x6db79a, (u32)fixture.animation);
    put((void*)0x6b73a3, 0);
    put((void*)0x6c0bb9, 1);
    put(fixture.animation+12, 5);
    put(fixture.animation+28, 8);
    put((void*)0x6b7387, 110);
    put((void*)0x6c0b9d, 170);
}

/* The addresses are used by the original producer and by the fallback path. */
static const u32 classifier_entries[] = {
    REGIONAL_HOSTILE_FILTER, REGIONAL_FRIENDLY_FILTER, REGIONAL_BASE_FILTER,
};

static void compare_classification(enum RegionalClassification mode, u32 index, u32 owner) {
    u8 before[2][REGION_BYTES], expected[2][REGION_BYTES];
    copy(before, fixture.regions, sizeof(before));
    if (mode == REGIONAL_BASE_HAZARDS)
        ((void (THIS *)(void*, u32))classifier_entries[mode])(fixture.brain, index);
    else
        ((void (THIS *)(void*, u32, u32))classifier_entries[mode])(fixture.brain, index, owner);
    copy(expected, fixture.regions, sizeof(expected));
    copy(fixture.regions, before, sizeof(before));
    regional_classify(fixture.brain, index, owner, mode);
    assert(!memcmp(fixture.regions, expected, sizeof(expected)));
    copy(fixture.regions, before, sizeof(before));
}

static void direct_classification_cases(u32* spell_pairs, u32* hazard_pairs, u32* fallback_pairs) {
    static const struct { int x, y, z; u32 radius; } positions[] = {
        {0, 0, 0, 0}, {30, 0, 0, 1}, {-1, 31, 0, 1}, {0, 0, 1, 0},
        {0, 0, 2, 0}, {0, 0, 0, 46341}, {0, 0, 0, 65536},
        {86, -64, -8, 5}, {15, 16, 0, 22}, {0, 0, 1 << 20, 0},
    };
    const u32 size = sizeof(positions) / sizeof(*positions);
    initialize(2);
    u8* region = fixture.regions[0];
    put(region + 4, -31);
    put(region + 8, 64);
    put(region + 12, 0);
    put((void*)0x6c5494, 31);
    for (u32 kind = 0x3f; kind <= 0x5e; ++kind) {
        for (u32 owner = 0; owner < REGIONAL_OWNERS; ++owner) {
            reset_effect_lists();
            include_effect(0, 0, kind, (owner + 1) % REGIONAL_OWNERS);
            u8* row = (u8*)regional_owner(owner);
            for (u32 i = 0; i < size; ++i) {
                row[24 + (owner + 1) % REGIONAL_OWNERS] = (i + kind + owner) % 2 ? 0x80 : 0;
                put(fixture.effects[0] + 8, positions[i].x);
                put(fixture.effects[0] + 12, positions[i].y);
                put(fixture.effects[0] + 16, positions[i].z);
                put((void*)(0x6b13c9 + 721*kind), positions[i].radius);
                memset(region + REGIONAL_PENDING_DANGER, i%2 ? 247 : 2, 14);
                compare_classification(REGIONAL_HOSTILE_EFFECTS, 0, owner);
                compare_classification(REGIONAL_FRIENDLY_EFFECTS, 0, owner);
                *spell_pairs += 2;
            }
        }
    }

    const u32 amounts[] = {0, 9, 10, 2490, 2550, ~0u};
    for (u32 lists = 0; lists < 8; ++lists) {
        for (u32 i = 0; i < size; ++i) {
            reset_effect_lists();
            for (u32 list = 1; list < 4; ++list) {
                if (!(lists & (1u << (list-1))))
                    continue;
                for (u32 j = 0; j < 2; ++j) {
                    const u32 index = 2*(list-1) + j;
                    include_effect(list, index, 0, 0);
                    put(fixture.effects[index] + 8, positions[i].x + j*5);
                    put(fixture.effects[index] + 12, positions[i].y);
                    put(fixture.effects[index] + 16, positions[i].z);
                }
            }
            put((void*)0x6be5af, positions[i].radius);
            put((void*)0x6b73a3, i%2);
            put((void*)0x6c0bb9, 1-i%2);
            put(fixture.animation+12, positions[i].radius);
            put(fixture.animation+28, positions[(i+1)%size].radius);
            for (u32 j = 0; j < sizeof(amounts)/sizeof(*amounts); ++j) {
                put((void*)0x6b7387, amounts[j]);
                put((void*)0x6c0b9d, amounts[(j+1)%6]);
                region[REGIONAL_PENDING_BASE] = (i+j)%2 ? 247 : 2;
                compare_classification(REGIONAL_BASE_HAZARDS, 0, 0);
                ++*hazard_pairs;
            }
        }
    }
    reset_effect_lists();
    for (u32 mode = 0; mode < sizeof(classifier_entries)/sizeof(*classifier_entries); ++mode) {
        compare_classification(mode, MAX_REGIONS, 0);
        put((void*)0x6c5494, 0);
        compare_classification(mode, 0, 0);
        put((void*)0x6c5494, 31);
        put((void*)REGIONAL_MAP_TABLE, 0);
        compare_classification(mode, 1, 0);
        put((void*)REGIONAL_MAP_TABLE, (u32)fixture.regions);
        *fallback_pairs += 3;
    }
}

static const u8 classifier_prologue[] = {0x8b, 0x4c, 0x24, 0x04, 0xa1, 0x0c, 0xaf, 0x6e, 0};
static void unexpected_stock_classifier(void) {
#ifdef MNM_SOURCE_WINE
    ExitProcess(241);
#else
    assert(!"unexpected stock classifier on the native path");
#endif
}

/* Reject stock classifier entry during native resident producer calls. */
static void guard_stock_classifiers(int native) {
    static int guarded;
    if (guarded == native)
        return;
    for (u32 i = 0; i < sizeof(classifier_entries)/sizeof(*classifier_entries); ++i) {
        if (native)
            patch(classifier_entries[i], unexpected_stock_classifier);
        else
            put_body(classifier_entries[i], classifier_prologue, sizeof(classifier_prologue));
    }
    guarded = native;
}

static void snapshot(struct Slice* slice) {
    const u32 offsets[] = {THREAT_OWNER, THREAT_KEY, THREAT_REGION, THREAT_COMMANDER, THREAT_TOTAL,
        SUPPORT_OWNER, SUPPORT_SLOT, SUPPORT_REGION, SUPPORT_ACTOR, SUPPORT_TOTAL, 0x12094};
    for (u32 i = 0; i < sizeof(offsets)/sizeof(*offsets); ++i)
        slice->cursor[i] = get(fixture.brain+offsets[i]);
    slice->cursor[11] = fixture.brain[THREAT_RESET];
    slice->cursor[12] = fixture.brain[SUPPORT_RESET];
    const u8* scratch = (const u8*)(REGIONAL_MAP_TABLE + 0x6a11);
    const u32 start = get(scratch), size = get(scratch+4)-start;
    assert(size <= ALLOC_BYTES);
    slice->cursor[13] = size;
    slice->cursor[14] = hash((const void*)start, size);
    slice->regions = hash(fixture.regions, fixture.count*REGION_BYTES);
    slice->actors = hash(fixture.actors, sizeof(fixture.actors));
    slice->memory = hash(fixture.memory, sizeof(fixture.memory));
    slice->allocations = fixture.allocations;
    slice->frees = fixture.frees;
    slice->error = GetLastError();
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(slice->fpu_status), "=m"(slice->fpu_control));
    slice->fpu_status &= 0x38ff;
}

static void run(u32 scenario, int native, u32* witnesses) {
    initialize(scenario);
    const unsigned short control = scenario%3==1 ? 0x037f : 0x027f;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    for (u32 tick = 0; tick < TICKS; ++tick) {
        if (tick == 37)
            fixture.brain[THREAT_RESET] = fixture.brain[SUPPORT_RESET] = 1;
        if (scenario%4!=3 && tick==23)
            for (u32 owner = 0; owner < 8; ++owner)
                memory_setup(owner, 3+owner%3, 5, 9+owner);
        if (scenario && tick==31)
            put((u8*)regional_owner(0)+4, 1);
        if (scenario && tick==33)
            put((u8*)regional_owner(0)+4, 0);
        if (scenario && tick==47) {
            ((u8*)regional_owner(2))[24] ^= 1;
            ((u8*)regional_owner(2))[40] ^= 1;
        }
        put(fixture.brain+0x14, 100+tick);
        const int resident = (scenario+tick)%19 != 13;
        if (native)
            guard_stock_classifiers(resident);
#ifdef MNM_SOURCE_WINE
        put((void*)0x6f34e0, 0x6cbb78);
        put((void*)0x6cbb7c, resident ? 2 : 1);
        put((void*)0x689920, 5);
        put((void*)0x68991c, 0);
        put((void*)0x6c4634, 0);
        *(u8*)0x6c4859 = 0;
#else
        world_ready = resident;
#endif
        const u32 producers[] = {0x41a060, 0x41d270};
        for (u32 i = 0; i < 2; ++i) {
            struct Slice current = {0};
            SetLastError(42);
            ((void (THIS *)(u8*))producers[i])(fixture.brain);
            snapshot(&current);
            assert(current.fpu_control == control && current.error == 42);
            if (!native) {
                reference[tick][i] = current;
            } else {
#ifndef MNM_SOURCE_WINE
                if (memcmp(&current, &reference[tick][i], sizeof(current))) {
                    printf("scenario %u", scenario);
                    printf(" tick %u", tick);
                    printf(" callback %u\n", i);
                    for (u32 j = 0; j < sizeof(current)/4; ++j) {
                        u32 stock = get((const u8*)&reference[tick][i]+4*j);
                        u32 patched = get((const u8*)&current+4*j);
                        if (stock != patched) {
                            printf("word %u", j);
                            printf(" stock %u", stock);
                            printf(" native %u\n", patched);
                        }
                    }
                }
#endif
                assert(!memcmp(&current, &reference[tick][i], sizeof(current)));
            }
        }
        if (native) {
            witnesses[0] += get(fixture.brain+THREAT_REGION)!=0;
            witnesses[1] += get(fixture.brain+SUPPORT_REGION)!=0;
            for (u32 region = 0; region < fixture.count; ++region) {
                const u8* bytes = fixture.regions[region];
                witnesses[2] += bytes[644] > 2;
                for (u32 owner = 0; owner < 8; ++owner) {
                    witnesses[3] += bytes[532+7*owner] > 3;
                    witnesses[4] += bytes[588+7*owner] > 3;
                }
            }
            witnesses[5] += get(fixture.actors[0]+0x922)!=0;
            witnesses[6] += get(fixture.actors[0]+0x926)!=0;
        }
    }
    if (native)
        guard_stock_classifiers(0);
    u32 result;
    typedef void (THIS *Erase)(void*, u32*, u32, u32);
    ((Erase)0x42acc0)(fixture.brain+0x12088, &result, get(fixture.region_header), (u32)fixture.region_header);
    /* 0x542810 reuses this manager-owned vector between calls. */
    u8* scratch = (u8*)(REGIONAL_MAP_TABLE + 0x6a11);
    release((void*)get(scratch));
    memset(scratch, 0, 12);
    assert(fixture.allocations == fixture.frees);
}

#ifdef MNM_SOURCE_WINE
void start(void) {
    original_map();
#else
int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections)/sizeof(*original_sections); ++i)
        copy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
             original_sections[i].size);
    attach_exception_segment();
#endif
    u32 results[11] = {SCENARIOS*TICKS};
    for (u32 i = 0; i < sizeof(classifier_entries)/sizeof(*classifier_entries); ++i)
        assert(same(classifier_entries[i], classifier_prologue, sizeof(classifier_prologue)));
    direct_classification_cases(results+8, results+9, results+10);
    u8 hooks[REGIONAL_THREAT_SITES][6];
    for (u32 i = 0; i < REGIONAL_THREAT_SITES; ++i)
        assert(same(regional_threat_sites[i].address, regional_threat_sites[i].bytes, regional_threat_sites[i].size));
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
    for (u32 i = 0; i < REGIONAL_THREAT_SITES; ++i) {
        const u32 site = regional_threat_sites[i].address;
        copy(hooks[i], (const void*)site, regional_threat_sites[i].size);
        assert(hooks[i][0] == 0xe9 && site+5+get(hooks[i]+1)-(u32)dll < 0x100000);
    }
#else
    for (u32 i = 0; i < REGIONAL_THREAT_SITES; ++i)
        jump_bytes(regional_threat_sites[i].address, regional_threat_sites[i].entry, hooks[i], regional_threat_sites[i].size);
#endif
    patch(0x597850, allocate);
    patch(0x597870, release);
    for (u32 scenario = 0; scenario < SCENARIOS; ++scenario) {
        for (u32 i = 0; i < REGIONAL_THREAT_SITES; ++i)
            put_body(regional_threat_sites[i].address, regional_threat_sites[i].bytes, regional_threat_sites[i].size);
        run(scenario, 0, results+1);
        for (u32 i = 0; i < REGIONAL_THREAT_SITES; ++i)
            put_body(regional_threat_sites[i].address, hooks[i], regional_threat_sites[i].size);
        run(scenario, 1, results+1);
    }
    for (u32 i = 0; i < sizeof(results)/sizeof(*results); ++i)
        assert(results[i]);
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE file = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    assert(file != (HANDLE)-1 && WriteFile(file, results, sizeof(results), &written, 0) &&
           written == sizeof(results) && CloseHandle(file));
    ExitProcess(0);
#else
    const char* fields[] = {"slices", "threat_pending", "support_pending", "base_cells",
        "danger_cells", "deduction_cells", "commander_threat", "commander_support",
        "spell_pairs", "hazard_pairs", "fallback_pairs", "memory_records", "friendly_actors", "danger_rows", "support_rows",
        "base_rows", "region_yields", "forwarded"};
    printf("{", 0);
    for (u32 i = 0; i < sizeof(fields)/sizeof(*fields); ++i) {
        const u32 measured = sizeof(results)/sizeof(*results);
        if (i) printf(",", 0);
        printf("\"", 0);
        printf(fields[i], 0);
        printf("\":%u", i < measured ? results[i] : regional_threat_counts[i-measured]);
    }
    printf("}\n", 0);
    return 0;
#endif
}
