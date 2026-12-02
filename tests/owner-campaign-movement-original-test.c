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
typedef unsigned char (THIS *Execute)(void *, unsigned, unsigned, unsigned);

static unsigned checks;
#define check(value) do { assert(value); ++checks; } while (0)

static unsigned char task[0x167], allocation[0x167], source[0x8d], profile[0x5c9];
static unsigned char caster[0xe4b], target[0xe4b], rejected[0xe4b], list[0x8d], context[0x8d];
static unsigned char allies[0x8d], opponents[0x8d], world[0x458], active_task[8];
static uint32_t order[5] = {2, 15, 11, 2, 16};
static unsigned spell, kind, range, allocations, availability_calls, next_calls, position_calls;
static unsigned context_count, opponent_count, alternate_calls, features_calls, final_calls;
static unsigned order_calls, inventory_calls, casts, propagation_steps, movement_wait;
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
    check(size == (spell == 83 ? 0x163u : 0x167u));
    ++allocations;
    return permit_allocation ? allocation : 0;
}

static unsigned char FAST available(void *a, void *b, unsigned id, void *out) {
    check(a == source && b == source && id == spell);
    ++availability_calls;
    put(out, 0, wait);
    return 1;
}

static void *THIS alternate_list(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2 && spell == 83);
    ++alternate_calls;
    return list;
}

static int THIS iterable_count(void *collection) {
    if (collection == list)
        return 2;
    if (collection == context)
        return context_count;
    check(collection == opponents);
    return opponent_count;
}

static unsigned THIS begin(void *collection) {
    check(collection == (spell == 83 ? list : source));
    return 9;
}

static void *THIS next(void *collection, unsigned cursor) {
    check(collection == (spell == 83 ? list : source) && cursor == 9);
    if (spell == 82)
        return caster;
    switch (next_calls++) {
    case 0: return rejected;
    case 1: return target;
    default: return 0;
    }
}

static int THIS deadline(void *receiver, int tick, unsigned id, void *task_source) {
    check(receiver == task && tick == 8 && id == kind && task_source == source);
    return 10;
}

static int THIS motion_status(void *actor) {
    check(spell == 83 && (actor == rejected || actor == target));
    return actor == rejected;
}

static int FAST can_cast(void *actor, unsigned id, int x, int y, int z, void *target_actor) {
    check(actor == caster && id == 83 && x == 15 && y == 3 && z == 2 && target_actor == target);
    ++position_calls;
    return !can_position;
}

static void *THIS feature_list(void *receiver, void *descriptor) {
    check(receiver == task && get(descriptor, 0x35) == (uintptr_t)target && spell == 83);
    return context;
}

static void check_area(void *receiver, unsigned owner, int x, int y, int z, unsigned distance) {
    check(receiver == task && owner == 2 && distance == range);
    check(spell == 83 ? x == 1 && y == 31 && z == 3 : x == 15 && y == 3 && z == 2);
}

static void *THIS nearby_opponents(void *receiver, unsigned owner, int x, int y, int z, unsigned distance) {
    check_area(receiver, owner, x, y, z, distance);
    return opponents;
}

static void *THIS nearby_allies(void *receiver, unsigned owner, int x, int y, int z, unsigned distance) {
    check_area(receiver, owner, x, y, z, distance);
    return allies;
}

static const uint32_t *THIS snapshot_order(void *actor, void *buffer) {
    check(actor == caster && buffer && spell == 82);
    ++order_calls;
    return order;
}

static void *THIS task_lookup(void *actor, unsigned index) {
    check(actor == caster && index == 0 && spell == 82);
    return active_task;
}

static int THIS ready(void *actor, unsigned id, unsigned count) {
    check(actor == caster && id == 82 && count == 1);
    return movement_wait;
}

static void THIS use_inventory(void *actor) {
    check(actor == caster);
    ++inventory_calls;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == 82 && get(descriptor, 0x1c) == 1 && get(descriptor, 0x20) == 1);
    check(get(descriptor, 0x24) == 1 && get(descriptor, 0x28) == UINT32_MAX && get(descriptor, 0x2c) == 0);
    ++casts;
}

static void THIS select_propagation(void *scratch, void *implementation) {
    check(scratch && implementation == (void *)0x650000);
}

static void THIS begin_propagation(void *scratch, unsigned key, unsigned phase) {
    check(scratch && key == 19 && phase == 0);
}

static int THIS propagate(void *scratch) {
    check(scratch);
    return ++propagation_steps == 3;
}

struct Feature { int id; double weight; };
static const struct Feature target83[] = {{12,2},{2,2},{7,1},{-6,1},{70,2},{-59,1},{60,2},{64,2}};
static const struct Feature area83[] = {{-1,1},{2,1},{-6,1},{7,1},{70,1},{-59,1},{60,1},{64,1}};
static const struct Feature area82[] = {{-1,1},{-123,1},{-6,1},{-7,2},{59,1},{60,1},{64,1},{65,2}};

