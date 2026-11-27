#include "rts-controls-freestanding32.h"
#include "hostile-original-image.h"

typedef unsigned u32;
typedef unsigned char u8;
#define THIS __attribute__((thiscall))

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

typedef void* HANDLE;
static int selection_only;
static int world(void) { return 1; }
static int same(u32 p, const u8* bytes, u32 size) {
    return !memcmp((const void*)p, bytes, size);
}
static u32 last_error;
static u32 GetLastError(void) { return last_error; }
static void SetLastError(u32 error) { last_error = error; }
extern u32 GetEnvironmentVariableA(const char*, char*, u32);
extern HANDLE CreateFileA(const char*, u32, u32, void*, u32, u32, HANDLE);
extern int WriteFile(HANDLE, const void*, u32, u32*, void*);
extern int CloseHandle(HANDLE);
#include "../runtime/rts-controls/hostile_preparation.h"
#include "../runtime/rts-controls/hostile_memory_grouping.h"

enum { MAX_OBSERVATIONS = 125, BLOCK_COUNT = 2048, BLOCK_SIZE = 2048 };
static u8 arena[BLOCK_COUNT][BLOCK_SIZE] __attribute__((aligned(16)));
static u8 expected_arena[BLOCK_COUNT][BLOCK_SIZE];
static u8 thread_data[4096];
static struct State {
    u8 actor[0xe4b], source[0x8d], task[0x1b4], cache[48];
    u8 observations[MAX_OBSERVATIONS][0xe68], head[0xe68], nil[0xe68];
    u32 sizes[BLOCK_COUNT], events[65536], event_count, allocated, salt;
    u32 region_calls, line_calls, results[2];
} state, expected;

