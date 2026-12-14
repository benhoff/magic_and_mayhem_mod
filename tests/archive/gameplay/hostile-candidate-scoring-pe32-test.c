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
#include "../runtime/rts-controls/candidate_scoring_hook.h"


enum { KINDS = 16, OWNERS = 6, PRECISIONS = 3, ROUNDINGS = 4 };
static const struct {
    u32 low_weight, high_weight, low_probability, high_probability, standalone_score;
} values[] = {
    {0x00000000, 0x00000000, 0x3f800000, 0x3f800000, 0x80000000}, /* signed zero */
    {0x3f333333, 0x3f4ccccd, 0x3eaaaaab, 0x3f2aaaab, 0xbeaaaaab},
    {0x00000000, 0x3f7fbe77, 0x3f800000, 0x3f800000, 0x3f7fffff}, /* near upper cap */
    {0x00000000, 0x3f800000, 0x3f800000, 0x3f800000, 0x3f800000}, /* upper cap */
    {0x40000000, 0x00000000, 0x3f800000, 0x3f800000, 0xbf800001}, /* lower cap */
    {0x3f800000, 0xbf800000, 0x3f800000, 0x3f800000, 0xbf800000},
    {0x00000001, 0x00000000, 0x00000001, 0x3f800000, 0x00000001}, /* subnormal */
    {0x00000000, 0x7fc00001, 0x3f800000, 0x3f800000, 0x7fc00001}, /* unordered */
    {0x00000000, 0x7f800001, 0x3f800000, 0x3f800000, 0x7f800001}, /* signaling NaN */
    {0x00000000, 0x7f800000, 0x3f800000, 0x00000000, 0x7f800000},
    {0x00000000, 0xff800000, 0x3f800000, 0x3f800000, 0xff800000},
    {0x3f800000, 0x3f800001, 0x3f7fffff, 0x3f7fffff, 0x3f000000}, /* cancellation */
};
enum { CASES = KINDS * OWNERS * PRECISIONS * ROUNDINGS * (sizeof(values)/sizeof(*values)) };

typedef long double (THIS *Score)(const u8*, const float*);
typedef void (THIS *Weight)(const u8*, u32, float*, u32);

static struct Sample {
    u8 extended[10];
    unsigned short score_status, stored_status, composed_status, weighted_status;
    u32 stored, composed, weighted;
} reference[CASES];
static u8 actors[3][0xe4b];

static void initialize_owners(void) {
    put((void*)0x6def58, (u32)actors);
    put((void*)0x6def5c, 3);
    for (u32 i = 0; i < 5; ++i) {
        u8* entry = (u8*)(0x643a80 + 0x154*i);
        put(entry, i != 3); /* owner 3 disabled */
        put(entry + 12, i); /* owner 4 commander slot out of range */
    }
    const int percentages[3][9] = {
        {100, 0, 50, 125, 200, 250, -50, 2459, -2147483647 - 1},
        {0, 50, 100, 200, 250, -50, 2459, -2147483647 - 1, 2147483647},
        {50, 100, 0, 250, -50, 2459, -2147483647 - 1, 2147483647, 125},
    };
    for (u32 actor = 0; actor < 3; ++actor)
        for (u32 slot = 0; slot < 9; ++slot)
            put(actors[actor] + 0x936 + 4*slot, percentages[actor][slot]);
}

static unsigned short status(void) {
    unsigned short word;
    __asm__ volatile("fnstsw %0" : "=m"(word));
    return word;
}

