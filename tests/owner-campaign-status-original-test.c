#include <stdarg.h>
#include <stdint.h>

#include "rts-controls-freestanding32.h"
#include "campaign-wizard-original.inc"

#define THIS __attribute__((thiscall))
#define FAST __attribute__((fastcall))
typedef void *(*Factory)(void);
typedef void (THIS *Prepare)(void *, void *, void *, int);
typedef unsigned char (THIS *Candidate)(void *, float *, void *, int);
typedef void (THIS *Save)(void *);
typedef int (THIS *Lifetime)(void *);

static unsigned checks;
#define check(value) do { assert(value); ++checks; } while (0)

static unsigned char task[0x163], allocation[0x163], source[0x8d], profile[0x5c9];
static unsigned char caster[0xe4b], rejected[0xe4b], list[0x8d], context[0x8d], allies[0x8d], opponents[0x8d];
static unsigned spell, kind, range, availability_calls, next_calls, motion_calls, cast_calls, score_calls;
static unsigned area_count, context_count;
static int wait, permit_allocation;

static void put(void *base, unsigned offset, uint32_t value) {
    memcpy((char *)base + offset, &value, sizeof(value));
}

static uint32_t get(const void *base, unsigned offset) {
    uint32_t value;
    memcpy(&value, (const char *)base + offset, sizeof(value));
    return value;
}

static void global(uint32_t address, uint32_t value) {
    put((void *)address, 0, value);
}

