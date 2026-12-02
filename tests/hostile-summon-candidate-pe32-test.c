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
static int summon_quick_world(void) { return 0; }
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
#include "../runtime/rts-controls/spell_readiness.h"
/* The source fixture never opens a host channel. In Wine the loaded release DLL
 * executes that path against the actual Win32 imports and shared file. */
extern int WIN QueryPerformanceFrequency(void*);
extern int WIN QueryPerformanceCounter(void*);
extern HANDLE WIN CreateFileMappingA(HANDLE, void*, u32, u32, u32, const char*);
extern void* WIN MapViewOfFile(HANDLE, u32, u32, u32, u32);
extern int WIN UnmapViewOfFile(const void*);
extern u32 WIN SetFilePointer(HANDLE, int, int*, u32);
#include "../runtime/rts-controls/summon_candidate.h"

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

static void put_body(u32 site, const u8* bytes, u32 size) {
    copy((void*)site, bytes, size);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)site, size));
#endif
}

static void patch(u32 site, const void* body, u32 size) {
    u8 jump[8] = {0xe9, 0, 0, 0, 0, 0x90, 0x90, 0x90};
    put(jump + 1, (u32)body - site - 5);
    put_body(site, jump, size);
}

enum { CASES = 256, SLICES = 7, ACTORS = 8, SUMMON_ENTRY = 0x4422a0 };
typedef u8 (THIS *Enumerate)(u8*, float*, u32*, int);
static u8 task[SUMMON_WAIT + 4], actors[ACTORS][READINESS_ACTOR_BYTES];
static u8 root[TASK_SOURCE_BYTES], leaves[ACTORS][TASK_SOURCE_BYTES];
static u32 children[ACTORS], budget[3];
static u32 variant, slice, owner;
static u8* scratch;
static float score;
static struct Slice {
    u32 event_count, events[32], answer, budget[3], cursor, species, wait, score, error;
    unsigned short fpu_status, fpu_control;
} trace, reference[SLICES];

static void observe(u32 value) {
    assert(trace.event_count < sizeof(trace.events)/sizeof(*trace.events));
    trace.events[trace.event_count++] = value;
    SetLastError(value);
}

static u8* THIS construct(u8* actor) {
    assert(!scratch);
    scratch = actor;
    memset(actor, 0, READINESS_ACTOR_BYTES);
    observe(0x10);
    return actor;
}

static void THIS destroy(u8* actor) {
    assert(actor == scratch);
    scratch = 0;
    observe(0x60);
}

static void THIS describe(u8* actor, u32 species, u32 caster_owner, u32 extra) {
    assert(GetLastError() == 0x10);
    assert(actor == scratch && species == get(task + SUMMON_SPECIES) && caster_owner == owner && !extra);
    put(actor + 0xa8, species);
    observe(0x20 + species);
}

static int THIS load_profile(const void* config, u32 species, u32 name) {
    assert((u32)config == 0x6a5f80 + species * 0x5c9);
    assert(name == get((const void*)((variant & 1 ? 0x5c5b14 : 0x5c5aa4) + species*4)));
    observe(0x30 + !!(variant & 1));
    return (variant + slice) % 7 != 0;
}

static int WIN profile_message(u32 window, const char* text, const char* title, u32 flags) {
    assert(!window && (u32)text == 0x5d95a0 && (u32)title == 0x5d95c0 && flags == 0x42030);
    observe(0x32);
    return 1;
}

static long double THIS base_score(u8* self, u8* caster, u8* temporary,
                                   u32 friendly, u32 hostile, u32 group, u32 context) {
    assert(self == task && caster == actors[0] && temporary == scratch);
    assert(friendly == (u32)root && hostile == 0x714258 && group == 0x735619 && context == 0x759139);
    observe(0x40);
    observe(budget[2]);
    if (variant & 16) {
        put(caster + SUMMON_USED_CAPACITY, 21 + variant);
        put(temporary + 0xa8, 23);
    }
    static const long double scores[] = {
        0.95L, -0.95L, 0x1.000001p-1L, -0.24L, 0, 0x1p40L,
        __builtin_infl(), -__builtin_infl(), __builtin_nanl(""),
    };
    return scores[(variant + slice) % (sizeof(scores)/sizeof(*scores))];
}

