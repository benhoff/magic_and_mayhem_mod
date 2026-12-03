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

static unsigned char task[0x1c8], source[0x8d], caster[0xe4b], target[0xe4b];
static unsigned char victim[0xe4b], ally[0xe4b];
static unsigned char tiles[8][16][32][12], terrain[3][0x164];
static unsigned char observed[8], filtered[8], near_allies[8], opponents[8], allies[8], context[8], result[32];
static uint32_t budget[3] = {10, 0, 5}, order[5] = {2, UINT32_MAX, 19, 1, 5};
static unsigned spell, kind, next_calls, opponent_cursor, ally_cursor, searches, support_calls, risk_calls;
static unsigned metrics, feature_calls, finals, moved, wait_calls, mana_calls, allowed_calls, cast_calls, restore_calls;
static int wait, prepared_count, area_count, filtered_count, remaining, stand_found, can_cast, benefit;
static int supported, hazard, expected_budget, pressured;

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

static unsigned char FAST available(void *a, void *b, unsigned selected, void *out) {
    check(a == source && b == source && selected == spell);
    put(out, 0, wait);
    return 1;
}

static int THIS count(void *list) {
    if (list == observed)
        return prepared_count;
    if (list == opponents)
        return area_count;
    check(list == near_allies);
    return filtered_count;
}

static unsigned THIS begin(void *list) {
    if (list == observed)
        return 9;
    check(spell == 75);
    if (list == opponents) {
        opponent_cursor = 0;
        return 10;
    }
    check(list == allies);
    ally_cursor = 0;
    return 11;
}

static void *THIS next(void *list, unsigned cursor) {
    if (list == opponents) {
        check(cursor == 10);
        return opponent_cursor++ ? 0 : victim;
    }
    if (list == allies) {
        check(cursor == 11);
        return ally_cursor++ ? 0 : ally;
    }
    check(list == observed && cursor == 9);
    return next_calls++ ? 0 : target;
}

static int THIS deadline(void *receiver, int tick, unsigned id, void *task_source) {
    check(receiver == task && tick == 8 && id == kind && task_source == source);
    return 10;
}

static void *THIS observe(void *receiver, unsigned owner, int x, int y, int z, unsigned radius) {
    check(receiver == task && owner == 2 && x == 31 && y == 3 && z == 2 && radius == 12);
    return observed;
}

static void *THIS filter(void *receiver, void *list) {
    check(receiver == task && list == context);
    return filtered;
}

static void *THIS observe_allies(void *receiver, unsigned owner, int x, int y, int z, unsigned radius) {
    check(receiver == task && owner == 2 && x == 31 && y == 3 && z == 2 && radius == 6);
    check(get(task, 0x15e) == (uintptr_t)filtered);
    return near_allies;
}

static unsigned char THIS caster_in_effect(void *receiver, void *actor, int x, int y, int z, unsigned radius) {
    check(receiver == task && spell == 75 && actor == caster && x == (int)get(target, 8) &&
          y == 3 && z == 3 && radius == 5);
    ++risk_calls;
    return hazard;
}

static int THIS support(void *actor, int x, int y, int z) {
    check(actor == target && (x == 7 || x == 6) && y == 3 && z == 3);
    ++support_calls;
    return supported;
}

static int THIS occupancy(void *actor, int x, int y, int z) {
    check(actor == target && (x == 7 || x == 6) && y == 3 && z == 3);
    return 1;
}

static int THIS boundary(void *actor, int x, int y, int z) {
    check(actor == target && (x == 7 || x == 6) && y == 3 && z == 3);
    return 0;
}

static unsigned char THIS find_stand(void *receiver, void *actor, unsigned selected,
                                     int x, int y, int z, int ax, int ay, int az,
                                     uint32_t *visit, void *grant) {
    check(receiver == task && actor == caster && selected == spell && visit == budget);
    check(grant == task + 0x1ab && x == 31 && y == 3 && z == 2 && ax == 7 && ay == 3 && az == 3);
    check((int)budget[2] == expected_budget);
    const unsigned old = get(grant, 0);
    check(task[0x8f] ? old == 50 : old == 48);
    task[0x8f] = 0;
    put(grant, 0, old - 2);
    ++searches;
    put(task, 0xd8, (uintptr_t)result);
    put(task, 0xdc, (uintptr_t)result + sizeof(result));
    put(result, 0, (uintptr_t)tiles[2][3][30]);
    put(result, 0x14, 0x41000000);
    return stand_found;
}

