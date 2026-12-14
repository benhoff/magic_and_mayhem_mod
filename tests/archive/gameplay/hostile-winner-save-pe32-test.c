#include "rts-controls-freestanding32.h"
#include "hostile-original-image.h"

typedef unsigned u32;
typedef unsigned char u8;
typedef void* HANDLE;
#define THIS __attribute__((thiscall))
typedef void (THIS *TaskSave)(void*);
static int selection_only;
static u32 last_error;
static u32 GetLastError(void) { return last_error; }
static void SetLastError(u32 error) { last_error = error; }
static int world(void) { return 1; }
static int readable(const void* p, u32 size) { return p && size; }
static int crowd_writable(u32 p, u32 size) { return readable((void*)p, size); }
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
#include "../runtime/rts-controls/hostile_candidate.h"
#include "../runtime/rts-controls/hostile_preparation.h"
#include "../runtime/rts-controls/hostile_winner_save.h"

struct Fixture {
    u8 task[WINNER_TASK_BYTES], source[0x8d], actor[0xe4b], target[0x8d];
    u32 values[128], previous[128], allocation[128];
    u32 events[4], event_count, error, fail_allocation;
};
static struct Fixture fixture, expected;

static void check_published_metadata(void) {
    assert(get(fixture.task + WINNER_SAVED_ROOT) == get(fixture.task + WINNER_ROOT));
    assert(get(fixture.task + WINNER_SAVED_RISK) == get(fixture.task + WINNER_RISK));
    assert(get(fixture.task + WINNER_SAVED_DURATION) == get(fixture.task + WINNER_DURATION));
}

static void release(void* address) {
    check_published_metadata();
    assert(fixture.event_count == 0 && (!address || address == fixture.previous));
    fixture.events[fixture.event_count++] = address ? 1 : 2;
    last_error = 71;
}

static void* allocate(u32 bytes) {
    check_published_metadata();
    assert(fixture.event_count == 1 && bytes <= sizeof(fixture.allocation));
    fixture.events[fixture.event_count++] = bytes;
    last_error = 72;
    if (fixture.fail_allocation)
        return 0;
    memset(fixture.allocation, 0x5c, sizeof(fixture.allocation));
    return fixture.allocation;
}

static void vector(u8* header, u32* words, u32 size, u32 capacity) {
    put(header + 4, (u32)words);
    put(header + 8, words ? (u32)(words + size) : 0);
    put(header + 12, words ? (u32)(words + capacity) : 0);
}

static void initialise(u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    memset(fixture.task, 0xa5, sizeof(fixture.task));
    const u32 mode = n % 8;
    const u32 owner = n / 64 % 4;
    put(fixture.task, HOSTILE_PREPARATION_SLOT);
    put(fixture.task + HOSTILE_KIND, 6);
    put(fixture.task + HOSTILE_SOURCE, (u32)fixture.source);
    put(fixture.task + HOSTILE_OWNER, owner);
    put(fixture.task + WINNER_ROOT, (u32)fixture.target);
    put(fixture.task + WINNER_RISK, 0xa5230000u + n * 37);
    put(fixture.task + WINNER_DURATION, n * 1770001u);
    put(fixture.source + 0x35, (u32)fixture.actor);
    put(fixture.actor + 4, 1);
    put(fixture.actor + 0xe4, 100);
    put(fixture.actor + 0x174, owner);
    put((void*)0x6def58, (u32)fixture.actor);
    put((void*)0x6df180, 1);
    put((void*)0x644520, mode == 4 ? owner : 7);
    put((void*)0x6e1f64, mode == 5);
    for (u32 i = 0; i < 128; ++i) {
        fixture.values[i] = (n * 6791u + i * 198319u) ^ 0x9f244ced;
        fixture.previous[i] = (n * 119u + i * 973u) ^ 0xff420340;
    }
    const u32 length = mode == 6 ? ((n >> 8) % 2 ? 0 : 71) : HOSTILE_FEATURE_COUNT;
    vector(fixture.task + HOSTILE_FEATURES, fixture.values, length, 128);
    static const u32 capacities[] = {0, 1, 23, 71, 72, 95, 126, 128};
    const u32 capacity = mode == 7 ? 128 : capacities[n / 8 % 8];
    vector(fixture.task + WINNER_SAVED_FEATURES,
           capacity ? (mode == 7 ? fixture.values : fixture.previous) : 0,
           capacity ? (n / 64 % (capacity + 1)) : 0, capacity);
}

static void run(void) {
    last_error = 37;
    const u8* table = (const u8*)get(fixture.task);
    ((TaskSave)get(table + 12))(fixture.task);
    fixture.error = last_error;
    check_published_metadata();
}

static void patch(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
}

int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    assert(same(HOSTILE_WINNER_SLOT, hostile_winner_slot_bytes, sizeof(hostile_winner_slot_bytes)));
    patch(0x597850, &allocate);
    patch(0x597870, &release);
    for (u32 n = 0; n < 4096; ++n) {
        initialise(n);
        run();
        memcpy(&expected, &fixture, sizeof(fixture));

        initialise(n);
        put((void*)HOSTILE_WINNER_SLOT, (u32)&hostile_winner_entry);
        run();
        assert(!memcmp(&fixture, &expected, sizeof(fixture)));
        put((void*)HOSTILE_WINNER_SLOT, HOSTILE_WINNER_ORIGINAL);
    }
    assert(hostile_winner_allocated == 1024 && hostile_winner_reused == 1024 &&
           hostile_winner_forwarded == 2048);

    /* Confirm that allocation failure cannot leave the released pointer in
     * the vector. The original has no safe result for this injected failure. */
    for (u32 n = 1; n <= 3; ++n) {
        initialise(n * 8);
        fixture.fail_allocation = 1;
        put((void*)HOSTILE_WINNER_SLOT, (u32)&hostile_winner_entry);
        run();
        const u8* saved = fixture.task + WINNER_SAVED_FEATURES;
        assert(fixture.event_count == 2 && fixture.events[0] == 1 &&
               fixture.events[1] == WINNER_VECTOR_BYTES && fixture.error == 72);
        assert(!get(saved + 4) && !get(saved + 8) && !get(saved + 12));
    }
    assert(hostile_winner_allocation_failures == 3);
    printf("{\"cases\":4096,\"allocated\":%u,", hostile_winner_allocated);
    printf("\"reused\":%u,", hostile_winner_reused);
    printf("\"forwarded\":%u,", hostile_winner_forwarded);
    printf("\"allocation_failure_controls\":%u}\n", hostile_winner_allocation_failures);
    return 0;
}
