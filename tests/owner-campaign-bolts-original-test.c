#include <stdarg.h>
#include <stdint.h>

#include "rts-controls-freestanding32.h"
#include "campaign-wizard-original.inc"

#define THIS __attribute__((thiscall))
#define FAST __attribute__((fastcall))
typedef void (THIS *Prepare)(void *, void *, void *, int);
typedef unsigned char (THIS *Candidate)(void *, float *, void *, int);
typedef void (THIS *Save)(void *);
typedef int (FAST *Lifetime)(void *, void *);
typedef unsigned char (THIS *Execute)(void *, unsigned, unsigned, unsigned);

static unsigned checks;
#define check(value) do { assert(value); ++checks; } while (0)

static unsigned char task[0x1b0], source[0x8d], actors[6][0xe4b], profiles[2][0x1a0];
static unsigned char observed[8], opponents[8], caster_context[8], enemy_context[8], result[32];
static unsigned char tiles[5][16][16][12];
static uint32_t budget[3], order[5] = {2, (uint32_t)-1, 19, 2, 5};
static unsigned spell, kind, reads, prepares, contexts, probes, features_seen, finals, cleanups;
static unsigned waits, uses, casts, allowed_calls, restores, moves, metrics, last;
static int wait, observed_count, remaining, can_cast;
#define caster actors[1]
#define target actors[2]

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