static int THIS budget_remaining(void *copy) {
    check(get(copy, 0) == budget[0] && get(copy, 4) == budget[1] && get(copy, 8) == budget[2]);
    return remaining;
}

__attribute__((naked)) static void truncate_travel(void) {
    __asm__ volatile("subl $4, %esp\n\tfisttpl (%esp)\n\tpopl %eax\n\tret");
}

static void *THIS sloth_opponents(void *receiver, void *actor, int x, int y, int z, unsigned radius) {
    check(spell == 68 && receiver == task && actor == caster && x == 7 && y == 3 && z == 3 && radius == 3);
    check((int)budget[2] == expected_budget - 1);
    return opponents;
}

static void *THIS sloth_allies(void *receiver, void *actor, int x, int y, int z, unsigned radius) {
    check(spell == 68 && receiver == task && actor == caster && x == 7 && y == 3 && z == 3 && radius == 3);
    return allies;
}

static void *THIS tornado_opponents(void *receiver, unsigned owner, int x, int y, int z, unsigned radius) {
    check(spell == 75 && receiver == task && owner == 2 && x == 7 && y == 3 && z == 6 && radius == 5);
    check((int)budget[2] == expected_budget - 1);
    return opponents;
}

static void *THIS tornado_owned(void *receiver, unsigned owner, int x, int y, int z, unsigned radius) {
    check(spell == 75 && receiver == task && owner == 2 && x == 7 && y == 3 && z == 6 && radius == 5);
    return allies;
}

struct Feature { int id; double weight; };
static const struct Feature sloth_features[] = {{-1,5},{-2,1},{-4,4},{-5,4},{-12,4},{59,5},{60,1},{62,3},{63,3},{70,3}};
static const struct Feature tornado_features[] = {{-1,3},{-2,1},{-4,2},{-5,2},{-70,5},{59,2},{60,1},{62,2},{63,2},{70,4}};
static const struct Feature filtered_features[] = {{-1,0.5},{-2,0.5},{-6,0.5},{-7,0.5},
                                                    {59,0.5},{60,0.5},{64,0.5},{65,0.5}};

static float features(void *first, void *second, float *input, float *score, unsigned count, ...) {
    const struct Feature *want;
    if (second == opponents) {
        check(first == allies && count == 10);
        check(spell == 68 ? *input == 0 && *score == 0 : *input == 3 && *score == 0.125f);
        want = spell == 68 ? sloth_features : tornado_features;
    } else {
        check(second == filtered);
        check(spell == 68 ? *input == 1 && *score == 0.125f : *input == 4 && *score == 0.25f);
        check(filtered_count ? first == near_allies && count == 8 : first == context && count == 4);
        want = filtered_features + (filtered_count ? 0 : 4);
    }
    va_list args;
    va_start(args, count);
    for (unsigned i = 0; i < count; ++i)
        check(va_arg(args, double) == want[i].weight && va_arg(args, int) == want[i].id);
    va_end(args);
    *input += 1;
    *score += 0.125f;
    ++feature_calls;
    return *score;
}

static void FAST metric(int feature, int measurement, float weight, float *input, float *score) {
    if (feature == 129) {
        check(spell == 75 && measurement == benefit && weight == 3 && *input == 0 && *score == 0);
        *input = 3;
        *score = 0.125f;
    } else {
        check(feature == (spell == 68 ? -128 : 128) && measurement == 33 && weight == (spell == 68 ? 1 : 2));
        check(spell == 68 ? *input == 2 && *score == 0.25f : *input == 5 && *score == 0.375f);
        *input += weight;
        *score += 0.25f;
    }
    ++metrics;
}

