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
#include "../runtime/rts-controls/spell_readiness.h"
#include "../runtime/rts-controls/source_queue.h"
#include "../runtime/rts-controls/wizard_spell_availability.h"

enum {
    UNKNOWN, OTHER_READY, OTHER_FINITE, OTHER_INFINITE, OTHER_NEGATIVE, MINIMUM,
    OWN_READY, OWN_INVENTORY, OWN_PRODUCTION, OWN_MAX_COST, OWN_INFINITE,
    NO_CASTER, INACTIVE, ORDINARY, EMPTY_PEERS, WORLD_ABSENT, VARIANTS,
    CASES = VARIANTS * 64, PEERS = 4, ACTORS = 5, POWER_ROWS = 4,
};
enum { OBSERVED_WAIT_ENTRY = 0x51e6c0, MAX_POWER_ROWS = 50 };
static const u8 observed_wait_bytes[] = {0x51, 0x8b, 0x81, 0x74, 0x01, 0, 0};
typedef u8 (__attribute__((fastcall)) *Available)(u8*, u8*, u32, int*);

static struct Fixture {
    u8 actors[ACTORS][READINESS_ACTOR_BYTES], nodes[PEERS + 3][TASK_SOURCE_BYTES];
    u32 definitions[ACTORS], children[PEERS], nested[2];
    u32 observed[64], power[POWER_ROWS][8], pool_cursor[4];
    int wait;
    u32 known, error, mode;
    unsigned short status, control;
} fixture, reference[VARIANTS - 1];
static u32 spell, variant, layout, caster_owner;
static u8 *root, *leaf;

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

static void unexpected_stock_observed_wait(void) {
#ifdef MNM_SOURCE_WINE
    ExitProcess(241);
#else
    assert(!"unexpected stock observed wait on the native path");
#endif
}

static void group(u8* node, u32* children, u32 count) {
    put(node + TASK_SOURCE_BEGIN, (u32)children);
    put(node + TASK_SOURCE_END, (u32)(children + count));
}

static u32 spell_row(void) {
    return WIZARD_OBSERVED_SPELL + spell * READINESS_SPELL_BYTES;
}

static void set_observed(u32 owner) {
    const u32 row = owner * 8 + caster_owner;
    put((void*)(spell_row() + 4 * row), layout & 1 ? ~0u : 1);
}

