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
typedef int (FAST *Lifetime)(void *, void *);

static unsigned checks;
#define check(value) do { assert(value); ++checks; } while (0)

static unsigned char task[0x163], allocation[0x163], source[0x8d], profile[0x5c9];
static unsigned char caster[0xe4b], target[0xe4b], rejected[0xe4b], list[0x8d], context[0x8d];
static unsigned char allies[0x8d], opponents[0x8d], world[0x498], seen[6][0xe4b];
static unsigned char ordinary_profile[0x5c9], active_task[8];
static unsigned spell, kind, range, availability_calls, next_calls, cast_calls, score_calls, final_calls, propagated;
static unsigned context_count, net_damage, alternate_calls, nearby_calls;
static int wait, permit_allocation, can_position;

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

static void *THIS ordinary_list(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2);
    check(spell == 79);
    return list;
}

static void *THIS alternate_list(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2 && spell == 42);
    ++alternate_calls;
    return list;
}

static int THIS iterable_count(void *collection) {
    if (collection == list)
        return 2;
    if (collection == context)
        return context_count;
    assert(0);
    return 0;
}

static unsigned THIS begin(void *collection) {
    check(collection == list);
    return 9;
}

static void *THIS next(void *collection, unsigned cursor) {
    check(collection == list && cursor == 9);
    switch (next_calls++) {
    case 0: return rejected;
    case 1: return target;
    default: return 0;
    }
}

static int FAST can_cast(void *actor, unsigned id, int x, int y, int z, void *target_actor) {
    check(actor == caster && id == spell && x == 15 && y == 3 && z == 2 && target_actor == target);
    ++cast_calls;
    return !can_position;
}

static void *THIS feature_list(void *receiver, void *descriptor) {
    check(receiver == task && get(descriptor, 0x35) == (uintptr_t)target);
    return context;
}

static void *THIS nearby_opponents(void *receiver, unsigned owner, int x, int y, int z, unsigned r) {
    check(receiver == task && owner == 2 && x == 1 && y == 15 && z == 3 && r == range);
    check(nearby_calls++ == 0);
    return opponents;
}

static void *THIS nearby_allies(void *receiver, unsigned owner, int x, int y, int z, unsigned r) {
    check(receiver == task && owner == 2 && x == 1 && y == 15 && z == 3 && r == range);
    check(nearby_calls++ == 1);
    return allies;
}

static int THIS deadline(void *receiver, int tick, unsigned id, void *task_source) {
    check(receiver == task && tick == 8 && id == kind && task_source == source);
    return 10;
}

static int THIS regional_metric(void *actor, unsigned category) {
    check(actor == target && category == 1 && spell == 42);
    return -7;
}

