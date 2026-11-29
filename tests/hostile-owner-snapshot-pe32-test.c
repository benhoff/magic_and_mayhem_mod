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
#include "../runtime/rts-controls/owner_snapshot.h"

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

enum {
    CASES = 96, PHASES = 4, BRAINSIZE = 0x11c02, SLOTS = 125, ACTOR_SIZE = 0xe4b,
    MAX_EVENTS = 2*SLOTS, FIELDS = 6,
};
typedef void (THIS *Snapshot)(u8*);
static struct State {
    u8 actors[SLOTS][ACTOR_SIZE], brain[BRAINSIZE + 32];
} state, reference[PHASES], before_swap;
static struct TileEvent { u32 install, slot, x, y, z, iterator_index, iterator_slot; } events[MAX_EVENTS];
static struct Trace { u32 count, cleared, installed, index, cursor, error; } trace, traces[PHASES];
static struct TileEvent event_reference[PHASES][MAX_EVENTS];

static void tile_event(u32 install, u8* actor, u32 x, u32 y, u32 z) {
    const u32 offset = (u32)actor - (u32)state.actors;
    assert(trace.count < MAX_EVENTS && offset % ACTOR_SIZE == 0 && offset / ACTOR_SIZE < SLOTS);
    const u32 index = get((const void*)READINESS_POOL_INDEX);
    const u32 cursor = get((const void*)READINESS_POOL_CURSOR);
    assert(index == offset / ACTOR_SIZE + 1 && cursor == (u32)actor + ACTOR_SIZE);
    assert(get(actor + 4));
    if (install)
        ++trace.installed;
    else {
        assert(!trace.installed);
        ++trace.cleared;
    }
    events[trace.count++] = (struct TileEvent){install, offset / ACTOR_SIZE, x, y, z, index, cursor};
    SetLastError(0x5000 + trace.count);
}

static void THIS clear_tile(u8* actor, u32 x, u32 y, u32 z) { tile_event(0, actor, x, y, z); }
static void THIS place_tile(u8* actor, u32 x, u32 y, u32 z) { tile_event(1, actor, x, y, z); }

static u32 scramble(u32 value) {
    return value * 1664525u + 1013904223u;
}

static void initialize(u32 catalog) {
    u32 random = 1 + catalog;
    for (u32 i = 0; i < sizeof(state); ++i) {
        random = scramble(random);
        ((u8*)&state)[i] = random >> 24;
    }
    const u32 available[] = {0, 1, 19, 124, 125, 125};
    put((void*)READINESS_POOL, (u32)state.actors);
    put((void*)(READINESS_POOL + 4), catalog % 8 == 5 ? 124 : SLOTS);
    put((void*)READINESS_POOL_SIZE, available[catalog % 6]);
    put((void*)READINESS_POOL_INDEX, 131);
    put((void*)READINESS_POOL_CURSOR, (u32)state.actors + 13);
    put(state.brain, catalog % 8 == 6 ? 2 : catalog & 1);
    const int resident = catalog % 8 != 7;
#ifdef MNM_SOURCE_WINE
    put((void*)0x689920, resident ? 5 : 4);
#else
    world_ready = resident;
#endif
    for (u32 i = 0; i < SLOTS; ++i) {
        u8* actor = state.actors[i];
        u8* saved = state.brain + 0xce + i * 0x244;
        const u32 route = (i + catalog) % 18;
        put(actor + 4, (i + catalog) % 3 != 0);
        put(actor + 0x5ec, (i + catalog) % 3 == 1 ? 5 : 7);
        put(actor + 0x5fc, (i + catalog) % 4 == 0 ? 0x13 : 3);
        put(actor + 0x618, (i + catalog) % 2);
        put(actor + 0x977, route);
        put(saved + 0x24, (i + catalog) % 5 == 0 ? 0x13 : 4);
        put(saved + 0x40, i % 4 ? route : 17 - route);
    }
}

static void change_live_slots(u32 catalog) {
    for (u32 i = 0; i < SLOTS; ++i) {
        u8* actor = state.actors[i];
        const u32 route = get(actor + 0x977);
        const u32 next_route = (i + catalog) % 4 ? (route + 1) % 18 : route;
        put(actor + 0x977, next_route);
        put(actor + 4, !get(actor + 4));
        put(actor + 8, i + 400);
        put(actor + 0x5ec, (i + catalog) % 4 == 0 ? 5 : 6);
        put(actor + 0x5fc, (i + catalog) % 5 == 0 ? 0x13 : 6);
        put(actor + 0x618, !get(actor + 0x618));
        put(actor + 0x97f + 28 * next_route + 8, catalog + 200);
    }
}