static void initialize(u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    variant = n % VARIANTS;
    layout = n / VARIANTS % 8;
    caster_owner = n / VARIANTS / 8;
    const u32 others[] = {(caster_owner + 1) % 8, caster_owner,
                          (caster_owner + 2) % 8, (caster_owner + 1) % 8};
    const u32 spell_ids[] = {1, 7, 33, 41, 73, 85};
    spell = spell_ids[(n / VARIANTS + variant) % 6];
    root = fixture.nodes[PEERS + 1];
    leaf = fixture.nodes[0];
    const u32 caster_kinds[] = {0, 24, 25, 26};
    for (u32 i = 0; i < ACTORS; ++i) {
        u8* actor = fixture.actors[i], *node = fixture.nodes[i];
        const u32 owner = i ? others[i - 1] : caster_owner;
        fixture.definitions[i] = i || variant == ORDINARY ? 17 : caster_kinds[layout % 4];
        put(actor + READINESS_DEFINITION, (u32)&fixture.definitions[i]);
        put(actor + READINESS_OWNER, owner);
        put(actor + READINESS_HEALTH, 100);
        put(actor + READINESS_ACTIVE, i != 0);
        put(actor + READINESS_PRODUCING, i == 2);
        put(actor + READINESS_MAX_MANA, variant == OWN_MAX_COST ? 8 : 32);
        put(node + TASK_SOURCE_ACTOR, (u32)actor);
        put(node + TASK_SOURCE_MODE, !i && variant == INACTIVE ? 1 : 4);
        if (i)
            fixture.children[i - 1] = (u32)node;
    }
    for (u32 i = 0; i < PEERS + 3; ++i) {
        u8* node = fixture.nodes[i];
        memset(node + TASK_SOURCE_FREE, layout & 2 ? 0 : 1, 8);
        put(node + 0x3d, (i + n) % 8);
    }
    if (layout & 4) {
        u8* nested = fixture.nodes[PEERS + 2];
        group(nested, fixture.children + 1, 3);
        fixture.nested[0] = fixture.children[0];
        fixture.nested[1] = (u32)nested;
        group(root, fixture.nested, 2);
    } else {
        group(root, fixture.children, PEERS);
    }
    if (variant == MINIMUM && layout & 2)
        put(fixture.nodes[3] + TASK_SOURCE_MODE, 1);
    if (variant == EMPTY_PEERS)
        group(root, fixture.children, 0);
    if (variant == NO_CASTER)
        leaf = root;
    /* Include the aliased cursor case, where caster and peers are one leaf. */
    if (variant == OWN_READY && layout == 7)
        root = leaf;

    put((void*)SOURCE_MODE, variant == INACTIVE ? 3 : layout % 4);
    put((void*)READINESS_POOL, (u32)fixture.actors);
    put((void*)READINESS_POOL_SIZE, ACTORS);
    put((void*)0x6def5c, ACTORS);
    for (u32 i = 0; i < 4; ++i)
        put((void*)(READINESS_POOL_INDEX + 4 * i), 0xdeadbeef + i);
    put((void*)READINESS_RATE, variant == OWN_INFINITE ? 0 : 3);
    put((void*)READINESS_PERIOD, variant == OTHER_NEGATIVE ? 0x80000001 : 5);
    put((void*)(READINESS_COST_TABLE + spell * READINESS_SPELL_BYTES), 9);
    put((void*)WIZARD_POWER_COUNT, variant == OTHER_INFINITE ? ~0u : POWER_ROWS);
    memset((void*)WIZARD_POWER_OWNERS, 0xff, sizeof(fixture.power));
    memset((void*)spell_row(), 0, sizeof(fixture.observed));
    u8* caster = fixture.actors[0];
    if (variant == OTHER_READY || variant == OTHER_FINITE || variant == OTHER_INFINITE ||
        variant == OTHER_NEGATIVE || variant == MINIMUM) {
        set_observed(others[0]);
        put((void*)(WIZARD_POWER_OWNERS + 4 * others[0]), caster_owner);
    }
    if (variant == OTHER_READY)
        put(caster + WIZARD_OBSERVED_MANA + 4 * others[0], 9 << 8);
    if (variant == MINIMUM) {
        set_observed(others[2]);
        put((void*)(WIZARD_POWER_OWNERS + 4 * others[2]), caster_owner);
        put(caster + WIZARD_OBSERVED_MANA + 4 * others[2], 6 << 8);
    }
    if (variant >= OWN_READY && variant <= OWN_INFINITE) {
        set_observed(caster_owner);
        if (variant == OWN_READY)
            put(caster + READINESS_MANA, 9 << 8);
        if (variant == OWN_INVENTORY) {
            u8* item = caster + READINESS_INVENTORY + (READINESS_ITEM_COUNT - 1) * READINESS_ITEM_BYTES;
            put(item, READINESS_MANA_ITEM);
            put(item + READINESS_ITEM_MAGNITUDE, 9);
            put(item + READINESS_ITEM_AVAILABLE, 1);
        }
    }
    if (variant >= NO_CASTER) {
        set_observed(others[0]);
        if (variant == WORLD_ABSENT)
            set_observed(caster_owner);
    }
    if (variant == UNKNOWN)
        put((void*)(spell_row() + 4 * (caster_owner * 8 + others[0])), 1);
#ifdef MNM_SOURCE_WINE
    put((void*)0x6cbb7c, variant == WORLD_ABSENT ? 1 : 2);
#else
    world_ready = variant != WORLD_ABSENT;
#endif
    fixture.wait = 0x11223344;
}

