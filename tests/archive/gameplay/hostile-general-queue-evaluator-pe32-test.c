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
#include "../runtime/rts-controls/owner_task_selection.h"
#include "../runtime/rts-controls/source_queue.h"
#include "../runtime/rts-controls/general_queue_evaluator.h"

enum {
    PRIMARY, READY, SECONDARY, BOTH_EXHAUSTED, NO_OWNER, BUSY, NO_WIZARD,
    EMPTY_SOURCE, OTHER_FAMILY, MISSING_PRIMARY, MISSING_SECONDARY, PRIMARY_RESUME,
    SECONDARY_RESUME, REBOUND, TIMER_MODE, WORLD_ABSENT, COMPLETE_STAGE, VARIANTS,
    CASES = VARIANTS * 8, WORDS = 1024, ACTOR_BYTES = 0xe4b,
};
enum { PREPARE = 0x100, NEXT = 0x200, SAVE = 0x300, REFRESH = 0x400, INSTALL = 0x500 };
static struct Fixture {
    u8 brain[0x12000], nodes[4][TASK_SOURCE_BYTES], actors[4][ACTOR_BYTES];
    u8 evaluators[4][0x150], installed[0x38];
    u32 children[3], slots[4], definitions[4][8], scratch[4], pending[6];
    u32 blocks[3][2][WORDS], maps[3][4], budget[3], events[32], event_count;
    u32 mode, error;
    unsigned short status, control;
} fixture, reference[2];
static u32 variant, layout;

static void event(u32 value) {
    assert(fixture.event_count < sizeof(fixture.events) / sizeof(*fixture.events));
    fixture.events[fixture.event_count++] = value;
}

static void vector(u8* v, u32* begin, u32 count, u32 capacity) {
    put(v + 4, (u32)begin);
    put(v + 8, (u32)(begin + count));
    put(v + 12, (u32)(begin + capacity));
}

static void iterator(u8* iter, u32* block, u32 offset, u32* map_slot) {
    put(iter, (u32)block);
    put(iter + 4, (u32)(block + WORDS));
    put(iter + 8, (u32)(block + offset));
    put(iter + 12, (u32)map_slot);
}

static void deque(u32 which, const u8* source) {
    u8* queue = fixture.brain + SOURCE_GENERAL + 0x30 * which;
    const u32 crosses = (layout + which) & 1;
    const u32 start = crosses ? WORDS - 3 : 4;
    const u32 count = layout == 3 ? 1 : 6;
    u32* map = fixture.maps[which];
    u32* first = fixture.blocks[which][0];
    u32* second = fixture.blocks[which][1];
    map[1] = (u32)first;
    map[2] = (u32)second;
    iterator(queue + 4, first, start, map + 1);
    const u32 end = start + count;
    if (end >= WORDS)
        iterator(queue + 20, second, end - WORDS, map + 2);
    else
        iterator(queue + 20, first, end, map + 1);
    put(queue + 0x24, (u32)map);
    put(queue + 0x28, 4);
    put(queue + SOURCE_DEQUE_COUNT, count);
    for (u32 i = 0; i < count; ++i) {
        u32* slot = i + start < WORDS ? first + i + start : second + i + start - WORDS;
        const u32 match = layout == 6 ? 0 : layout == 3 || (i + which + layout) % 3 == 0;
        *slot = match ? (u32)source : (u32)fixture.nodes[0];
    }
}

static void THIS prepare(u8* evaluator, u8* source, void* snapshot, u32 tick) {
    assert(get(evaluator + 8) == (u32)source);
    assert(get(evaluator + 0x27) == (layout & 4 ? 3u : 2u));
    assert(snapshot == fixture.brain + TASK_SNAPSHOT && tick == 313);
    const u32 kind = get(evaluator + 4);
    assert(evaluator[0x149] == (kind == 14));
    event(PREPARE + kind);
    const u32 index = (evaluator - fixture.evaluators[0]) / sizeof(fixture.evaluators[0]);
    /* The original discard closes this scratch vector after exhausting an evaluator. */
    vector(evaluator + 0x37, fixture.scratch + index, 1, 1);
}

