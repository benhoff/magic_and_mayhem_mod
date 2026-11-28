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
enum { MEMORY_MARKED = 0x14, MEMORY_OWNERS = 8 };
#include "../runtime/rts-controls/task_target_refresh.h"
#include "../runtime/rts-controls/spell_readiness.h"
#include "../runtime/rts-controls/source_queue.h"
#include "../runtime/rts-controls/wizard_task_execution.h"

enum {
    EXAMPLES = 4096, BATCH = 128,
    EVENT_MAXIMUM = 1, EVENT_WAIT, EVENT_MANA, EVENT_POSITION, EVENT_CAST, EVENT_ORDER,
    EVENT_REFRESH, EVENT_MOVE,
};
#define TASK_SPELL(spell, site) spell,
static const u32 spells[] = {WIZARD_ACTOR_EXECUTION_SITES(TASK_SPELL) SPHERE_SPELL};
#undef TASK_SPELL
_Static_assert(sizeof(spells)/sizeof(*spells) == WIZARD_EXECUTION_SITES, "fixture site order");
static struct Fixture {
    u8 task[0x1a4], actors[4][READINESS_ACTOR_BYTES], budget[12], rows[8*48];
    u32 definition, trace[64], length, return_value, error, erased_health, rebound;
    u32 casts, orders, mana_used, after_mana, dead_position, refreshes, moves, moved_rebound, move_flag;
    unsigned short control, status;
} fixture, baseline[BATCH];
static u32 variant, family_spell;

static void trace(u32 tag, const u32* words, u32 count) {
    assert(fixture.length + count + 1 <= sizeof(fixture.trace)/sizeof(*fixture.trace));
    fixture.trace[fixture.length++] = tag;
    copy(fixture.trace+fixture.length, words, count*4);
    fixture.length += count;
    SetLastError(100+tag);
}

static u32 THIS maximum_health(const u8* actor) {
    const u32 arguments[] = {get(actor)};
    trace(EVENT_MAXIMUM, arguments, 1);
    return 100;
}

static int THIS wait_for_mana(u8* actor, u32 spell, u32 count) {
    const u32 arguments[] = {get(actor), spell, count};
    trace(EVENT_WAIT, arguments, 3);
    assert(count == 1);
    if (variant % 7 == 5) {
        put(fixture.actors[1]+READINESS_HEALTH, 0);
        fixture.erased_health = 1;
    }
    if (variant % 11 == 3)
        put(fixture.task+(family_spell == SPHERE_SPELL ? SPHERE_TARGET : ACTOR_TARGET), (u32)fixture.actors[3]);
    if (variant % 19 == 11)
        put(fixture.task+WIZARD_EXECUTION_CASTER, (u32)fixture.actors[2]);
    const int waits[] = {0, 1, READINESS_NEVER, -1};
    return waits[(variant >> 5) & 3];
}

static void THIS use_mana(u8* actor) {
    const u32 arguments[] = {get(actor)};
    trace(EVENT_MANA, arguments, 1);
    ++fixture.mana_used;
    if (variant % 3 == 1)
        put(actor+READINESS_MANA, get(actor+READINESS_MANA)+(150u << 8));
}

static int __attribute__((fastcall)) position(u8* actor, u32 spell, u32 x, u32 y, u32 z,
                                              const u8* target) {
    const u32 arguments[] = {get(actor), spell, x, y, z, get(target)};
    trace(EVENT_POSITION, arguments, 6);
    if (fixture.mana_used) {
        assert(family_spell == 74);
        ++fixture.after_mana;
    }
    if (family_spell == 79 && !get(target + READINESS_HEALTH))
        ++fixture.dead_position;
    if (variant % 3 != 0) {
        put(fixture.task+WIZARD_EXECUTION_CASTER, (u32)fixture.actors[2]);
        put(fixture.task+(family_spell == SPHERE_SPELL ? SPHERE_TARGET : ACTOR_TARGET), (u32)fixture.actors[3]);
        fixture.rebound = 1;
    }
    return !!(variant & 128);
}