static void attach_exception_segment(void) {
    static uint32_t thread[1024];
    struct { uint32_t index, base, limit, flags; } descriptor = {~0u, (uintptr_t)thread, 0xfffff, 0x51};
    int result;
    __asm__ volatile("int $0x80" : "=a"(result) : "0"(243), "b"(&descriptor) : "memory");
    check(!result);
    const unsigned short selector = (unsigned short)((descriptor.index << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
}

static unsigned char FAST available(void *a, void *b, unsigned id, void *out) {
    check(a == source && b == source && id == spell && out == task + 0x14e);
    put(out, 0, wait);
    return 1;
}

static int THIS count(void *list) {
    if (list == observed)
        return observed_count;
    check(list == opponents);
    return last == 2;
}

static unsigned THIS begin(void *list) {
    check(list == observed);
    return 9;
}

static void *THIS next(void *list, unsigned cursor) {
    check(list == observed && cursor == 9);
    static const unsigned ids[] = {2,5,3};
    return reads < 3 ? actors[ids[reads++]] : (++reads, (void *)0);
}

static int THIS deadline(void *receiver, int tick, unsigned id, void *task_source) {
    check(receiver == task && tick == 8 && id == kind && task_source == source);
    return 10;
}

static void *THIS observe(void *receiver, unsigned owner, int x, int y, int z, unsigned radius) {
    check(receiver == task && owner == 2 && x == 15 && y == 3 && z == 2 && radius == 9);
    ++prepares;
    return observed;
}

static void *THIS prepare_context(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2);
    ++contexts;
    return enemy_context;
}

static void *THIS prepare_opponents(void *receiver, void *context) {
    check(receiver == task && context == enemy_context && contexts == 1);
    return opponents;
}

static unsigned char THIS find_stand(void *receiver, void *actor, unsigned selected,
                                     int x, int y, int z, void *candidate, uint32_t *visit, void *grant) {
    check(receiver == task && actor == caster && selected == spell && visit == budget);
    check(grant == task + 0x18b && x == 15 && y == 3 && z == 2);
    last = get(candidate, 0);
    check(last == 2 || last == 3 || last == 5);
    const unsigned initial = spell == 71 ? 100 : 50;
    const unsigned old = get(grant, 0);
    check(probes == 1 ? old == initial - 2 && !task[0x8f] : old == initial && task[0x8f]);
    ++probes;
    task[0x8f] = 0;
    put(grant, 0, old - 2);
    put(task, 0xd8, (uintptr_t)result);
    put(task, 0xdc, (uintptr_t)result + sizeof(result));
    put(result, 0, (uintptr_t)tiles[2][3][14]);
    put(result, 0x14, 0x41000000);
    return spell != 71 || last != 5;
}

static int THIS budget_remaining(void *copy) {
    check(get(copy, 0) == budget[0] && get(copy, 4) == budget[1] && get(copy, 8) == budget[2]);
    return remaining;
}

static void THIS cleanup(void *descriptor) {
    check(get(descriptor, 0x35) == (uintptr_t)actors[last]);
    ++cleanups;
}

__attribute__((naked)) static void truncate_travel(void) {
    __asm__ volatile("subl $4, %esp\n\tfisttpl (%esp)\n\tpopl %eax\n\tret");
}

static void *THIS bounce_actor(void *iterator) {
    static const unsigned ordered[] = {1,3,4};
    check(spell == 87 && iterator == (void *)0x6def58);
    const unsigned index = get(iterator, 8);
    put(iterator, 8, index + 1);
    return index < 3 ? actors[ordered[index]] : 0;
}

static int THIS can_bounce(void *from, void *to) {
    check(from != to && spell == 87 && (to == caster || to == actors[3] || to == actors[4]));
    return from == target || from == actors[4];
}

struct Feature { int id; double weight; };
static const struct Feature fire_target[] = {{-6,1},{-7,1},{64,1},{65,2},{70,1}};
static const struct Feature chain_target[] = {{-123,1},{-6,1},{-7,1},{64,1},{65,1},{70,1}};
static const struct Feature group[] = {{-1,1},{-2,1},{-6,1},{-7,1},{59,1},{60,1},{64,1},{65,1}};
static const struct Feature fire_context[] = {{-59,1},{60,1},{64,1},{65,1}};
static const struct Feature chain_context[] = {{59,1},{60,1},{64,1},{65,1}};
static const struct Feature chain_wizard[] = {{59,1},{60,1},{62,1},{63,1}};

static int near(float actual, float expected) {
    return actual > expected - 0.000001f && actual < expected + 0.000001f;
}

static float features(void *first, void *second, float *input, float *score, unsigned count, ...) {
    check(*input == (spell == 87 && last == 2 ? get(caster, 0xe8) >= 0x400 ? 2.0f : 1.0f : 0.0f));
    const struct Feature *want;
    if (count == 5 || count == 6) {
        check(first == caster_context && get(second, 0x35) == (uintptr_t)actors[last]);
        if (spell == 71)
            check(((const unsigned char *)second)[0x25] == 1);
        check(count == (spell == 71 ? 5u : 6u));
        want = spell == 71 ? fire_target : chain_target;
    } else if (count == 8) {
        check(first == opponents && second == enemy_context && last == 2);
        want = group;
    } else {
        check(count == 4 && first == caster_context && second == enemy_context);
        want = spell == 71 ? fire_context : last == 2 ? chain_wizard : chain_context;
    }
    va_list args;
    va_start(args, count);
    for (unsigned i = 0; i < count; ++i) {
        const double weight = va_arg(args, double);
        const int id = va_arg(args, int);
        check(weight == want[i].weight && id == want[i].id);
    }
    va_end(args);
    *score += 0.0625f;
    ++features_seen;
    return *score;
}

static void FAST metric(int feature, int measurement, float weight, float *input, float *score) {
    check(feature == 129 && weight == (spell == 71 ? 2 : 5));
    check(measurement == (last == 2 ? (spell == 71 ? 90 : 65) : (spell == 71 ? 80 : 45)));
    const int wizard_chain = spell == 87 && last == 2;
    const int affordable = get(caster, 0xe8) >= 0x400;
    check(*input == (wizard_chain ? affordable ? 2.0f : 1.0f : 0.0f));
    check(near(*score, wizard_chain ? affordable ? 1.0f : 0.2f : 0.0f));
    *score += 0.125f;
    ++metrics;
}

static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score,
                             unsigned count_) {
    check(receiver == task && actor == caster && selected == spell && count_ == 1);
    const int affordable = get(caster, 0xe8) >= 0x400;
    check(*input == (spell == 87 && last == 2 ? affordable ? 2.0f : 1.0f : 0.0f));
    check(near(*score, last == 3 ? 0.25f : spell == 71 ? 0.5f : affordable ? 1.3125f : 0.5125f));
    ++finals;
}

static int __attribute__((stdcall)) squared(int x, int y, int z, int tx, int ty, int tz) {
    check(spell == 71 && moves > 0 && x == 464 && y == 112 && z == 32 && tx == 7 && ty == 103 && tz == 40);
    return 1600;
}

static const uint32_t *THIS snapshot_order(void *actor, void *scratch) {
    check(actor == caster && scratch);
    return order;
}

static void THIS move(void *actor, int x, int y, int z, int delay, int b, int c) {
    check(actor == caster && x == 14 && y == 3 && z == 2 && !b && !c && !task[0x1a3]);
    check(delay == 0);
    put(caster, 0x5fc, 2);
    put(caster, 0xb63, 576);
    ++moves;
}

static int THIS ready(void *actor, unsigned selected, unsigned count) {
    check(actor == caster && selected == spell && count == 1);
    return waits++ == 0 ? 2 : 0;
}

static void THIS inventory(void *actor) {
    check(actor == caster);
    ++uses;
}