static void run(int native) {
    const Score score = (Score)CANDIDATE_SCORE_SITE;
    const Weight weight = (Weight)CANDIDATE_WEIGHT_SITE;
    const unsigned short precision[] = {0, 0x200, 0x300};
    u32 checked = 0;
    for (u32 p = 0; p < PRECISIONS; ++p) {
        for (u32 r = 0; r < ROUNDINGS; ++r) {
            const unsigned short control = 0x7f | precision[p] | (r << 10);
            __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
            for (u32 kind = 0; kind < KINDS; ++kind) {
                u8 task[12] = {0};
                put(task + 4, kind);
                for (u32 i = 0; i < sizeof(values)/sizeof(*values); ++i) {
                    u8* coefficients = (u8*)(0x6c48fc + 12*kind);
                    put(coefficients, values[i].low_weight);
                    put(coefficients + 4, 0x7f800001); /* unused */
                    put(coefficients + 8, values[i].high_weight);
                    float probabilities[3];
                    put(probabilities, values[i].low_probability);
                    put(probabilities + 1, 0x7f800001); /* unused */
                    put(probabilities + 2, values[i].high_probability);
                    for (u32 n = 0; n < OWNERS; ++n) {
                        const u32 owner = n == OWNERS - 1 ? ~0u : n;
                        struct Sample sample;
                        __asm__ volatile("fnclex");
                        const long double result = score(task, probabilities);
                        float composed;
                        __asm__ volatile("fnstsw %[status]\n fstpt %[extended]"
                            : [status] "=m"(sample.score_status), [extended] "=m"(sample.extended)
                            : "t"(result) : "st");
                        __asm__ volatile("fldt %[extended]\n fstps %[stored]"
                            : [stored] "=m"(composed) : [extended] "m"(sample.extended) : "st");
                        sample.stored_status = status();
                        sample.stored = get(&composed);
                        weight(task, kind, &composed, owner);
                        sample.composed_status = status();
                        sample.composed = get(&composed);

                        __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
                        float standalone;
                        put(&standalone, values[i].standalone_score);
                        weight(task, kind, &standalone, owner);
                        sample.weighted_status = status();
                        sample.weighted = get(&standalone);
                        unsigned short after;
                        __asm__ volatile("fnstcw %0" : "=m"(after));
                        assert(after == control);
                        assert(!(sample.weighted_status & 0x3800));
                        if (owner >= 3) {
                            assert(sample.composed == sample.stored);
                            assert(sample.weighted == values[i].standalone_score);
                        }
                        struct Sample* expected = &reference[checked++];
                        if (native) {
                            assert(!memcmp(sample.extended, expected->extended, sizeof(sample.extended)));
                            /* The entry ABI includes status and exception bits, and balanced stack. */
                            assert(sample.score_status == expected->score_status);
                            assert(sample.stored_status == expected->stored_status);
                            assert(sample.composed_status == expected->composed_status);
                            assert(sample.weighted_status == expected->weighted_status);
                            assert(sample.stored == expected->stored);
                            assert(sample.composed == expected->composed);
                            assert(sample.weighted == expected->weighted);
                        } else
                            *expected = sample;
                    }
                }
            }
        }
    }
    assert(checked == CASES);
    __asm__ volatile("fninit");
}

#ifdef MNM_SOURCE_WINE
void start(void) {
    original_map();
#else
int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections)/sizeof(*original_sections); ++i)
        copy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
             original_sections[i].size);
#endif
    assert(same(CANDIDATE_SCORE_SITE, candidate_score_bytes, sizeof(candidate_score_bytes)));
    assert(same(CANDIDATE_WEIGHT_SITE, candidate_weight_bytes, sizeof(candidate_weight_bytes)));
    initialize_owners();
    run(0);
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
    for (u32 i = 0; i < CANDIDATE_SCORING_SITES; ++i) {
        const u32 site = candidate_scoring_sites[i].address;
        assert(*(const u8*)site == 0xe9 && site+5+get((const void*)(site+1))-(u32)dll < 0x100000);
    }
#else
    for (u32 i = 0; i < CANDIDATE_SCORING_SITES; ++i) {
        const u32 site = candidate_scoring_sites[i].address;
        *(u8*)site = 0xe9;
        put((void*)(site+1), (u32)candidate_scoring_sites[i].entry - site - 5);
    }
#endif
    run(1);
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    const u32 cases = CASES;
    HANDLE file = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    assert(file != (HANDLE)-1 && WriteFile(file, &cases, sizeof(cases), &written, 0) &&
           written == sizeof(cases) && CloseHandle(file));
    ExitProcess(0);
#else
    printf("{\"cases\":%u", CASES);
    printf(",\"score_calls\":%u", candidate_scoring_counts[CANDIDATE_SCORE_CALLS]);
    printf(",\"weight_calls\":%u}\n", candidate_scoring_counts[CANDIDATE_WEIGHT_CALLS]);
    return 0;
#endif
}
