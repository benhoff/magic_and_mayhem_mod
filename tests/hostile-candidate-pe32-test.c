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
static int readable(const void* p, u32 size) { return p && size; }
static int same(u32 p, const u8* bytes, u32 size) {
    return !memcmp((const void*)p, bytes, size);
}
static u32 error_state;
static u32 GetLastError(void) { return error_state; }
static void SetLastError(u32 error) { error_state = error; }
extern u32 GetEnvironmentVariableA(const char*, char*, u32);
extern HANDLE CreateFileA(const char*, u32, u32, void*, u32, u32, HANDLE);
extern int WriteFile(HANDLE, const void*, u32, u32*, void*);
extern int CloseHandle(HANDLE);
#include "../runtime/rts-controls/hostile_candidate_hook.h"

struct Fixture {
    u8 pool[2 * 0xe4b], configs[2 * 0x5c9], source[0x8d], target[0x8d];
    u8 region[660], task[0x1b4];
    int features[80], observed[HOSTILE_FEATURE_COUNT];
    int allocations[8][256];
    u32 allocation_words[8], allocation_count, release_count;
    u32 random[252], budget[3];
    float score, probabilities[3];
    u32 inference_calls;
};
static struct Fixture fixture, initial, expected;
static u32* const random_state = (u32*)0x6a29d8;
static const unsigned short normal_control = 0x023f, alternate_control = 0x027f | 0x0400;

static void* allocate(u32 bytes) {
    assert(bytes && bytes <= sizeof(fixture.allocations[0]) && !(bytes & 3));
    assert(fixture.allocation_count < sizeof(fixture.allocations) / sizeof(*fixture.allocations));
    const u32 index = fixture.allocation_count++;
    fixture.allocation_words[index] = bytes / 4;
    return fixture.allocations[index];
}

static void release(void* memory) {
    if (!memory)
        return;
    int owned = memory == fixture.features;
    for (u32 i = 0; i < fixture.allocation_count; ++i)
        owned |= memory == fixture.allocations[i];
    assert(owned);
    ++fixture.release_count;
}

static void THIS inference(void* model, u32 kind, u8* values, int n, float* result) {
    assert(model == (void*)0x6c3898 && kind == 6 && n == 3);
    assert(values == fixture.task + HOSTILE_FEATURES);
    assert(get(values + 8) - get(values + 4) == sizeof(fixture.observed));
    memcpy(fixture.observed, (void*)get(values + 4), sizeof(fixture.observed));
    memcpy(result, fixture.probabilities, sizeof(fixture.probabilities));
    ++fixture.inference_calls;
}

static void set_global(u32 address, u32 value) { put((void*)address, value); }
static void set_float(u32 address, float value) {
    memcpy((void*)address, &value, sizeof(value));
}
static void initialise(u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    for (u32 i = 0; i < 2; ++i) {
        u8* actor = fixture.pool + i * 0xe4b;
        u8* config = fixture.configs + i * 0x5c9;
        put(actor, i);
        put(actor + 4, 1);
        put(actor + 8, 2 + i * 4);
        put(actor + 12, 2);
        put(actor + 16, 2);
        put(actor + 0xe4, 100);
        put(actor + 0xa8, 17 + i);
        put(actor + 0xac, (u32)config);
        put(actor + 0x174, i);
        put(actor + 0xf8, 1);
        put(config, 1);
        put(config + 0x589, 24);
        set_global(0x6a5f80 + (17 + i) * 0x5c9, 1);
    }
    put(fixture.pool + 0x936, n % 3 == 0 ? 100 : n % 201);
    if (n % 16 == 3)
        put(fixture.pool + 0xf8, 0);
    set_global(0x643a80, n % 11 != 0);
    set_global(0x643a8c, 0);
    set_global(0x644520, n % 16 == 7 ? 0 : 2);
    set_global(0x6def58, (u32)fixture.pool);
    set_global(0x6def5c, 2);
    set_global(0x6df180, 2);
    set_global(0x5d854c, 3);
    set_global(0x6c5494, 32);
    set_global(0x6c5498, 32);
    set_global(0x6c549c, 8);
    set_global(0x6c5c84, 0);
    set_global(0x6e1f64, 0);
    set_global(0x6eaf08, (u32)fixture.region);
    set_global(0x6eaf0c, 1);
    put(fixture.region + 0x20c, 1 + n % 3);
    memset(fixture.source + 0x41, 1, 8);
    memset(fixture.target + 0x41, 1, 8);
    put(fixture.source + 0x35, (u32)fixture.pool);
    put(fixture.source + 0x89, 3);
    put(fixture.target + 0x35, (u32)(fixture.pool + 0xe4b));
    put(fixture.target + 0x89, 3);
    put(fixture.target + 0x1d, (n % 1024) * (n % 103));
    put(fixture.task + HOSTILE_KIND, 6);
    put(fixture.task + HOSTILE_SOURCE, (u32)fixture.source);
    put(fixture.task + 0x16, 122);
    fixture.task[0x149] = 1;
    put(fixture.task + HOSTILE_TARGET, (u32)fixture.target);
    put(fixture.task + 0x1a8, 1);
    put(fixture.task + HOSTILE_TRAVEL, n % 100);
    put(fixture.task + HOSTILE_DANGER, n % 31);
    put(fixture.task + HOSTILE_RISK, n % 47);
    memset(fixture.features, 0xa5, sizeof(fixture.features));
    if (n % 16 != 1) {
        const u32 capacity = 67 + n % 14;
        put(fixture.task + HOSTILE_FEATURES + 4, (u32)fixture.features);
        put(fixture.task + HOSTILE_FEATURES + 8, (u32)(fixture.features + n % (capacity + 1)));
        put(fixture.task + HOSTILE_FEATURES + 12, (u32)(fixture.features + capacity));
    }
    set_float(0x6c48fc + 6 * 12, (n % 5) * .25f);
    set_float(0x6c4904 + 6 * 12, (n % 3) * .5f);
    fixture.probabilities[0] = (n % 13) * .0625f;
    fixture.probabilities[1] = .125f;
    fixture.probabilities[2] = (n % 7) * .125f;
    if (n % 17 == 0)
        fixture.probabilities[0] = __builtin_nanf("");
    if (n % 29 == 0)
        fixture.probabilities[2] = -2.0f;
    fixture.budget[2] = 100;
    fixture.random[1] = 103;
    u32 seed = n + 11;
    for (u32 i = 2; i < 252; ++i) {
        seed = 1664525 * seed + 1013904223;
        fixture.random[i] = seed;
    }
}