static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score,
                             unsigned count) {
    check(receiver == task && actor == caster && selected == spell && count == 1);
    check(spell == 68 ? *input == 3 && *score == (pressured ? 0.6f : 0.5f)
                      : *input == 7 && *score == 0.625f);
    ++finals;
}

static const uint32_t *THIS snapshot_order(void *actor, void *scratch) {
    check(actor == caster && scratch);
    return order;
}

static void THIS move(void *actor, int x, int y, int z, int a, int b, int c) {
    check(actor == caster && x == 30 && y == 3 && z == 2 && !a && !b && !c && !task[0x1c3]);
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
    check(actor == caster && selected == spell && x == 30 && y == 3 && z == 2 && ax == 7 && ay == 3 && az == 3);
    ++allowed_calls;
    return !can_cast;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == spell && get(descriptor, 0x10) == 227 && get(descriptor, 0x14) == 94 &&
          get(descriptor, 0x18) == 53 && get(descriptor, 0x1c) == 1 && get(descriptor, 0x20) == UINT32_MAX);
    check(!restore_calls);
    ++cast_calls;
}

static void THIS restore(void *actor, unsigned command, int x, int y, int z, unsigned argument) {
    check(actor == caster && command == 2 && argument == 5 && x == 31 && y == 3 && z == 1 && cast_calls == 1);
    ++restore_calls;
}

struct Methods {
    unsigned spell, kind, range, cost, margin;
    uint32_t vtable, prepare, candidate, save, lifetime, execute;
};