static void THIS final_score(u8* self, u8* caster, u32 species, u8* score_input,
                             float* result, u32 summon) {
    assert(self == task && caster == actors[0] && score_input == scratch - 4 && result == &score && summon == 1);
    assert(get(score_input) == 0x425c0000);
    observe(0x50);
    observe(species);
    observe(get(score_input));
    observe(get(result));
    put(result, get(result) ^ (variant & 2));
}

static u32 species_for(u32 option) {
    const u32 species[] = {1, 7, 23, 21, 9};
    return species[(variant + option) % (sizeof(species)/sizeof(*species))];
}

static void initialize(u32 n) {
    variant = n;
    owner = (n / 3) % 8;
    memset(task, 0, sizeof(task));
    memset(root, 0, sizeof(root));
    memset(leaves, 0, sizeof(leaves));
    memset(actors, 0, sizeof(actors));

    const u32 count = n % 6;
    put(task + HOSTILE_KIND, 15);
    put(task + HOSTILE_OWNER, owner);
    put(task + HOSTILE_SOURCE, (u32)root);
    put(task + SUMMON_DEADLINE, n & 8 ? (u32)-7 : 100);
    put(task + SUMMON_CASTER, (u32)actors[0]);
    put(task + SUMMON_FRIENDLY, (u32)root);
    put(task + SUMMON_HOSTILE, 0x714258);
    put(task + SUMMON_GROUP, 0x735619);
    put(task + SUMMON_CONTEXT, 0x759139);
    put(task + SUMMON_COUNT, count);
    put(task + SUMMON_CURSOR, (n & 16) && count > 1);
    put(task + SUMMON_SPECIES, 0xdeadbeef);
    put(task + SUMMON_WAIT, 0xdeadbeef);
    for (u32 i = 0; i < count; ++i) {
        put(task + SUMMON_OPTIONS + 8 * i, species_for(i));
        put(task + SUMMON_OPTIONS + 8 * i + 4, 0x7ffffffe + i);
    }

    const u32 ally = (owner + 1) % 8, peer = (owner + 2) % 8;
    for (u32 i = 0; i < ACTORS; ++i) {
        const u32 actor_owner = !i ? owner : i % 2 ? ally : peer;
        put(actors[i], i + 1);
        put(actors[i] + READINESS_OWNER, actor_owner);
        put(actors[i] + READINESS_ACTIVE, i != 2);
        put(actors[i] + READINESS_HEALTH, i == 3 ? 0 : 100);
        put(actors[i] + 0x124, i == 4 ? 1 : 2);
        put(actors[i] + 0xa8, species_for((i + (n & 3)) % 5));
        put(actors[i] + 0x24 + 4 * owner, i == 5 || (n & 4) ? 0 : 1);
        put(leaves[i] + TASK_SOURCE_ACTOR, (u32)actors[i]);
        put(leaves[i] + TASK_SOURCE_MODE, 4);
        children[i] = (u32)leaves[i];
    }
    memset(root + TASK_SOURCE_FREE, 1, 8);
    for (u32 i = 0; i < ACTORS; ++i)
        memset(leaves[i] + TASK_SOURCE_FREE, 1, 8);
    put(root + TASK_SOURCE_BEGIN, (u32)children);
    put(root + TASK_SOURCE_END, (u32)(children + n % (ACTORS + 1)));
    put(actors[0] + SUMMON_USED_CAPACITY, n & 4 ? (u32)-3 : n % 17);
    put(actors[0] + SUMMON_MAX_CAPACITY, n & 32 ? n % 9 : 20);

    put((void*)(0x643a80 + ally*340 + 24 + owner), n & 32 ? 1 : 0);
    put((void*)(0x643a80 + peer*340 + 24 + owner), 0);
    put((void*)SOURCE_MODE, 0);
    put((void*)READINESS_POOL, (u32)actors);
    put((void*)READINESS_POOL_SIZE, n & 64 ? ACTORS : 0);
    put((void*)0x6def5c, ACTORS);
    *(u8*)0x6dbe9d = n & 1;
    put((void*)0x6e1f64, n % 41 == 1);
#ifndef MNM_SOURCE_WINE
    world_ready = n % 41 != 2;
#endif
    put((void*)0x689920, n % 41 == 2 ? 4 : 5);
    budget[0] = n;
    budget[1] = n ^ 0x80000000;
    budget[2] = n % 6;
    put(&score, 0x3f000000);
}