static void invoke(void) {
    const unsigned short control = 0x027f;
    SetLastError(123);
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    fixture.known = ((Available)WIZARD_AVAILABILITY_SITE)(root, leaf, spell, &fixture.wait);
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=m"(fixture.status), "=m"(fixture.control));
    fixture.error = GetLastError();
    fixture.mode = get((void*)SOURCE_MODE);
    copy(fixture.pool_cursor, (const void*)READINESS_POOL_INDEX, sizeof(fixture.pool_cursor));
    copy(fixture.observed, (const void*)spell_row(), sizeof(fixture.observed));
    copy(fixture.power, (const void*)WIZARD_POWER_OWNERS, sizeof(fixture.power));
    assert(fixture.error == 123 && fixture.control == control && !fixture.status);
}

static void compare_observed_waits(u32* results) {
    static const struct {
        u32 cost, maximum, mana, rate, period, matches;
        int rows;
    } inputs[] = {
        {9, 32, 2304, 2, 5, 1, 1},
        {9, 8, 2304, 2, 5, 1, 1},               /* Ready before the maximum gate. */
        {9, 8, 2303, 2, 5, 1, 1},
        {9, 32, 2303, 2, 5, 1, 1},
        {9, 32, 0, 2, 5, 0, 4},                 /* Wrong owner column is populated. */
        {9, 32, 0, 2, 5, 1, 4},
        {9, 32, 0, 2, 5, 4, 4},
        {9, 32, 0, 2, 5, 2, MAX_POWER_ROWS},    /* Includes the last power row. */
        {9, 32, 0, 2, 5, 0, 0},
        {9, 32, 0, 2, 5, 0, -1},
        {9, 32, 0, 0, 5, 1, 1},
        {9, 32, 0, ~0u, 5, 2, 4},
        {9, 32, 0, 0xc00000, 5, 2, 4},         /* Signed nonpositive accumulated income. */
        {9, 32, 0, 0xc00000, 5, 3, 4},         /* Wrapped positive accumulated income. */
        {9, 32, 0, 0xc00000, 5, 4, 4},
        {9, 32, 0, 3, 0x80000001, 1, 1},      /* Signed wrapped wait. */
        {9, 32, 0, 3, 0, 1, 1},
        {0x7fffff, ~0u, 0xffffff01, 3, 1, 1, 1}, /* Wrapped signed numerator. */
        {0x1000009, 9, 2304, 3, 5, 1, 1},
        {0x1000009, 9, 2303, 3, 5, 1, 1},
        {9, 32, 0x80000900, 3, 5, 1, 1},      /* Nonpositive signed deficit. */
        {9, 32, 2305, 3, 5, 1, 1},
    };
    const u32 spells[] = {1, 41, 73, 85};
    const WizardSameOwnerWait stock = (WizardSameOwnerWait)OBSERVED_WAIT_ENTRY;
    u8* caster = fixture.actors[0];
    for (u32 owner = 0; owner < WIZARD_OBSERVED_ROW; ++owner) {
        put(caster + READINESS_OWNER, owner);
        for (u32 peer = 0; peer < WIZARD_OBSERVED_ROW; ++peer) {
            if (owner == peer)
                continue;
            for (u32 i = 0; i < sizeof(inputs)/sizeof(*inputs); ++i) {
                const u32 id = spells[(owner + peer + i) % (sizeof(spells)/sizeof(*spells))];
                put(caster + READINESS_MAX_MANA, inputs[i].maximum);
                put(caster + WIZARD_OBSERVED_MANA + 4*peer, inputs[i].mana);
                put((void*)(READINESS_COST_TABLE + id * READINESS_SPELL_BYTES), inputs[i].cost);
                put((void*)READINESS_RATE, inputs[i].rate);
                put((void*)READINESS_PERIOD, inputs[i].period);
                put((void*)WIZARD_POWER_COUNT, inputs[i].rows);
                memset((void*)WIZARD_POWER_OWNERS, 0xff, MAX_POWER_ROWS * WIZARD_POWER_ROW_BYTES);
                for (int row = 0; row < inputs[i].rows; ++row) {
                    const u32 address = WIZARD_POWER_OWNERS + (u32)row * WIZARD_POWER_ROW_BYTES;
                    put((void*)(address + 4*owner), owner);
                    if ((u32)(inputs[i].rows - row) <= inputs[i].matches)
                        put((void*)(address + 4*peer), owner);
                }
                const int original = stock(caster, peer, id);
                assert(wizard_observed_wait(caster, peer, id) == original);
                ++results[0];
                results[1] += original == 0;
                results[2] += original > 0 && original != READINESS_NEVER;
                results[3] += original == READINESS_NEVER;
                results[4] += original < 0;
            }
        }
    }
    assert(results[1] && results[2] && results[3] && results[4]);
}

