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
#include "../runtime/rts-controls/hostile_preparation.h"
#include "../runtime/rts-controls/hostile_memory_grouping.h"
#include "../runtime/rts-controls/hostile_task_install.h"
#include "../runtime/rts-controls/hostile_task_execution.h"

#ifndef MNM_SOURCE_WINE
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

#endif

enum {
    BASE_CASES = 2048, WIZARD_CASES = 2048, EXAMPLES = BASE_CASES + WIZARD_CASES, ACTOR_COUNT = 7, SOURCE_LIMIT = 3, TARGET_LIMIT = 3,
    MEMORY_BYTES = 0xe68, GROUP_BYTES = 0x8d, ACTOR_BYTES = 0xe4b,
    ATTACK = 1, MOVE, STOP, RELEASE,
    CASES = 0, WIZARD_SINGLETON, WIZARD_GROUP, WIZARD_BUSY_ATTACK, WIZARD_SPREAD_STOP,
    WIZARD_RANGED_OVERRIDE, WIZARD_WRAPPED, WIZARD_DIRTY, COVERAGE_FIELDS,
};

static u32 coverage[COVERAGE_FIELDS];

static struct Fixture {
    u8 actors[ACTOR_COUNT][ACTOR_BYTES], config[ACTOR_COUNT][0x5c9];
    u8 source[GROUP_BYTES], members[SOURCE_LIMIT][GROUP_BYTES];
    u8 root[GROUP_BYTES], wrappers[TARGET_LIMIT][GROUP_BYTES], targets[TARGET_LIMIT][GROUP_BYTES];
    u8 task[0x1b4], other[0x37], opposite[GROUP_BYTES];
    u8 rows[8 * EXECUTION_OWNER_ROW], head[MEMORY_BYTES], nil[MEMORY_BYTES];
    u8 records[TARGET_LIMIT][MEMORY_BYTES], region[660];
    u32 source_children[SOURCE_LIMIT], target_children[TARGET_LIMIT], wrapper_children[TARGET_LIMIT];
    u32 assigned[EXECUTION_TARGET_LIMIT], budget[3], result, activity, error, floating;
    u32 event_count, owner, tick;
    struct Event { u32 action, actor, args[6]; } events[8];
} fixture, expected;

static struct Event* command(u32 action, const u8* actor) {
    assert(fixture.event_count < sizeof(fixture.events) / sizeof(*fixture.events));
    assert(GetLastError() == 100 + fixture.event_count);
    struct Event* event = fixture.events + fixture.event_count++;
    SetLastError(100 + fixture.event_count);
    event->action = action;
    event->actor = actor ? get(actor) : 0;
    return event;
}

static void THIS attack(u8* actor, const u8* target) {
    struct Event* event = command(ATTACK, actor);
    event->args[0] = get(target);
    event->args[1] = execution_assigned[event->args[0]];
}

static void THIS move(u8* actor, u32 x, u32 y, u32 z, u32 force, u32 adjust, u32 other) {
    struct Event* event = command(MOVE, actor);
    event->args[0] = x;
    event->args[1] = y;
    event->args[2] = z;
    event->args[3] = force;
    event->args[4] = adjust;
    event->args[5] = other;
}

static void THIS stop(u8* actor, u32 force) {
    command(STOP, actor)->args[0] = force;
}

static void release(void* memory) {
    assert(!memory);
    command(RELEASE, 0);
}

static void patch_jump(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)address, 5));
#endif
}

static void group(u8* node, u8* parent, u8* actor, u32* children, u32 count, u32 rotation) {
    memset(node + 0x41, 1, 8);
    put(node + 0x3d, rotation);
    put(node + GROUP_ACTOR, (u32)actor);
    put(node + GROUP_PARENT, (u32)parent);
    put(node + 0x89, 3);
    if (count) {
        put(node + GROUP_BEGIN, (u32)children);
        put(node + GROUP_END, (u32)(children + count));
        put(node + GROUP_CAPACITY, (u32)(children + count));
    }
}

static void position(u8* fields, u32 x, u32 y, u32 z) {
    put(fields, x);
    put(fields + 4, y);
    put(fields + 8, z);
}