static void invoke(void) {
    memset(&trace, 0, sizeof(trace));
    const unsigned short control = variant % 41 == 3 ? 0x037f : 0x027f;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    const int deadline = (int)get(task + SUMMON_DEADLINE);
    const int tick = deadline + (variant % 5 == slice ? 1 : slice & 1 ? 0 : -1);
    const u32 cursor = get(task + SUMMON_CURSOR), old_budget = budget[2];
    const u32 previous_species = get(task + SUMMON_SPECIES), previous_wait = get(task + SUMMON_WAIT);
    u32 previous_exception, exception;
    __asm__ volatile("movl %%fs:0, %0" : "=r"(previous_exception));
    SetLastError(0xee);
    trace.answer = ((Enumerate)SUMMON_ENTRY)(task, &score, budget, tick);
    __asm__ volatile("fnstsw %0\n fnstcw %1\n movl %%fs:0, %2"
                     : "=m"(trace.fpu_status), "=m"(trace.fpu_control), "=r"(exception));
    trace.fpu_status &= 0x38ff;
    trace.error = GetLastError();
    assert(exception == previous_exception && !scratch && trace.fpu_control == control);
    assert(trace.events[0] == 0x10 && trace.events[trace.event_count - 1] == 0x60);
    assert(trace.answer == (cursor < get(task + SUMMON_COUNT) && tick <= deadline));
    assert(get(task + SUMMON_CURSOR) == cursor + trace.answer);
    assert(budget[2] == old_budget - trace.answer*2);
    trace.cursor = get(task + SUMMON_CURSOR);
    trace.species = get(task + SUMMON_SPECIES);
    trace.wait = get(task + SUMMON_WAIT);
    assert(trace.species == (trace.answer ? species_for(cursor) : previous_species));
    assert(trace.wait == (trace.answer ? get(task + SUMMON_OPTIONS + 8*cursor + 4) : previous_wait));
    trace.score = get(&score);
    copy(trace.budget, budget, sizeof(budget));
}

static void compare(const struct Slice* expected) {
    const u8* a = (const u8*)expected;
    const u8* b = (const u8*)&trace;
    for (u32 i = 0; i < sizeof(trace); ++i) {
        if (a[i] == b[i])
            continue;
#ifdef MNM_SOURCE_WINE
        const u32 mismatch[] = {variant, slice, i, a[i], b[i]};
        HANDLE file = CreateFileA("difference.bin", 0x40000000, 1, 0, 2, 0, 0);
        u32 written;
        WriteFile(file, mismatch, sizeof(mismatch), &written, 0);
        CloseHandle(file);
#else
        printf("case %u ", variant);
        printf("slice %u ", slice);
        printf("offset %u ", i);
        printf("expected %u ", a[i]);
        printf("actual %u\n", b[i]);
#endif
        assert(0);
    }
}

#ifdef MNM_SOURCE_WINE
void start(void) {
    original_map();
#else
int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, PROT_READ | PROT_WRITE | PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        copy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
             original_sections[i].size);
    attach_exception_segment();