static void THIS cast(const WizardCastDescriptor* descriptor) {
    const u32 arguments[] = {descriptor->spell, descriptor->caster, descriptor->target,
                             descriptor->count, descriptor->item, descriptor->flags};
    trace(EVENT_CAST, arguments, 6);
    assert(descriptor->count == 1 && descriptor->item == ~0u && !descriptor->flags);
    assert(fixture.task[family_spell == SPHERE_SPELL ? SPHERE_ISSUED : ACTOR_ISSUED] == 0);
    if (fixture.rebound)
        assert(descriptor->caster == 2 && descriptor->target == 3);
    if (family_spell == 79 && variant % 7 == 0)
        put(fixture.task+ACTOR_TARGET, (u32)fixture.actors[1]);
    if (family_spell == SPHERE_SPELL && variant % 5 == 1) {
        put(fixture.task+SPHERE_SAVED_ORDER+4, 413);
        put(fixture.task+WIZARD_EXECUTION_CASTER, (u32)fixture.actors[0]);
    }
    ++fixture.casts;
}

static void THIS order(u8* actor, u32 command, u32 x, u32 y, u32 z, u32 argument) {
    const u32 arguments[] = {get(actor), command, x, y, z, argument};
    trace(EVENT_ORDER, arguments, 6);
    assert(family_spell == SPHERE_SPELL && x < get((const void*)0x6c5494) && y < get((const void*)0x6c5498));
    ++fixture.orders;
}

static void THIS target_refresh(u8* target) {
    const u32 words[] = {get(target)};
    assert(family_spell == 79 && fixture.casts == 1 && !fixture.task[ACTOR_ISSUED]);
    trace(EVENT_REFRESH, words, 1);
    ++fixture.refreshes;
    if (variant % 3 == 0) {
        put(fixture.task+ACTOR_TARGET, (u32)fixture.actors[2]);
        fixture.moved_rebound = 1;
    }
}

static void THIS target_move(u8* target, u8 flag) {
    const u32 words[] = {get(target), flag};
    assert(family_spell == 79 && fixture.refreshes == 1 && !fixture.task[ACTOR_ISSUED]);
    trace(EVENT_MOVE, words, 2);
    ++fixture.moves;
    fixture.move_flag = flag;
}

static void put_body(u32 site, const void* bytes, u32 size) {
    copy((void*)site, bytes, size);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)site, size));
#endif
}

static void jump_bytes(u32 site, const void* entry, u8* bytes, u32 size) {
    memset(bytes, 0x90, size);
    bytes[0] = 0xe9;
    put(bytes+1, (u32)entry-site-5);
}

static void patch(u32 site, const void* entry) {
    u8 bytes[5];
    jump_bytes(site, entry, bytes, sizeof(bytes));
    put_body(site, bytes, sizeof(bytes));
}

static void run(u32 index, u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    variant = n;
    family_spell = spells[index];
    const int sphere = family_spell == SPHERE_SPELL;
    memset(fixture.budget, 0x47, sizeof(fixture.budget));
    memset(fixture.rows, 0x6a, sizeof(fixture.rows));
    const u32 mana[] = {2303, 2304, 2401, 0};
    const u32 hp[] = {0, 50, 100, 101};
    const u32 status[] = {0, 1, 2, ~0u};
    for (u32 i = 0; i < 4; ++i) {
        u8* actor = fixture.actors[i];
        put(actor, i);
        put(actor+8, n % 251 - 123 + i*4);
        put(actor+12, n % 149 - 77 + i*7);
        put(actor+16, n % 19 - 8 + i);
        put(actor+READINESS_HEALTH, i == 1 ? hp[n & 3] : 50);
        put(actor+READINESS_MANA, mana[(n >> 3) & 3]);
        put(actor+READINESS_MAX_MANA, n % 13 == 4 ? 8 : 16);
        put(actor+READINESS_DEFINITION, (u32)&fixture.definition);
        put(actor+WIZARD_EXECUTION_ACTION, (n & 256) ? 2 : 15);
        put(actor+0x94, status[(n/3 + i) & 3]);
        put(actor+0x90, status[(n/5 + i) & 3]);
        put(actor+0x78c, status[(n/7 + i) & 3]);
        put(actor+0x8c, status[(n/11 + i) & 3]);
        put(actor+WIZARD_TARGET_MOTION_STATUS, status[(n/13 + i) & 3]);
        put(actor+WIZARD_TARGET_FORM, status[(n/19 + i) & 3]);
        if (n & 64) {
            u8* item = actor + READINESS_INVENTORY + 41 * READINESS_ITEM_BYTES;
            put(item, READINESS_MANA_ITEM);
            put(item+READINESS_ITEM_MAGNITUDE, 9);
            put(item+READINESS_ITEM_AVAILABLE, 1);
        }
    }
    put(fixture.task+WIZARD_EXECUTION_CASTER, (u32)fixture.actors[0]);
    const u32 target = sphere ? SPHERE_TARGET : ACTOR_TARGET;
    put(fixture.task+target, (u32)fixture.actors[1]);
    fixture.task[sphere ? SPHERE_ISSUED : ACTOR_ISSUED] = n & 4 ? 7 : 0;
    if (sphere) {
        for (u32 i = 0; i < 3; ++i)
            put(fixture.task+SPHERE_STAND+4*i, get(fixture.actors[0]+8+4*i) + ((n >> 9 & 3) == i+1));
        put(fixture.task+SPHERE_SAVED_ORDER, n % 5);
        put(fixture.task+SPHERE_SAVED_ORDER+4, n % 133 - 95);
        put(fixture.task+SPHERE_SAVED_ORDER+8, n % 379 - 156);
        put(fixture.task+SPHERE_SAVED_ORDER+12, n % 7 - 3);
        put(fixture.task+SPHERE_SAVED_ORDER+16, n % 29);
    }
    put((void*)(READINESS_COST_TABLE+family_spell*READINESS_SPELL_BYTES), 9);
    put((void*)READINESS_RATE, 0);
    put((void*)0x6c5494, 8+n%31);
    put((void*)0x6c5498, 11+n%35);
    put((void*)0x6e1f0c, n%31 == 9 ? 2 : 1);
#ifdef MNM_SOURCE_WINE
    put((void*)0x6f34e0, 0x6cbb78);
    put((void*)0x6cbb7c, n%37 == 12 ? 1 : 2);
    put((void*)0x689920, 5);
    put((void*)0x68991c, 0);
    put((void*)0x6c4634, 0);
    *(u8*)0x6c4859 = 0;
#else
    world_ready = n%37 != 12;
#endif
    const unsigned short control = n & 1 ? 0x027f : 0x037f;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    SetLastError(42);
    const WizardExecutionBody body = (WizardExecutionBody)wizard_execution_sites[index].address;
    fixture.return_value = body(fixture.task, fixture.rows, n, fixture.budget);
    fixture.error = GetLastError();
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(fixture.status), "=m"(fixture.control));
    assert(fixture.control == control);
    assert(fixture.error == 42 || (fixture.error >= 101 && fixture.error <= 100 + EVENT_MOVE));
}

