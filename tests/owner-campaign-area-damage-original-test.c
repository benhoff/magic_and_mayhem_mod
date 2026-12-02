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

static unsigned char task[0x1e0], source[0x8d], owners[4*0x30], caster[0xe4b], actors[8][0xe4b];
static unsigned char observer[7][0x19], profiles[2][4], tiles[5][16][16][12], terrain[0x164], feet[32];
static unsigned char observed[8], enemies[8], friends[8], context[8], group[8], caster_context[8], effect[0x216];
static uint32_t effect_list[2][3], budget[3], order[5] = {2, (uint32_t)-1, 19, 1, 5};
static unsigned spell, kind, reads, prep_lists, contexts, placements, searches, area_calls, owned_calls, features_seen, finals, metrics;
static unsigned actor_cursor, wait_calls, mana_calls, cast_calls, allowed_calls, restore_calls, moved;
static int wait, observation_count, remaining, x, y, z, can_cast;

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

static void ret28(uint32_t address) {
    unsigned char *code = (void *)address;
    code[0] = 0xc2;
    code[1] = 28;
    code[2] = 0;
}

static int ground(void) {
    return spell == 65;
}

static unsigned grant_field(void) {
    return ground() ? 0x1af : 0x1b3;
}

static unsigned issued(void) {
    return ground() ? 0x1c7 : 0x1cb;
}

static unsigned char FAST available(void *a, void *b, unsigned selected, void *out) {
    check(a == source && b == source && selected == spell && out == task + (ground() ? 0x152 : 0x14e));
    put(out, 0, wait);
    return 1;
}

static int THIS count(void *list) {
    if (list == observed)
        return observation_count;
    if (list == enemies)
        return !ground() || y != 5;
    check(list == (ground() ? friends : group));
    return x == 4;
}

static unsigned THIS begin(void *list) {
    if (list == observed)
        return 17;
    check(!ground() && list == enemies);
    actor_cursor = 0;
    return 18;
}

static void *THIS next_region(void *list, unsigned cursor) {
    check(ground() && list == observed && cursor == 17);
    return reads < 7 ? observer[reads++] : (++reads, (void *)0);
}

static void *THIS next_actor(void *list, unsigned cursor) {
    check(!ground());
    if (list == observed) {
        check(cursor == 17);
        return reads < 5 ? actors[reads++] : (++reads, (void *)0);
    }
    check(list == enemies && cursor == 18);
    return actor_cursor < (y == 5 ? 1u : 3u) ? actors[5 + actor_cursor++] : 0;
}

static int THIS deadline(void *receiver, int tick, unsigned id, void *task_source) {
    check(receiver == task && tick == 8 && id == kind && task_source == source);
    return 10;
}

static void *THIS build_regions(void *receiver, void *row, int tick, int mode) {
    check(ground() && receiver == task && row == owners + 0x60 && tick == 8 && !mode);
    ++prep_lists;
    return observed;
}

static void *THIS build_opponents(void *receiver, unsigned owner, int from_x, int from_y, int from_z,
                                  unsigned radius) {
    check(!ground() && receiver == task && owner == 2);
    if (radius == 8) {
        check(from_x == 15 && from_y == 3 && from_z == 2);
        ++prep_lists;
        return observed;
    }
    check(radius == 1 && from_x == x && from_y == y && from_z == z);
    ++area_calls;
    return enemies;
}

static void *THIS prepare_context(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2);
    ++contexts;
    return context;
}

static void *THIS filter_context(void *receiver, void *list) {
    check(!ground() && receiver == task && list == context && contexts == 1);
    return group;
}

static int THIS placement(void *receiver, void *actor, int *px, int *py, int *pz, int *height, unsigned selected) {
    check(ground() && receiver == task && actor == caster && selected == spell && *pz == 3 && *height == 3);
    x = *px;
    y = *py;
    z = *pz;
    check((x == 4 && y == 3) || (x == 5 && y >= 3 && y <= 5));
    ++placements;
    *height = 4;
    return y != 4;
}

