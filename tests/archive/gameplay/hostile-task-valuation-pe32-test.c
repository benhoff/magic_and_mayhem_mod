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
#include "../runtime/rts-controls/task_valuation.h"


typedef u32 (__attribute__((fastcall)) *Valuate)(u32, u32, u32, u32, u32, u32);

static const struct Input {
    u32 level, quantity, amount, delta, extra;
} inputs[] = {
    {0, 0, 0, 0, 0},
    {5, 1, 0x42000000, 0x3f800000, 0x3dcccccd},
    {100, 10, 0x43a28000, 0x41500000, 0xbdcccccd},
    {2147483647, 0x80000000, 0x4f000000, 0x3f800000, 0x3f000001},
    {0x80000000, 0xffffffff, 0, 0xbfc00000, 0xbeffffff},
    {0x80000000, 0x80000002, 0, 0x41000000, 0x3a83126f},
    {65535, 65535, 0x80000000, 0x80000000, 0x80000000},
    {99, 100, 0x3f800000, 0x3f800000, 0x3eaaaaab}, /* Zero before-quantity divisor. */
    {0xffffffff, 1, 0xbf800000, 0xbf800000, 0xbeaaaaab}, /* Zero current-quantity divisor. */
    {8, 1, 0xc1f00000, 0, 0}, /* Zero resource denominators. */
    {8, 2, 0, 0x41f00000, 0x3f800000},
    {7, 1, 0xc1f00001, 0, 0x3f800001},
    {1, 2, 0xc1efffff, 0xbeaaaaab, 0xbf7fffff},
    {123, 4, 0x7f800000, 0x7f800000, 0},
    {123, 5, 0xff800000, 0x3f800000, 0x7f800000},
    {12, 1, 0, 0x7fc00001, 0x7f800001},
    {42, 0x80000000, 0x7f800001, 0x7f800000, 0},
    {1, 0, 0x00000001, 0x80000001, 0x80000001},
    {2, 1, 0, 0, 0x7f7fffff},
    {12, 15, 0x42200000, 0xbc800000, 0xff7fffff},
    {10, 2, 0, 0, 0x50000000},
    {11, 1, 0, 0, 0xd0000000},
    {15, 1, 0x41000000, 0xc3000000, 0x3a800000},
    {15, 0xfffffffe, 0xc1000000, 0x43000000, 0xba800000},
};
enum {
    CATALOGS = 4, PRECISIONS = 3, ROUNDINGS = 4,
    SAMPLES = sizeof(inputs)/sizeof(*inputs), CONTROLS = PRECISIONS * ROUNDINGS,
    BASE_CASES = CATALOGS * VALUATION_PROFILE_COUNT * SAMPLES * CONTROLS,
    FALLBACK_CASES = 3,
};
static struct Sample {
    u32 value, sentinel;
    unsigned short control, status;
} reference[BASE_CASES + FALLBACK_CASES];
static const u32 sentinel = 0x3eaaaaab;
static u8 saved_catalog[(VALUATION_PROFILE_COUNT + 1) * VALUATION_PROFILE_BYTES];

static void initialize(u32 catalog) {
    static const u32 capacities[] = {21, 65535, 0x80000000, ~0u};
    for (u32 type = 0; type <= VALUATION_PROFILE_COUNT; ++type) {
        u8* profile = (u8*)valuation_profile(type);
        const u32 kind = (type * 5 + catalog * 3) % VALUATION_PROFILE_COUNT;
        put(profile, kind);
        put(profile + VALUATION_CAPACITY, capacities[(type + catalog) % CATALOGS]);
        put(profile + VALUATION_FLAG, catalog == 1 || (catalog > 1 && type % 3 == 0));
        for (u32 target = 0; target < VALUATION_PROFILE_COUNT; ++target) {
            const u32 seed = type * 137 + target * 29 + catalog;
            put(profile + VALUATION_FIRST + 4 * target,
                catalog < 2 ? seed : ((seed ^ 0x7fffffff) + (target << 29)));
            put(profile + VALUATION_SECOND + 4 * target,
                catalog < 2 ? 0u - seed / 2 : ((seed ^ 0x80000000) + (target << 28)));
        }
    }
    copy(saved_catalog, (const void*)VALUATION_PROFILES, sizeof(saved_catalog));
}

