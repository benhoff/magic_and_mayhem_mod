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
#include "../runtime/rts-controls/spell_readiness.h"
#include "../runtime/rts-controls/source_queue.h"
#include "../runtime/rts-controls/hostile_memory_grouping.h"
#include "../runtime/rts-controls/hostile_task_install.h"
#include "../runtime/rts-controls/hostile_task_execution.h"
enum { MEMORY_MARKED = 0x14, MEMORY_OWNERS = 8 };
#include "../runtime/rts-controls/task_target_refresh.h"
#include "../runtime/rts-controls/group_task_execution.h"


enum {
    ORDINARY, RISK_FIRST, RISK_SECOND, OWNER_RETREAT, FREE_WIZARD_MEMBER, EFFECT_ENDED,
    LEADER_FILTERED, OTHER_TASK, PLACEHOLDER_TASK, MOVEMENT_BUSY, WIZARD_BUSY,
    LEADER_GOAL_LOCK, NEAR_GOALS, EMPTY_GROUP, ALIASED_LEADER, WORLD_ABSENT,
    OTHER_BUDGET_MODE, EFFECT_REBOUND, WRAPPED_POWER, VARIANTS,
    LAYOUTS = 16, SLICES = 10, MEMBERS = 4, OWNER_ACTOR = MEMBERS, ACTORS = MEMBERS + 1,
    POWER = 1, MOVE, STOP,
};
static struct Fixture {
    u8 actors[ACTORS][READINESS_ACTOR_BYTES], definitions[ACTORS][0x40];
    u8 task[0x190], effects[2][0x14], active[8], rows[20];
    u8 root[TASK_SOURCE_BYTES], nested[TASK_SOURCE_BYTES], leaves[MEMBERS][TASK_SOURCE_BYTES];
    u8 leader[TASK_SOURCE_BYTES], other[TASK_SOURCE_BYTES];
    u32 children[MEMBERS], inner[MEMBERS], budget[3], raw[MEMBERS], adjusted[MEMBERS];
    u32 event_count, answer, error;
    struct Event { u32 type, actor, args[6]; } events[24];
    unsigned short status, control;
} fixture, reference[SLICES];
static u32 variant, layout, kind, visit;

static struct Event* event(u32 type, const u8* actor) {
    const u32 id = get(actor);
    assert(id < MEMBERS && fixture.event_count < sizeof(fixture.events)/sizeof(*fixture.events));
    assert(GetLastError() == 200 + fixture.event_count);
    struct Event* record = fixture.events + fixture.event_count++;
    SetLastError(200 + fixture.event_count);
    record->type = type;
    record->actor = id;
    return record;
}

static u32 THIS power(const u8* actor, u32 adjusted) {
    struct Event* record = event(POWER, actor);
    assert(adjusted <= 1);
    record->args[0] = adjusted;
    record->args[1] = adjusted ? fixture.adjusted[record->actor] : fixture.raw[record->actor];
    return record->args[1];
}

static void THIS move(u8* actor, u32 x, u32 y, u32 z, u32 force, u32 adjust, u32 other) {
    struct Event* record = event(MOVE, actor);
    record->args[0] = x;
    record->args[1] = y;
    record->args[2] = z;
    record->args[3] = force;
    record->args[4] = adjust;
    record->args[5] = other;
    put(actor + GROUP_EXECUTION_ACTOR_GOAL, x);
    put(actor + GROUP_EXECUTION_ACTOR_GOAL + 4, y);
    put(actor + GROUP_EXECUTION_ACTOR_GOAL + 8, z);
    if (kind == 13 && variant == EFFECT_REBOUND && record->actor != 0)
        put(fixture.task + KIND13_EXECUTION_EFFECT, (u32)fixture.effects[1]);
}

static void THIS stop(u8* actor, u32 force) {
    struct Event* record = event(STOP, actor);
    record->args[0] = force;
}

static void patch_jump(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)address, 5));
#endif
}

static void group(u8* source, u8* parent, u8* actor, const u32* children, u32 count) {
    memset(source + TASK_SOURCE_FREE, 1, 8);
    put(source + TASK_SOURCE_PARENT, (u32)parent);
    put(source + TASK_SOURCE_ACTOR, (u32)actor);
    put(source + TASK_SOURCE_MODE, 3);
    put(source + 0x3d, layout % 8);
    if (count) {
        put(source + TASK_SOURCE_BEGIN, (u32)children);
        put(source + TASK_SOURCE_END, (u32)(children + count));
    }
    if (layout & 8)
        memset(source + TASK_SOURCE_FREE, 0, 5);
}

static void position(u8* point, u32 x, u32 y, u32 z) {
    put(point, x);
    put(point + 4, y);
    put(point + 8, z);
}