#endif
    assert(same(SUMMON_CANDIDATE_SITE, summon_candidate_bytes, sizeof(summon_candidate_bytes)));
#ifdef MNM_SOURCE_WINE
    put((void*)0x6f34e0, 0x6cbb78);
    put((void*)0x6cbb7c, 2);
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
#else
    patch(SUMMON_CANDIDATE_SITE, &summon_candidate_entry, sizeof(summon_candidate_bytes));
#endif
    u8 hook[sizeof(summon_candidate_bytes)];
    copy(hook, (const void*)SUMMON_CANDIDATE_SITE, sizeof(hook));
    assert(hook[0] == 0xe9 && hook[5] == 0x90);
#ifdef MNM_SOURCE_WINE
    assert(SUMMON_CANDIDATE_SITE + 5 + get(hook + 1) - (u32)dll < 0x100000);
#endif
    patch(0x505db0, construct, 5);
    patch(0x505f70, destroy, 5);
    patch(0x522250, describe, 5);
    patch(0x5055a0, load_profile, 5);
    patch(0x40f1b0, base_score, 5);
    patch(0x40ec70, final_score, 5);
    put((void*)0x5c520c, (u32)&profile_message);

    u32 candidates = 0, expired = 0, profile_errors = 0, forwarded = 0, forwarded_candidates = 0;
    for (u32 n = 0; n < CASES; ++n) {
        put_body(SUMMON_CANDIDATE_SITE, summon_candidate_bytes, sizeof(hook));
        initialize(n);
        for (slice = 0; slice < SLICES; ++slice) {
            invoke();
            reference[slice] = trace;
        }

        put_body(SUMMON_CANDIDATE_SITE, hook, sizeof(hook));
        initialize(n);
        for (slice = 0; slice < SLICES; ++slice) {
            const u32 cursor = get(task + SUMMON_CURSOR);
            invoke();
            compare(&reference[slice]);
            candidates += trace.answer;
            expired += cursor < get(task + SUMMON_COUNT) && !trace.answer;
            const u32 fallback = n % 41 >= 1 && n % 41 <= 3;
            forwarded += fallback;
            forwarded_candidates += fallback && trace.answer;
            profile_errors += trace.answer && trace.events[3] == 0x32;
        }
    }
    assert(candidates && expired && profile_errors && forwarded_candidates);
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    const u32 values[] = {CASES, CASES*SLICES, candidates, expired, profile_errors, forwarded};
    HANDLE file = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    assert(file != (HANDLE)-1);
    assert(WriteFile(file, values, sizeof(values), &written, 0) && written == sizeof(values));
    assert(CloseHandle(file));
    ExitProcess(0);
#else
    assert(summon_candidate_counts[SUMMON_CANDIDATE_CALLS] == candidates - forwarded_candidates);
    assert(summon_candidate_counts[SUMMON_CANDIDATE_FORWARDED] == forwarded);
    assert(summon_candidate_counts[SUMMON_CANDIDATE_PENALTIES] != 0);
    printf("{\"cases\":%u,", CASES);
    printf("\"slices\":%u,", CASES*SLICES);
    printf("\"candidates\":%u,", candidates);
    printf("\"expired\":%u,", expired);
    printf("\"profile_errors\":%u,", profile_errors);
    printf("\"expected_forwarded\":%u,", forwarded);
    printf("\"emitted\":%u,", summon_candidate_counts[SUMMON_CANDIDATE_CALLS]);
    printf("\"exhausted\":%u,", summon_candidate_counts[SUMMON_CANDIDATE_EXHAUSTED]);
    printf("\"forwarded\":%u,", summon_candidate_counts[SUMMON_CANDIDATE_FORWARDED]);
    printf("\"penalties\":%u}\n", summon_candidate_counts[SUMMON_CANDIDATE_PENALTIES]);
    return 0;
#endif
}
