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
static unsigned char caster[0xe4b], rejected[0xe4b], list[0x8d], context[0x8d], allies[0x8d], opponents[0x8d], world[0x228];
static unsigned spell, kind, range, availability_calls, next_calls, cast_calls, score_calls, final_calls, propagated;
static unsigned area_count, context_count;
static int wait, permit_allocation, apply_existing_effect;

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

static int FAST can_cast(void *actor, unsigned id, int x, int y, int z, void *target) {
    check(actor == caster && id == spell && x == 15 && y == 3 && z == 2 && target == caster);
    ++cast_calls;
    if (apply_existing_effect)
        put(caster, 0x8c, 1);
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

static int THIS regional_metric(void *actor, unsigned category) {
    check(actor == caster && category == 0 && spell == 85);
    return -7;
}

static void FAST add_metric(unsigned feature, int value, float weight, float *input, float *score) {
    check(feature == 55 && value == -7 && weight == 2 && *input == 2 && *score == 0.5f);
    *score += 0.125f;
}

static void THIS select_propagation(void *scratch, void *implementation) {
    check(scratch != 0 && implementation == (void *)0x650000);
}

static void THIS begin_propagation(void *scratch, unsigned key, unsigned phase) {
    check(scratch != 0 && key == 19 && phase == 0);
}

static int THIS propagate(void *scratch) {
    check(scratch != 0);
    return ++propagated == 3;
}

struct Feature { int id; double weight; };
static const struct Feature target74[] = {
    {12,2},{2,2},{6,2},{7,2},{-59,2},{-60,2},{64,2},{65,2}
};
static const struct Feature area74[] = {
    {-1,1},{-2,1},{-6,1},{-7,1},{59,1},{60,1},{64,1},{65,1}
};
static const struct Feature target85[] = {{2,5},{6,2},{7,2}};
static const struct Feature area85[] = {
    {-12,1},{-1,1},{2,2},{7,1},{70,1},{59,2},{60,2},{64,1},{65,2}
};

static float seed(void) {
    return spell == 85 ? 0.625f : (context_count ? 1.0f : 0.0f);
}

static float features(void *first, void *second, float *input, float *value, unsigned count, ...) {
    const int local = second == context;
    check(local ? get(first, 0x35) == (uintptr_t)caster : first == allies && second == opponents);
    const struct Feature *expected = spell == 74 ? (local ? target74 : area74) : (local ? target85 : area85);
    check(count == (spell == 74 ? 8u : (local ? 3u : 9u)));
    check(*input == (seed() ? 2.0f : 0.0f) && *value == seed() + 0.125f * score_calls);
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
    check(*input == (seed() ? 2.0f : 0.0f) && *value == seed() + 0.125f * score_calls);
    ++final_calls;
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
    next_calls = cast_calls = score_calls = final_calls = 0;
    context_count = 1;
    area_count = 1;
    put(rejected, 0x90, spell == 74 ? 1 : 0);
    put(rejected, 0x78c, spell == 85 ? 1 : 0);
    put(rejected, 0x5ec, 2);
    check(!next_candidate(task, &score, 0, 11) && next_calls == 1 && !cast_calls && score == 13);
    next_calls = 0;
    check(next_candidate(task, &score, 0, 10) && next_calls == 2 && cast_calls == 1 && final_calls == 1 &&
          score_calls == (spell == 74 ? 2u : 1u) && score == (spell == 74 ? 1.5f : 1.0f));
    ((Save)m->save)(task);
    check(get(task, 0x15e) == (uintptr_t)caster);
    check(!next_candidate(task, &score, 0, 10) && !get(task, 0x15a) &&
          get(task, 0x15e) == (uintptr_t)caster);
    next_calls = score_calls = final_calls = 0;
    context_count = 0;
    check(next_candidate(task, &score, 0, 10) && score_calls == 2 && final_calls == 1 &&
          score == (spell == 74 ? 0.5f : 1.125f));
    next_calls = score_calls = final_calls = 0;
    if (spell == 74)
        area_count = 0;
    else
        apply_existing_effect = 1;
    check(!next_candidate(task, &score, 0, 10) && score_calls == (spell == 74 ? 1u : 0u) &&
          !final_calls && get(task, 0x15e) == (uintptr_t)caster);
    put(caster, 0x8c, 0);
    apply_existing_effect = 0;

    task[0x162] = 1;
    global(0x6be42b, 3);
    check(((Lifetime)m->lifetime)(task) == (spell == 74 ? 24 : 21) &&
          !task[0x162] && get(task, 0x15e) == (uintptr_t)caster);
    if (spell == 74) {
        global(0x6be42b, 0);
        global(0x6898d0, (uintptr_t)world);
        global(0x6894a0, 0x650000);
        put(world, 0x220, 19);
        propagated = 0;
        check(((Lifetime)m->lifetime)(task) == 18 && propagated == 3);
        global(0x6898d0, 0u - 0x220u);
        check(((Lifetime)m->lifetime)(task) == 15 && propagated == 3);
    }

}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x420000, 0x440000, 0x450000, 0x460000, 0x4e0000, 0x520000, 0x590000};
    const uint32_t data[] = {0x5e0000, 0x650000, 0x680000, 0x6b0000, 0x6c0000};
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
    stub(0x523240, regional_metric);
    stub(0x40ea00, add_metric);
    stub(0x464ca0, select_propagation);
    stub(0x464cb0, begin_propagation);
    stub(0x464ec0, propagate);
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
    global(0x6c1855, 11);
    global(0x6c1b26, 17);
    global(0x6c1df7, 13);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0x8, 15);
    put(caster, 0xc, 3);
    put(caster, 0x10, 2);
    put(caster, 0x1c, 18);
    put(caster, 0xac, (uintptr_t)profile);
    put(caster, 0x5ec, 2);
    put(caster, 0x174, 2);
    put(caster, 0x95a, 1);
    put(profile, 0, 25);
    put(profile, 0x19c, 24);
    const struct Methods spell74 = {0x41e050, 0x44f3a0, 0x44f460, 0x44f8d0, 0x44f8e0, 0x5c55ec, 74, 39, 17};
    const struct Methods spell85 = {0x420ac0, 0x45b5d0, 0x45b690, 0x45bb00, 0x45bb10, 0x5c57c8, 85, 51, 17};
    verify(&spell74);
    verify(&spell85);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign effects: %u checks\n", checks);
    return 0;
}