static void initialize(u32 n, u32 task_kind) {
    memset(&fixture, 0, sizeof(fixture));
    variant = n % VARIANTS;
    layout = n / VARIANTS;
    kind = task_kind;
    const u32 owner = layout % 8;
    const u32 x = layout & 1 ? (u32)-7 : 7, y = layout & 2 ? 327 : 9, z = 32;
    for (u32 i = 0; i < ACTORS; ++i) {
        u8* actor = fixture.actors[i];
        u8* definition = fixture.definitions[i];
        const int wizard = i == OWNER_ACTOR || (variant == FREE_WIZARD_MEMBER && i == 1) ||
                           (variant == WIZARD_BUSY && i < 2);
        put(actor, i);
        put(actor + READINESS_DEFINITION, (u32)definition);
        put(actor + READINESS_OWNER, owner);
        put(actor + READINESS_HEALTH, wizard ? 30 : 80);
        put(actor + 0x90e, 1u - (layout & 1));
        put(actor + 0xa8, i == 2 ? 18u : 23u);
        put(definition, wizard ? 24 + (i % 3) : 7);
        put(definition + 0x18, 120);
        position(actor + GROUP_EXECUTION_ACTOR_POSITION, x + i, y, z);
        position(actor + GROUP_EXECUTION_ACTOR_GOAL, x + 40 + i, y, z);
        if (i == OWNER_ACTOR)
            continue;
        fixture.raw[i] = 120;
        fixture.adjusted[i] = 80;
        if (variant == RISK_FIRST || (variant == RISK_SECOND && i == 1))
            fixture.adjusted[i] = fixture.raw[i];
        if (variant == WRAPPED_POWER) {
            fixture.raw[i] = 0x80000002u;
            fixture.adjusted[i] = 0x7ffffffdu;
        }
        group(fixture.leaves[i], fixture.root, actor, 0, 0);
        fixture.children[i] = (u32)fixture.leaves[i];
    }
    if (variant == EFFECT_REBOUND) {
        fixture.children[0] = (u32)fixture.leaves[1];
        fixture.children[1] = (u32)fixture.leaves[0];
    }
    u32 count = variant == EMPTY_GROUP ? 0 : MEMBERS;
    if (variant == ALIASED_LEADER) {
        group(fixture.root, 0, fixture.actors[0], 0, 0);
    } else if (count && layout & 4) {
        fixture.inner[0] = fixture.children[2];
        fixture.inner[1] = fixture.children[3];
        group(fixture.nested, fixture.root, 0, fixture.inner, 2);
        put(fixture.leaves[2] + TASK_SOURCE_PARENT, (u32)fixture.nested);
        put(fixture.leaves[3] + TASK_SOURCE_PARENT, (u32)fixture.nested);
        fixture.children[2] = (u32)fixture.nested;
        group(fixture.root, 0, 0, fixture.children, count - 1);
    } else {
        group(fixture.root, 0, 0, fixture.children, count);
    }
    if (variant == ALIASED_LEADER)
        put(fixture.task + KIND13_EXECUTION_LEADER, (u32)fixture.root);
    else {
        group(fixture.leader, 0, fixture.actors[0], 0, 0);
        put(fixture.task + KIND13_EXECUTION_LEADER, (u32)fixture.leader);
    }
    if (variant == LEADER_FILTERED)
        put(fixture.leader + TASK_SOURCE_MODE, 1);
    if (variant == LEADER_GOAL_LOCK)
        put(fixture.actors[0] + GROUP_EXECUTION_MOVE_BLOCKED, 1);
    if (variant == MOVEMENT_BUSY || variant == WIZARD_BUSY)
        for (u32 i = 0; i < MEMBERS; ++i)
            put(fixture.actors[i] + (i % 3 == 0 ? 0x664 : i % 3 == 1 ? 0x668 : 0x164), 1);
    if (variant == OTHER_TASK || variant == PLACEHOLDER_TASK) {
        group(fixture.other, 0, 0, 0, 0);
        put(fixture.active + HOSTILE_KIND, variant == OTHER_TASK ? 6 : 0x3b);
        put(fixture.other + 5, (u32)fixture.active);
        put(fixture.actors[0] + 0x67c, (u32)fixture.other);
        put(fixture.actors[1] + 0x67c, (u32)fixture.other);
    }
    if (variant == NEAR_GOALS) {
        position(fixture.actors[1] + GROUP_EXECUTION_ACTOR_GOAL, x + 5, y, z);
        position(fixture.actors[2] + GROUP_EXECUTION_ACTOR_GOAL, x + 6, y, z);
        position(fixture.actors[3] + GROUP_EXECUTION_ACTOR_GOAL, x + 256, y - 320, z);
    }

    put(fixture.task, kind == 12 ? 0x5c5a14 : 0x5c5a30);
    put(fixture.task + HOSTILE_KIND, kind);
    put(fixture.task + HOSTILE_OWNER, owner);
    put(fixture.task + HOSTILE_SOURCE, (u32)fixture.root);
    const u32 risk = variant == WRAPPED_POWER ? 0x7fffffffu : 110;
    if (kind == 12) {
        position(fixture.task + KIND12_DESTINATION, x - 256, y + 320, z);
        put(fixture.task + KIND12_RISK, risk);
    } else {
        put(fixture.task + KIND13_EXECUTION_EFFECT, (u32)fixture.effects[0]);
        put(fixture.task + KIND13_EXECUTION_RISK, risk);
        put(fixture.effects[0] + GROUP_EXECUTION_EFFECT_ACTIVE, variant != EFFECT_ENDED);
        put(fixture.effects[1] + GROUP_EXECUTION_EFFECT_ACTIVE, 1);
        position(fixture.effects[0] + GROUP_EXECUTION_EFFECT_POSITION, x + 300, y - 640, z + 2);
        position(fixture.effects[1] + GROUP_EXECUTION_EFFECT_POSITION, x + 17, y + 4, z + 3);
    }

    const int owner_retreat = variant == OWNER_RETREAT || variant == FREE_WIZARD_MEMBER;
    put(fixture.actors[OWNER_ACTOR] + 0x922, owner_retreat ? 3u : 1u);
    put(fixture.actors[OWNER_ACTOR] + 0x926, 2);
    const u32 row = 0x643a80 + owner*340;
    put((void*)row, variant != EFFECT_ENDED && (variant != ORDINARY || (layout & 2)));
    put((void*)(row + 12), OWNER_ACTOR);
    put((void*)(row + 16), ~0u);
    put((void*)READINESS_POOL, (u32)fixture.actors);
    put((void*)0x6def5c, ACTORS);
    put((void*)0x5faf1c, variant == WRAPPED_POWER ? 0x80000009 : 50);
    put((void*)0x6c5494, 256);
    put((void*)0x6c5498, 320);
    put((void*)SOURCE_MODE, 2);
    put((void*)0x6e1f64, variant == OTHER_BUDGET_MODE);
    put((void*)0x689920, variant == WORLD_ABSENT ? 4 : 5);
#ifndef MNM_SOURCE_WINE
    world_ready = variant != WORLD_ABSENT;
#endif
    fixture.budget[0] = 0x7843 + n;
    fixture.budget[1] = 0x8521 - n;
    fixture.budget[2] = layout & 1 ? 8 : 0;
}