static unsigned short run(const unsigned short* control) {
    typedef u32 (THIS *Original)(void*, float*, u32*, u32);
    memcpy(random_state, fixture.random, sizeof(fixture.random));
    error_state = 123;
    __asm__ volatile("fnclex\n fldcw %0" : : "m"(*control));
    const u32 result = ((Original)0x431ce0)(fixture.task, &fixture.score, fixture.budget, 100);
    unsigned short status, restored;
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=m"(status), "=m"(restored));
    assert((result & 255) == 1 && fixture.task[HOSTILE_EMITTED] == 1);
    assert(error_state == 123 && restored == *control && fixture.inference_calls == 1);
    memcpy(fixture.random, random_state, sizeof(fixture.random));
    /* Exception flags and TOP are observable. Condition codes are clobbered
     * by the original score callbacks and subsequent x87 instructions. */
    return status & 0x383f;
}

static void patch_jump(u32 address, const void* destination) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)destination - address - 5);
}

static void install_fs(void) {
    static u32 thread[1024];
    struct {
        u32 slot, base, limit, flags;
    } segment = {~0u, (u32)thread, 0xfffff, 0x51};
    u32 result;
    __asm__ volatile("int $0x80" : "=a"(result) : "a"(243), "b"(&segment) : "memory");
    assert(result == 0);
    const unsigned short selector = (segment.slot << 3) | 3;
    __asm__ volatile("movw %0, %%fs" : : "rm"(selector));
}

int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    install_fs();
    patch_jump(0x4766b0, &inference);
    patch_jump(0x597850, &allocate);
    patch_jump(0x597870, &release);
    u32 growth = 0, nonphysical = 0;
    for (u32 n = 0; n < 4096; ++n) {
        initialise(n);
        memcpy(&initial, &fixture, sizeof(initial));
        const unsigned short* control = n % 8 ? &normal_control : &alternate_control;
        assert(same(HOSTILE_CANDIDATE_SITE, hostile_candidate_bytes, sizeof(hostile_candidate_bytes)));
        const unsigned short status = run(control);
        memcpy(&expected, &fixture, sizeof(expected));
        memcpy(&fixture, &initial, sizeof(initial));
        patch_jump(HOSTILE_CANDIDATE_SITE, &hostile_candidate_entry);
        const u32 prior_admissions = hostile_candidate_applied;
        const unsigned short patched_status = run(control);
        assert(!memcmp(&fixture, &expected, sizeof(fixture)));
        assert(status == patched_status);
        if (hostile_candidate_applied != prior_admissions) {
            growth += fixture.allocation_count != 0;
            nonphysical += !get(fixture.pool + 0xf8);
        }
        memcpy((void*)HOSTILE_CANDIDATE_SITE, hostile_candidate_bytes, sizeof(hostile_candidate_bytes));
    }
    assert(hostile_candidate_applied == 3328 && hostile_candidate_forwarded == 768);
    assert(hostile_candidate_refused[HOSTILE_CANDIDATE_FLOAT] == 512);
    assert(hostile_candidate_refused[HOSTILE_CANDIDATE_OWNER] == 256 && growth && nonphysical == 256);
    printf("{\"cases\":4096,\"applied\":%u,", hostile_candidate_applied);
    printf("\"forwarded\":%u,", hostile_candidate_forwarded);
    printf("\"feature_growth\":%u,", growth);
    printf("\"nonphysical\":%u}\n", nonphysical);
    return 0;
}