static float features(void *first, void *second, float *input, float *value, unsigned count, ...) {
    const struct Feature *expected;
    check(count == 8);
    if (second == context) {
        check(spell == 83 && get(first, 0x35) == (uintptr_t)target && features_calls == 0);
        check(*input == 2 && *value == 1);
        expected = target83;
    } else {
        check(first == allies && second == opponents);
        expected = spell == 83 ? area83 : area82;
        if (spell == 82)
            check(*input == 3 && *value == 0.25f);
    }
    va_list args;
    va_start(args, count);
    for (unsigned i = 0; i < count; ++i) {
        const double weight = va_arg(args, double);
        const int id = va_arg(args, int);
        check(weight == expected[i].weight && id == expected[i].id);
    }
    va_end(args);
    ++features_calls;
    *value += 0.125f;
    return *value;
}

static void FAST add_metric(unsigned feature, int distance, float weight, float *input, float *score) {
    check(spell == 82 && feature == 128 && distance == 3 && weight == 1);
    check(*input == (opponent_count ? 3 : 1));
    *score += 0.125f;
}

static void THIS final_score(void *receiver, void *actor, unsigned id, float *input, float *value, unsigned count) {
    check(receiver == task && actor == caster && id == spell && count == 1);
    check(*input == (spell == 83 ? (context_count ? 2 : 0) : (opponent_count ? 3 : 1)));
    ++final_calls;
    *value += 0.25f;
}

static void factory(Factory make, uint32_t vtable) {
    permit_allocation = 0;
    check(!make());
    permit_allocation = 1;
    memset(allocation, 0, sizeof(allocation));
    check(make() == allocation);
    check(get(allocation, 4) == kind && get(allocation, 0) == vtable && get(allocation, 0x23) == UINT32_MAX);
    memcpy(task, allocation, sizeof(task));
}

static void change_range(unsigned max) {
    range = max;
    global(0x6c1855, 5);
    global(0x6c1b26, range);
    global(0x6c1df7, 5);
}

static void excalibur(void) {
    spell = 83;
    kind = 47;
    factory((Factory)0x41e2c0, 0x5c5608);
    Prepare prepare = (Prepare)0x44faf0;
    Candidate candidate = (Candidate)0x44fbb0;
    put(source, 0x39, 1);
    prepare(task, source, 0, 8);
    check(!task[0x149] && availability_calls == 0);
    put(source, 0x39, 0);
    wait = INT32_MAX;
    prepare(task, source, 0, 8);
    check(!task[0x149] && availability_calls == 1);
    wait = 7;
    prepare(task, source, 0, 8);
    check(task[0x149] && get(task, 0x14a) == (uintptr_t)caster && get(task, 0x14e) == 7 &&
          get(task, 0x152) == (uintptr_t)list && get(task, 0x156) == 9 && get(task, 0x16) == 10 &&
          alternate_calls == 1);
    float score = 13;
    check(!candidate(task, &score, 0, 11) && next_calls == 1 && position_calls == 0 && score == 13);
    next_calls = 0;
    check(!candidate(task, &score, 0, 10) && position_calls == 1 && final_calls == 0 && score == 13);
    next_calls = 0;
    context_count = opponent_count = 1;
    can_position = 1;
    check(candidate(task, &score, 0, 10) && position_calls == 2 && features_calls == 2 && score == 1.5f);
    ((Save)0x450040)(task);
    check(get(task, 0x15e) == (uintptr_t)target);
    check(!candidate(task, &score, 0, 10) && get(task, 0x15a) == 0 &&
          get(task, 0x15e) == (uintptr_t)target);
    next_calls = context_count = opponent_count = 0;
    check(candidate(task, &score, 0, 10) && features_calls == 2 && score == 0.25f);

    task[0x162] = 1;
    global(0x6bfd84, 3);
    check(((Lifetime)0x450050)(task, 0) == 21 && !task[0x162]);
}