static void invoke(void) {
    const unsigned short control = layout & 4 ? 0x037f : 0x027f;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    SetLastError(200);
    fixture.event_count = 0;
    memset(fixture.events, 0, sizeof(fixture.events));
    const u32 before = fixture.budget[2];
    const u32 site = kind == 12 ? KIND12_EXECUTION_SLOT : KIND13_EXECUTION_SLOT;
    fixture.answer = ((GroupExecutionBody)get((const void*)site))(
        fixture.task, fixture.rows, 0x1234 + visit, (u8*)fixture.budget);
    fixture.error = GetLastError();
    assert(fixture.error == 200 + fixture.event_count);
    assert(fixture.budget[2] == before - 8 && fixture.answer <= 1);
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=m"(fixture.status), "=m"(fixture.control));
    fixture.status &= 0x38ff;
    assert(fixture.control == control && !(fixture.status & 0x3800));
}

static void compare(const struct Fixture* expected) {
    const u8* a = (const u8*)expected;
    const u8* b = (const u8*)&fixture;
    for (u32 i = 0; i < sizeof(fixture); ++i) {
        if (a[i] == b[i])
            continue;
#ifdef MNM_SOURCE_WINE
        const u32 mismatch[] = {kind, variant, layout, visit, i, a[i], b[i]};
        HANDLE file = CreateFileA("difference.bin", 0x40000000, 1, 0, 2, 0, 0);
        u32 written;
        WriteFile(file, mismatch, sizeof(mismatch), &written, 0);
        CloseHandle(file);
#else
        printf("kind %u ", kind);
        printf("variant %u ", variant);
        printf("layout %u ", layout);
        printf("visit %u ", visit);
        printf("offset %u ", i);
        printf("expected %u ", a[i]);
        printf("actual %u\n", b[i]);
#endif
        assert(0);
    }
}

