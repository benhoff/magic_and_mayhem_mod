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

static unsigned char task[0x177], allocation[0x177], source[0x8d], profile[0x5c9];
static unsigned char actors[5][0xe4b], producers[4][0xe4b], list[0x8d], context[0x8d];
static unsigned char allies[0x8d], opponents[0x8d], active_task[8];
static unsigned char inventory_entry[6 * 4];
static unsigned kind, allocations, availability_calls, next_cursor, motion_calls, feature_calls, final_calls;
static unsigned ally_calls, owner_calls, area_calls, producer_cursor, inventory_reads, casts;
static uint32_t budget[3];
static int wait, permit_allocation, execution_wait, pressured;
#define caster (actors[0])
#define target (actors[3])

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

static int near(float value, float expected) {
    const float diff = value - expected;
    return diff > -0.000001f && diff < 0.000001f;
}

static void *allocate(unsigned size) {
    check(size == (kind == 30 ? 0x177u : 0x15bu));
    ++allocations;
    return permit_allocation ? allocation : 0;
}

static unsigned char FAST available(void *a, void *b, unsigned spell, void *out) {
    check(a == source && b == source && spell == 60 && kind == 30);
    ++availability_calls;
    put(out, 0, wait);
    return 1;
}

static void *THIS ordinary_list(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2);
    ++ally_calls;
    return list;
}

static void *THIS owner_context(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2);
    ++owner_calls;
    return context;
}

static void *THIS caster_context(void *receiver, void *current) {
    check(receiver == task && current == context && kind == 59);
    return context;
}

static int THIS count(void *collection) {
    check(collection == list);
    return 5;
}

static unsigned THIS begin(void *collection) {
    check(collection == list);
    return 9;
}

static void *THIS next(void *collection, unsigned cursor) {
    check(collection == list && cursor == 9);
    if (next_cursor == 5)
        return 0;
    return actors[next_cursor++];
}

static int THIS deadline(void *receiver, int tick, unsigned id, void *task_source) {
    check(receiver == task && tick == 8 && id == 30 && task_source == source);
    return 10;
}

static void check_area(void *receiver, unsigned owner, int x, int y, int z, unsigned range) {
    check(receiver == task && owner == 2 && x == 15 && y == 3 && z == 2 && range == 17);
}

static void *THIS nearby_opponents(void *receiver, unsigned owner, int x, int y, int z, unsigned range) {
    check_area(receiver, owner, x, y, z, range);
    check(area_calls++ == 0);
    return opponents;
}

static void *THIS nearby_allies(void *receiver, unsigned owner, int x, int y, int z, unsigned range) {
    check_area(receiver, owner, x, y, z, range);
    check(area_calls++ == 1);
    return allies;
}

static int THIS motion_status(void *actor) {
    check(actor == actors[2] || actor == actors[3] || actor == actors[4]);
    ++motion_calls;
    return 0;
}

static void *THIS task_lookup(void *actor, unsigned index) {
    check(index == 0 && actor == caster);
    return active_task;
}

static float features(void *first, void *second, float *input, float *score, unsigned count, ...) {
    check(first == list && second == opponents && count == 2 && *input == 8);
    check(near(*score, 0.6f));
    va_list args;
    va_start(args, count);
    check(va_arg(args, double) == 1 && va_arg(args, int) == -120);
    check(va_arg(args, double) == 2 && va_arg(args, int) == 113);
    va_end(args);
    ++feature_calls;
    *input += 1;
    *score += 0.125f;
    return *score;
}

static int THIS regional_metric(void *actor, unsigned category) {
    check(actor == caster && category == 1);
    return 9;
}

static void FAST add_metric(unsigned feature, int distance, float weight, float *input, float *score) {
    if (feature == 55) {
        check(distance == 9 && weight == 2 && *input == 9 && near(*score, 0.725f));
        *input += 1;
        *score += 0.125f;
    } else {
        check(feature == 128 && weight == 1 && *input == 20);
        check(distance == (final_calls ? 0 : 5) && near(*score, final_calls ? 0.95f : 0.85f));
    }
}

static void THIS final_score(void *receiver, void *actor, unsigned spell,
                             float *input, float *score, unsigned count) {
    check(receiver == task && actor == caster && spell == 60 && count == 1 && *input == 20);
    check(near(*score, final_calls ? 0.95f : 0.85f));
    ++final_calls;
}

