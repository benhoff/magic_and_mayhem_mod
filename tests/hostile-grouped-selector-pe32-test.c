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

enum { CASES = 2048, EVALUATORS = 6, SCORES = 12, ACTOR_BYTES = 0xe4b };
static struct Fixture {
    u8 brain[0x12000], root[TASK_SOURCE_BYTES], children[4][TASK_SOURCE_BYTES];
    u8 actors[3][ACTOR_BYTES], evaluators[EVALUATORS][0x40], previous[0x37];
    u32 draw[252], budget[3], links[4], events[128], event_count, last_input;
    unsigned short control, stack;
} fixture, before, expected;

static u32* const rng = (u32*)0x6a29d8;
static void* const threshold = (void*)0x5d854c;
static u32 list[EVALUATORS], methods[4];
static u32 limits[EVALUATORS];
static float scores[EVALUATORS][SCORES];
static u32 first_owner, site_index, bias, save_flag, reject_one;
static const u8* previous;

static void event(u32 kind, u32 detail) {
    assert(fixture.event_count < sizeof(fixture.events) / sizeof(*fixture.events));
    fixture.events[fixture.event_count++] = kind << 24 | detail;
}

static void THIS prepare(void* object, void* source, void* snapshot, u32 tick) {
    u8* evaluator = object;
    assert(source == fixture.root && snapshot == fixture.brain + TASK_SNAPSHOT);
    assert(tick == 100 && get(evaluator + 8) == (u32)source);
    assert(get(evaluator + 0x27) == first_owner && get(threshold) == 3);
    const u32 index = get(evaluator + 0x30);
    put(evaluator + 0x34, 0);
    event(1, index);
}

static u32 THIS next_score(void* object, float* score, u8* budget, u32 tick) {
    u8* evaluator = object;
    const u32 index = get(evaluator + 0x30);
    const u32 index_in_scores = get(evaluator + 0x34);
    const u32 count = get(budget + 8);
    fixture.last_input = get(score);
    event(2, index << 16 | (count & 0xffff));
    assert(tick == 100 && index < EVALUATORS);
    if ((int)count <= 0 || index_in_scores == limits[index])
        return 0;
    put(evaluator + 0x34, index_in_scores + 1);
    put(budget + 8, count - 1);
    *score = scores[index][index_in_scores];
    return 1;
}

static void THIS save(void* object) {
    const u8* evaluator = object;
    const u32 cursor = get(evaluator + 0x34);
    assert(cursor);
    event(3, get(evaluator + 0x30) << 16 | cursor);
}

static u8* THIS owner_lookup(void* owners, u32 owner) {
    assert(owners == (void*)0x643a80 && owner == first_owner);
    event(4, owner);
    return 0;
}

static void source_vector(u8* node, u32* begin, u32 length) {
    put(node + TASK_SOURCE_BEGIN, (u32)begin);
    put(node + TASK_SOURCE_END, (u32)(begin + length));
    put(node + 0x31, (u32)(begin + length));
    memset(node + TASK_SOURCE_FREE, 1, 8);
}

