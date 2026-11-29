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
#include "../runtime/rts-controls/actor_regional_support.h"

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
    WIZARD, RANGED, NARROW, FLYING_KIND18, BLOCKED, NO_ALLIANCE, OWNER_DISABLED,
    OWNER_SLOT_INVALID, NO_START, NO_HOME, SAME_REGION, DISCONNECTED, NO_CLEARANCE,
    WORLD_ABSENT, WRAPPED_STRENGTH, OWN_COMMANDER, MOVEMENT_FLAGS, VARIANTS,
    CATALOGS = 8, PRECISIONS = 3, ROUNDINGS = 4, CASES = VARIANTS*CATALOGS*PRECISIONS*ROUNDINGS,
    REGIONS = 6, REGION_BYTES = 660, BLOCKS = 12, BLOCK_BYTES = 1024,
    CENTER = 0x542810, CENTER_VECTOR = REGIONAL_MAP_TABLE + 0x6a0d,
};
typedef u32 (THIS *Support)(const u8*, u32, u32);
typedef long double (THIS *ProjectedSupport)(const u8*, u32);
static const u8 center_bytes[] = {0x83, 0xec, 0x38, 0x8b, 0x44, 0x24, 0x48};
static const u32 center_resume __asm__("mnm_actor_support_center_resume")
    __attribute__((used)) = CENTER + sizeof(center_bytes);

static struct Fixture {
    u8 actors[2][READINESS_ACTOR_BYTES], config[0x48], regions[REGIONS][REGION_BYTES];
    u32 pool[BLOCKS][BLOCK_BYTES/4], taken[BLOCKS], allocations, releases;
} fixture;
static struct Sample {
    u32 value, sentinel, error, cursors[4], allocations, releases, vector;
    u32 center_calls, center_result, from, to, center_middle;
    unsigned short status, control;
    u8 movement[22], extended[10];
} trace, reference[CASES][2];
static u32 variant, catalog, owner, querying_owner, initial_region;
static int projected;

static u32 hash(const void* data, u32 size, u32 value) {
    const u8* p = data;
    for (u32 i = 0; i < size; ++i)
        value = (value ^ p[i]) * 16777619u;
    return value;
}

static void* allocate(u32 size) {
    assert(size <= BLOCK_BYTES);
    for (u32 i = 0; i < BLOCKS; ++i) {
        if (fixture.taken[i])
            continue;
        fixture.taken[i] = 1;
        ++fixture.allocations;
        return memset(fixture.pool[i], 0, size);
    }
    assert(0);
    return 0;
}

static void release(void* memory) {
    if (!memory)
        return;
    const u32 offset = (u32)memory - (u32)fixture.pool;
    assert(offset % BLOCK_BYTES == 0 && offset / BLOCK_BYTES < BLOCKS && fixture.taken[offset/BLOCK_BYTES]);
    fixture.taken[offset/BLOCK_BYTES] = 0;
    ++fixture.releases;
}

static u32 THIS __attribute__((naked)) original_center(void* map, int first, int last,
                                                       const u8* movement, int* middle) {
    __asm__ volatile("subl $0x38, %esp\n movl 0x48(%esp), %eax\n jmp *mnm_actor_support_center_resume");
}

static u32 THIS observe_center(void* map, int first, int last, const u8* movement, int* middle) {
    assert((u32)map == REGIONAL_MAP_TABLE && first == (int)initial_region);
    assert(!trace.center_calls++ && GetLastError() == 0x385);
    trace.from = first;
    trace.to = last;
    copy(trace.movement, movement, sizeof(trace.movement));
    SetLastError(0x5428);
    const u32 result = original_center(map, first, last, movement, middle);
    trace.center_result = result;
    trace.center_middle = *middle;
    return result;
}