static void FAST add_metric(unsigned feature, int value, float weight, float *input, float *score) {
    if (spell == 79)
        check(feature == 129 && value == (int)net_damage && weight == 1 && *input == 0);
    else
        check(feature == 55 && value == -7 && weight == 2 && *input == 4);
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
static const struct Feature target79[] = {{-1,1},{59,1},{2,1},{60,1},{-6,1},{-7,1},{64,1},{65,1},{70,1},{-12,1}};
static const struct Feature target42[] = {{12,2},{6,1},{70,2},{-59,1},{60,2},{64,2}};
static const struct Feature creature42[] = {{2,2},{4,2},{-5,1},{113,1}};
static const struct Feature area42[] = {{-1,1},{-2,1},{-6,1},{-7,1},{70,1},{59,1},{60,1},{64,1},{65,1}};

static void *THIS task_lookup(void *actor, unsigned index) {
    check(actor == caster && index == 0 && spell == 42 && !context_count);
    return active_task;
}

static int THIS motion_status(void *actor) {
    check(actor == target && spell == 79);
    return 0;
}

static int THIS connected(void *scratch, int tx, int ty, int tz, int ox, int oy, int oz,
                          unsigned height, unsigned center, unsigned other, int z1, int z2, void *query) {
    check(scratch && query && height == 28 && center == 3 && other >= 4 && other <= 6 && z1 == 0 && z2 == 0);
    check(tx == 0 && ty == 0 && tz == 42 && ox == 0 && oy == 0 && oz == 24);
    return 1;
}

static int THIS is_opponent(void *actor, void *relative_to) {
    check(relative_to == caster && (actor == seen[0] || actor == seen[1] || actor == seen[2]));
    return actor != seen[2];
}

static float features(void *first, void *second, float *input, float *value, unsigned count, ...) {
    const struct Feature *expected;
    unsigned size;
    if (spell == 79) {
        check(second == context && score_calls == 0 && *input == 0 && *value == 0);
        expected = target79;
        size = sizeof(target79)/sizeof(*target79);
    } else if (second == context) {
        check(score_calls == 0 && *input == 4 && *value == 0);
        expected = target42;
        size = sizeof(target42)/sizeof(*target42);
    } else if (second == opponents) {
        check(first == allies && nearby_calls == 2 && score_calls == 1 + context_count);
        expected = area42;
        size = sizeof(area42)/sizeof(*area42);
    } else {
        check(get(second, 0x35) == 0 && score_calls == context_count);
        expected = creature42;
        size = sizeof(creature42)/sizeof(*creature42);
    }
    if (first != allies)
        check(get(first, 0x35) == (uintptr_t)target);
    check(count == size);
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
    check(*input == (spell == 79 ? 0.0f : 4.0f));
    ++final_calls;
    *value += 0.25f;
}

struct Methods {
    uint32_t factory, prepare, candidate, save, lifetime, vtable;
    unsigned spell, kind, range, mode, slot;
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
    alternate_calls = 0;
    ((Prepare)m->prepare)(task, source, 0, 8);
    check(task[0x149] && get(task, 0x14a) == (uintptr_t)caster &&
          get(task, 0x152) == (uintptr_t)list && get(task, 0x156) == 9 && get(task, 0x16) == 10);
    check(alternate_calls == (spell == 42));

    Candidate next_candidate = (Candidate)m->candidate;
    float score = 13;
    next_calls = cast_calls = score_calls = final_calls = nearby_calls = 0;
    can_position = 0;
    context_count = 1;
    net_damage = 29;
    check(!next_candidate(task, &score, 0, 11) && next_calls == 1 && !cast_calls && score == 13);
    next_calls = 0;
    check(!next_candidate(task, &score, 0, 10) && cast_calls == 1 && !final_calls && score == 13);
    next_calls = 0;
    can_position = 1;
    check(next_candidate(task, &score, 0, 10) && next_calls == 2 && cast_calls == 2 && final_calls == 1 &&
          score_calls == (spell == 79 ? 1u : 3u) && score == (spell == 79 ? 0.5f : 0.75f));
    ((Save)m->save)(task);
    check(get(task, 0x15e) == (uintptr_t)target);
    check(!next_candidate(task, &score, 0, 10) && !get(task, 0x15a) &&
          get(task, 0x15e) == (uintptr_t)target);
    context_count = next_calls = score_calls = final_calls = nearby_calls = 0;
    put(active_task, 4, 6);
    check(next_candidate(task, &score, 0, 10) && score_calls == (spell == 79 ? 0u : 2u) &&
          final_calls == 1 && score == (spell == 79 ? 0.375f : 0.6f + 0.625f));
    next_calls = score_calls = final_calls = nearby_calls = 0;
    if (spell == 79) {
        global(0x6df180, 0);
        check(!next_candidate(task, &score, 0, 10) && !final_calls && !get(task, 0x15a));
        global(0x6df180, 6);
    } else {
        put(active_task, 4, 5);
        check(next_candidate(task, &score, 0, 10) && final_calls == 1 && score == -0.6f + 0.625f);
    }

    task[0x162] = 1;
    global(m->mode, 3);
    check(((Lifetime)m->lifetime)(task, 0) == 21 && !task[0x162] && get(task, 0x15e) == (uintptr_t)target);
    global(m->mode, 0);
    global(0x6898d0, (uintptr_t)world);
    global(0x6894a0, 0x650000);
    put(world, m->slot, 19);
    propagated = 0;
    check(((Lifetime)m->lifetime)(task, 0) == 15 && propagated == 3);
    global(0x6898d0, 0u - m->slot);
    check(((Lifetime)m->lifetime)(task, 0) == 12 && propagated == 3);
}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x420000, 0x440000, 0x450000, 0x460000, 0x4e0000, 0x510000, 0x520000, 0x590000};
    const uint32_t data[] = {0x5c0000, 0x5e0000, 0x650000, 0x680000, 0x6b0000, 0x6c0000, 0x6d0000};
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
    returning(0x597870, 0);
    stub(0x40f910, ordinary_list);
    stub(0x40f9e0, alternate_list);
    stub(0x4078a0, iterable_count);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x40eff0, deadline);
    stub(0x523240, regional_metric);
    stub(0x522770, task_lookup);
    stub(0x51fef0, motion_status);
    stub(0x51e4a0, is_opponent);
    stub(0x4e1db0, connected);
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
    put(caster, 0x8, -1);
    put(caster, 0xc, 19);
    put(caster, 0x10, 2);
    put(caster, 0x174, 2);
    put(caster, 0x95a, 1);
    put(rejected, 0x7c, 1);
    put(rejected, 0xac, (uintptr_t)ordinary_profile);
    put(target, 0, 3);
    put(target, 0x8, 17);
    put(target, 0xc, -1);
    put(target, 0x10, 3);
    put(target, 0x1c, 18);
    put(target, 0xac, (uintptr_t)ordinary_profile);
    put(target, 0x90, -5);
    put(target, 0xe4, 10);
    put(target, 0x778, 30);
    put(ordinary_profile, 0, 1);
    put(ordinary_profile, 0x19c, 24);
    put(profile, 0, 25);
    put(profile, 0x19c, 24);
    for (unsigned i = 0; i < 6; ++i) {
        put(seen[i], 0, i + 4);
        put(seen[i], 4, i != 3);
        put(seen[i], 8, 2);
        put(seen[i], 0xc, 15);
        put(seen[i], 0x10, 3);
        put(seen[i], 0xac, (uintptr_t)ordinary_profile);
        put(seen[i], 0xe4, 100);
    }
    put(seen[0], 0xac, (uintptr_t)profile);
    put(seen[0], 0xe4, 30);
    put(seen[1], 0x90, 1);
    put(seen[1], 0xa0, 1);
    put(seen[1], 0xe4, 9);
    put(seen[2], 0xe4, 20);
    put(seen[4], 0xe4, 0);
    put(seen[5], 8, 1);
    put(seen[5], 0x10, 63);
    global(0x6def58, (uintptr_t)seen);
    global(0x6def5c, 1);
    global(0x6df180, 6);
    global(0x6bf244, 200);
    global(0x6bf268, 0);
    global(0x6bf0f3, 5);
    global(0x6be2de, 50);
    global(0x6b9577, 60);
    global(0x6be433, 20);
    global(0x6bfabb, 40);
    const struct Methods spell79 = {0x41cc70, 0x44bca0, 0x44bd40, 0x44c460, 0x44c470, 0x5c5560, 79, 44, 17, 0x6bf240, 0x460};
    const struct Methods spell42 = {0x421230, 0x45ca80, 0x45cb40, 0x45d1b0, 0x45d1c0, 0x5c5800, 42, 52, 17, 0x6b8a0b, 0x490};
    verify(&spell79);
    verify(&spell42);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign enchant: %u checks\n", checks);
    return 0;
}