static void verify(const struct Methods *m) {
    spell = m->spell;
    kind = m->kind;
    const void *vtable = (void *)m->vtable;
    check(get(vtable, 0) == m->prepare && get(vtable, 8) == m->candidate &&
          get(vtable, 12) == m->save && get(vtable, 16) == m->lifetime && get(vtable, 20) == m->execute);
    memset(task, 0, sizeof(task));
    put(task, 4, kind);
    put(caster, 8, UINT32_MAX);
    put(caster, 0x5fc, 0);
    put(caster, 0x664, 0);
    put(caster, 0x80d, 0);
    put(victim, 0xa8, 15);
    put(victim, 0xe4, 80);
    put(ally, 0xa8, 5);
    put(ally, 0xe4, 30);
    global(m->range, 12);
    global(m->cost, 2);
    expected_budget = budget[2] = 5;
    next_calls = searches = support_calls = risk_calls = metrics = feature_calls = finals = moved = 0;
    wait_calls = mana_calls = allowed_calls = cast_calls = restore_calls = 0;
    prepared_count = remaining = pressured = hazard = 0;
    area_count = filtered_count = stand_found = supported = 1;
    benefit = 108;
    Prepare prepare = (Prepare)m->prepare;
    Candidate candidate = (Candidate)m->candidate;

    put(source, 0x39, 1);
    prepare(task, source, 0, 8);
    check(!task[0x149]);
    put(source, 0x39, 0);
    wait = INT32_MAX;
    prepare(task, source, 0, 8);
    check(!task[0x149]);
    wait = 7;
    prepare(task, source, 0, 8);
    check(!task[0x149]);
    prepared_count = 2;
    prepare(task, source, 0, 8);
    check(task[0x149] && get(task, 0x14a) == (uintptr_t)caster && get(task, 0x16) == 10 &&
          get(task, 0x156) == 9 && get(task, 0x162) == (uintptr_t)near_allies);

    float score = 13;
    check(!candidate(task, &score, budget, 11) && next_calls == 1 && !searches && score == 13);
    check(!candidate(task, &score, budget, 10) && next_calls == 1 && searches == 1 && budget[2] == 5);
    check(get(task, 0x15a) == (uintptr_t)target && get(task, 0x1ab) == 48);
    remaining = 1;
    check(candidate(task, &score, budget, 10) && next_calls == 1 && searches == 2 && budget[2] == 4);
    check(score == (spell == 68 ? 0.5f : 0.625f) && feature_calls == 2 && finals == 1);
    ((Save)m->save)(task);
    const unsigned saved = 0x182;
    check(get(task, saved) == 7 && get(task, saved + 4) == 3 && get(task, saved + 8) == 3);
    check(get(task, saved + 12) == 30 && get(task, saved + 16) == 3 && get(task, saved + 20) == 2 &&
          get(task, saved + 24) == 8);
    check(!candidate(task, &score, budget, 10) && next_calls == 2 && budget[2] == 4);

    budget[2] = 5;
    next_calls = 0;
    const unsigned old_risk_calls = risk_calls;
    const unsigned exclusion = spell == 68 ? 0x77c : 0xde3;
    put(target, exclusion, 1);
    prepare(task, source, 0, 8);
    check(!candidate(task, &score, budget, 10) && searches == 2 && risk_calls == old_risk_calls);
    put(target, exclusion, 0);
    next_calls = 0;
    supported = 0;
    prepare(task, source, 0, 8);
    check(!candidate(task, &score, budget, 10) && searches == 2 && support_calls == 3 && budget[2] == 5);
    supported = 1;
    stand_found = 0;
    next_calls = 0;
    prepare(task, source, 0, 8);
    check(!candidate(task, &score, budget, 10) && searches == 3 && budget[2] == 5 && get(task, 0x1ab) == 50);
    stand_found = 1;
    area_count = 0;
    next_calls = 0;
    prepare(task, source, 0, 8);
    check(!candidate(task, &score, budget, 10) && searches == 4 && budget[2] == 4 &&
          task[0x8f] && get(task, 0x1ab) == 50 && finals == 1);

    next_calls = 0;
    budget[2] = 5;
    area_count = 1;
    filtered_count = 0;
    if (spell == 68) {
        pressured = 1;
        put(caster, 0x80d, 1);
        prepare(task, source, 0, 8);
        check(candidate(task, &score, budget, 10) && score == 0.6f && finals == 2 && budget[2] == 4);
        next_calls = 0;
        budget[2] = 5;
        put(caster, 0x80d, 0);
        put(caster, 0x664, 1);
        prepare(task, source, 0, 8);
        check(candidate(task, &score, budget, 10) && score == 0.6f && finals == 3 && budget[2] == 4);
    } else {
        target[0x723] = 1;
        prepare(task, source, 0, 8);
        check(!candidate(task, &score, budget, 10) && searches == 4 && budget[2] == 5);
        target[0x723] = 0;
        next_calls = 0;
        hazard = 1;
        prepare(task, source, 0, 8);
        check(!candidate(task, &score, budget, 10) && searches == 4 && budget[2] == 5);
        hazard = 0;
        next_calls = 0;
        put(target, 8, 7);
        prepare(task, source, 0, 8);
        check(!candidate(task, &score, budget, 10) && searches == 4 && budget[2] == 5);
        put(target, 8, 8);
        put(victim, 0xa8, 5);
        put(ally, 0xa8, 15);
        next_calls = 0;
        prepare(task, source, 0, 8);
        check(!candidate(task, &score, budget, 10) && searches == 5 && finals == 1 && budget[2] == 4);
        next_calls = 0;
        budget[2] = 5;
        put(ally, 0xe4, 9);
        benefit = 16;
        prepare(task, source, 0, 8);
        check(candidate(task, &score, budget, 10) && score == 0.625f && finals == 2 && searches == 6 &&
              budget[2] == 4);
    }
    check(metrics == (spell == 68 ? 3u : 4u));

    task[0x1c3] = 1;
    check(((Lifetime)m->lifetime)(task, 0) == (int)m->margin + 16 && !task[0x1c3] && moved == 1);
    put(task, 0x14e, 20);
    check(((Lifetime)m->lifetime)(task, 0) == (int)m->margin + 20 && moved == 2);
    put(caster, 0xe8, 511);
    Execute execute = (Execute)m->execute;
    check(execute(task, 0, 0, 0) && !mana_calls && !cast_calls);
    check(execute(task, 0, 0, 0) && mana_calls == 1 && !cast_calls);
    put(caster, 0xe8, 512);
    check(execute(task, 0, 0, 0) && !allowed_calls && !cast_calls);
    put(caster, 8, 30);
    check(execute(task, 0, 0, 0) && !allowed_calls && !cast_calls);
    put(caster, 0x5fc, 0);
    can_cast = 0;
    check(execute(task, 0, 0, 0) && allowed_calls == 1 && !cast_calls);
    can_cast = 1;
    check(execute(task, 0, 0, 0) && task[0x1c3] && allowed_calls == 2 && cast_calls == 1 && restore_calls == 1);
    check(execute(task, 0, 0, 0) && wait_calls == 6 && cast_calls == 1 && restore_calls == 1);
}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x440000, 0x450000, 0x4e0000,
                             0x500000, 0x510000, 0x520000, 0x570000, 0x590000};
    const uint32_t data[] = {0x5c0000, 0x650000, 0x6b0000, 0x6c0000};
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
    stub(0x40fc40, filter);
    stub(0x411ab0, observe_allies);
    stub(0x4078a0, count);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x40eff0, deadline);
    stub(0x414cc0, caster_in_effect);
    stub(0x414890, support);
    stub(0x414940, occupancy);
    stub(0x4149f0, boundary);
    stub(0x40b280, find_stand);
    stub(0x407600, budget_remaining);
    stub(0x59bee0, truncate_travel);
    stub(0x411010, sloth_opponents);
    stub(0x412630, sloth_allies);
    stub(0x411550, tornado_opponents);
    stub(0x412ac0, tornado_owned);
    stub(0x40eba0, features);
    stub(0x40ea00, metric);
    stub(0x40ec70, final_score);
    stub(0x520790, snapshot_order);
    stub(0x50fd50, move);
    stub(0x51e530, ready);
    stub(0x51d570, inventory);
    stub(0x40af00, allowed);
    stub(0x57c6e0, cast);
    stub(0x520b30, restore);
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i) {
        int result;
        __asm__ volatile("int $0x80" : "=a"(result) : "0"(125), "b"(code[i]), "c"(0x10000),
                          "d"(PROT_READ | PROT_EXEC) : "memory");
        check(result == 0);
    }
    global(0x6c5494, 32);
    global(0x6c5498, 16);
    global(0x6c549c, 8);
    global(0x6c54a0, 32 * 16);
    global(0x6c54dc, (uintptr_t)tiles);
    global(0x65660c, (uintptr_t)terrain);
    global(0x6bd34d, 127);
    for (unsigned z = 0; z < 8; ++z)
        global(0x6cb8c2 + 4 * z, z * 32 * 16);
    for (unsigned y = 0; y < 16; ++y)
        global(0x6cb942 + 4 * y, y * 32);
    for (unsigned z = 0; z < 8; ++z)
        for (unsigned y = 0; y < 16; ++y)
            for (unsigned x = 0; x < 32; ++x)
                put(tiles[z][y][x], 4, 0xffff);
    for (unsigned x = 6; x <= 7; ++x) {
        tiles[2][3][x][11] = 0x40;
        put(tiles[4][3][x], 4, 0);
    }
    put(tiles[4][3][7], 0, 2);
    put(tiles[5][3][7], 0, 2);
    put(tiles[7][3][7], 0, 2);
    put(terrain[0], 0xb8, 3);
    put(terrain[0], 0xbc, (uint32_t)-2);
    put(terrain[0], 0xc0, 5);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0, 1);
    put(caster, 0xc, 3);
    put(caster, 0x10, 2);
    put(caster, 0x174, 2);
    put(caster, 0x678, (uintptr_t)context);
    put(target, 8, 8);
    put(target, 0xc, 3);
    put(target, 0x10, 3);
    const struct Methods sloth = {68, 33, 0x6bd1ec, 0x6bd1f4, 50, 0x5c57ac,
                                   0x45a9c0, 0x45ab30, 0x45b280, 0x45b2a0, 0x45b390};
    const struct Methods tornado = {75, 40, 0x6be5a3, 0x6be5ab, 60, 0x5c57e4,
                                     0x45bc90, 0x45be00, 0x45c730, 0x45c750, 0x45c840};
    verify(&sloth);
    verify(&tornado);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign ground-effects: %u checks\n", checks);
    return 0;
}