static void initialize(u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    const u32 mode = n % 16;
    const u32 rotation = n / 4 % 8;
    const u32 source_count = n / 16 % SOURCE_LIMIT + 1;
    const u32 target_count = n % 5 ? TARGET_LIMIT : 1;
    const u32 owner = fixture.owner = n / 17 % 6 + 1;
    const u32 tick = fixture.tick = n & 0x100 ? n + 31 : 0xffffffff - n % 11;
    u8* owner_row = (u8*)(0x643a80 + owner * 340);

    put((void*)0x6def58, (u32)fixture.actors);
    put((void*)0x6def5c, ACTOR_COUNT);
    put((void*)0x6df180, ACTOR_COUNT);
    put((void*)0x644520, mode == 14 ? owner : 0);
    memset((void*)(0x643a80 + 0x18), 0, 8);
    memset(owner_row + 0x18, 0, 8);
    owner_row[0x18] = mode == 7;
    owner_row[0x18 + owner] = 1;
    put(owner_row, 1);
    put(owner_row + 0xc, mode == 8 ? 6 : 0);
    put((void*)0x6c5494, n & 32 ? 32 : 64);
    put((void*)0x6c5498, n & 64 ? 32 : 64);
    put((void*)0x6c549c, 8);
    put((void*)0x6e1f64, mode == 15);
    const int resident = n < BASE_CASES || mode != 14;
#ifdef MNM_SOURCE_WINE
    put((void*)0x689920, resident ? 5 : 4);
#else
    world_ready = resident;
#endif
    put((void*)0x5d854c, 3);
    put((void*)0x6eaf08, (u32)fixture.region);
    put((void*)0x6eaf0c, 1);
    fixture.region[644] = 5 + n % 17;
    for (u32 i = 0; i < 7; ++i) {
        fixture.region[532 + i * 7 + 1] = n / 13 % 25;
        fixture.region[588 + owner * 7 + i] = n / 9 % 13;
    }
    put((void*)0x5faf1c, mode == 1 ? 0 : 300);
    for (u32 i = 0; i < EXECUTION_TARGET_LIMIT; ++i)
        execution_assigned[i] = n + i + 1;

    for (u32 i = 0; i < ACTOR_COUNT; ++i) {
        u8* actor = fixture.actors[i];
        put(actor, i);
        put(actor + 4, 1);
        position(actor + 8, (n + 7 * i) % 32, (n / 3 + 5 * i) % 32, (n + i) % 8);
        put(actor + 0xe4, 30 + (n + 11 * i) % 101);
        put(actor + 0xa8, n & 64 ? 17 : 18);
        put(actor + 0xac, (u32)fixture.config[i]);
        put(actor + 0xf8, (n / 32 + i) % 2);
        put(actor + 0x174, i < SOURCE_LIMIT || i == 6 ? owner : 0);
        put(actor + EXECUTION_THREAT, 40 + (n * 7 + 131 * i) % 501);
        put(actor + 0x64c, 0xffffffff);
        put(actor + 0x90e, (n / 8 + i) % 2);
        put(fixture.config[i], i < SOURCE_LIMIT ? 1 + (n / 32 + i) % 4 : 1);
    }
    if (mode == 8) {
        put(fixture.config[6], 0);
        put(fixture.actors[6] + 0xe4, 1);
        put(fixture.actors[6] + 0x922, 10000);
        put(fixture.config[6] + 0x18, 100);
    }
    if (mode == 2) {
        const u32 fields[] = {0x664, 0x668, 0x164, 0x932};
        put(fixture.actors[0] + fields[n / 16 % 4], 1);
    }
    if (mode == 3 || mode == 4) {
        put(fixture.opposite + 5, (u32)fixture.other);
        put(fixture.other + 4, mode == 3 ? 6 : 0x3b);
        put(fixture.actors[0] + 0x67c, (u32)fixture.opposite);
    }
    if (mode == 6)
        for (u32 i = 0; i < TARGET_LIMIT; ++i)
            put(fixture.actors[SOURCE_LIMIT + i] + 0xe4, 0);
    if (mode == 9) {
        put(fixture.actors[3] + 0x5ec, 3);
        put(fixture.actors[3] + 0x64c, 6);
        put(fixture.config[6], 24);
        put(fixture.config[4], 25);
    }
    if (mode == 10) {
        for (u32 i = 0; i < TARGET_LIMIT; ++i) {
            u8* actor = fixture.actors[SOURCE_LIMIT + i];
            put(actor + 0xe4, 10);
            put(actor + 0xf8, 0);
            put(actor + EXECUTION_THREAT, 10);
        }
    }
    if (mode == 11) {
        put(fixture.actors[3] + 0x5fc, 20);
        put(fixture.actors[3] + 0x6a8, 6);
        put(fixture.actors[6] + 0x664, 1);
    }
    if (mode == 12)
        put(fixture.config[0] + 0x34, 1);
    if (mode == 13)
        put(fixture.config[0], 0);

    if (n >= BASE_CASES) {
        const u32 classes[] = {0, 24, 25, 26};
        for (u32 i = 0; i < SOURCE_LIMIT; ++i) {
            put(fixture.config[i], classes[(n / 16 + i) % 4]);
            put(fixture.config[i] + 0x34, (n / 128 + i) % 5 == 0);
            if (mode == 9 && source_count > 1) {
                /* Keep two non-ranged wizards at very different distances. */
                put(fixture.config[i] + 0x34, i == 2);
                position(fixture.actors[i] + 8, i == 1 ? 43 : 24, 24, 0);
            }
            if (mode == 10)
                position(fixture.actors[i] + 8, (u32)(-8 - (int)i), 83 + i, 0);
        }
        if (mode == 2)
            put(fixture.actors[0] + (n / 16 % 4 == 3 ? 0x932 : 0x664), 1);
    }

    if (source_count == 1) {
        group(fixture.source, 0, fixture.actors[0], 0, 0, rotation);
    } else {
        for (u32 i = 0; i < source_count; ++i) {
            const u32 slot = n & 0x80 ? source_count - 1 - i : i;
            group(fixture.members[i], fixture.source, fixture.actors[slot], 0, 0, rotation);
            fixture.source_children[i] = (u32)fixture.members[i];
        }
        group(fixture.source, 0, 0, fixture.source_children, source_count, rotation);
    }
    put(fixture.source + 5, (u32)fixture.task);
    put(fixture.task, INSTALL_KIND6_VTABLE);
    put(fixture.task + 4, 6);
    put(fixture.task + INSTALL_SOURCE, (u32)fixture.source);
    put(fixture.task + INSTALL_OWNER, owner);
    put(fixture.task + EXECUTION_TARGETS, (u32)fixture.root);
    put(fixture.task + EXECUTION_RISK, mode == 1 ? 0 : 1000);

    group(fixture.root, 0, 0, fixture.target_children, target_count, rotation);
    position(fixture.root + GROUP_X, mode == 5 && n & 64 ? get(fixture.actors[0] + 8) : 24,
        mode == 5 && n & 64 ? get(fixture.actors[0] + 12) : 24,
        mode == 5 && n & 64 ? get(fixture.actors[0] + 16) : 0);
    put(fixture.nil + 0xe64, 1);
    put((void*)0x5faf4c, (u32)fixture.nil);
    put(fixture.rows + owner * EXECUTION_OWNER_ROW + 4, (u32)fixture.head);
    put(fixture.head, (u32)fixture.records[0]);
    put(fixture.head + 4, (u32)fixture.records[0]);
    put(fixture.head + 8, (u32)fixture.records[target_count - 1]);
    for (u32 i = 0; i < target_count; ++i) {
        const u32 target_slot = mode == 9 && i == 2 ? 3 : SOURCE_LIMIT + i;
        group(fixture.wrappers[i], fixture.root, 0, fixture.wrapper_children + i, 1, rotation);
        group(fixture.targets[i], fixture.wrappers[i], fixture.actors[target_slot], 0, 0, rotation);
        fixture.target_children[i] = (u32)fixture.wrappers[i];
        fixture.wrapper_children[i] = (u32)fixture.targets[i];
        const u32 key = 5 + i * 3;
        put(fixture.targets[i] + 9, key + (mode == 0 && i == 1));
        u8* memory = fixture.records[i];
        put(memory, (u32)fixture.nil);
        put(memory + 4, i ? (u32)fixture.records[i - 1] : (u32)fixture.head);
        put(memory + 8, i + 1 < target_count ? (u32)fixture.records[i + 1] : (u32)fixture.nil);
        put(memory + 12, key);
        put(memory + 20, mode == 5 ? tick - 1 : tick);
        put(memory + 24, target_slot);
        put(memory + 0xe64, 1);
    }
    fixture.budget[0] = 0x12345678;
    fixture.budget[1] = 0xabcdef;
    fixture.budget[2] = n & 64 ? n % 17 : 0x80000000 + n % 17;
}