#ifdef MNM_SOURCE_WINE
void start(void) {
    original_map();
#else
int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections)/sizeof(*original_sections); ++i)
        copy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
             original_sections[i].size);
#endif
    u8 hooks[WIZARD_EXECUTION_SITES][6], wait_hook[sizeof(spell_readiness_bytes)], supplied_wait[5];
    for (u32 i = 0; i < WIZARD_EXECUTION_SITES; ++i)
        assert(same(wizard_execution_sites[i].address, wizard_execution_sites[i].bytes, wizard_execution_sites[i].size));
    assert(same(SPELL_READINESS_SITE, spell_readiness_bytes, sizeof(wait_hook)));
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
    for (u32 i = 0; i < WIZARD_EXECUTION_SITES; ++i) {
        const u32 site = wizard_execution_sites[i].address;
        copy(hooks[i], (const void*)site, wizard_execution_sites[i].size);
        assert(hooks[i][0] == 0xe9 && site+5+get(hooks[i]+1)-(u32)dll < 0x100000);
    }
    copy(wait_hook, (const void*)SPELL_READINESS_SITE, sizeof(wait_hook));
    assert(wait_hook[0] == 0xe9 && SPELL_READINESS_SITE+5+get(wait_hook+1)-(u32)dll < 0x100000);
#else
    for (u32 i = 0; i < WIZARD_EXECUTION_SITES; ++i)
        jump_bytes(wizard_execution_sites[i].address, wizard_execution_sites[i].entry,
                   hooks[i], wizard_execution_sites[i].size);
    jump_bytes(SPELL_READINESS_SITE, spell_readiness_entry, wait_hook, sizeof(wait_hook));
