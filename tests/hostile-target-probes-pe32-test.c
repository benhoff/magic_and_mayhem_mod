#include "rts-controls-freestanding32.h"
#include "hostile-original-image.h"

typedef unsigned u32;
typedef unsigned char u8;
typedef void* HANDLE;
#define THIS __attribute__((thiscall))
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
#include "../runtime/rts-controls/hostile_candidate_hook.h"
#include "../runtime/rts-controls/hostile_preparation.h"
#include "../runtime/rts-controls/hostile_target_probes.h"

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

enum { REGION_BYTES = 660, MAX_REGIONS = 32, MAX_SLICES = 64, EXAMPLES = 512 };
static struct Fixture {
    u8 task[0x1b4], actor[0xe4b], config[0x5c9];
    u8 source[0x8d], root[0x8d], targets[5][0x8d];
    u32 children[5];
    u8 regions[MAX_REGIONS][REGION_BYTES];
    u32 used, allocations, releases, error;
    struct Allocation { u32 offset, size, origin; } allocation_log[1024];
    u32 arena[32768];
} fixture, expected;

static struct Slice {
    u32 budget, score, returned, target, phase, member_phase, remaining, state;
    unsigned short exceptions, control;
} original[MAX_SLICES], native[MAX_SLICES];

static const u32 original_success __asm__("test_probes_success") __attribute__((used)) = 0x4328b6;
static void __attribute__((naked)) record_candidate(void) {
    /* Observe both completion handoffs through the real original epilogue. */
    __asm__ volatile("movl 0x138(%esp), %eax\n movl $0x3f400000, (%eax)\n jmp *test_probes_success");
}

static void* allocate(u32 size) {
    const u32 words = (size + 3) / 4;
    assert(words && fixture.used + words <= sizeof(fixture.arena) / sizeof(*fixture.arena));
    u32* memory = fixture.arena + fixture.used;
    fixture.used += words;
    assert(fixture.allocations < sizeof(fixture.allocation_log) / sizeof(*fixture.allocation_log));
    fixture.allocation_log[fixture.allocations++] =
        (struct Allocation){(u8*)memory - (u8*)fixture.arena, words * 4,
                            (u32)__builtin_return_address(0)};
    return memory;
}

static void release(void* p) {
    if (p) {
        assert((u32)p >= (u32)fixture.arena && (u32)p < (u32)(fixture.arena + fixture.used));
        ++fixture.releases;
    }
}

static void patch(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
}

static u32 fingerprint(const void* p, u32 bytes, u32 value) {
    const u8* data = p;
    for (u32 i = 0; i < bytes; ++i)
        value = (value ^ data[i]) * 16777619;
    return value;
}

static u32 arena_fingerprint(u32 value) {
    const u8* arena = (const u8*)fixture.arena;
    for (u32 i = 0; i < fixture.allocations; ++i) {
        const struct Allocation* block = fixture.allocation_log + i;
        const u8* bytes = arena + block->offset;
        if (block->origin == 0x43e958 && block->size == 56) {
            /* Default search records copy two untouched stack words from
             * 0x43e0a0. The evaluator also copies them into each path row. */
            value = fingerprint(bytes, 28, value);
            value = fingerprint(bytes + 36, 20, value);
        } else if (block->origin == 0x43e3d6) {
            assert(!(block->size % 32));
            for (u32 row = 0; row < block->size; row += 32) {
                value = fingerprint(bytes + row, 8, value);
                value = fingerprint(bytes + row + 16, 16, value);
            }
        } else {
            value = fingerprint(bytes, block->size, value);
        }
    }
    return value;
}