static void haste(void) {
    spell = 82;
    kind = 53;
    factory((Factory)0x421480, 0x5c581c);
    check(get(task, 0x14e) == 0 && get(task, 0x152) == 0 && get(task, 0x156) == 0 &&
          get(task, 0x15a) == 0 && get(task, 0x15e) == 0);
    Prepare prepare = (Prepare)0x45d3e0;
    Candidate candidate = (Candidate)0x45d4d0;
    Execute execute = (Execute)0x45d880;
    const unsigned prior_availability = availability_calls;
    put(caster, 0x778, 1);
    prepare(task, source, 0, 8);
    check(!task[0x149] && order_calls == 0 && availability_calls == prior_availability);
    put(caster, 0x778, 0);
    put(source, 0x39, 1);
    prepare(task, source, 0, 8);
    check(!task[0x149] && order_calls == 1 && availability_calls == prior_availability);
    put(source, 0x39, 0);
    wait = INT32_MAX;
    prepare(task, source, 0, 8);
    check(!task[0x149] && availability_calls == prior_availability + 1);
    wait = 7;
    prepare(task, source, 0, 8);
    check(task[0x149] && get(task, 0x14a) == (uintptr_t)caster && get(task, 0x162) == 7 &&
          get(task, 0x16) == 10 && memcmp(task + 0x14e, order, sizeof(order)) == 0);
    put(caster, 0x778, 1);
    float score = 13;
    check(!candidate(task, &score, 0, 100) && task[0x149] && score == 13);
    put(caster, 0x778, 0);
    put(caster, 0x668, 1);
    put(active_task, 4, 12);
    features_calls = final_calls = 0;
    opponent_count = 1;
    check(candidate(task, &score, 0, 100) && !task[0x149] && features_calls == 1 && score == 0.75f);
    check(!candidate(task, &score, 0, 100) && final_calls == 1);
    prepare(task, source, 0, 8);
    change_range(32);
    check(!candidate(task, &score, 0, 8) && !task[0x149] && features_calls == 1 && final_calls == 1);
    change_range(17);
    prepare(task, source, 0, 8);
    put(caster, 0x668, 0);
    put(active_task, 4, 4);
    opponent_count = 0;
    check(candidate(task, &score, 0, 8) && features_calls == 1 && final_calls == 2 && score == 0.125f);

    task[0x166] = 1;
    global(0x6bfab3, 3);
    check(((Lifetime)0x45d790)(task, 0) == 21 && !task[0x166]);
    global(0x6bfab3, 0);
    global(0x6898d0, (uintptr_t)world);
    global(0x6894a0, 0x650000);
    put(world, 0x450, 19);
    check(((Lifetime)0x45d790)(task, 0) == 15 && propagation_steps == 3);
    global(0x6898d0, 0u - 0x450u);
    check(((Lifetime)0x45d790)(task, 0) == 12 && propagation_steps == 3);

    movement_wait = 1;
    order_calls = 0;
    put(caster, 0xe8, 511);
    global(0x6bf962, 2);
    check(execute(task, 0, 0, 0) && !order_calls && !inventory_calls && !casts);
    movement_wait = 0;
    check(execute(task, 0, 0, 0) && !order_calls && inventory_calls == 1 && !casts);
    put(caster, 0xe8, 512);
    order[1] = (uint32_t)-1;
    order[2] = 35;
    check(execute(task, 0, 0, 0) && order_calls == 1 && !task[0x166] && !casts);
    order[1] = 15;
    order[2] = 11;
    check(execute(task, 0, 0, 0) && order_calls == 2 && task[0x166] && casts == 1);
    check(execute(task, 0, 0, 0) && order_calls == 2 && casts == 1);
    put(caster, 0x778, 1);
    check(!execute(task, 0, 0, 0) && casts == 1);
}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x420000, 0x440000, 0x450000, 0x460000, 0x4e0000,
                             0x510000, 0x520000, 0x570000, 0x590000};
    const uint32_t data[] = {0x5c0000, 0x5e0000, 0x650000, 0x680000, 0x6b0000, 0x6c0000};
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
    returning(0x429b60, 12);
    returning(0x429c60, 12);
    returning(0x429d70, 12);
    returning(0x429e70, 12);
    returning(0x4296c0, 4);
    returning(0x429420, 8);
    returning(0x429530, 4);
    returning(0x429580, 4);
    returning(0x41b010, 0);
    stub(0x40a950, available);
    stub(0x40f9e0, alternate_list);
    stub(0x4078a0, iterable_count);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x40eff0, deadline);
    stub(0x51fef0, motion_status);
    stub(0x40ad00, can_cast);
    stub(0x40fc40, feature_list);
    stub(0x40ff50, nearby_opponents);
    stub(0x411ab0, nearby_allies);
    stub(0x520790, snapshot_order);
    stub(0x522770, task_lookup);
    stub(0x51e530, ready);
    stub(0x51d570, use_inventory);
    stub(0x57c6e0, cast);
    stub(0x464ca0, select_propagation);
    stub(0x464cb0, begin_propagation);
    stub(0x464ec0, propagate);
    stub(0x40ea00, add_metric);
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
    global(0x6c5498, 32);
    global(0x6c549c, 4);
    global(0x5e147c, 9);
    change_range(17);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0, 1);
    put(caster, 0x8, -1);
    put(caster, 0xc, 35);
    put(caster, 0x10, 2);
    put(caster, 0x1c, 18);
    put(caster, 0x174, 2);
    put(caster, 0x95a, 1);
    put(caster, 0xac, (uintptr_t)profile);
    put(target, 0x8, 17);
    put(target, 0xc, -1);
    put(target, 0x10, 3);
    put(target, 0x1c, 18);
    put(target, 0xac, (uintptr_t)profile);
    put(profile, 0, 25);
    put(profile, 0x19c, 24);
    excalibur();
    haste();
    check(allocations == 4);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign movement: %u checks\n", checks);
    return 0;
}