static unsigned char stand_result(void *receiver, void *actor, unsigned selected, int cx, int cy, int cz,
                                  uint32_t *visit, void *grant) {
    check(receiver == task && actor == caster && selected == spell && visit == budget);
    check(cx == 15 && cy == 3 && cz == 2 && grant == task + grant_field());
    const unsigned old = get(grant, 0);
    const unsigned initial = ground() ? 100 : 50;
    check(searches == 1 ? old == initial - 2 && !task[0x8f] : old == initial && task[0x8f]);
    task[0x8f] = 0;
    put(grant, 0, old - 2);
    put(caster, 0x574, x == 4 ? 41 : 40);
    ++searches;
    put(task, 0xd8, (uintptr_t)feet);
    put(task, 0xdc, (uintptr_t)feet + sizeof(feet));
    put(feet, 0, (uintptr_t)tiles[2][3][14]);
    put(feet, 0x14, 0x41000000);
    return 1;
}

static unsigned char THIS ground_stand(void *receiver, void *actor, unsigned selected, int cx, int cy, int cz,
                                      int ax, int ay, int az, uint32_t *visit, void *grant) {
    check(ground() && ax == x && ay == y && az == z);
    return stand_result(receiver, actor, selected, cx, cy, cz, visit, grant);
}

static unsigned char THIS target_stand(void *receiver, void *actor, unsigned selected, int cx, int cy, int cz,
                                      void *target, uint32_t *visit, void *grant) {
    check(!ground() && (target == actors[2] || target == actors[3] || target == actors[4]));
    x = get(target, 8);
    y = get(target, 0xc);
    z = get(target, 0x10);
    return stand_result(receiver, actor, selected, cx, cy, cz, visit, grant);
}

static int THIS budget_remaining(void *copy) {
    check(get(copy, 0) == budget[0] && get(copy, 4) == budget[1] && get(copy, 8) == budget[2]);
    return remaining;
}

__attribute__((naked)) static void truncate_travel(void) {
    __asm__ volatile("subl $4, %esp\n\tfisttpl (%esp)\n\tpopl %eax\n\tret");
}

static void *THIS affected_enemies(void *receiver, unsigned owner, int ax, int ay, int az, unsigned radius) {
    check(ground() && receiver == task && owner == 2 && ax == x && ay == y && az == z && radius == 1);
    ++area_calls;
    return enemies;
}

static void *THIS affected_owned(void *receiver, unsigned owner, int ax, int ay, int az, unsigned radius) {
    check(ground() && receiver == task && owner == 2 && ax == x && ay == y && az == z && radius == 1 && y != 5);
    ++owned_calls;
    return friends;
}

struct Feature { int id; double weight; };
static const struct Feature pestilence_owned[] =
    {{-1,6},{-2,2},{-6,2},{-7,2},{-13,2},{-12,4},{59,4},{60,1},{64,1},{65,1},{71,1},{70,6}};
static const struct Feature pestilence_solo[] = {{59,4},{60,1},{62,1},{63,1},{70,6},{71,1}};
static const struct Feature judgement_area[] = {{-6,0.5},{-7,0.5},{64,0.5},{65,0.5},{60,1},{-66,1},{59,5},{70,3}};
static const struct Feature judgement_group[] =
    {{-1,0.5},{-2,0.5},{-6,0.5},{-7,0.5},{59,0.5},{60,0.5},{64,0.5},{65,0.5}};
static const struct Feature judgement_solo[] = {{59,0.5},{60,0.5},{64,0.5},{65,0.5}};

static int near(float actual, float expected) {
    return actual > expected - 0.000001f && actual < expected + 0.000001f;
}