static void initialize(u32 n) {
    const u32 count = 5 + n % (MAX_REGIONS - 4);
    const u32 mode = n % 8;
    memset(&fixture, 0, sizeof(fixture));
    for (u32 global = 0x5faf3c; global <= 0x5faf48; global += 4)
        put((void*)global, 0);
    ((void (THIS *)(u8*))0x41b010)(fixture.task + 0xec);
    /* Empty allocator objects in the original constructor copy stack bytes. */
    fixture.task[0x101] = fixture.task[0x102] = 0;
    fixture.task[0x111] = fixture.task[0x112] = 0;
    fixture.task[0x121] = fixture.task[0x131] = 0;
    put(fixture.actor + 4, 1);
    put(fixture.actor + 8, 2);
    put(fixture.actor + 12, 2);
    put(fixture.actor + 16, 2);
    put(fixture.actor + 0xe4, 100);
    put(fixture.actor + 0xf8, 1);
    put(fixture.actor + 0xa8, 17);
    put(fixture.actor + 0xac, (u32)fixture.config);
    put(fixture.actor + 0x174, 7);
    put(fixture.actor + 0xde7, mode == 4 ? 0xffffffff : 0);
    put(fixture.config, 1);
    put(fixture.config + 8, 1);
    put(fixture.config + 12, 1);
    put(fixture.config + 0x44, 3);
    put(fixture.config + 0x589, 24);
    put((void*)(0x6a5f80 + 17 * 0x5c9), 1);
    put((void*)0x6def58, (u32)fixture.actor);
    put((void*)0x6def5c, 1);
    put((void*)0x6df180, 1);
    put((void*)0x644520, mode == 5 ? 7 : 0);
    put((void*)0x6c5494, 32);
    put((void*)0x6c5498, 32);
    put((void*)0x6c549c, 8);
    put((void*)0x5e1780, 8);
    put((void*)0x6c5c84, 0);
    put((void*)0x5d854c, 3);
    put((void*)0x6e1f64, 0);
    put((void*)0x6eaf08, (u32)fixture.regions);
    put((void*)0x6eaf0c, count);
    for (u32 i = 0; i < count; ++i) {
        u8* region = fixture.regions[i];
        put(region + 4, i);
        put(region + 8, n % 32);
        put(region + 12, 2 + i % 3);
        put(region + 524, 1);
        region[644] = (i * 7 + n) % 20;
        if (i + 2 < count) {
            u8* edge = region + 16;
            put(edge, 4 + (i * 13 + n) % 60);
            put(edge + 4, i + 1);
            memset(edge + 8, 8, 20);
        }
    }
    for (u32 i = 0; i < 5; ++i) {
        fixture.children[i] = (u32)fixture.targets[i];
        put(fixture.targets[i] + 0x39, (u32)fixture.root);
        put(fixture.targets[i] + 0x19, i == 1 ? 0xffffffff : i == 2 ? count - 1 : i == 3 ? n % (count - 1) : 0);
    }
    if (mode == 3)
        fixture.children[2] = 0;
    put(fixture.targets[0] + 0x35, (u32)fixture.actor);
    memset(fixture.root + 0x41, 1, 8);
    memset(fixture.source + 0x41, 1, 8);
    put(fixture.root + 0x29, (u32)fixture.children);
    put(fixture.root + 0x2d, (u32)(fixture.children + 5));
    put(fixture.root + 0x31, (u32)(fixture.children + 5));
    put(fixture.source + 0x35, (u32)fixture.actor);
    put(fixture.source + 0x89, 3);
    put(fixture.task + HOSTILE_KIND, 6);
    put(fixture.task + HOSTILE_SOURCE, (u32)fixture.source);
    put(fixture.task + HOSTILE_OWNER, 7);
    fixture.task[PREPARATION_ELIGIBLE] = mode != 7;
    fixture.task[HOSTILE_EMITTED] = 1;
    fixture.task[PREPARATION_WIZARD] = mode == 2;
    put(fixture.task + PREPARATION_DEADLINE, mode == 1 ? 12 : 100);
    put(fixture.task + PREPARATION_GROUPS, (u32)fixture.root);
    put(fixture.task + PREPARATION_CURSOR, ((TaskSourceBegin)0x407920)(fixture.root));
}