static int THIS ready(void *actor, unsigned spell, unsigned count) {
    check(actor == caster && spell == 60 && count == 1);
    return execution_wait;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == 60 && get(descriptor, 0x1c) == 1 && get(descriptor, 0x20) == 4);
    check(get(descriptor, 0x24) == 1 && get(descriptor, 0x28) == UINT32_MAX && get(descriptor, 0x2c) == 0);
    ++casts;
}

static void *THIS next_producer(void *manager) {
    check(manager == (void *)0x6def58 && get(manager, 0x10) == 0x412aa0);
    typedef unsigned char (THIS *Predicate)(void *);
    Predicate eligible = (Predicate)(uintptr_t)get(manager, 0x10);
    while (producer_cursor < 4) {
        void *actor = producers[producer_cursor++];
        if (get(actor, 4) && eligible(actor))
            return actor;
    }
    return 0;
}

static void *THIS inventory(void *actor, unsigned slot) {
    check(actor == caster && slot == inventory_reads++ % 42);
    put(inventory_entry, 0, (slot == 1 || slot == 3) ? 0x13 : 0x12);
    put(inventory_entry, 4, slot == 1 ? 12 : 20);
    put(inventory_entry, 0x14, slot != 3);
    return inventory_entry;
}

static int THIS pressure(void *actor) {
    check(actor == caster && kind == 59);
    return pressured;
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

static void unsummon(void) {
    kind = 30;
    factory((Factory)0x41ee00, 0x5c5694);
    Prepare prepare = (Prepare)0x4524d0;
    Candidate candidate = (Candidate)0x4526d0;
    Execute execute = (Execute)0x452a10;
    put(source, 0x39, 1);
    prepare(task, source, 0, 8);
    check(!task[0x175] && availability_calls == 0);
    put(source, 0x39, 0);
    wait = INT32_MAX;
    prepare(task, source, 0, 8);
    check(!task[0x175] && availability_calls == 1 && !ally_calls);
    wait = 7;
    put(caster, 0xe8, 50u << 8);
    prepare(task, source, 0, 8);
    check(!task[0x175] && availability_calls == 2 && !ally_calls && get(task, 0x16d) == 0xbf800000);
    put(caster, 0xe8, 10u << 8);
    prepare(task, source, 0, 8);
    check(task[0x175] && get(task, 0x151) == (uintptr_t)caster && get(task, 0x16) == 10);
    check(get(task, 0x159) == (uintptr_t)opponents && get(task, 0x15d) == (uintptr_t)allies &&
          get(task, 0x155) == (uintptr_t)context && owner_calls == 1 && ally_calls == 1 && area_calls == 2);

    float score = 13;
    check(!candidate(task, &score, budget, 11) && next_cursor == 1 && feature_calls == 1 && !motion_calls);
    put(active_task, 4, 8);
    check(!candidate(task, &score, budget, 10) && !get(task, 0x149) && !final_calls && feature_calls == 1);
    put(active_task, 4, 7);
    next_cursor = 1;
    motion_calls = 0;
    check(candidate(task, &score, budget, 10) && near(score, 0.85f) &&
          get(task, 0x149) == (uintptr_t)target && motion_calls == 2 && feature_calls == 1);
    ((Save)0x4529b0)(task);
    check(get(task, 0x14d) == (uintptr_t)target);
    check(candidate(task, &score, budget, 10) && near(score, 0.95f) &&
          get(task, 0x149) == (uintptr_t)actors[4] && get(task, 0x14d) == (uintptr_t)target);
    check(!candidate(task, &score, budget, 10) && feature_calls == 1 && final_calls == 2 &&
          get(task, 0x14d) == (uintptr_t)target);
    task[0x176] = 1;
    check(((Lifetime)0x4529c0)(task, 0) == 21 && !task[0x176]);
    execution_wait = 2;
    check(execute(task, 0, 0, 0) && !casts && !task[0x176]);
    execution_wait = 0;
    check(execute(task, 0, 0, 0) && casts == 1 && task[0x176]);
    check(execute(task, 0, 0, 0) && casts == 1);
    put(target, 0xe4, 0);
    check(!execute(task, 0, 0, 0) && casts == 1);
}

static void reserve(void) {
    kind = 59;
    factory((Factory)0x41c660, 0x5c550c);
    Prepare prepare = (Prepare)0x44a0a0;
    Candidate candidate = (Candidate)0x44a160;
    check(((int (*)(void))0x44a3c0)() == 40);
    put(profile, 0, 1);
    prepare(task, source, 0, 8);
    check(!task[0x149] && ally_calls == 1);
    put(profile, 0, 25);
    put(caster, 0xec, 0);
    prepare(task, source, 0, 8);
    check(!task[0x149] && ally_calls == 1);
    put(caster, 0xec, 100);
    put(source, 0x39, 1);
    prepare(task, source, 0, 8);
    check(task[0x149] && ally_calls == 2 && owner_calls == 2 && availability_calls == 3 &&
          get(task, 0x14e) == (uintptr_t)list && get(task, 0x152) == (uintptr_t)context &&
          get(task, 0x156) == (uintptr_t)context);

    put(caster, 0x8f1, 4);
    put(caster, 0x8f5, 2);
    put(caster, 0x922, 5);
    budget[2] = 3;
    float score;
    check(candidate(task, &score, budget, 100) && near(score, -0.06f) &&
          !task[0x149] && budget[2] == 2 && inventory_reads == 42);
    check(!candidate(task, &score, budget, 100) && budget[2] == 2 && inventory_reads == 42);
    pressured = 1;
    producer_cursor = 0;
    prepare(task, source, 0, 8);
    check(candidate(task, &score, budget, 100) && near(score, -0.76f) && budget[2] == 1 && inventory_reads == 84);
    pressured = 0;
    producer_cursor = 0;
    put(caster, 0xe8, 99u << 8);
    put(caster, 0x922, 0);
    prepare(task, source, 0, 8);
    check(candidate(task, &score, budget, 100) && near(score, -0.15f) && budget[2] == 0 && inventory_reads == 126);
    producer_cursor = 0;
    global(0x5e1908, 100);
    prepare(task, source, 0, 8);
    check(candidate(task, &score, budget, 100) && score == 1.0f && budget[2] == UINT32_MAX);
}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x420000, 0x440000, 0x450000, 0x4e0000, 0x500000,
                             0x510000, 0x520000, 0x570000, 0x590000};
    const uint32_t data[] = {0x5c0000, 0x5e0000, 0x6b0000, 0x6c0000, 0x6d0000};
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
    returning(0x429b60, 12);
    returning(0x429c60, 12);
    returning(0x429d70, 12);
    returning(0x429e70, 12);
    returning(0x4296c0, 4);
    stub(0x40a950, available);
    stub(0x40f910, ordinary_list);
    stub(0x40fb30, owner_context);
    stub(0x40fc40, caster_context);
    stub(0x4078a0, count);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x40eff0, deadline);
    stub(0x40ff50, nearby_opponents);
    stub(0x411ab0, nearby_allies);
    stub(0x51fef0, motion_status);
    stub(0x522770, task_lookup);
    stub(0x523240, regional_metric);
    stub(0x40eba0, features);
    stub(0x40ea00, add_metric);
    stub(0x40ec70, final_score);
    stub(0x51e530, ready);
    stub(0x57c6e0, cast);
    stub(0x52a710, next_producer);
    stub(0x509790, inventory);
    stub(0x51e470, pressure);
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
    global(0x5e1908, 2);
    global(0x6c1855, 5);
    global(0x6c1b26, 17);
    global(0x6c1df7, 5);
    global(0x6b1268, 4);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0, 1);
    put(caster, 0x8, -1);
    put(caster, 0xc, 35);
    put(caster, 0x10, 2);
    put(caster, 0xec, 100);
    put(caster, 0xac, (uintptr_t)profile);
    put(caster, 0x174, 2);
    put(caster, 0x678, (uintptr_t)context);
    put(caster, 0x95a, 1);
    for (unsigned i = 1; i < 5; ++i) {
        put(actors[i], 0, i + 1);
        put(actors[i], 0xc, 3);
        put(actors[i], 0x10, 2);
    }
    put(actors[1], 0xfc, 1);
    put(actors[2], 0x8, 3);
    put(target, 0x8, 4);
    put(target, 0xe4, 21);
    put(target, 0x1c, 18);
    put(target, 0xac, (uintptr_t)profile);
    put(actors[4], 0x8, 15);
    put(actors[4], 0x5ec, 6);
    put(profile, 0, 25);
    put(profile, 0x19c, 24);
    put(active_task, 4, 7);
    for (unsigned i = 0; i < 4; ++i) {
        put(producers[i], 4, i != 2);
        put(producers[i], 0xe4, i != 1);
        put(producers[i], 0xfc, 1);
        put(producers[i], 0x174, i == 3 ? 3 : 2);
    }
    unsummon();
    reserve();
    check(allocations == 4);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign mana: %u checks\n", checks);
    return 0;
}