static void initialize(u32 number) {
    const float sample[SCORES] = {
        -1, -.875f, -.5f, -0.0f, 0.0f, .5f, .75f, 1, 1,
        __builtin_nanf(""), __builtin_inff(), -__builtin_inff(),
    };
    const float biases[] = {0, -1.5f, -.875f, -.25f, 0x1p-25f, -0x1p-26f, .25f, -0.0f};
    const float old_scores[] = {-1.0f, 0.0f, .25f, .75f, 1.0f, -0.0f};
    const u32 count = number % (EVALUATORS + 1);
    memset(&fixture, 0, sizeof(fixture));

    const int grouped = number % 4 != 0;
    site_index = grouped ? 1 + number / 4 % 2 : 0;
    put((void*)0x5d854c, 3);
    put((void*)0x6def58, (u32)fixture.actors);
    put((void*)0x6def5c, 3);
    put((void*)0x6df180, 3);
    put((void*)0x644520, 0);
    first_owner = number % 19 == 4 ? 0 : 4;
    *(u8*)(0x643a80 + 0x18 + 4) = number % 23 == 7;
    put((void*)0x6e1f64, number % 13 == 7);
    put((void*)0x6a4910, 0);
    const int resident = number % 29 != 5;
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

    for (u32 i = 0; i < 3; ++i) {
        u8* actor = fixture.actors[i];
        put(actor, i);
        put(actor + 4, 1);
        put(actor + 0xe4, 10);
        put(actor + 0x174, first_owner);
        u8* leaf = fixture.children[i];
        put(leaf + TASK_SOURCE_ACTOR, (u32)actor);
        put(leaf + TASK_SOURCE_MODE, i == 0 && number & 16 ? 2 : 3);
        memset(leaf + TASK_SOURCE_FREE, 1, 8);
        fixture.links[i] = (u32)leaf;
    }

    u8* root = fixture.root;
    if (grouped && number & 8) {
        source_vector(fixture.children[3], fixture.links, 2);
        fixture.links[3] = (u32)fixture.children[3];
        source_vector(root, fixture.links + 2, 2);
    } else if (grouped) {
        source_vector(root, fixture.links, 3);
    } else {
        put(root + TASK_SOURCE_ACTOR, (u32)fixture.actors[0]);
        put(root + TASK_SOURCE_MODE, 3);
        memset(root + TASK_SOURCE_FREE, 1, 8);
    }
    if (number & 32)
        put(root + TASK_SOURCE_PARENT, (u32)fixture.children[3]);

    previous = site_index == 2 && number % 5 ? fixture.previous : 0;
    fixture.previous[0x15] = number % 7 == 1;
    fixture.previous[0x1a] = number % 7 == 2;
    put(fixture.previous + 0x27, first_owner);
    put(fixture.previous + 0xc, 20);
    put(fixture.previous + 0x10, 30 + number % 141);
    put(fixture.previous + 0x2f, number % 3);
    put(fixture.previous + 0x33, 30 + number % 21);
    task_write_score(fixture.previous + 0x1b, old_scores[number % 6]);
    task_write_score(fixture.previous + 0x2b, number & 64 ? .001f : .75f);
    bias = 0;
    if (site_index)
        task_write_score(&bias, biases[number / 11 % 8]);
    save_flag = number % 17 != 6;
    reject_one = site_index == 2;

    put(fixture.brain + TASK_EVALUATORS_BEGIN, (u32)list);
    put(fixture.brain + TASK_EVALUATORS_END, (u32)(list + count));
    put(fixture.brain + TASK_TICK, 100);
    task_write_score(fixture.brain + TASK_BEST, number % 7 == 4 ? 1.f : -2.f);
    fixture.brain[TASK_WEIGHTED] = number % 3 != 0;
    fixture.brain[TASK_RESET] = 1;
    for (u32 i = 0; i < count; ++i) {
        put(fixture.evaluators[i], (u32)methods);
        put(fixture.evaluators[i] + 0x30, i);
        limits[i] = (number + 3 * i) % (SCORES + 1);
        for (u32 j = 0; j < limits[i]; ++j)
            scores[i][j] = sample[(number / 7 + 2 * i + 5 * j) % SCORES];
    }
    fixture.draw[1] = 103;
    u32 seed = number + 11;
    for (u32 i = 2; i < 252; ++i) {
        seed = 1664525 * seed + 1013904223;
        fixture.draw[i] = seed;
    }
}

static u32 invoke(OriginalTaskSelector selector, unsigned short mode) {
    memcpy(rng, fixture.draw, sizeof(fixture.draw));
    put(threshold, 3);
    SetLastError(42);
    __asm__ volatile("fninit\n fldcw %0" :: "m"(mode));
    const u32 result = selector(fixture.brain, fixture.root, fixture.budget, bias,
                                 (void*)previous, save_flag, reject_one) & 255;
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(fixture.stack), "=m"(fixture.control));
    fixture.stack &= 0x3800;
    assert(fixture.control == mode && !fixture.stack && GetLastError() == 42);
    assert(get(threshold) == 3);
    memcpy(fixture.draw, rng, sizeof(fixture.draw));
    return result;
}