static void initialize(u32 which, u32 layout) {
    variant = which;
    catalog = layout;
    owner = catalog;
    querying_owner = catalog & 1 ? owner : owner ^ 1;
    initial_region = variant == NO_START ? ~0u : catalog & 2 ? 1 : 0;
    const u32 home = variant == NO_HOME ? ~0u : variant == SAME_REGION ? initial_region : REGIONS - 1;
    memset(&fixture, 0, sizeof(fixture));

    for (u32 row = 0; row < REGIONAL_OWNERS; ++row) {
        u8* target = (u8*)regional_owner(row);
        memset(target, 0, REGIONAL_OWNER_BYTES);
        const int in_fixture = row == querying_owner || row == owner;
        put(target, in_fixture && variant != OWNER_DISABLED);
        put(target + 12, variant == OWNER_SLOT_INVALID ? ~0u : variant == OWN_COMMANDER ? 0 : 1);
        target[24 + owner] = in_fixture && variant != NO_ALLIANCE ? 0x80 : 0;
        if (row == owner && owner != querying_owner)
            target[24 + querying_owner] = 1;
    }
    put((void*)READINESS_POOL, (u32)fixture.actors);
    put((void*)0x6def5c, 2);
    put((void*)REGIONAL_MAP_TABLE, (u32)fixture.regions);
    put((void*)(REGIONAL_MAP_TABLE + 4), REGIONS);
    put((void*)REGIONAL_REGION_COUNT, REGIONS - (catalog & 1));
    memset((void*)CENTER_VECTOR, 0, 16);
    put((void*)0x6c5494, 96);
    put((void*)0x6c5498, 128);

    u8* actor = fixture.actors[0];
    put(actor + READINESS_OWNER, owner);
    put(actor + READINESS_DEFINITION, (u32)fixture.config);
    put(actor + REGIONAL_ACTOR_REGION, variant == OWN_COMMANDER ? home : 3);
    put(fixture.actors[1] + REGIONAL_ACTOR_REGION, home);
    put(actor + 0x92a, 15 + catalog * 27); /* Movement scoring uses this previous contribution. */
    put(actor + 0x922, 1 + catalog * 37);
    const u32 strengths[] = {0, 499, 500, 0x13a01, 0x11404000, 0x0912ffff, 0x0fffff00, 0xefffefff};
    put(actor + READINESS_MANA, variant == WRAPPED_STRENGTH ? 0xffffff01u : strengths[catalog]);
    put(actor + REGIONAL_ACTOR_VALUE, variant == WRAPPED_STRENGTH ? 0x77777777u : 541u + catalog);
    put(actor + 0x7c, variant == BLOCKED);
    put(actor + 0xa8, variant == FLYING_KIND18 ? 18 : 4 + catalog);
    put(actor + 0x104, catalog & 1);
    put(actor + 0x108, variant == FLYING_KIND18);
    put(actor + 0x5ec, variant == MOVEMENT_FLAGS && catalog & 1 ? 14 : 0);
    actor[0x723] = variant == MOVEMENT_FLAGS && !(catalog & 1);
    const u32 wizards[] = {0, 24, 25, 26};
    put(fixture.config, variant == WIZARD ? wizards[catalog % 4] : 7);
    put(fixture.config + 8, 1 + catalog % 3);
    put(fixture.config + 12, variant == NO_CLEARANCE ? 28 : 2 + catalog);
    put(fixture.config + 0x34, variant == RANGED || variant == FLYING_KIND18 ? 3 : 0);
    put(fixture.config + 0x44, catalog % 4);

    for (u32 i = 0; i < REGIONS; ++i) {
        u8* region = fixture.regions[i];
        put(region + 4, (catalog & 1 ? (u32)-5 : 100) + 4*i);
        put(region + 8, (catalog & 2 ? 131 : (u32)-9) + i/2);
        put(region + 12, 2 + ((catalog & 4) ? i : 0));
        for (u32 j = 0; j < 4; ++j) {
            u8* edge = region + 16 + j*28;
            put(edge, j == 0 && i+1 < REGIONS && !(variant == DISCONNECTED && i == 2));
            put(edge+4, i+1);
            memset(edge+8, 20, 20);
        }
    }
    put((void*)0x689920, variant == WORLD_ABSENT ? 4 : 5);
#ifndef MNM_SOURCE_WINE
    world_ready = variant != WORLD_ABSENT;
#endif
}