static void compare(u32 n, const struct Fixture* expected) {
    const u8* a = (const u8*)expected, *b = (const u8*)&fixture;
    for (u32 i = 0; i < sizeof(fixture); ++i) {
        if (a[i] == b[i])
            continue;
#ifdef MNM_SOURCE_WINE
        const u32 mismatch[] = {n, i, a[i], b[i]};
        HANDLE file = CreateFileA("difference.bin", 0x40000000, 1, 0, 2, 0, 0);
        u32 written;
        WriteFile(file, mismatch, sizeof(mismatch), &written, 0);
        CloseHandle(file);
#else
        printf("case %u ", n);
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
    assert(same(WIZARD_AVAILABILITY_SITE, wizard_availability_bytes, sizeof(wizard_availability_bytes)));
    assert(same(SPELL_READINESS_SITE, spell_readiness_bytes, sizeof(spell_readiness_bytes)));
    assert(same(OBSERVED_WAIT_ENTRY, observed_wait_bytes, sizeof(observed_wait_bytes)));
    u32 direct[5] = {0};
    compare_observed_waits(direct);
#ifdef MNM_SOURCE_WINE
    put((void*)0x6f34e0, 0x6cbb78);
    put((void*)0x689920, 5);
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
#else
    patch(WIZARD_AVAILABILITY_SITE, &wizard_availability_entry, sizeof(wizard_availability_bytes));
    patch(SPELL_READINESS_SITE, &spell_readiness_entry, sizeof(spell_readiness_bytes));
#endif
    u8 availability_hook[sizeof(wizard_availability_bytes)], readiness_hook[sizeof(spell_readiness_bytes)];
    copy(availability_hook, (const void*)WIZARD_AVAILABILITY_SITE, sizeof(availability_hook));
    copy(readiness_hook, (const void*)SPELL_READINESS_SITE, sizeof(readiness_hook));
    assert(availability_hook[0] == 0xe9 && availability_hook[7] == 0x90 && readiness_hook[0] == 0xe9);
#ifdef MNM_SOURCE_WINE
    assert((WIZARD_AVAILABILITY_SITE + 5 + get(availability_hook + 1)) - (u32)dll < 0x100000);
    assert((SPELL_READINESS_SITE + 5 + get(readiness_hook + 1)) - (u32)dll < 0x100000);
#endif

    u32 unknown = 0, ready = 0, finite = 0, infinite = 0, negative = 0, composed = 0;
    static const int expected[] = {
        READINESS_NEVER, 0, 15, READINESS_NEVER, (-2147483647 - 1) + 3, 5,
        0, 0, 15, READINESS_NEVER, READINESS_NEVER,
        READINESS_NEVER, READINESS_NEVER, READINESS_NEVER, READINESS_NEVER, 15,
    };
    for (u32 first = 0; first < CASES;) {
        const int resident = first % VARIANTS != WORLD_ABSENT;
        const u32 length = resident ? VARIANTS - 1 : 1;
        put_body(OBSERVED_WAIT_ENTRY, observed_wait_bytes, sizeof(observed_wait_bytes));
        put_body(WIZARD_AVAILABILITY_SITE, wizard_availability_bytes, sizeof(availability_hook));
        put_body(SPELL_READINESS_SITE, spell_readiness_bytes, sizeof(readiness_hook));
        for (u32 i = 0; i < length; ++i) {
            initialize(first+i);
            invoke();
            assert(fixture.wait == (variant == MINIMUM && layout & 2 ? 15 : expected[variant]));
            assert(fixture.known == ((variant > UNKNOWN && variant <= OWN_INFINITE) || variant == WORLD_ABSENT));
            copy(&reference[i], &fixture, sizeof(fixture));
        }

        put_body(WIZARD_AVAILABILITY_SITE, availability_hook, sizeof(availability_hook));
        if (layout & 1) {
            put_body(SPELL_READINESS_SITE, readiness_hook, sizeof(readiness_hook));
            composed += length;
        }
        if (resident)
            patch(OBSERVED_WAIT_ENTRY, unexpected_stock_observed_wait, sizeof(observed_wait_bytes));
        for (u32 i = 0; i < length; ++i) {
            const u32 n = first+i;
            initialize(n);
            invoke();
            compare(n, &reference[i]);
            unknown += !fixture.known;
            ready += fixture.known && fixture.wait == 0;
            finite += fixture.known && fixture.wait > 0 && fixture.wait != READINESS_NEVER;
            infinite += fixture.known && fixture.wait == READINESS_NEVER;
            negative += fixture.known && fixture.wait < 0;
        }
        first += length;
    }
    assert(unknown + ready + finite + infinite + negative == CASES);
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    const u32 values[] = {CASES, composed, unknown, ready, finite, infinite, negative,
                          direct[0], direct[1], direct[2], direct[3], direct[4]};
    HANDLE file = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    assert(file != (HANDLE)-1);
    assert(WriteFile(file, values, sizeof(values), &written, 0) && written == sizeof(values));
    assert(CloseHandle(file));
    ExitProcess(0);
#else
    printf("{\"cases\":%u,", CASES);
    printf("\"composed\":%u,", composed);
    printf("\"unknown\":%u,", unknown);
    printf("\"ready\":%u,", ready);
    printf("\"finite\":%u,", finite);
    printf("\"infinite\":%u,", infinite);
    printf("\"negative\":%u,", negative);
    printf("\"cross_wait_cases\":%u,", direct[0]);
    printf("\"cross_wait_ready\":%u,", direct[1]);
    printf("\"cross_wait_finite\":%u,", direct[2]);
    printf("\"cross_wait_never\":%u,", direct[3]);
    printf("\"cross_wait_negative\":%u,", direct[4]);
    printf("\"availability_calls\":%u,", wizard_availability_counts[WIZARD_AVAILABILITY_CALLS]);
    printf("\"availability_forwarded\":%u,", wizard_availability_counts[WIZARD_AVAILABILITY_FORWARDED]);
    printf("\"known\":%u,", wizard_availability_counts[WIZARD_AVAILABILITY_KNOWN]);
    printf("\"observed_waits\":%u,", wizard_availability_counts[WIZARD_AVAILABILITY_WAITS]);
    printf("\"readiness_calls\":%u,", spell_readiness_counts[READINESS_CALLS]);
    printf("\"readiness_forwarded\":%u,", spell_readiness_counts[READINESS_FORWARDED]);
    printf("\"max_cost\":%u,", spell_readiness_counts[READINESS_MAX_COST]);
    printf("\"inventory_scans\":%u,", spell_readiness_counts[READINESS_INVENTORY_SCANS]);
    printf("\"readiness_ready\":%u,", spell_readiness_counts[READINESS_READY]);
    printf("\"production_scans\":%u,", spell_readiness_counts[READINESS_PRODUCTION_SCANS]);
    printf("\"calculated_wait\":%u,", spell_readiness_counts[READINESS_CALCULATED_WAIT]);
    printf("\"unavailable\":%u}\n", spell_readiness_counts[READINESS_UNAVAILABLE]);
    return 0;
#endif
}