static void run(u32 n, ExecutionBody body) {
    initialize(n);
    const unsigned short control = n % 16 == 0 && n & 0x100 ? 0x037f : 0x027f;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    SetLastError(100);
    fixture.result = (u8)body(fixture.task, fixture.rows, fixture.tick, (u8*)fixture.budget);
    unsigned short status, after;
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(status), "=m"(after));
    assert(after == control);
    fixture.floating = status & 0x38ff;
    fixture.activity = get((void*)0x5d854c);
    fixture.error = GetLastError();
    memcpy(fixture.assigned, execution_assigned, sizeof(fixture.assigned));
    assert(fixture.budget[2] == (n & 64 ? n % 17 : 0x80000000 + n % 17) - 8);
    assert(fixture.event_count && fixture.events[fixture.event_count - 1].action == RELEASE);
}

static int wizard_admitted(u32 n) {
    return n >= BASE_CASES && n % 16 < 14 && (n % 16 || !(n & 0x100));
}

static void cover_wizards(u32 n) {
    if (!wizard_admitted(n))
        return;
    const u32 number = n / 16 % SOURCE_LIMIT + 1;
    ++coverage[number == 1 ? WIZARD_SINGLETON : WIZARD_GROUP];
    if (n % 16 == 10)
        ++coverage[WIZARD_WRAPPED];
    if (get(fixture.actors[0] + 0x932)) {
        for (u32 i = 0; i < fixture.event_count; ++i)
            assert(fixture.events[i].action == RELEASE || fixture.events[i].actor != 0);
        ++coverage[WIZARD_DIRTY];
    }
    for (u32 i = 0; i < fixture.event_count; ++i) {
        const struct Event* event = &fixture.events[i];
        if (event->action == ATTACK && execution_busy(fixture.actors[event->actor]))
            ++coverage[WIZARD_BUSY_ATTACK];
        if (n % 16 == 9 && number > 1) {
            if (event->action == STOP && fixture.result)
                ++coverage[WIZARD_SPREAD_STOP];
            if (event->action == ATTACK && get(fixture.config[event->actor] + 0x34))
                ++coverage[WIZARD_RANGED_OVERRIDE];
        }
    }
}

