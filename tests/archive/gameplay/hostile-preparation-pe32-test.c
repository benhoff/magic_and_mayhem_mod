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

struct Fixture {
    u8 actor[0xe4b], config[0x5c9], source[0x8d], child[0x8d], groups[0x8d];
    u8 task[0x1b4], memories[8 * 48];
    u32 child_address, callbacks, owner, tick, flags;
};
static struct Fixture fixture, initial, expected;

static u32 THIS special_cell(void* actor) {
    assert(actor == fixture.actor && !fixture.task[PREPARATION_ELIGIBLE]);
    fixture.callbacks = fixture.callbacks * 4 + 1;
    return !!(fixture.flags & 16);
}
static u32 THIS distressed(void* actor) {
    assert(actor == fixture.actor && !fixture.task[PREPARATION_ELIGIBLE]);
    fixture.callbacks = fixture.callbacks * 4 + 2;
    return !!(fixture.flags & 128);
}
static u8* THIS build_groups(void* task, void* memory, u32 tick, u32 stale) {
    assert(task == fixture.task && memory == fixture.memories + fixture.owner * 48);
    assert(tick == fixture.tick && stale == 1 && !fixture.task[PREPARATION_ELIGIBLE]);
    fixture.callbacks = fixture.callbacks * 4 + 3;
    return fixture.groups;
}

static void initialise(u32 flags) {
    memset(&fixture, 0, sizeof(fixture));
    fixture.flags = flags;
    fixture.owner = (flags >> 9) & 3;
    fixture.tick = flags & 0x800 ? 0xffffffffu - flags % 22 : 100 + flags;
    put(fixture.actor + 4, 1);
    put(fixture.actor + 0x174, fixture.owner);
    put(fixture.actor + 0xac, (u32)fixture.config);
    put(fixture.actor + 0xe4, 100);
    put(fixture.actor + 0xde7, flags & 8 ? ~0u : 2);
    put(fixture.actor + 0x8f5, flags & 32 ? 1 : 0);
    put(fixture.actor + 0x936, flags & 1 ? 0 : fixture.owner & 1 ? 100 : (u32)-100);
    put(fixture.config, flags & 32 ? 24 : 17);
    put(fixture.source, !!(flags & 2));
    put(fixture.source + 0x35, (u32)fixture.actor);
    put(fixture.source + 0x39, flags & 4 ? (u32)fixture.child : 0);
    put(fixture.source + 0x89, 3);
    memset(fixture.source + 0x41, !(flags & 0x200), 8);
    put(fixture.child + 0x35, (u32)fixture.actor);
    put(fixture.child + 0x89, 3);
    fixture.child_address = (u32)fixture.child;
    put(fixture.groups + 0x29, (u32)&fixture.child_address);
    put(fixture.groups + 0x2d, (u32)&fixture.child_address + (flags & 256 ? 0 : 4));

    memset(fixture.task, 0xa5, sizeof(fixture.task));
    put(fixture.task, HOSTILE_PREPARATION_SLOT);
    put(fixture.task + PREPARATION_KIND, 6);
    put(fixture.task + 8, (u32)fixture.source);
    put(fixture.task + PREPARATION_OWNER, fixture.owner);
    put((void*)(0x643a80 + fixture.owner * 340), !(flags & 64));
    put((void*)(0x643a80 + fixture.owner * 340 + 12), 0);
    put((void*)0x644520, flags & 0x400 ? fixture.owner : 7);
    put((void*)0x6def58, (u32)fixture.actor);
    put((void*)0x6def5c, 1);
    put((void*)0x6df180, 1);
    put((void*)0x5d854c, 3);
    put((void*)0x6e1f64, 0);
}

static void run(void) {
    last_error = 123;
    const u32 vtable = get(fixture.task);
    ((HostilePrepare)get((void*)vtable))(fixture.task, fixture.source, fixture.memories, fixture.tick);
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
    assert(same(HOSTILE_PREPARATION_SLOT, hostile_preparation_slot_bytes,
                sizeof(hostile_preparation_slot_bytes)));
    replace_service(0x522690, &special_cell);
    replace_service(0x52a3a0, &distressed);
    replace_service(0x413330, &build_groups);
    for (u32 n = 0; n < 4096; ++n) {
        initialise(n);
        memcpy(&initial, &fixture, sizeof(initial));
        run();
        memcpy(&expected, &fixture, sizeof(expected));
        memcpy(&fixture, &initial, sizeof(initial));
        put((void*)HOSTILE_PREPARATION_SLOT, (u32)&hostile_preparation_entry);
        run();
        assert(!memcmp(&fixture, &expected, sizeof(fixture)));
        put((void*)HOSTILE_PREPARATION_SLOT, HOSTILE_PREPARATION_ORIGINAL);
    }
    assert(hostile_preparation_prepared && hostile_preparation_rejected);
    assert(hostile_preparation_forwarded == 2048);
    assert(hostile_preparation_prepared + hostile_preparation_rejected == 2048);
    printf("{\"cases\":4096,\"prepared\":%u,", hostile_preparation_prepared);
    printf("\"rejected\":%u,", hostile_preparation_rejected);
    printf("\"forwarded\":%u}\n", hostile_preparation_forwarded);
    return 0;
}