static void attach_exception_segment(void) {
    struct { u32 index, base, limit, flags; } descriptor = {
        ~0u, (u32)thread_data, 0xfffff, 0x51,
    };
    int result;
    __asm__ volatile("int $0x80" : "=a"(result) : "0"(243), "b"(&descriptor) : "memory");
    assert(!result);
    const unsigned short selector = (unsigned short)((descriptor.index << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
}

static void event(u32 value) {
    assert(state.event_count < sizeof(state.events) / sizeof(*state.events));
    state.events[state.event_count++] = value;
}

static void* allocate(u32 bytes) {
    assert(bytes <= BLOCK_SIZE && state.allocated < BLOCK_COUNT);
    const u32 index = state.allocated++;
    state.sizes[index] = bytes;
    event(bytes);
    return memset(arena[index], 0xa5, bytes);
}

static void release(void* address) {
    if (!address)
        return;
    const u32 offset = (u32)address - (u32)arena;
    assert(!(offset % BLOCK_SIZE) && offset / BLOCK_SIZE < state.allocated);
    event(0x10000000 | offset / BLOCK_SIZE);
}

static void check_movement(const u8* parameters) {
    assert(get(parameters) == 4 && get(parameters + 4) == 1 &&
           get(parameters + 8) == 1 && get(parameters + 12) == 3);
    for (u32 i = 16; i < 22; ++i)
        assert(!parameters[i]);
}

static u32 THIS regional(void* graph, int from, int to, const u8* parameters, int* middle) {
    assert(graph == (void*)0x6eaf08);
    check_movement(parameters);
    ++state.region_calls;
    event(0x20000000 | (u32)from << 8 | (u32)to);
    *middle = (from + to + (int)state.salt) % 16;
    return ((u32)(7 * from + 3 * to) + state.salt) % 5 != 0;
}

static u32 THIS line(void* map, int x, int y, int z, int tx, int ty, int tz, const u8* parameters) {
    assert(map == (void*)0x6c5490);
    check_movement(parameters);
    ++state.line_calls;
    event(0x30000000 | (u32)x << 12 | (u32)y << 6 | (u32)z);
    event(0x40000000 | (u32)tx << 12 | (u32)ty << 6 | (u32)tz);
    return ((u32)(x + ty) + state.salt) % 3 != 0;
}

static void initialise(u32 n) {
    memset(&state, 0, sizeof(state));
    state.salt = n;
    const u32 count = n == 960 || n == 1023 ? MAX_OBSERVATIONS : n % 19;
    const u32 head = (u32)state.head, nil = (u32)state.nil;
    const u32 owner = (n >> 2) & 3;
    put(state.task + PREPARATION_KIND, 6);
    put(state.task + 8, (u32)state.source);
    put(state.task + PREPARATION_OWNER, owner);
    put(state.source + GROUP_ACTOR, (u32)state.actor);
    put(state.actor + 4, 1);
    put(state.actor + 0xe4, 100);
    put(state.actor + 0x174, owner);
    put((void*)0x644520, n & 1 ? owner : 7);
    put((void*)0x6def58, (u32)state.actor);
    put((void*)0x6df180, 1);
    put((void*)0x6e1f64, (n >> 5) & 1);
    put((void*)0x5d854c, 3);
    put((void*)0x6c5494, 32);
    put((void*)0x6c5498, 32);
    put((void*)0x6c549c, 8);
    put((void*)0x5faf4c, nil);
    put(state.cache + 4, head);
    put(state.head, count ? (u32)state.observations[0] : head);
    put(state.head + 4, count ? (u32)state.observations[0] : nil);
    put(state.head + 8, count ? (u32)state.observations[count - 1] : head);
    put(state.nil + 0xe64, 1);
    memset((void*)(0x643a80 + 340 * owner + 0x18), 0, 8);
    ((u8*)(0x643a80 + 340 * owner + 0x18))[5] = n % 7 == 0;
    for (u32 i = 0; i < count; ++i) {
        u8* record = state.observations[i];
        put(record, nil);
        put(record + 4, i ? (u32)state.observations[i - 1] : head);
        put(record + 8, i + 1 < count ? (u32)state.observations[i + 1] : nil);
        put(record + 12, 3 * i + 5);
        put(record + 16, 100 - (n % 11 == 0 ? 99000 : n % 23 + i));
        put(record + 20, (n + i) % 4 ? 100 : 99);
        put(record + 24, i);
        put(record + 32, (n + 5 * i) % 32);
        put(record + 36, (n / 5 + 3 * i) % 32);
        put(record + 40, i % 7);
        put(record + 0xfc, (n + i) % 9 ? 100 : 0);
        put(record + 0x18c, 4 + i % 2);
        put(record + 0x11c, (n + i) % 5 == 0);
        put(record + 0xdff, (n + i) % 5 ? i % 16 : ~0u);
        put(record + 0xb7b, 1 + n % 7);
        put(record + 0xe64, 1);
    }
}

static void run(u32 n) {
    const PreparationBuildGroups grouping = (PreparationBuildGroups)0x413330;
    const u32 bank = (n >> 1) & 1;
    last_error = 123;
    state.results[0] = (u32)grouping(state.task, state.cache, 100, bank);
    const u32 reachability = state.region_calls + state.line_calls;
    const u32 applied = hostile_grouping_applied, forwarded = hostile_grouping_forwarded;
    state.results[1] = (u32)grouping(state.task, state.cache, 101, bank);
    assert(state.region_calls + state.line_calls == reachability);
    assert(hostile_grouping_applied == applied && hostile_grouping_forwarded == forwarded);
    assert(state.results[0] && state.results[1] && state.results[0] != state.results[1]);
    assert(last_error == 123);
}

static void replace_service(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
}

int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    attach_exception_segment();
    assert(same(HOSTILE_GROUPING_SITE, hostile_grouping_bytes, sizeof(hostile_grouping_bytes)));
    replace_service(0x597850, &allocate);
    replace_service(0x597870, &release);
    replace_service(0x542810, &regional);
    replace_service(0x4f4ba0, &line);
    u32 region_calls = 0, line_calls = 0;
    for (u32 n = 0; n < 1024; ++n) {
        initialise(n);
        run(n);
        memcpy(&expected, &state, sizeof(state));
        for (u32 i = 0; i < state.allocated; ++i)
            memcpy(expected_arena[i], arena[i], state.sizes[i]);

        initialise(n);
        replace_service(HOSTILE_GROUPING_SITE, &hostile_grouping_entry);
        memset((void*)(HOSTILE_GROUPING_SITE + 5), 0x90, sizeof(hostile_grouping_bytes) - 5);
        run(n);
        assert(!memcmp(&state, &expected, sizeof(state)));
        for (u32 i = 0; i < state.allocated; ++i)
            assert(!memcmp(arena[i], expected_arena[i], state.sizes[i]));
        memcpy((void*)HOSTILE_GROUPING_SITE, hostile_grouping_bytes, sizeof(hostile_grouping_bytes));
        region_calls += state.region_calls;
        line_calls += state.line_calls;
    }
    assert(hostile_grouping_applied == 256 && hostile_grouping_forwarded >= 768);
    assert(region_calls && line_calls && hostile_grouping_merges);
    printf("{\"cases\":1024,\"cache_hits\":1024,\"applied\":%u,", hostile_grouping_applied);
    printf("\"forwarded\":%u,", hostile_grouping_forwarded);
    printf("\"merges\":%u,", hostile_grouping_merges);
    printf("\"regional_calls\":%u,", region_calls);
    printf("\"line_calls\":%u}\n", line_calls);
    return 0;
}