static void check(u32 index, int patched, u32 type, const struct Input* input, unsigned short control) {
    __asm__ volatile("fninit\n fldcw %0\n flds %1" :: "m"(control), "m"(sentinel) : "st");
    SetLastError(0x2a1);
    const u32 value = ((Valuate)TASK_VALUATION_SITE)(
        type, input->level, input->quantity, input->amount, input->delta, input->extra);
    struct Sample sample;
    sample.value = value;
    assert(GetLastError() == 0x2a1);
    __asm__ volatile("fnstsw %0\n fnstcw %1\n fstps %2"
        : "=m"(sample.status), "=m"(sample.control), "=m"(sample.sentinel) :: "st");
    assert(sample.control == control);
    assert((sample.status & 0x3800) == 0x3800 && sample.sentinel == sentinel);
    /* The x87 condition bits other than TOP are unspecified after arithmetic. */
    sample.status &= 0x38ff;
    if (!patched) {
        reference[index] = sample;
        return;
    }
    if (!memcmp(&sample, &reference[index], sizeof(sample)))
        return;
#ifdef MNM_SOURCE_WINE
    const u32 mismatch[] = {index, type, control, reference[index].value, value,
                            reference[index].status, sample.status};
    HANDLE file = CreateFileA("difference.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    WriteFile(file, mismatch, sizeof(mismatch), &written, 0);
    CloseHandle(file);
#else
    printf("case %u ", index);
    printf("type %u ", type);
    printf("control %u ", control);
    printf("stock %u ", reference[index].value);
    printf("native %u ", value);
    printf("stock status %u ", reference[index].status);
    printf("native status %u\n", sample.status);
#endif
    assert(0);
}

static void resident(int ready) {
#ifndef MNM_SOURCE_WINE
    world_ready = ready;
#endif
    put((void*)0x689920, ready ? 5 : 4);
}

static void run(int patched) {
    const unsigned short precision[] = {0, 0x200, 0x300};
    resident(1);
    u32 index = 0;
    for (u32 catalog = 0; catalog < CATALOGS; ++catalog) {
        initialize(catalog);
        for (u32 p = 0; p < PRECISIONS; ++p) {
            for (u32 r = 0; r < ROUNDINGS; ++r) {
                const unsigned short control = 0x7f | precision[p] | (r << 10);
                for (u32 type = 0; type < VALUATION_PROFILE_COUNT; ++type)
                    for (u32 i = 0; i < SAMPLES; ++i)
                        check(index++, patched, type, &inputs[i], control);
            }
        }
        assert(same(VALUATION_PROFILES, saved_catalog, sizeof(saved_catalog)));
    }

    check(index++, patched, VALUATION_PROFILE_COUNT, &inputs[1], 0x27f);
    check(index++, patched, 13, &inputs[1], 0x27e); /* Unmasked invalid, finite case. */
    resident(0);
    check(index++, patched, 13, &inputs[1], 0x27f);
    assert(index == BASE_CASES + FALLBACK_CASES);
    __asm__ volatile("fninit");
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
    assert(same(TASK_VALUATION_SITE, task_valuation_bytes, sizeof(task_valuation_bytes)));
    run(0);
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
    assert(TASK_VALUATION_SITE+5+get((void*)(TASK_VALUATION_SITE+1))-(u32)dll < 0x100000);
#else
    *(u8*)TASK_VALUATION_SITE = 0xe9;
    put((void*)(TASK_VALUATION_SITE+1), (u32)task_valuation_entry - TASK_VALUATION_SITE - 5);
    *(u8*)(TASK_VALUATION_SITE+5) = 0x90;
#endif
    assert(*(u8*)TASK_VALUATION_SITE == 0xe9 && *(u8*)(TASK_VALUATION_SITE+5) == 0x90);
    run(1);

    u32 indefinite = 0, exceptions = 0;
    for (u32 i = 0; i < BASE_CASES; ++i) {
        indefinite += (reference[i].status & 1) != 0 && reference[i].value == 0;
        exceptions += (reference[i].status & 0x3f) != 0;
    }
    assert(indefinite && exceptions);
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    const u32 values[] = {BASE_CASES + FALLBACK_CASES, CONTROLS, indefinite, exceptions};
    HANDLE file = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    assert(file != (HANDLE)-1 && WriteFile(file, values, sizeof(values), &written, 0) &&
           written == sizeof(values) && CloseHandle(file));
    ExitProcess(0);
#else
    assert(task_valuation_counts[VALUATION_WIZARD] == CATALOGS*4*SAMPLES*CONTROLS);
    assert(task_valuation_counts[VALUATION_CREATURE] == CATALOGS*24*SAMPLES*CONTROLS);
    assert(task_valuation_counts[VALUATION_FORWARDED] == FALLBACK_CASES);
    printf("{\"cases\":%u,", BASE_CASES + FALLBACK_CASES);
    printf("\"controls\":%u,", CONTROLS);
    printf("\"masked_indefinite\":%u,", indefinite);
    printf("\"exception_status\":%u,", exceptions);
    printf("\"creature\":%u,", task_valuation_counts[VALUATION_CREATURE]);
    printf("\"wizard\":%u,", task_valuation_counts[VALUATION_WIZARD]);
    printf("\"forwarded\":%u}\n", task_valuation_counts[VALUATION_FORWARDED]);
    return 0;
#endif
}