static int FAST allowed(void *actor, unsigned selected, int x, int y, int z, void *victim) {
    check(actor == caster && selected == spell && x == 14 && y == 3 && z == 2 && victim == target);
    ++allowed_calls;
    return !can_cast;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == spell && get(descriptor, 0x1c) == 1 && get(descriptor, 0x20) == 2 &&
          get(descriptor, 0x24) == 1 && get(descriptor, 0x28) == UINT32_MAX && get(descriptor, 0x2c) == 0);
    check(restores == 1 && !task[0x1a3]);
    ++casts;
}

static void THIS restore(void *actor, unsigned command, int x, int y, int z, unsigned argument) {
    check(actor == caster && command == 2 && argument == 5 && x == 15 && y == 3 && z == 2 && (restores == 0 || casts == 1));
    ++restores;
}

struct Methods {
    unsigned spell, kind, range, cost, table;
    uint32_t prepare, candidate, save, lifetime, execute;
};

static void verify(const struct Methods *m) {
    spell = m->spell;
    kind = m->kind;
    const unsigned *table = (void *)m->table;
    check(table[0] == m->prepare && table[2] == m->candidate && table[3] == m->save &&
          table[4] == m->lifetime && table[5] == m->execute);
    memset(task, 0, sizeof(task));
    put(task, 4, kind);
    put(caster, 8, (uint32_t)-1);
    put(caster, 0xe8, 0x3ff);
    put(caster, 0x5fc, 0);
    put(target, 0xe4, 100);
    global(m->range, 9);
    global(m->cost, 4);
    reads = prepares = contexts = probes = features_seen = finals = cleanups = 0;
    waits = uses = casts = allowed_calls = restores = moves = metrics = 0;
    Prepare prepare = (Prepare)m->prepare;
    Candidate candidate = (Candidate)m->candidate;
    wait = 7;
    put(source, 0x39, 1);
    prepare(task, source, 0, 8);
    check(!task[0x149] && !prepares);
    put(source, 0x39, 0);
    wait = INT32_MAX;
    prepare(task, source, 0, 8);
    check(!task[0x149] && !prepares);
    wait = 7;
    observed_count = 0;
    prepare(task, source, 0, 8);
    check(!task[0x149] && prepares == 1 && !contexts);
    observed_count = 1;
    prepare(task, source, 0, 8);
    check(task[0x149] && prepares == 2 && contexts == 1 && get(task, 0x16) == 10 && get(task, 0x14e) == 7);
    check(get(task, 0x15a) == (uintptr_t)enemy_context && get(task, 0x15e) == (uintptr_t)opponents);
    budget[0] = 10;
    budget[1] = 0;
    budget[2] = 5;
    float score = 13;
    remaining = 0;
    check(!candidate(task, &score, budget, 11) && reads == 1 && !probes && score == 13);
    check(!candidate(task, &score, budget, 10) && reads == 1 && probes == 1 && budget[2] == 5);
    remaining = 1;
    check(candidate(task, &score, budget, 10) && finals == 1 && budget[2] == (spell == 71 ? 5 : 4));
    ((Save)m->save)(task);
    check(get(task, 0x176) == (uintptr_t)target && get(task, 0x17a) == 14 && get(task, 0x17e) == 3 &&
          get(task, 0x182) == 2 && get(task, 0x186) == 8);
    check(candidate(task, &score, budget, 10) && last == 3 && budget[2] == (spell == 71 ? 5 : 2));
    check(probes == 4 && metrics == 2 && cleanups == 2 && features_seen == (spell == 71 ? 4 : 5));
    check(!candidate(task, &score, budget, 10) && reads == 4 && get(task, 0x176) == (uintptr_t)target);
    reads = 0;
    task[0x18a] = 1;
    put(caster, 0xe8, 0x400);
    check(candidate(task, &score, budget, 10) && near(score, spell == 71 ? 1.0f : 1.3125f));
    check(finals == (spell == 71 ? 2 : 3) && get(task, 0x176) == (uintptr_t)target);
    put(caster, 0xe8, 0x3ff);

    task[0x1a3] = 1;
    check(((Lifetime)m->lifetime)(task, 0) == (spell == 71 ? 26 : 31) && !task[0x1a3] && moves == 1);
    put(task, 0x14e, 20);
    check(((Lifetime)m->lifetime)(task, 0) == (spell == 71 ? 30 : 35) && moves == 2);
    Execute execute = (Execute)m->execute;
    put(target, 0xe4, 0);
    check(!execute(task, 0, 0, 0) && restores == 1 && !waits);
    put(target, 0xe4, 100);
    check(execute(task, 0, 0, 0) && !uses && !casts);
    check(execute(task, 0, 0, 0) && uses == 1 && !casts);
    put(caster, 0xe8, 0x400);
    check(execute(task, 0, 0, 0) && !allowed_calls);
    put(caster, 8, 14);
    check(execute(task, 0, 0, 0) && !allowed_calls);
    put(caster, 0x5fc, 0);
    can_cast = 0;
    check(execute(task, 0, 0, 0) && allowed_calls == 1 && !casts);
    can_cast = 1;
    check(execute(task, 0, 0, 0) && task[0x1a3] && allowed_calls == 2 && casts == 1 && restores == 2);
    put(target, 0xe4, 0);
    check(execute(task, 0, 0, 0) == (spell == 87) && restores == (spell == 71 ? 3 : 2) && waits == 6);
}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x440000, 0x450000, 0x4e0000, 0x4f0000,
                             0x500000, 0x510000, 0x520000, 0x570000, 0x590000};
    const uint32_t data[] = {0x5c0000, 0x640000, 0x6b0000, 0x6c0000, 0x6d0000};
    attach_exception_segment();
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i)
        check(mmap((void *)code[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)code[i]);
    for (unsigned i = 0; i < sizeof(data) / sizeof(data[0]); ++i)
        check(mmap((void *)data[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)data[i]);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        memcpy((void *)bodies[i].address, bodies[i].bytes, bodies[i].size);
    stub(0x40a950, available);
    stub(0x40ff50, observe);
    stub(0x40fb30, prepare_context);
    stub(0x40fc40, prepare_opponents);
    stub(0x4078a0, count);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x40eff0, deadline);
    stub(0x40b130, find_stand);
    stub(0x407600, budget_remaining);
    stub(0x407650, cleanup);
    stub(0x59bee0, truncate_travel);
    stub(0x52a670, bounce_actor);
    stub(0x515270, can_bounce);
    stub(0x40eba0, features);
    stub(0x40ea00, metric);
    stub(0x40ec70, final_score);
    stub(0x520790, snapshot_order);
    stub(0x50fd50, move);
    stub(0x40a710, squared);
    stub(0x51e530, ready);
    stub(0x51d570, inventory);
    stub(0x40ad00, allowed);
    stub(0x57c6e0, cast);
    stub(0x520b30, restore);
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i) {
        int value;
        __asm__ volatile("int $0x80" : "=a"(value) : "0"(125), "b"(code[i]), "c"(0x10000),
                          "d"(PROT_READ | PROT_EXEC) : "memory");
        check(value == 0);
    }
    global(0x6c5494, 16);
    global(0x6c5498, 16);
    global(0x6c549c, 5);
    global(0x6c54a0, 16 * 16);
    global(0x6c54dc, (uintptr_t)tiles);
    global(0x6bdbb4, 4);
    global(0x6bdbbc, 90);
    global(0x6c08cc, 90);
    global(0x6c077b, 30);
    global(0x6be2de, 50);
    global(0x6b9577, 20);
    *(unsigned char *)0x643d42 = 1;
    for (unsigned z = 0; z < 5; ++z)
        global(0x6cb8c2 + 4 * z, z * 16 * 16);
    for (unsigned y = 0; y < 16; ++y)
        global(0x6cb942 + 4 * y, y * 16);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0x678, (uintptr_t)caster_context);
    put(profiles[0], 0, 25);
    put(profiles[0], 0x198, 5);
    put(profiles[0], 0x19c, 8);
    put(profiles[1], 0, 5);
    static const unsigned xs[] = {0,15,0,4,1,9};
    static const unsigned owners[] = {0,2,3,3,2,3};
    static const unsigned health[] = {0,100,100,40,10,10};
    for (unsigned id = 1; id <= 5; ++id) {
        put(actors[id], 0, id);
        put(actors[id], 8, xs[id]);
        put(actors[id], 0xc, 3);
        put(actors[id], 0x10, 2);
        put(actors[id], 0x2c, 1);
        put(actors[id], 0x174, owners[id]);
        put(actors[id], 0xe4, health[id]);
        put(actors[id], 0xac, (uintptr_t)profiles[id == 1 || id == 3 || id == 4]);
    }
    put(target, 0x14, 2);
    put(target, 0x18, 98);
    put(target, 0x1c, 32);
    put(actors[3], 0x90, 1);
    put(actors[5], 0xa0, 1);
    const struct Methods fireball = {71,36,0x6bda5f,0x6bda67,0x5c5410,
                                      0x442e90,0x442fb0,0x443420,0x443440,0x4435f0};
    const struct Methods lightning = {87,49,0x6c076f,0x6c0777,0x5c5678,
                                       0x4518f0,0x451a10,0x452190,0x4521b0,0x4522b0};
    verify(&fireball);
    verify(&lightning);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign bolts: %u checks\n", checks);
    return 0;
}