#endif
    jump_bytes(SPELL_READINESS_SITE, wait_for_mana, supplied_wait, sizeof(supplied_wait));
    patch(0x5075f0, maximum_health);
    patch(0x51d570, use_mana);
    patch(0x40ad00, position);
    patch(0x57c6e0, cast);
    patch(0x520b30, order);
    patch(0x51f5b0, target_refresh);
    patch(0x50fef0, target_move);

    u32 finished[WIZARD_EXECUTION_SITES] = {0}, casts[WIZARD_EXECUTION_SITES] = {0};
    u32 orders = 0, compose = 0, rebind = 0, erased = 0, expected_forwarded = 0;
    u32 after_mana = 0, dead_position = 0, refreshes = 0, moves = 0, move_rebinds = 0, move_flags = 0;
    for (u32 index = 0; index < WIZARD_EXECUTION_SITES; ++index) {
        const u32 site = wizard_execution_sites[index].address;
        const u32 size = wizard_execution_sites[index].size;
        for (u32 first = 0; first < EXAMPLES; first += BATCH) {
            const int composed = first >= EXAMPLES/2;
            put_body(SPELL_READINESS_SITE, composed ? spell_readiness_bytes : supplied_wait, sizeof(wait_hook));
            put_body(site, wizard_execution_sites[index].bytes, size);
            for (u32 i = 0; i < BATCH; ++i) {
                run(index, first+i);
                baseline[i] = fixture;
            }

            put_body(site, hooks[index], size);
            if (composed)
                put_body(SPELL_READINESS_SITE, wait_hook, sizeof(wait_hook));
            for (u32 i = 0; i < BATCH; ++i) {
                const u32 n = first+i;
                run(index, n);
#ifndef MNM_SOURCE_WINE
                if (memcmp(&fixture, &baseline[i], sizeof(fixture))) {
                    printf("spell %u", spells[index]);
                    printf(" case %u", n);
                    for (u32 j = 0; j < sizeof(fixture); ++j)
                        if (((const u8*)&fixture)[j] != ((const u8*)&baseline[i])[j]) {
                            printf(" first differing byte %u\n", j);
                            break;
                        }
                }
#endif
                assert(!memcmp(&fixture, &baseline[i], sizeof(fixture)));
                finished[index] += !fixture.return_value;
                casts[index] += fixture.casts;
                orders += fixture.orders;
                rebind += fixture.rebound;
                erased += fixture.erased_health;
                compose += composed;
                expected_forwarded += n%31 == 9 || n%37 == 12;
                after_mana += fixture.after_mana;
                dead_position += fixture.dead_position;
                refreshes += fixture.refreshes;
                moves += fixture.moves;
                move_rebinds += fixture.moved_rebound;
                move_flags += fixture.move_flag;
            }
        }
        assert(finished[index] && casts[index]);
        if (spells[index] == 79)
            assert(refreshes == casts[index] && moves == casts[index]);
    }

    u32 actor_finished = 0, actor_casts = 0;
    const u32 sphere = WIZARD_EXECUTION_SITES - 1;
    for (u32 i = 1; i < sphere; ++i) {
        actor_finished += finished[i];
        actor_casts += casts[i];
    }
    assert(orders && rebind && erased && after_mana && dead_position && move_rebinds && move_flags && move_flags < moves);
    const u32 results[] = {WIZARD_EXECUTION_SITES*EXAMPLES, finished[0], finished[sphere],
        casts[0], casts[sphere], orders, compose, rebind, erased, actor_finished, actor_casts,
        after_mana, dead_position, refreshes, moves, move_rebinds, move_flags, expected_forwarded};
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE file = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    assert(file != (HANDLE)-1 && WriteFile(file, results, sizeof(results), &written, 0) &&
           written == sizeof(results) && CloseHandle(file));
    ExitProcess(0);
#else
    const char* fields[] = {"cases", "cure_finished", "sphere_finished", "cure_casts", "sphere_casts",
        "orders", "composed_cases", "rebound", "erased_health", "actor_finished", "actor_casts",
        "after_mana", "spell79_dead_position", "spell79_refreshes", "spell79_moves",
        "spell79_move_rebinds", "spell79_move_flags", "expected_forwarded",
        "native_cure", "native_sphere", "forwarded", "native_finished", "native_mana",
        "native_cure_casts", "native_sphere_casts", "native_orders",
        "readiness_calls", "readiness_forwarded", "max_cost", "inventory_scans", "readiness_ready",
        "production_scans", "calculated_wait", "unavailable",
    };
    assert(expected_forwarded == wizard_execution_counts[WIZARD_EXECUTION_FORWARDED]);
    printf("{", 0);
    for (u32 i = 0; i < sizeof(fields)/sizeof(*fields); ++i) {
        const u32 measured = sizeof(results)/sizeof(*results);
        const u32 runtime = measured+WIZARD_EXECUTION_COUNTS;
        if (i) printf(",", 0);
        printf("\"", 0);
        printf(fields[i], 0);
        printf("\":%u", i < measured ? results[i] :
            i < runtime ? wizard_execution_counts[i-measured] : spell_readiness_counts[i-runtime]);
    }
    printf("}\n", 0);
    return 0;
#endif
}