static float features(void *first, void *second, float *input, float *score, unsigned count, ...) {
    const struct Feature *want;
    if (ground()) {
        check(second == enemies && *input == 0);
        check(x == 4 ? first == friends && count == 12 : first == caster_context && count == 6);
        want = x == 4 ? pestilence_owned : pestilence_solo;
        *input = 4;
    } else if (second == enemies) {
        check(first == caster_context && count == 8);
        want = judgement_area;
    } else {
        check(second == context);
        check(x == 4 ? first == group && count == 8 : first == caster_context && count == 4);
        want = x == 4 ? judgement_group : judgement_solo;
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
    if (ground())
        check(feature == 125 && measurement == 5 && weight == 0.5f && *input == 4);
    else
        check(feature == 129 && measurement == 75 && weight == 5 && *input == 0);
    *score += 0.125f;
    ++metrics;
}

static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score,
                             unsigned count) {
    check(receiver == task && actor == caster && selected == spell && count == 1);
    check(*input == (ground() ? 4 : 0) && budget[2] == 5);
    check(near(*score, ground() ? x == 4 ? 0.2875f : 0.1875f : 0.25f));
    ++finals;
}

static const uint32_t *THIS snapshot_order(void *actor, void *scratch) {
    check(actor == caster && scratch);
    return order;
}

static void THIS move(void *actor, int x, int y, int z, int a, int b, int c) {
    check(actor == caster && x == 14 && y == 3 && z == 2 && !a && !b && !c && !task[issued()]);
    put(caster, 0x5fc, 2);
    put(caster, 0xb63, 576);
    ++moved;
}

static int THIS ready(void *actor, unsigned selected, unsigned count) {
    check(actor == caster && selected == spell && count == 1);
    return wait_calls++ == 0 ? 2 : 0;
}

static void THIS inventory(void *actor) {
    check(actor == caster);
    ++mana_calls;
}

static int FAST allowed(void *actor, unsigned selected, int x, int y, int z, int ax, int ay, int az) {
    check(ground() && actor == caster && selected == spell && x == 14 && y == 3 && z == 2 && ax == 4 && ay == 3 && az == 3);
    ++allowed_calls;
    return !can_cast;
}

static int FAST allowed_target(void *actor, unsigned selected, int x, int y, int z, void *target) {
    check(!ground() && actor == caster && selected == spell && x == 14 && y == 3 && z == 2 && target == actors[2]);
    ++allowed_calls;
    return !can_cast;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == spell && !restore_calls && !task[issued()]);
    if (ground()) {
        check(get(descriptor, 0x10) == 131 && get(descriptor, 0x14) == 94 && get(descriptor, 0x18) == 53 &&
              get(descriptor, 0x1c) == 1 && get(descriptor, 0x20) == UINT32_MAX);
    } else {
        check(get(descriptor, 0x1c) == 1 && get(descriptor, 0x20) == 12 &&
              get(descriptor, 0x24) == 1 && get(descriptor, 0x28) == UINT32_MAX);
    }
    ++cast_calls;
}

static void THIS restore(void *actor, unsigned command, int x, int y, int z, unsigned argument) {
    check(actor == caster && command == 2 && argument == 5 && x == 15 && y == 3 && z == 1 && cast_calls == 1);
    ++restore_calls;
}