static u32 THIS next(u8* evaluator, float* score, u8* budget, u32 tick) {
    assert(score == (void*)(fixture.brain + TASK_BEST));
    assert(budget == (void*)fixture.budget && tick == 313);
    const u32 kind = get(evaluator + 4);
    event(NEXT + kind);
    ++evaluator[0x110];
    if (variant == TIMER_MODE || variant == PRIMARY_RESUME ||
        (kind == 14 && variant == SECONDARY_RESUME))
        --fixture.budget[2];
    put(score, 0x3f100000 + kind + evaluator[0x110]);
    const int candidate = (kind == 5 && (variant == PRIMARY || variant == NO_OWNER ||
                           variant == BUSY || variant == NO_WIZARD || variant == REBOUND ||
                           variant == WORLD_ABSENT || (variant == PRIMARY_RESUME && evaluator[0x110] == 2))) ||
                          (kind == 12 && variant == READY) ||
                          (kind == 14 && (variant == SECONDARY ||
                           (variant == SECONDARY_RESUME && evaluator[0x110] == 2)));
    /* A nonzero high byte is not a candidate. */
    return candidate ? 0x501 : 0x500;
}

static void THIS save(u8* evaluator) {
    event(SAVE + get(evaluator + 4));
    assert(fixture.brain[TASK_WEIGHTED] == 1);
}

static void THIS refresh(u8* brain) {
    assert(brain == fixture.brain && !brain[TASK_WEIGHTED]);
    event(REFRESH + get((void*)SOURCE_MODE));
}

static void THIS install(u8* brain, u8* source) {
    assert(brain == fixture.brain && !brain[TASK_WEIGHTED]);
    assert(get((void*)SOURCE_MODE) == 3);
    event(INSTALL + get(general_selected(brain) + 4));
    put(source + SOURCE_RECIPIENT, (u32)fixture.installed);
    if (variant == REBOUND)
        put((void*)get(brain + TASK_WINNER), (u32)fixture.evaluators[2]);
}

static void release(void* p) {
    assert((const u8*)p >= (const u8*)fixture.blocks &&
           (const u8*)p < (const u8*)(&fixture + 1));
    event((u32)p);
}

static void* vtable[] = {prepare, 0, next, save};