#ifdef MNM_SOURCE_WINE
void start(void) {
    original_map();
    put((void*)0x6f34e0, 0x6cbb78);
    put((void*)0x6cbb7c, 2);
#else
int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections)/sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    attach_exception_segment();
#endif
    assert(same(HOSTILE_EXECUTION_SLOT, hostile_execution_slot_bytes, sizeof(hostile_execution_slot_bytes)));
    const ExecutionBody stock = (ExecutionBody)get((void*)HOSTILE_EXECUTION_SLOT);
    patch_jump(0x50af10, attack);
    patch_jump(0x50fd50, move);
    patch_jump(0x50fef0, stop);
    patch_jump(0x597870, release);
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000 && get((void*)HOSTILE_EXECUTION_SLOT) - (u32)dll < 0x100000);
#else
    put((void*)HOSTILE_EXECUTION_SLOT, (u32)hostile_execution_entry);
#endif
    for (u32 example = 0; example < EXAMPLES; ++example) {
        run(example, stock);
        memcpy(&expected, &fixture, sizeof(fixture));
#ifndef MNM_SOURCE_WINE
        const u32 applied = execution_applied;
#endif
        run(example, (ExecutionBody)get((void*)HOSTILE_EXECUTION_SLOT));
#ifndef MNM_SOURCE_WINE
        if (example >= BASE_CASES)
            assert(execution_applied - applied == (u32)wizard_admitted(example));
#endif
        if (memcmp(&expected, &fixture, sizeof(fixture))) {
#ifndef MNM_SOURCE_WINE
            printf("case %u\n", example);
            const u8* original = (const u8*)&expected;
            const u8* native = (const u8*)&fixture;
            for (u32 i = 0; i < sizeof(fixture); ++i) {
                if (original[i] != native[i]) {
                    printf("first differing byte %u\n", i);
                    printf("original %u\n", original[i]);
                    printf("native %u\n", native[i]);
                    break;
                }
            }
#endif
            assert(0);
        }
        ++coverage[CASES];
        cover_wizards(example);
    }
    for (u32 field = 0; field < COVERAGE_FIELDS; ++field)
        assert(coverage[field]);
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE file = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    assert(file != (HANDLE)-1 && WriteFile(file, coverage, sizeof(coverage), &written, 0) &&
           written == sizeof(coverage) && CloseHandle(file));
    ExitProcess(0);
#else
    assert(execution_applied + execution_forwarded == EXAMPLES && execution_forwarded);
    assert(execution_grouped && execution_attacks && execution_moves && execution_stops);
    assert(execution_blocked && execution_completed);
    printf("{\"cases\":%u,", coverage[CASES]);
    printf("\"wizard_singletons\":%u,", coverage[WIZARD_SINGLETON]);
    printf("\"wizard_groups\":%u,", coverage[WIZARD_GROUP]);
    printf("\"wizard_busy_attacks\":%u,", coverage[WIZARD_BUSY_ATTACK]);
    printf("\"wizard_spread_stops\":%u,", coverage[WIZARD_SPREAD_STOP]);
    printf("\"wizard_ranged_attacks\":%u,", coverage[WIZARD_RANGED_OVERRIDE]);
    printf("\"wizard_wrapped\":%u,", coverage[WIZARD_WRAPPED]);
    printf("\"wizard_dirty\":%u,", coverage[WIZARD_DIRTY]);
    printf("\"applied\":%u,", execution_applied);
    printf("\"grouped\":%u,", execution_grouped);
    printf("\"attacks\":%u,", execution_attacks);
    printf("\"moves\":%u,", execution_moves);
    printf("\"stops\":%u,", execution_stops);
    printf("\"blocked\":%u,", execution_blocked);
    printf("\"completed\":%u,", execution_completed);
    printf("\"forwarded\":%u}\n", execution_forwarded);
    return 0;
#endif
}