static u32 readonly_state(void) {
    u32 digest = hash(fixture.actors, sizeof(fixture.actors), 2166136261u);
    digest = hash(fixture.config, sizeof(fixture.config), digest);
    digest = hash(fixture.regions, sizeof(fixture.regions), digest);
    return hash((const void*)REGIONAL_OWNER_TABLE, REGIONAL_OWNERS*REGIONAL_OWNER_BYTES, digest);
}

static void invoke(unsigned short control) {
    static const u32 sentinel = 0x3eaaaaab;
    memset(&trace, 0, sizeof(trace));
    __asm__ volatile("fninit\n fldcw %0\n flds %1" :: "m"(control), "m"(sentinel) : "st");
    u32 old_exception, exception;
    __asm__ volatile("movl %%fs:0, %0" : "=r"(old_exception));
    SetLastError(0x385);
    if (projected) {
        const long double value = ((ProjectedSupport)0x52a0f0)(fixture.actors[0], initial_region);
        __asm__ volatile("fstpt %0" : "=m"(trace.extended) : "t"(value) : "st");
    } else {
        trace.value = ((Support)ACTOR_SUPPORT_SITE)(fixture.actors[0], initial_region, querying_owner);
    }
    trace.error = GetLastError();
    __asm__ volatile("fnstsw %0\n fnstcw %1\n fstps %2\n movl %%fs:0, %3"
        : "=m"(trace.status), "=m"(trace.control), "=m"(trace.sentinel), "=r"(exception) :: "st");
    trace.status &= 0x38ff;
    assert(exception == old_exception && trace.control == control &&
           trace.sentinel == sentinel && (trace.status & 0x3800) == 0x3800);
    assert(trace.error == (trace.center_calls ? 0x5428u : 0x385u));
    copy(trace.cursors, (const void*)CENTER_VECTOR, sizeof(trace.cursors));
    trace.allocations = fixture.allocations;
    trace.releases = fixture.releases;
    const u32 start = get((const void*)(CENTER_VECTOR + 4));
    const u32 end = get((const void*)(CENTER_VECTOR + 8));
    assert(end - start <= BLOCK_BYTES);
    if (start)
        trace.vector = hash((const void*)start, end - start, 2166136261u);
}

static void compare(const struct Sample* expected) {
    const u8* a = (const u8*)expected;
    const u8* b = (const u8*)&trace;
    for (u32 i = 0; i < sizeof(trace); ++i) {
        if (a[i] == b[i])
            continue;
#ifdef MNM_SOURCE_WINE
        const u32 mismatch[] = {variant, catalog, projected, trace.control, i, a[i], b[i]};
        HANDLE file = CreateFileA("difference.bin", 0x40000000, 1, 0, 2, 0, 0);
        u32 written;
        WriteFile(file, mismatch, sizeof(mismatch), &written, 0);
        CloseHandle(file);
#else
        printf("variant %u ", variant);
        printf("catalog %u ", catalog);
        printf("projection %u ", projected);
        printf("control %u ", trace.control);
        printf("offset %u ", i);
        printf("stock %u ", a[i]);
        printf("native %u\n", b[i]);
#endif
        assert(0);
    }
}