static u8* initialize(u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    variant = n % VARIANTS;
    layout = n / VARIANTS;
    put(fixture.brain, variant == OTHER_FAMILY);
    fixture.brain[GENERAL_KEEP_SNAPSHOT] = !!(layout & 1);
    fixture.brain[GENERAL_RESTART] = variant != COMPLETE_STAGE;
    put(fixture.brain + GENERAL_STAGE, variant == COMPLETE_STAGE ? 6 : 0x1234);
    fixture.brain[TASK_WEIGHTED] = 1;
    put(fixture.brain + TASK_BEST, 0xc0000000);
    put(fixture.brain + TASK_TICK, 313);
#ifdef MNM_SOURCE_WINE
    put((void*)0x6cbb7c, variant == WORLD_ABSENT ? 1 : 2);
#else
    world_ready = variant != WORLD_ABSENT;
#endif
    put((void*)SOURCE_MODE, layout % 3);
    put((void*)0x6e1f64, variant == TIMER_MODE);
    put((void*)0x6a4910, 0);
    for (u32 i = 0; i < 3; ++i) {
        fixture.definitions[i][0] = i == 1 && variant != NO_WIZARD ? 24 : 1;
        u8* actor = fixture.actors[i];
        put(actor + SOURCE_ACTOR_DEFINITION, (u32)fixture.definitions[i]);
        put(actor + 0x174, layout & 4 ? 3 : 2);
        put(actor + SOURCE_ACTOR_BUSY, variant == BUSY);
        u8* leaf = fixture.nodes[i];
        put(leaf + TASK_SOURCE_ACTOR, (u32)actor);
        put(leaf + TASK_SOURCE_MODE, variant == EMPTY_SOURCE ? 2 : 4);
        memset(leaf + TASK_SOURCE_FREE, layout & 2 ? 0 : 1, 8);
        fixture.children[i] = (u32)leaf;
    }
    u8* owner = fixture.actors[3];
    fixture.definitions[3][0] = 26;
    put(owner + SOURCE_ACTOR_DEFINITION, (u32)fixture.definitions[3]);
    put(owner + 0x174, ~0u);
    put(owner + 0x8c1, 100);
    put(owner + 0x922, variant == READY ? 100 : 0);
    put((void*)0x6def58, (u32)fixture.actors);
    put((void*)0x6def5c, 4);
    u8* record = (u8*)0x643a80 + (layout & 4 ? 3 : 2) * 340;
    put(record, variant != NO_OWNER);
    put(record + 0xc, 3);
    u8* source = fixture.nodes[3];
    memset(source + TASK_SOURCE_FREE, layout & 2 ? 0 : 1, 8);
    vector(source + 0x25, fixture.children, 3, 3);
    if (layout == 7 && (variant == PRIMARY || variant == READY)) {
        source = fixture.nodes[1];
    } else if (layout == 6) {
        /* Nest the first two leaves inside the second group. */
        u8* nested = fixture.nodes[2];
        put(nested + TASK_SOURCE_ACTOR, 0);
        vector(nested + 0x25, fixture.children, 2, 2);
        vector(source + 0x25, fixture.children + 2, 1, 1);
    }

    const u32 kinds[] = {14, 5, 12, 5};
    u32 size = 0;
    for (u32 i = 0; i < 4; ++i) {
        u8* evaluator = fixture.evaluators[i];
        put(evaluator, (u32)vtable);
        put(evaluator + 4, kinds[i]);
        if ((variant == MISSING_PRIMARY && kinds[i] == 5) ||
            (variant == MISSING_SECONDARY && kinds[i] == 14))
            continue;
        fixture.slots[size++] = (u32)evaluator;
    }
    vector(fixture.brain + 4, fixture.slots, size, 4);
    for (u32 i = 0; i < 3; ++i)
        deque(i, source);
    for (u32 i = 0; i < 6; ++i)
        fixture.pending[i] = (u32)(i % 2 ? source : fixture.nodes[3]);
    if (source == fixture.nodes[3])
        for (u32 i = 0; i < 6; i += 2)
            fixture.pending[i] = (u32)fixture.nodes[0];
    vector(fixture.brain + SOURCE_ROOTS_PENDING, fixture.pending, 6, 6);
    fixture.budget[0] = 19;
    fixture.budget[1] = 41;
    fixture.budget[2] = variant == BOTH_EXHAUSTED ? 8 : 1;
    return source;
}

static void put_body(u32 site, const u8* bytes, u32 size) {
    copy((void*)site, bytes, size);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)site, size));
#endif
}

static void patch(u32 site, const void* body) {
    u8 jump[5] = {0xe9};
    put(jump + 1, (u32)body - site - 5);
    put_body(site, jump, sizeof(jump));
}

static void invoke(u8* source) {
    SetLastError(123);
    const unsigned short control = 0x027f;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    ((void (THIS *)(u8*, u8*, u8*))GENERAL_EVALUATOR_SITE)(fixture.brain, source, (u8*)fixture.budget);
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=m"(fixture.status), "=m"(fixture.control));
    fixture.status &= 0x3800;
    fixture.mode = get((const void*)SOURCE_MODE);
    fixture.error = GetLastError();
    assert(fixture.error == 123 && fixture.control == control && !fixture.status);
}