static void attach_exception_segment(void) {
    static uint32_t thread[1024];
    struct { uint32_t index, base, limit, flags; } descriptor = {~0u, (uintptr_t)thread, 0xfffff, 0x51};
    int result;
    __asm__ volatile("int $0x80" : "=a"(result) : "0"(243), "b"(&descriptor) : "memory");
    check(!result);
    const unsigned short selector = (unsigned short)((descriptor.index << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
}

static void stub(uint32_t address, const void *callback) {
    unsigned char *code = (void *)address;
    code[0] = 0xe9;
    put(code, 1, (uintptr_t)callback - address - 5);
}

static void returning(uint32_t address, unsigned pop) {
    unsigned char *code = (void *)address;
    code[0] = 0xc2;
    code[1] = pop;
    code[2] = 0;
}

static void *allocate(unsigned size) {
    check(size == sizeof(allocation));
    return permit_allocation ? allocation : 0;
}

static unsigned char FAST available(void *a, void *b, unsigned id, void *out) {
    check(a == source && b == source && id == spell);
    ++availability_calls;
    put(out, 0, wait);
    return 1;
}

static void *THIS ally_list(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2);
    return list;
}

static int THIS iterable_count(void *collection) {
    if (collection == list)
        return 2;
    if (collection == context)
        return context_count;
    check(collection == opponents);
    return area_count;
}

static unsigned THIS begin(void *collection) {
    check(collection == list);
    return 9;
}

static void *THIS next(void *collection, unsigned cursor) {
    check(collection == list && cursor == 9);
    switch (next_calls++) {
    case 0: return rejected;
    case 1: return caster;
    default: return 0;
    }
}

static int THIS motion_status(void *actor) {
    check(actor == caster || actor == rejected);
    ++motion_calls;
    return actor == rejected;
}

static int FAST can_cast(void *actor, unsigned id, int x, int y, int z, void *target) {
    check(actor == caster && id == spell && x == 15 && y == 3 && z == 2 && target == caster);
    ++cast_calls;
    return 0;
}

static void *THIS feature_list(void *receiver, void *descriptor) {
    check(receiver == task && get(descriptor, 0x35) == (uintptr_t)caster);
    return context;
}

static void *THIS nearby_opponents(void *receiver, unsigned owner, int x, int y, int z, unsigned r) {
    check(receiver == task && owner == 2 && x == 15 && y == 3 && z == 2 && r == range);
    return opponents;
}

static void *THIS nearby_allies(void *receiver, unsigned owner, int x, int y, int z, unsigned r) {
    check(receiver == task && owner == 2 && x == 15 && y == 3 && z == 2 && r == range);
    return allies;
}

static int THIS deadline(void *receiver, int tick, unsigned id, void *task_source) {
    check(receiver == task && tick == 8 && id == kind && task_source == source);
    return 10;
}

struct Feature { int id; double weight; };
static const struct Feature target78[] = {
    {12, 1}, {2, 1}, {6, 1}, {-7, 1}, {70, 1}, {-59, 1}, {60, 1}, {-64, 1}
};
static const struct Feature area78[] = {
    {-1, 1}, {2, 2}, {6, 1}, {-7, 1}, {70, 2}, {-59, 1}, {60, 2}
};
static const struct Feature target84[] = {
    {-12, 1}, {2, 8}, {-6, 1}, {7, 2}, {60, 1}, {-65, 1}, {64, 1}
};
static const struct Feature area84[] = {
    {12, 1}, {-1, 1}, {2, 2}, {7, 1}, {70, 1}, {59, 2}, {60, 2}, {64, 1}, {-65, 2}
};

static float features(void *first, void *second, float *input, float *value, unsigned count, ...) {
    const int local = second == context;
    check(local ? get(first, 0x35) == (uintptr_t)caster : first == allies && second == opponents);
    const struct Feature *expected = spell == 78 ? (local ? target78 : area78) : (local ? target84 : area84);
    check(count == (spell == 78 ? (local ? 8u : 7u) : (local ? 7u : 9u)));
    check(*input == 2.0f && *value == (spell == 78 ? 1.0f : 0.5f) + 0.125f * score_calls);
    va_list args;
    va_start(args, count);
    for (unsigned i = 0; i < count; ++i) {
        const double weight = va_arg(args, double);
        const int id = va_arg(args, int);
        check(weight == expected[i].weight && id == expected[i].id);
    }
    va_end(args);
    ++score_calls;
    *value += 0.125f;
    return *value;
}

static void THIS final_score(void *receiver, void *actor, unsigned id, float *input, float *value, unsigned count) {
    check(receiver == task && actor == caster && id == spell && count == 1);
    const float seed = spell == 84 ? 0.5f : (context_count ? 1.0f : 0.0f);
    check(*input == (seed ? 2.0f : 0.0f) && *value == seed + 0.125f * score_calls);
    *value += 0.25f;
}

struct Methods {
    uint32_t factory, prepare, candidate, save, lifetime, vtable;
    unsigned spell, kind, range;
};

static void verify(const struct Methods *m) {
    spell = m->spell;
    kind = m->kind;
    range = m->range;
    permit_allocation = 0;
    check(!((Factory)m->factory)());
    permit_allocation = 1;
    memset(allocation, 0, sizeof(allocation));
    check(((Factory)m->factory)() == allocation);
    check(get(allocation, 4) == kind && get(allocation, 0) == m->vtable &&
          get(allocation, 0x23) == UINT32_MAX);
    memcpy(task, allocation, sizeof(task));

    put(source, 0x39, 1);
    availability_calls = 0;
    ((Prepare)m->prepare)(task, source, 0, 8);
    check(!task[0x149] && !availability_calls);
    put(source, 0x39, 0);
    wait = 0x7fffffff;
    ((Prepare)m->prepare)(task, source, 0, 8);
    check(!task[0x149] && get(task, 0x14e) == 0x7fffffffu);
    wait = 7;
    ((Prepare)m->prepare)(task, source, 0, 8);
    check(task[0x149] && get(task, 0x14a) == (uintptr_t)caster &&
          get(task, 0x152) == (uintptr_t)list && get(task, 0x156) == 9 && get(task, 0x16) == 10);

    Candidate next_candidate = (Candidate)m->candidate;
    float score = 13;
    next_calls = motion_calls = cast_calls = score_calls = 0;
    context_count = area_count = 1;
    check(!next_candidate(task, &score, 0, 11) && next_calls == 1 && !motion_calls && score == 13);
    next_calls = 0;
    check(next_candidate(task, &score, 0, 10) && next_calls == 2 && motion_calls == 2 && cast_calls == 1 &&
          score_calls == 2 && score == (spell == 78 ? 1.5f : 1.0f));
    ((Save)m->save)(task);
    check(get(task, 0x15e) == (uintptr_t)caster);
    check(!next_candidate(task, &score, 0, 10) && !get(task, 0x15a) &&
          get(task, 0x15e) == (uintptr_t)caster);
    next_calls = score_calls = 0;
    context_count = area_count = 0;
    check(next_candidate(task, &score, 0, 10) && !score_calls && score == (spell == 78 ? 0.25f : 0.75f));
    if (spell == 84) {
        const uint32_t overhead = 0x650000 + (15 + 3 * 16 + 3 * 256) * 12;
        global(overhead, 1);
        next_calls = 0;
        check(!next_candidate(task, &score, 0, 10) && !get(task, 0x15a));
        global(overhead, 0);
        global(overhead + 4, 1);
        next_calls = 0;
        check(!next_candidate(task, &score, 0, 10));
        global(overhead + 4, 0xffff);
        next_calls = 0;
        check(next_candidate(task, &score, 0, 10));
    }

    task[0x162] = 1;
    check(((Lifetime)m->lifetime)(task) == 21 && !task[0x162] && get(task, 0x15e) == (uintptr_t)caster);
}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x420000, 0x440000, 0x450000, 0x4e0000, 0x510000, 0x590000};
    const uint32_t data[] = {0x5e0000, 0x650000, 0x6b0000, 0x6c0000};
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i)
        check(mmap((void *)code[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)code[i]);
    for (unsigned i = 0; i < sizeof(data) / sizeof(data[0]); ++i)
        check(mmap((void *)data[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)data[i]);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        memcpy((void *)bodies[i].address, bodies[i].bytes, bodies[i].size);
    stub(0x597850, allocate);
    returning(0x4e1360, 0);
    returning(0x407650, 0);
    const uint32_t constructors[] = {0x429b60, 0x429c60, 0x429d70, 0x429e70};
    for (unsigned i = 0; i < sizeof(constructors) / sizeof(constructors[0]); ++i)
        returning(constructors[i], 12);
    returning(0x4296c0, 4);
    stub(0x40a950, available);
    stub(0x40f9e0, ally_list);
    stub(0x4078a0, iterable_count);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x40eff0, deadline);
    stub(0x51fef0, motion_status);
    stub(0x40ad00, can_cast);
    stub(0x40fc40, feature_list);
    stub(0x40ff50, nearby_opponents);
    stub(0x411ab0, nearby_allies);
    stub(0x40eba0, features);
    stub(0x40ec70, final_score);
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i) {
        int result;
        __asm__ volatile("int $0x80" : "=a"(result) : "0"(125), "b"(code[i]), "c"(0x10000),
                          "d"(PROT_READ | PROT_EXEC) : "memory");
        check(result == 0);
    }
    attach_exception_segment();
    global(0x6c5494, 16);
    global(0x6c5498, 16);
    global(0x6c549c, 4);
    global(0x5e147c, 9);
    global(0x6c54dc, 0x650000);
    global(0x6cb942 + 3 * 4, 3 * 16);
    global(0x6cb8c6 + 2 * 4, 3 * 256);
    global(0x6c1855, 11);
    global(0x6c1b26, 17);
    global(0x6c1df7, 13);
    global(0x6bee16, 23);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0x8, 15);
    put(caster, 0xc, 3);
    put(caster, 0x10, 2);
    put(caster, 0x1c, 18);
    put(caster, 0xac, (uintptr_t)profile);
    put(caster, 0x174, 2);
    put(caster, 0x95a, 1);
    put(profile, 0, 25);
    put(profile, 0x19c, 24);
    const struct Methods spell78 = {0x41e530, 0x4501f0, 0x4502b0, 0x450720, 0x450730, 0x5c5624, 78, 43, 23};
    const struct Methods spell84 = {0x41e7a0, 0x4508b0, 0x450970, 0x450e80, 0x450e90, 0x5c5640, 84, 48, 17};
    verify(&spell78);
    verify(&spell84);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign status: %u checks\n", checks);
    return 0;
}