enum { FIELDS = 6 };
static void run(const u32* hooks, u32* values, u32* counts) {
    for (u32 family = 0; family < 2; ++family) {
        const u32 slot = family ? KIND13_EXECUTION_SLOT : KIND12_EXECUTION_SLOT;
        const u32 original = family ? KIND13_EXECUTION_ORIGINAL : KIND12_EXECUTION_ORIGINAL;
        for (u32 n = 0; n < VARIANTS*LAYOUTS; ++n) {
            put((void*)slot, original);
            initialize(n, 12 + family);
            for (visit = 0; visit < SLICES; ++visit) {
                invoke();
                reference[visit] = fixture;
            }
            put((void*)slot, hooks[family]);
            initialize(n, 12 + family);
            for (visit = 0; visit < SLICES; ++visit) {
                invoke();
                compare(&reference[visit]);
                ++values[0];
                values[1] += kind == 12 && !fixture.answer;
                values[2] += kind == 13 && !fixture.answer;
                if (variant == WORLD_ABSENT || variant == OTHER_BUDGET_MODE) {
                    ++values[3];
                    ++counts[GROUP_EXECUTION_FORWARDED];
                    continue;
                }
                ++counts[family ? KIND13_EXECUTION_CALLS : KIND12_EXECUTION_CALLS];
                for (u32 i = 0; i < fixture.event_count; ++i) {
                    const struct Event* record = fixture.events + i;
                    if (record->type == POWER)
                        continue;
                    if (record->type == STOP)
                        ++counts[family ? KIND13_EXECUTION_STOPS : KIND12_EXECUTION_STOPS];
                    else {
                        ++counts[family ? (record->actor == 0 ? KIND13_EXECUTION_TARGET_MOVES :
                                                               KIND13_EXECUTION_FOLLOW_MOVES) :
                                          KIND12_EXECUTION_MOVES];
                        values[4] += family && record->args[4] == 1;
                        values[5] += family && variant == EFFECT_REBOUND && record->actor == 0 &&
                            record->args[2] == 35;
                    }
                }
            }
        }
    }
    for (u32 i = 0; i < GROUP_EXECUTION_COUNTS; ++i)
        assert(counts[i]);
    for (u32 i = 0; i < FIELDS; ++i)
        assert(values[i]);
}

#ifdef MNM_SOURCE_WINE
void start(void) {
    original_map();
    put((void*)0x6f34e0, 0x6cbb78);
    put((void*)0x6cbb7c, 2);
#else
int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections)/sizeof(*original_sections); ++i)
        copy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
             original_sections[i].size);
#endif
    assert(same(KIND12_EXECUTION_SLOT, kind12_execution_bytes, sizeof(kind12_execution_bytes)));
    assert(same(KIND13_EXECUTION_SLOT, kind13_execution_bytes, sizeof(kind13_execution_bytes)));
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
    const u32 hooks[] = {get((void*)KIND12_EXECUTION_SLOT), get((void*)KIND13_EXECUTION_SLOT)};
    assert(hooks[0] - (u32)dll < 0x100000 && hooks[1] - (u32)dll < 0x100000 && hooks[0] != hooks[1]);
#else
    const u32 hooks[] = {(u32)kind12_execution_entry, (u32)kind13_execution_entry};
#endif
    patch_jump(0x523240, power);
    patch_jump(0x50fd50, move);
    patch_jump(0x50fef0, stop);

    u32 values[FIELDS] = {0}, counts[GROUP_EXECUTION_COUNTS] = {0};
    run(hooks, values, counts);
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE file = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    assert(file != (HANDLE)-1 && WriteFile(file, values, sizeof(values), &written, 0) &&
           written == sizeof(values) && CloseHandle(file));
    ExitProcess(0);
#else
    assert(!memcmp(counts, group_execution_counts, sizeof(counts)));
    printf("{\"cases\":%u,", values[0]);
    printf("\"kind12_finished\":%u,", values[1]);
    printf("\"kind13_finished\":%u,", values[2]);
    printf("\"expected_forwarded\":%u,", values[3]);
    printf("\"adjusted_moves\":%u,", values[4]);
    printf("\"effect_rebound\":%u,", values[5]);
    printf("\"kind12_calls\":%u,", counts[KIND12_EXECUTION_CALLS]);
    printf("\"kind13_calls\":%u,", counts[KIND13_EXECUTION_CALLS]);
    printf("\"forwarded\":%u,", counts[GROUP_EXECUTION_FORWARDED]);
    printf("\"kind12_moves\":%u,", counts[KIND12_EXECUTION_MOVES]);
    printf("\"kind12_stops\":%u,", counts[KIND12_EXECUTION_STOPS]);
    printf("\"kind13_target_moves\":%u,", counts[KIND13_EXECUTION_TARGET_MOVES]);
    printf("\"kind13_follow_moves\":%u,", counts[KIND13_EXECUTION_FOLLOW_MOVES]);
    printf("\"kind13_stops\":%u}\n", counts[KIND13_EXECUTION_STOPS]);
    return 0;
#endif
}