static void compare(u32 n, u32 slice) {
    const u8* a = (const u8*)&reference[slice];
    const u8* b = (const u8*)&fixture;
    for (u32 i = 0; i < sizeof(fixture); ++i) {
        if (a[i] == b[i])
            continue;
#ifdef MNM_SOURCE_WINE
        const u32 mismatch[] = {n, slice, i, a[i], b[i]};
        HANDLE file = CreateFileA("difference.bin", 0x40000000, 1, 0, 2, 0, 0);
        u32 written;
        WriteFile(file, mismatch, sizeof(mismatch), &written, 0);
        CloseHandle(file);
#else
        printf("case %u ", n);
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
#endif
    assert(same(GENERAL_EVALUATOR_SITE, general_evaluator_bytes, sizeof(general_evaluator_bytes)));
    assert(same(GENERAL_EVALUATOR_CLEANUP, general_cleanup_bytes, sizeof(general_cleanup_bytes)));
#ifdef MNM_SOURCE_WINE
    put((void*)0x6f34e0, 0x6cbb78);
    put((void*)0x689920, 5);
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
#else
    patch(GENERAL_EVALUATOR_SITE, &general_evaluator_entry);
    *(u8*)(GENERAL_EVALUATOR_SITE + 5) = 0x90;
#endif
    u8 hook[sizeof(general_evaluator_bytes)];
    copy(hook, (const void*)GENERAL_EVALUATOR_SITE, sizeof(hook));
    assert(hook[0] == 0xe9 && hook[5] == 0x90);
#ifdef MNM_SOURCE_WINE
    assert((GENERAL_EVALUATOR_SITE + 5 + get(hook + 1)) - (u32)dll < 0x100000);
#endif
    patch(0x428f80, refresh);
    patch(0x4289e0, install);
    patch(0x597870, release);

    u32 slices = 0, completed = 0, retained = 0;
    for (u32 n = 0; n < CASES; ++n) {
        const u32 limit = n % VARIANTS == PRIMARY_RESUME || n % VARIANTS == SECONDARY_RESUME ? 2 : 1;
        put_body(GENERAL_EVALUATOR_SITE, general_evaluator_bytes, sizeof(hook));
        u8* source = initialize(n);
        for (u32 slice = 0; slice < limit; ++slice) {
            if (slice)
                fixture.budget[2] = 1;
            invoke(source);
            copy(&reference[slice], &fixture, sizeof(fixture));
        }

        put_body(GENERAL_EVALUATOR_SITE, hook, sizeof(hook));
        source = initialize(n);
        for (u32 slice = 0; slice < limit; ++slice) {
            if (slice)
                fixture.budget[2] = 1;
            invoke(source);
            compare(n, slice);
            ++slices;
            if (limit == 2 && !slice) {
                assert(!fixture.brain[GENERAL_RESTART] && !get(source + SOURCE_RECIPIENT));
                assert(get(fixture.brain + GENERAL_STAGE) ==
                       (variant == PRIMARY_RESUME ? GENERAL_PRIMARY_NEXT : GENERAL_SECONDARY_NEXT));
            }
            if (!get(source + SOURCE_RECIPIENT))
                continue;
            ++completed;
            const u32 kind = get(general_selected(fixture.brain) + 4);
            assert(fixture.brain[GENERAL_RESTART] && fixture.mode == 2 && !fixture.brain[TASK_WEIGHTED]);
            assert(fixture.installed[0x15] == (kind != 5));
            assert(get(fixture.brain + SOURCE_GENERAL + SOURCE_DEQUE_COUNT) == (layout == 3 ? 1 : 6));
            assert(get(fixture.brain + SOURCE_ROOTS_PENDING + SOURCE_VECTOR_END) ==
                   (u32)(fixture.pending + (kind == 14 ? 6 : 3)));
            retained += kind == 14;
        }
    }
    assert(completed == 80 && retained == 16);
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE file = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    const u32 values[] = {CASES, slices, completed, retained};
    u32 written;
    assert(file != (HANDLE)-1);
    assert(WriteFile(file, values, sizeof(values), &written, 0) && written == sizeof(values));
    assert(CloseHandle(file));
    ExitProcess(0);
#else
    for (u32 i = 0; i < GENERAL_COUNTS; ++i)
        assert(general_evaluator_counts[i]);
    printf("{\"cases\":%u,", CASES);
    printf("\"slices\":%u,", slices);
    printf("\"completed\":%u,", completed);
    printf("\"retained_specialized\":%u,", retained);
    printf("\"applied\":%u,", general_evaluator_counts[GENERAL_APPLIED]);
    printf("\"forwarded\":%u,", general_evaluator_counts[GENERAL_FORWARDED]);
    printf("\"kind5_prepared\":%u,", general_evaluator_counts[GENERAL_KIND5]);
    printf("\"kind12_prepared\":%u,", general_evaluator_counts[GENERAL_KIND12]);
    printf("\"kind14_prepared\":%u,", general_evaluator_counts[GENERAL_KIND14]);
    printf("\"yielded\":%u,", general_evaluator_counts[GENERAL_YIELDED]);
    printf("\"installed\":%u}\n", general_evaluator_counts[GENERAL_INSTALLED]);
    return 0;
#endif
}