static u32 run(u32 example, struct Slice* trace) {
    initialize(example);
    const unsigned short control = example % 8 == 6 ? 0x037f : 0x027f;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    last_error = 37;
    for (u32 slice = 0; slice < MAX_SLICES; ++slice) {
        const int tick = slice + 2;
        u32 budget[] = {0, 0, slice ? 1 + (example + slice) % 7 : 0};
        float score = -1.f;
        const u32 result = ((HostileNext)get((void*)HOSTILE_PROBES_SLOT))(
            fixture.task, &score, (u8*)budget, tick) & 255;
        unsigned short status, actual_control;
        __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(status), "=m"(actual_control));
        assert(actual_control == control);
        fixture.error = last_error;
        struct Slice* state = trace + slice;
        state->budget = budget[2];
        state->score = get(&score);
        state->returned = result;
        state->target = get(fixture.task + HOSTILE_TARGET);
        state->phase = get(fixture.task + PROBE_PHASE);
        state->member_phase = get(fixture.task + PROBE_MEMBER_PHASE);
        state->remaining = get(fixture.task + PROBE_REMAINING);
        state->exceptions = status & 0x38ff;
        state->control = actual_control;
        state->state = arena_fingerprint(
            fingerprint(&fixture, (u8*)fixture.arena - (u8*)&fixture, 2166136261u));
        if ((!state->target && !fixture.task[HOSTILE_EMITTED]) ||
            tick > (int)get(fixture.task + PREPARATION_DEADLINE) || example % 8 == 4 || example % 8 == 7)
            return slice + 1;
    }
    assert(0);
    return 0;
}

int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    attach_exception_segment();
    assert(same(HOSTILE_PROBES_SLOT, hostile_probes_slot_bytes, 4));
    assert(same(HOSTILE_PROBES_EXIT, hostile_probes_exit_bytes, sizeof(hostile_probes_exit_bytes)));
    assert(same(HOSTILE_CANDIDATE_SITE, hostile_candidate_bytes, sizeof(hostile_candidate_bytes)));
    patch(0x597850, &allocate);
    patch(0x597870, &release);
    patch(HOSTILE_CANDIDATE_SITE, &record_candidate);

    u32 slices = 0, completions = 0;
    for (u32 n = 0; n < EXAMPLES; ++n) {
        /* The shared exit shim must also replay displaced bytes for the
         * original path whenever the next slot forwards a call. */
        copy((void*)HOSTILE_PROBES_EXIT, hostile_probes_exit_bytes, sizeof(hostile_probes_exit_bytes));
        put((void*)HOSTILE_PROBES_SLOT, HOSTILE_PROBES_ORIGINAL);
        const u32 count = run(n, original);
        memcpy(&expected, &fixture, sizeof(fixture));
        patch(HOSTILE_PROBES_EXIT, &hostile_probes_exit);
        put((void*)HOSTILE_PROBES_SLOT, (u32)&hostile_probes_entry);
        const u32 actual = run(n, native);
        assert(actual == count);
        for (u32 i = 0; i < count; ++i) {
            if (memcmp(original + i, native + i, sizeof(original[0]))) {
                printf("case %u ", n);
                printf("slice %u\n", i);
                const u32* before = (const u32*)(original + i);
                const u32* after = (const u32*)(native + i);
                for (u32 k = 0; k < sizeof(original[0]) / 4; ++k) {
                    printf("expected %u ", before[k]);
                    printf("actual %u\n", after[k]);
                }
                assert(0);
            }
            completions += original[i].returned;
        }
        assert(!memcmp(&fixture, &expected, (u8*)fixture.arena - (u8*)&fixture));
        slices += count;
    }
    assert(hostile_probes_targets && hostile_probes_grants && hostile_probes_yields &&
           hostile_probes_candidates && hostile_probes_misses && hostile_probes_forwarded);
    printf("{\"cases\":%u,", EXAMPLES);
    printf("\"slices\":%u,", slices);
    printf("\"completions\":%u,", completions);
    printf("\"native_targets\":%u,", hostile_probes_targets);
    printf("\"native_grants\":%u,", hostile_probes_grants);
    printf("\"native_yields\":%u,", hostile_probes_yields);
    printf("\"native_candidates\":%u,", hostile_probes_candidates);
    printf("\"native_misses\":%u,", hostile_probes_misses);
    printf("\"forwarded\":%u}\n", hostile_probes_forwarded);
    return 0;
}