enum { FIELDS = 6 };
static void run(int native, u32* values, u32* counts) {
    const unsigned short precision[] = {0, 0x200, 0x300};
    const u8 broad[22] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    u32 n = 0;
    for (u32 v = 0; v < VARIANTS; ++v) {
        for (u32 c = 0; c < CATALOGS; ++c) {
            for (u32 mode = 0; mode < PRECISIONS*ROUNDINGS; ++mode) {
                initialize(v, c);
                const u32 state = readonly_state();
                const unsigned short control = 0x7f | precision[mode/ROUNDINGS] | (mode%ROUNDINGS << 10);
                for (projected = 0; projected < 2; ++projected) {
                    invoke(control);
                    assert(readonly_state() == state);
                    if (native)
                        compare(&reference[n][projected]);
                    else {
                        reference[n][projected] = trace;
                        continue;
                    }
                    ++values[projected];
                    const int called = !projected || (v != OWNER_DISABLED &&
                        v != OWNER_SLOT_INVALID && v != OWN_COMMANDER);
                    const int forwarded = called && v == WORLD_ABSENT;
                    values[2] += !projected && trace.value != 0;
                    values[3] += trace.center_calls && !trace.center_result;
                    values[4] += forwarded;
                    values[5] += trace.center_calls && trace.movement[21];
                    if (forwarded)
                        ++counts[ACTOR_SUPPORT_FORWARDED];
                    else if (called) {
                        ++counts[ACTOR_SUPPORT_CALLS];
                        if (!trace.center_calls)
                            ++counts[ACTOR_SUPPORT_INELIGIBLE];
                        else {
                            const int is_broad = !memcmp(trace.movement, broad, sizeof(broad));
                            ++counts[is_broad ? ACTOR_SUPPORT_BROAD : ACTOR_SUPPORT_NARROW];
                            counts[ACTOR_SUPPORT_CONNECTED] += trace.center_result != 0;
                        }
                    }
                }
                release((void*)get((const void*)(CENTER_VECTOR + 4)));
                assert(fixture.allocations == fixture.releases);
                ++n;
            }
        }
    }
    assert(n == CASES);
    __asm__ volatile("fninit");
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
    attach_exception_segment();
#endif
    assert(same(ACTOR_SUPPORT_SITE, actor_support_bytes, sizeof(actor_support_bytes)));
    assert(same(CENTER, center_bytes, sizeof(center_bytes)));
    patch(0x597850, allocate);
    patch(0x597870, release);
    u8 jump[sizeof(center_bytes)];
    jump_bytes(CENTER, observe_center, jump, sizeof(jump));
    put_body(CENTER, jump, sizeof(jump));

    u32 values[FIELDS] = {0}, counts[ACTOR_SUPPORT_COUNTS] = {0};
    run(0, values, counts);
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000 && *(u8*)ACTOR_SUPPORT_SITE == 0xe9);
    assert(ACTOR_SUPPORT_SITE + 5 + get((const void*)(ACTOR_SUPPORT_SITE + 1)) - (u32)dll < 0x100000);
#else
    patch(ACTOR_SUPPORT_SITE, &actor_support_entry);
#endif
    run(1, values, counts);
    for (u32 i = 0; i < FIELDS; ++i)
        assert(values[i]);
    for (u32 i = 0; i < ACTOR_SUPPORT_COUNTS; ++i)
        assert(counts[i]);
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE file = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    assert(file != (HANDLE)-1 && WriteFile(file, values, sizeof(values), &written, 0) &&
           written == sizeof(values) && CloseHandle(file));
    ExitProcess(0);
#else
    assert(!memcmp(counts, actor_support_counts, sizeof(counts)));
    printf("{\"direct\":%u,", values[0]);
    printf("\"movement_scoring\":%u,", values[1]);
    printf("\"nonzero\":%u,", values[2]);
    printf("\"disconnected\":%u,", values[3]);
    printf("\"expected_forwarded\":%u,", values[4]);
    printf("\"descriptor_flags\":%u,", values[5]);
    printf("\"applied\":%u,", counts[ACTOR_SUPPORT_CALLS]);
    printf("\"ineligible\":%u,", counts[ACTOR_SUPPORT_INELIGIBLE]);
    printf("\"broad\":%u,", counts[ACTOR_SUPPORT_BROAD]);
    printf("\"narrow\":%u,", counts[ACTOR_SUPPORT_NARROW]);
    printf("\"connected\":%u,", counts[ACTOR_SUPPORT_CONNECTED]);
    printf("\"forwarded\":%u}\n", counts[ACTOR_SUPPORT_FORWARDED]);
    return 0;
#endif
}