static void sample(int native, u32 catalog, u32* values, u32* counts) {
    initialize(catalog);
    const Snapshot refresh = native ? (Snapshot)OWNER_SNAPSHOT_REFRESH_SITE : owner_snapshot_original_refresh;
    const Snapshot swap = native ? (Snapshot)OWNER_SNAPSHOT_SWAP_SITE : owner_snapshot_original_swap;
    const int admitted = catalog % 8 < 5;
    for (u32 phase = 0; phase < PHASES; ++phase) {
        const int exchange = phase == 1 || phase == 2;
        if (phase == 1) {
            change_live_slots(catalog);
            copy(&before_swap, &state, sizeof(state));
        }
        if (native && admitted) {
            for (u32 i = 0; i < SLOTS; ++i) {
                const u8* saved = state.brain + 0xce + i * 0x244;
                counts[SNAPSHOT_SECOND_ROUTE] += get(saved + 0x40) != get(state.actors[i] + 0x977);
            }
        }
        memset(&trace, 0, sizeof(trace));
        const u32 old_index = get((const void*)READINESS_POOL_INDEX);
        const u32 old_cursor = get((const void*)READINESS_POOL_CURSOR);
        SetLastError(0x4800 + phase);
        (exchange ? swap : refresh)(state.brain);
        trace.error = GetLastError();
        trace.index = get((const void*)READINESS_POOL_INDEX);
        trace.cursor = get((const void*)READINESS_POOL_CURSOR);
        assert(trace.error == (trace.count ? 0x5000 + trace.count : 0x4800 + phase));
        if (exchange) {
            assert(trace.index == get((const void*)READINESS_POOL_SIZE));
            assert(trace.cursor == (u32)state.actors + trace.index * ACTOR_SIZE);
        } else {
            assert(!trace.count && trace.index == old_index && trace.cursor == old_cursor);
        }
        if (phase == 2)
            assert(!memcmp(&state, &before_swap, sizeof(state)));
        if (!native) {
            copy(&reference[phase], &state, sizeof(state));
            traces[phase] = trace;
            copy(event_reference[phase], events, trace.count * sizeof(events[0]));
            continue;
        }
        assert(!memcmp(&reference[phase], &state, sizeof(state)));
        assert(!memcmp(&traces[phase], &trace, sizeof(trace)));
        assert(!memcmp(event_reference[phase], events, trace.count * sizeof(events[0])));
        ++values[exchange ? 1 : 0];
        values[2] += !admitted;
        values[3] += trace.cleared;
        values[4] += trace.installed;
        values[5] += exchange && !trace.count;
        if (!admitted) {
            ++counts[SNAPSHOT_FORWARDED];
            continue;
        }
        ++counts[exchange ? SNAPSHOT_SWAPPED : SNAPSHOT_REFRESHED];
        counts[SNAPSHOT_CLEARED] += trace.cleared;
        counts[SNAPSHOT_PLACED] += trace.installed;
    }
}

#ifdef MNM_SOURCE_WINE
void start(void) {
    original_map();
    put((void*)0x6f34e0, 0x6cbb78);
    put((void*)0x6cbb7c, 2);
#else
int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections)/sizeof(*original_sections); ++i)
        copy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
             original_sections[i].size);
#endif
    assert(same(OWNER_SNAPSHOT_REFRESH_SITE, owner_snapshot_refresh_bytes, sizeof(owner_snapshot_refresh_bytes)));
    assert(same(OWNER_SNAPSHOT_SWAP_SITE, owner_snapshot_swap_bytes, sizeof(owner_snapshot_swap_bytes)));
    patch(SNAPSHOT_CLEAR_TILE, clear_tile);
    patch(SNAPSHOT_PLACE_TILE, place_tile);
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
    assert(*(u8*)OWNER_SNAPSHOT_REFRESH_SITE == 0xe9 && *((u8*)OWNER_SNAPSHOT_REFRESH_SITE+5) == 0x90);
    assert(*(u8*)OWNER_SNAPSHOT_SWAP_SITE == 0xe9);
    assert(OWNER_SNAPSHOT_REFRESH_SITE + 5 + get((const void*)(OWNER_SNAPSHOT_REFRESH_SITE + 1)) - (u32)dll < 0x100000);
    assert(OWNER_SNAPSHOT_SWAP_SITE + 5 + get((const void*)(OWNER_SNAPSHOT_SWAP_SITE + 1)) - (u32)dll < 0x100000);
#else
    patch(OWNER_SNAPSHOT_REFRESH_SITE, owner_snapshot_refresh_entry);
    patch(OWNER_SNAPSHOT_SWAP_SITE, owner_snapshot_swap_entry);
#endif
    u32 values[FIELDS] = {0}, counts[SNAPSHOT_COUNTS] = {0};
    for (u32 catalog = 0; catalog < CASES; ++catalog) {
        sample(0, catalog, values, counts);
        sample(1, catalog, values, counts);
    }
    for (u32 i = 0; i < FIELDS; ++i)
        assert(values[i]);
    for (u32 i = 0; i < SNAPSHOT_COUNTS; ++i)
        assert(counts[i]);
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE file = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    assert(file != (HANDLE)-1 && WriteFile(file, values, sizeof(values), &written, 0) &&
           written == sizeof(values) && CloseHandle(file));
    ExitProcess(0);
#else
    assert(!memcmp(counts, owner_snapshot_counts, sizeof(counts)));
    printf("{\"refresh_calls\":%u,", values[0]);
    printf("\"swap_calls\":%u,", values[1]);
    printf("\"expected_forwarded\":%u,", values[2]);
    printf("\"tile_clears\":%u,", values[3]);
    printf("\"tile_installs\":%u,", values[4]);
    printf("\"empty_swaps\":%u,", values[5]);
    printf("\"refreshed\":%u,", counts[0]);
    printf("\"swapped\":%u,", counts[1]);
    printf("\"forwarded\":%u,", counts[2]);
    printf("\"cleared\":%u,", counts[3]);
    printf("\"placed\":%u,", counts[4]);
    printf("\"second_route\":%u}\n", counts[5]);
    return 0;
#endif
}