struct Methods {
    unsigned spell, kind, range, radius, cost, table;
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
    put(caster, 0xe8, 0x5ff);
    put(caster, 0x5fc, 0);
    global(m->range, 8);
    global(m->radius, 1);
    global(m->cost, 2);
    reads = prep_lists = contexts = placements = searches = area_calls = owned_calls = features_seen = finals = metrics = 0;
    wait_calls = mana_calls = cast_calls = allowed_calls = restore_calls = moved = 0;
    const unsigned eligible = ground() ? 0x14d : 0x149;
    const unsigned wait_field = ground() ? 0x152 : 0x14e;
    Prepare prepare = (Prepare)m->prepare;
    Candidate candidate = (Candidate)m->candidate;
    wait = 7;
    put(source, 0x39, 1);
    prepare(task, source, owners, 8);
    check(!task[eligible] && !prep_lists);
    put(source, 0x39, 0);
    wait = INT32_MAX;
    prepare(task, source, owners, 8);
    check(!task[eligible] && !prep_lists);
    wait = 7;
    observation_count = 0;
    prepare(task, source, owners, 8);
    check(!task[eligible] && prep_lists == 1 && !contexts);
    observation_count = 1;
    if (ground()) {
        global(0x6c5c84, 3);
        global(0x6c5648, 1);
        global(0x6c5668, 3);
        global(0x6c5688, 4);
        prepare(task, source, owners, 8);
        check(!task[eligible] && prep_lists == 2 && !contexts);
        global(0x6c5688, 2);
    }
    prepare(task, source, owners, 8);
    check(task[eligible] && prep_lists == (ground() ? 3 : 2) && contexts == 1 && get(task, 0x16) == 10 &&
          get(task, wait_field) == 7 && get(task, 0x15e) == (uintptr_t)context);
    budget[0] = 10;
    budget[1] = 0;
    budget[2] = 5;
    float score = 13;
    remaining = 0;
    check(!candidate(task, &score, budget, 11) && reads == 1 && !searches && score == 13);
    check(!candidate(task, &score, budget, 10) && reads == (ground() ? 4 : 3) && searches == 1 && !area_calls);
    check(!task[0x8f] && get(task, grant_field()) == (ground() ? 98 : 48));
    remaining = 1;
    check(candidate(task, &score, budget, 10) && finals == 1 && searches == 2);
    ((Save)m->save)(task);
    if (ground()) {
        check(get(task, 0x186) == 4 && get(task, 0x18a) == 3 && get(task, 0x18e) == 3);
        check(get(task, 0x192) == 14 && get(task, 0x196) == 3 && get(task, 0x19a) == 2 && get(task, 0x19e) == 8);
    } else {
        check(get(task, 0x192) == (uintptr_t)actors[2] && get(task, 0x196) == 14 &&
              get(task, 0x19a) == 3 && get(task, 0x19e) == 2 && get(task, 0x1a2) == 8);
    }
    check(candidate(task, &score, budget, 10) && finals == 2 && searches == 4 && x == 5 && y == 3);
    check(!candidate(task, &score, budget, 10) && budget[2] == 5 && area_calls == 3);
    check(owned_calls == (ground() ? 2 : 0) && placements == (ground() ? 5 : 0) &&
          metrics == 2 && features_seen == (ground() ? 2 : 4));
    task[issued()] = 1;
    check(((Lifetime)m->lifetime)(task, 0) == (ground() ? 66 : 46) && !task[issued()] && moved == 1);
    put(task, wait_field, 20);
    check(((Lifetime)m->lifetime)(task, 0) == (ground() ? 70 : 50) && moved == 2);
    put(caster, 0xe8, 511);
    Execute execute = (Execute)m->execute;
    check(execute(task, 0, 0, 0) && !mana_calls && !cast_calls);
    check(execute(task, 0, 0, 0) && mana_calls == 1 && !cast_calls);
    put(caster, 0xe8, 512);
    check(execute(task, 0, 0, 0) && !allowed_calls);
    put(caster, 8, 14);
    check(execute(task, 0, 0, 0) && !allowed_calls);
    put(caster, 0x5fc, 0);
    can_cast = 0;
    check(execute(task, 0, 0, 0) && allowed_calls == 1 && !cast_calls);
    can_cast = 1;
    check(execute(task, 0, 0, 0) && task[issued()] && allowed_calls == 2 && cast_calls == 1 && restore_calls == 1);
    check(execute(task, 0, 0, 0) && wait_calls == 6 && cast_calls == 1 && restore_calls == 1);
}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x440000, 0x450000, 0x460000,
                             0x4d0000, 0x500000, 0x510000, 0x520000, 0x570000, 0x590000};
    const uint32_t data[] = {0x5c0000, 0x5f0000, 0x650000, 0x680000, 0x6b0000, 0x6c0000};
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i)
        check(mmap((void *)code[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)code[i]);
    for (unsigned i = 0; i < sizeof(data) / sizeof(data[0]); ++i)
        check(mmap((void *)data[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)data[i]);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        memcpy((void *)bodies[i].address, bodies[i].bytes, bodies[i].size);
    ret28(0x40e250);
    stub(0x40a950, available);
    stub(0x413330, build_regions);
    stub(0x40ff50, build_opponents);
    stub(0x40fb30, prepare_context);
    stub(0x40fc40, filter_context);
    stub(0x4078a0, count);
    stub(0x407920, begin);
    stub(0x407990, next_region);
    stub(0x4079f0, next_actor);
    stub(0x40eff0, deadline);
    stub(0x412fc0, placement);
    stub(0x40b280, ground_stand);
    stub(0x40b130, target_stand);
    stub(0x407600, budget_remaining);
    stub(0x59bee0, truncate_travel);
    stub(0x410390, affected_enemies);
    stub(0x411d20, affected_owned);
    stub(0x40eba0, features);
    stub(0x40ea00, metric);
    stub(0x40ec70, final_score);
    stub(0x520790, snapshot_order);
    stub(0x50fd50, move);
    stub(0x51e530, ready);
    stub(0x51d570, inventory);
    stub(0x40af00, allowed);
    stub(0x40ad00, allowed_target);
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
    global(0x65660c, (uintptr_t)terrain);
    global(0x5f8454, 0x41000000);
    global(0x6bf7e6, 31);
    global(0x6898e4, (uintptr_t)effect_list[0]);
    effect_list[0][0] = (uintptr_t)effect_list[1];
    effect_list[1][0] = (uintptr_t)effect_list[0];
    effect_list[1][2] = (uintptr_t)effect;
    put(effect, 8, 0);
    put(effect, 0xc, 14);
    put(effect, 0x10, 3);
    put(effect, 0x4c, 65);
    for (unsigned z = 0; z < 5; ++z)
        global(0x6cb8c2 + 4 * z, z * 16 * 16);
    for (unsigned y = 0; y < 16; ++y)
        global(0x6cb942 + 4 * y, y * 16);
    put(terrain, 0xb8, 3);
    put(terrain, 0xbc, (uint32_t)-2);
    put(terrain, 0xc0, 5);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0, 1);
    put(caster, 0xc, 3);
    put(caster, 0x10, 2);
    put(caster, 0x174, 2);
    put(caster, 0x678, (uintptr_t)caster_context);
    put(caster, 0x56c, 2);
    put(caster, 0x570, 55);
    static const unsigned regions[7][3] = {{7,10,3},{0,3,2},{0,12,3},{4,3,3},{5,4,3},{5,5,3},{5,3,3}};
    for (unsigned i = 0; i < 7; ++i)
        for (unsigned axis = 0; axis < 3; ++axis)
            put(observer[i], 0xd + 4 * axis, regions[i][axis]);
    const unsigned cells[] = {1,0,3,5,6};
    put(profiles[0], 0, 25);
    put(profiles[1], 0, 6);
    for (unsigned i = 0; i < 8; ++i) {
        put(actors[i], 0, 10 + i);
        put(actors[i], 0xac, (uintptr_t)profiles[i != 0 && i != 5]);
        if (i < 5)
            for (unsigned axis = 0; axis < 3; ++axis)
                put(actors[i], 8 + 4 * axis, regions[cells[i]][axis]);
    }
    put(actors[6], 0xe4, 101);
    put(actors[6], 0x84, 16);
    put(actors[7], 0xe4, 20);
    put(actors[7], 0x84, 31);
    const struct Methods pestilence = {65,32,0x6bc979,0x6bcada,0x6bc981,0x5c5598,
                                        0x44d9f0,0x44db10,0x44e180,0x44e1a0,0x44e290};
    const struct Methods judgement = {81,46,0x6bf689,0x6bf7ea,0x6bf691,0x5c573c,
                                       0x456750,0x456870,0x456df0,0x456e10,0x456f00};
    verify(&pestilence);
    verify(&judgement);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign area-damage: %u checks\n", checks);
    return 0;
}