static void compare(u32 number, u32 slice, u32 answer, u32 reference) {
    if (answer == reference && !memcmp(&fixture, &expected, sizeof(fixture)))
        return;
    const u8* a = (const u8*)&expected;
    const u8* b = (const u8*)&fixture;
    u32 index = 0;
    while (index < sizeof(fixture) && a[index] == b[index])
        ++index;
    const u32 expected_byte = index < sizeof(fixture) ? a[index] : ~0u;
    const u32 actual_byte = index < sizeof(fixture) ? b[index] : ~0u;
#ifdef MNM_SOURCE_WINE
    const u32 mismatch[] = {number, slice, answer, reference, index, expected_byte, actual_byte};
    HANDLE file = CreateFileA("difference.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    WriteFile(file, mismatch, sizeof(mismatch), &written, 0);
    CloseHandle(file);
#else
    printf("case %u ", number);
    printf("slice %u ", slice);
    printf("answer %u ", answer);
    printf("reference %u ", reference);
    printf("offset %u ", index);
    printf("expected %u ", expected_byte);
    printf("actual %u\n", actual_byte);
#endif
    assert(0);
}

#ifndef MNM_SOURCE_WINE
static void fs_setup(void) {
    static u32 thread[1024];
    struct { u32 entry, base, limit, flags; } descriptor = {~0u, (u32)thread, 0xfffff, 0x51};
    int result;
    __asm__ volatile("int $0x80" : "=a"(result) : "0"(243), "b"(&descriptor) : "memory");
    assert(!result);
    const unsigned short selector = (unsigned short)((descriptor.entry << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
}
#endif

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
    fs_setup();
#endif
    assert(same(OWNER_TASK_CALL, owner_task_call_bytes, sizeof(owner_task_call_bytes)));
    assert(same(OWNER_TASK_SPLIT_CALL, owner_task_split_call_bytes, sizeof(owner_task_split_call_bytes)));
    assert(same(OWNER_TASK_MERGE_CALL, owner_task_merge_call_bytes, sizeof(owner_task_merge_call_bytes)));
    const u32 sites[] = {OWNER_TASK_CALL, OWNER_TASK_SPLIT_CALL, OWNER_TASK_MERGE_CALL};
#ifdef MNM_SOURCE_WINE
    const HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
#else
    for (u32 i = 0; i < 3; ++i)
        put((void*)(sites[i] + 1), (u32)&owner_task_entry - sites[i] - 5);
#endif
    OriginalTaskSelector hooks[3];
    for (u32 i = 0; i < 3; ++i) {
        assert(*(const u8*)sites[i] == 0xe8);
        hooks[i] = (OriginalTaskSelector)(sites[i] + 5 + get((const void*)(sites[i] + 1)));
#ifdef MNM_SOURCE_WINE
        assert(((u32)hooks[i] & ~0xfffffu) == ((u32)dll & ~0xfffffu));
#endif
        assert(hooks[i] == hooks[0]);
    }
    *(u8*)0x466870 = 0xe9;
    put((void*)0x466871, (u32)&owner_lookup - 0x466875);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)0x466870, 5));
#endif

    methods[0] = (u32)&prepare;
    methods[2] = (u32)&next_score;
    methods[3] = (u32)&save;
    for (u32 i = 0; i < EVALUATORS; ++i)
        list[i] = (u32)fixture.evaluators[i];

    u32 slices[3] = {0, 0, 0};
    for (u32 number = 0; number < CASES; ++number) {
        initialize(number);
        const unsigned short mode = number % 31 == 9 ? 0x037f : 0x027f;
        u32 slice = 0;
        do {
            fixture.budget[0] = 120;
            fixture.budget[1] = 0xa5a5a5a5u;
            fixture.budget[2] = 1 + (number + slice) % 7;
            fixture.event_count = 0;
            memcpy(&before, &fixture, sizeof(fixture));
            const u32 reference = invoke((OriginalTaskSelector)0x4284e0, mode);
            memcpy(&expected, &fixture, sizeof(fixture));
            memcpy(&fixture, &before, sizeof(fixture));
            const u32 answer = invoke(hooks[site_index], mode);
            compare(number, slice, answer, reference);
            ++slices[site_index];
            assert(++slice < 140);
        } while (!fixture.brain[TASK_RESET]);
    }

#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE report = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    const u32 counts[] = {CASES, slices[0], slices[1], slices[2]};
    u32 written;
    assert(report != (HANDLE)-1);
    assert(WriteFile(report, counts, sizeof(counts), &written, 0) && written == sizeof(counts));
    assert(CloseHandle(report));
    ExitProcess(0);
#else
    assert(owner_task_applied && owner_task_forwarded && owner_task_candidates);
    printf("{\"cases\":%u,", CASES);
    printf("\"direct_slices\":%u,", slices[0]);
    printf("\"split_slices\":%u,", slices[1]);
    printf("\"merge_slices\":%u,", slices[2]);
    printf("\"applied\":%u,", owner_task_applied);
    printf("\"forwarded\":%u,", owner_task_forwarded);
    printf("\"candidates\":%u,", owner_task_candidates);
    printf("\"saved_slices\":%u,", owner_task_saves);
    printf("\"completed_sweeps\":%u}\n", owner_task_sweeps);
    return 0;
#endif
}
