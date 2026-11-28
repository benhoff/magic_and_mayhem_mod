/* Exercise the live selector body against the immutable No-CD function with
 * identical strategic RNG, evaluator callbacks and packed engine state. */
#include "rts-controls-freestanding32.h"
#include "owner-task-original-image.h"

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
#include "../runtime/rts-controls/owner_task_selection.h"

enum { EVALUATORS = 7, SCORES = 11 };
struct Fixture {
    u8 brain[0x12000], source[0x8d], actor[0x178], evaluators[EVALUATORS][0x40];
    u32 rng[252], budget[3], events[256], event_count, draws;
} state, before, expected;

static u32* const rng = (u32*)0x6a29d8;
static u32* const threshold = (u32*)0x5d854c;
static u32 list[EVALUATORS], methods[4];
static u32 limits[EVALUATORS];
static float scores[EVALUATORS][SCORES];

static void event(u32 kind, u8* evaluator, u32 detail) {
    assert(state.event_count < sizeof(state.events) / sizeof(*state.events));
    state.events[state.event_count++] = kind | get(evaluator + 0x30) << 8 | detail << 12;
}

static void THIS prepare(void* object, void* source, void* snapshot, u32 tick) {
    u8* evaluator = object;
    assert(source == state.source && snapshot == state.brain + TASK_SNAPSHOT);
    assert(tick == 100 && get(evaluator + 8) == (u32)source);
    assert(get(evaluator + 0x27) == 4);
    put(evaluator + 0x34, 0);
    event(0, evaluator, 0);
}

static u32 THIS next_score(void* object, float* score, void* raw_budget, u32 tick) {
    u8* evaluator = object;
    u32* budget = raw_budget;
    const u32 index = get(evaluator + 0x30);
    const u32 cursor = get(evaluator + 0x34);
    event(1, evaluator, budget[2]);
    assert(tick == 100 && index < EVALUATORS);
    if ((int)budget[2] <= 0 || cursor == limits[index])
        return 0;
    put(evaluator + 0x34, cursor + 1);
    --budget[2];
    *score = scores[index][cursor];
    return 1;
}

static void THIS save(void* object) {
    u8* evaluator = object;
    const u32 cursor = get(evaluator + 0x34);
    assert(cursor);
    event(2, evaluator, cursor);
}

static void initialise(u32 number) {
    const float sample[] = {-1, -.875f, -.5f, -0.0f, 0.0f, .5f, .75f, 1, 1,
                            __builtin_nanf(""), __builtin_inff()};
    const u32 count = number % (EVALUATORS + 1);
    memset(&state, 0, sizeof(state));
    put(state.brain + TASK_EVALUATORS_BEGIN, (u32)list);
    put(state.brain + TASK_EVALUATORS_END, (u32)(list + count));
    put(state.brain + TASK_TICK, 100);
    task_write_score(state.brain + TASK_BEST, -2);
    state.brain[TASK_WEIGHTED] = number % 3 != 0;
    state.brain[TASK_RESET] = 1;
    put(state.source + 0x35, (u32)state.actor);
    put(state.source + 0x89, 3);
    put(state.actor + 0x174, 4);
    memset(state.source + 0x41, 1, 8);
    for (u32 i = 0; i < count; ++i) {
        put(state.evaluators[i], (u32)methods);
        put(state.evaluators[i] + 0x30, i);
        limits[i] = (number + 3 * i) % (SCORES + 1);
        for (u32 j = 0; j < limits[i]; ++j)
            scores[i][j] = sample[(number / 7 + 2 * i + 5 * j) % SCORES];
    }
    state.rng[0] = 0;
    state.rng[1] = 103;
    u32 seed = number + 11;
    for (u32 i = 2; i < 252; ++i) {
        seed = 1664525 * seed + 1013904223;
        state.rng[i] = seed;
    }
}

static char* append(char* out, const char* label, u32 value) {
    while (*label)
        *out++ = *label++;
    char digits[10];
    u32 count = 0;
    do {
        digits[count++] = '0' + value % 10;
        value /= 10;
    } while (value);
    while (count)
        *out++ = digits[--count];
    return out;
}

int main(void) {
    assert(mmap((void*)0x400000, 0x300000, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)0x400000);
    for (u32 i = 0; i < sizeof(original_parts) / sizeof(*original_parts); ++i)
        memcpy((void*)original_parts[i].address, original_parts[i].bytes, original_parts[i].size);
    methods[0] = (u32)&prepare;
    methods[2] = (u32)&next_score;
    methods[3] = (u32)&save;
    for (u32 i = 0; i < EVALUATORS; ++i)
        list[i] = (u32)state.evaluators[i];

    typedef u32 (THIS *Original)(void*, void*, void*, u32, void*, u32, u32);
    const Original original = (Original)0x4284e0;
    u32 slices = 0, saves = 0, candidates = 0, yields = 0;
    const unsigned short control = 0x023f;
    __asm__ volatile("fldcw %0" : : "m"(control));
    for (u32 number = 0; number < 4096; ++number) {
        initialise(number);
        do {
            state.budget[2] = 1 + (number + slices) % 5;
            state.event_count = 0;
            memcpy(&before, &state, sizeof(state));
            memcpy(rng, state.rng, sizeof(state.rng));
            *threshold = 3;
            const u32 saved = original(state.brain, state.source, state.budget, 0, 0, 1, 0) & 255;
            assert(*threshold == 3);
            memcpy(state.rng, rng, sizeof(state.rng));
            memcpy(&expected, &state, sizeof(state));
            memcpy(&state, &before, sizeof(state));
            memcpy(rng, state.rng, sizeof(state.rng));
            assert((u32)task_select(state.brain, state.source, (u8*)state.budget,
                                   0, 0, 1, 0, &candidates) == saved);
            assert(*threshold == 3);
            memcpy(state.rng, rng, sizeof(state.rng));
            assert(memcmp(&state, &expected, sizeof(state)) == 0);
            ++slices;
            saves += saved;
            yields += !state.brain[TASK_RESET];
            assert(slices < 200000);
        } while (!state.brain[TASK_RESET]);
    }
    assert(saves && candidates && yields);
    for (u32 i = 0; i < sizeof(original_parts) / sizeof(*original_parts); ++i)
        assert(memcmp((void*)original_parts[i].address, original_parts[i].bytes,
                      original_parts[i].size) == 0);
    char result[160];
    char* end = append(result, "{\"cases\":", 4096);
    end = append(end, ",\"slices\":", slices);
    end = append(end, ",\"saved_slices\":", saves);
    end = append(end, ",\"candidates\":", candidates);
    end = append(end, ",\"yielded_slices\":", yields);
    *end++ = '}';
    *end++ = '\n';
    output(result, end - result);
    return 0;
}
