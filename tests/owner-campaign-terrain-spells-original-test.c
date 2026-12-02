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

static unsigned char task[0x1d0], source[0x8d], caster[0xe4b], rejected[0xe4b], target[0xe4b];
static unsigned char victim[0xe4b], ally[0xe4b], victim_profile[16], ally_profile[16];
static unsigned char tiles[4][16][16][12], terrain[0x164];
static unsigned char observed[8], prepared[8], filtered[8], opponents[8], allies[8], context[8], result[32];
static uint32_t budget[3], order[5] = {2, (uint32_t)-1, 19, 1, 5};
static unsigned spell, kind, next_calls, context_calls, area_calls, stand_calls, feature_calls, finals;
static unsigned wait_calls, mana_calls, cast_calls, allowed_calls, restore_calls, moved, metric_calls, cleanups;
static unsigned effects, rays, steps, opposing_cursor, allied_cursor;
static int wait, available_count, remaining, area_count, filtered_count, benefit, can_cast, stand_available;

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

static void attach_exception_segment(void) {
    static uint32_t thread[1024];
    struct { uint32_t index, base, limit, flags; } descriptor = {~0u, (uintptr_t)thread, 0xfffff, 0x51};
    int result;
    __asm__ volatile("int $0x80" : "=a"(result) : "0"(243), "b"(&descriptor) : "memory");
    check(!result);
    const unsigned short selector = (unsigned short)((descriptor.index << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
}

static unsigned char FAST available(void *a, void *b, unsigned selected, void *out) {
    check(a == source && b == source && selected == spell);
    put(out, 0, wait);
    return 1;
}

static int THIS count(void *list) {
    if (list == observed)
        return available_count;
    if (list == opponents)
        return area_count;
    check(list == filtered);
    return filtered_count;
}

static unsigned THIS begin(void *list) {
    if (list == observed)
        return 9;
    if (list == opponents) {
        opposing_cursor = 0;
        return 10;
    }
    check(list == allies);
    allied_cursor = 0;
    return 11;
}

static void *THIS next(void *list, unsigned cursor) {
    if (list == opponents) {
        check(cursor == 10);
        return opposing_cursor++ ? 0 : victim;
    }
    if (list == allies) {
        check(cursor == 11);
        return allied_cursor++ ? 0 : ally;
    }
    check(list == observed && cursor == 9);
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

static void *THIS observe(void *receiver, unsigned owner, int x, int y, int z, unsigned radius) {
    check(receiver == task && owner == 2);
    if (radius == 8) {
        check(x == 15 && y == 3 && z == 2);
        return observed;
    }
    check(radius == 9 && x == 1 && y == 3 && z == 3);
    ++area_calls;
    return opponents;
}

static void *THIS prepare_context(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2);
    ++context_calls;
    return prepared;
}

static void *THIS filter(void *receiver, void *list) {
    check(receiver == task && list == prepared);
    return filtered;
}

static unsigned char THIS find_stand(void *receiver, void *actor, unsigned selected,
                        int x, int y, int z, int ax, int ay, int az,
                        uint32_t *visit, void *grant) {
    check(receiver == task && actor == caster && selected == spell && visit == budget);
    check(grant == task + 0x1ab && x == 15 && y == 3 && z == 2 && ax == 1 && ay == 3 && az == 3);
    const unsigned old = get(grant, 0);
    check(task[0x8f] ? old == 50 : old == 48);
    task[0x8f] = 0;
    put(grant, 0, old - 2);
    ++stand_calls;
    put(task, 0xd8, (uintptr_t)result);
    put(task, 0xdc, (uintptr_t)result + sizeof(result));
    put(result, 0, (uintptr_t)tiles[2][3][14]);
    put(result, 0x14, 0x41000000);
    return stand_available;
}

static int THIS budget_remaining(void *copy) {
    check(get(copy, 0) == budget[0] && get(copy, 4) == budget[1] && get(copy, 8) == budget[2]);
    return remaining;
}

__attribute__((naked)) static void truncate_travel(void) {
    __asm__ volatile("subl $4, %esp\n\tfisttpl (%esp)\n\tpopl %eax\n\tret");
}

static void *THIS affected_allies(void *receiver, unsigned owner, int x, int y, int z, unsigned range) {
    check(receiver == task && owner == 2 && x == 1 && y == 3 && z == 3 && range == 9);
    return allies;
}

static void THIS reset_scratch(void *scratch) {
    check(scratch);
}

static void THIS begin_effect(void *scratch, int x, int y, int z, unsigned power, unsigned falloff,
                              int extra, int mode) {
    check(scratch && x == 1 && y == 3 && z == 3 && power == 60 && falloff == 5 && extra == 0 && mode == 2);
    ++effects;
    rays = steps = 0;
}

static void THIS begin_ray(void *line, int x, int y, int z, int gx, int gy, int gz, void *error) {
    check(line && error && x == 9 && y == 9 && z == 9 && gy == 9);
    check(rays++ == 0 ? gx == 10 && gz == 10 : gx == 9 && gz == 9 && steps == 2);
}

static void THIS step_ray(void *line, int *x, int *y, int *z, void *error) {
    check(line && error && rays == 1 && *y == 9 && *z == 9);
    if (steps++ == 0) {
        check(*x == 9);
        *x = 10;
    } else {
        check(*x == 10 && steps == 2);
        *z = 10;
    }
}

static int THIS attenuate(void *scratch, int x, int y, int z, int nx, int ny, int nz, int power) {
    check(scratch && y == 9 && z == 9 && nx == 10 && ny == 9);
    check(steps == 1 ? x == 9 && nz == 9 && power == 60 : x == 10 && nz == 10 && power == 50);
    return power - 10;
}

static int THIS protection(void *actor) {
    check(spell == 43 && actor == victim);
    return 2;
}

static void THIS cleanup(void *descriptor) {
    check(get(descriptor, 0x35) == (uintptr_t)target);
    ++cleanups;
}

struct Feature { int id; double weight; };
static const struct Feature target_features[] = {{-6,0.5},{-7,0.5},{64,0.5},{65,0.5},{60,1},{-66,1},{70,3}};
static const struct Feature filtered_features[] = {{-1,0.5},{-2,0.5},{-6,0.5},{-7,0.5},
                                                    {59,0.5},{60,0.5},{64,0.5},{65,0.5}};
static const struct Feature fallback_features[] = {{59,0.5},{60,0.5},{64,0.5},{65,0.5}};

static float features(void *first, void *second, float *input, float *score, unsigned count, ...) {
    const struct Feature *want;
    check(*input == 4);
    if (feature_calls++ % 2 == 0) {
        check(first == context && get(second, 0x35) == (uintptr_t)target &&
              ((unsigned char *)second)[0x25] == 1 && count == 7 && *score == 0.5f);
        want = target_features;
    } else {
        check(second == prepared && *score == 0.75f);
        check(filtered_count ? first == filtered && count == 8 : first == context && count == 4);
        want = filtered_count ? filtered_features : fallback_features;
    }
    va_list args;
    va_start(args, count);
    for (unsigned i = 0; i < count; ++i)
        check(va_arg(args, double) == want[i].weight && va_arg(args, int) == want[i].id);
    va_end(args);
    *score += 0.25f;
    return *score;
}

static void FAST metric(int feature, int measurement, float weight, float *input, float *score) {
    check(feature == 129 && measurement == benefit && weight == 5 && *input == 0 && *score == 0);
    *input = 4;
    *score = 0.5f;
    ++metric_calls;
}

static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score,
                             unsigned count) {
    check(receiver == task && actor == caster && selected == spell && *input == 4 && count == 1);
    check(*score == 1.0f);
    ++finals;
}

static const uint32_t *THIS snapshot_order(void *actor, void *scratch) {
    check(actor == caster && scratch);
    return order;
}

static void THIS move(void *actor, int x, int y, int z, int a, int b, int c) {
    check(actor == caster && x == 14 && y == 3 && z == 2 && !a && !b && !c && !task[0x1c3]);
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
    check(actor == caster && selected == spell && x == 14 && y == 3 && z == 2 && ax == 1 && ay == 3 && az == 3);
    ++allowed_calls;
    return !can_cast;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == spell && get(descriptor, 0x10) == 35 && get(descriptor, 0x14) == 94 &&
          get(descriptor, 0x18) == 53 && get(descriptor, 0x1c) == 1 && get(descriptor, 0x20) == UINT32_MAX);
    check(!restore_calls && get((void *)0x6e1fa8, 0) == 3);
    ++cast_calls;
}

static void THIS restore(void *actor, unsigned command, int x, int y, int z, unsigned argument) {
    check(actor == caster && command == 2 && argument == 5 && x == 15 && y == 3 && z == 1 && cast_calls == 1);
    check(get((void *)0x6e1fa8, 0) == (spell == 38 ? 3u : 0u));
    ++restore_calls;
}

struct Methods {
    unsigned spell, kind, range, cost;
    uint32_t prepare, candidate, save, lifetime, execute;
};

static void verify(const struct Methods *m) {
    spell = m->spell;
    kind = m->kind;
    memset(task, 0, sizeof(task));
    put(task, 4, kind);
    put(caster, 8, 15);
    put(caster, 0x5fc, 0);
    next_calls = context_calls = stand_calls = area_calls = feature_calls = finals = 0;
    metric_calls = cleanups = effects = 0;
    filtered_count = 1;
    benefit = spell == 38 ? 37 : 171;
    put(ally, 0xe4, 20);
    global(0x6e1fa8, 3);
    wait_calls = mana_calls = cast_calls = allowed_calls = restore_calls = moved = 0;
    stand_available = area_count = 1;
    global(m->range, 8);
    global(m->cost, 2);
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
    available_count = 0;
    prepare(task, source, 0, 8);
    check(!task[0x149] && !context_calls);
    available_count = 2;
    prepare(task, source, 0, 8);
    check(task[0x149] && get(task, 0x14a) == (uintptr_t)caster && get(task, 0x16) == 10 &&
          get(task, 0x156) == 9 && context_calls == 1);

    budget[0] = 10;
    budget[1] = 0;
    budget[2] = 5;
    float score = 13;
    remaining = 0;
    check(!candidate(task, &score, budget, 11) && next_calls == 1 && !stand_calls && score == 13);
    check(!candidate(task, &score, budget, 10) && next_calls == 2 && stand_calls == 1 && budget[2] == 5);
    check(get(task, 0x15a) == (uintptr_t)target && get(task, 0x1ab) == 48);
    remaining = 1;
    check(candidate(task, &score, budget, 10) && next_calls == 2 && stand_calls == 2 &&
          budget[2] == 5 && feature_calls == 2 && finals == 1 && effects == 1 && cleanups == 1);
    ((Save)m->save)(task);
    const unsigned saved = 0x182;
    check(get(task, saved) == 1 && get(task, saved + 4) == 3 && get(task, saved + 8) == 3);
    check(get(task, saved + 12) == 14 && get(task, saved + 16) == 3 && get(task, saved + 20) == 2 &&
          get(task, saved + 24) == 8);
    check(!candidate(task, &score, budget, 10) && next_calls == 3 && budget[2] == 5);
    next_calls = 0;
    area_count = 0;
    prepare(task, source, 0, 8);
    check(!candidate(task, &score, budget, 10) && budget[2] == 5 && finals == 1 &&
          task[0x8f] && get(task, 0x1ab) == 50);
    next_calls = 0;
    area_count = 1;
    stand_available = 0;
    prepare(task, source, 0, 8);
    check(!candidate(task, &score, budget, 10) && budget[2] == 5 && finals == 1 &&
          task[0x8f] && get(task, 0x1ab) == 50);
    next_calls = 0;
    stand_available = 1;
    filtered_count = 0;
    put(ally, 0xe4, 500);
    benefit = -323;
    prepare(task, source, 0, 8);
    check(!!candidate(task, &score, budget, 10) == (spell == 38));
    check(budget[2] == 5 && effects == 2 && finals == (spell == 38 ? 2u : 1u));
    if (spell == 43) {
        next_calls = 0;
        put(ally, 0xe4, 20);
        benefit = 171;
        prepare(task, source, 0, 8);
        check(candidate(task, &score, budget, 10) && budget[2] == 5 && effects == 3);
    }
    check(metric_calls == 2 && cleanups == 2 && feature_calls == 4 && finals == 2);
    const unsigned issued = 0x1c3;
    task[issued] = 1;
    check(((Lifetime)m->lifetime)(task, 0) == (spell == 38 ? 66 : 76) && !task[issued] && moved == 1);
    put(task, 0x14e, 20);
    check(((Lifetime)m->lifetime)(task, 0) == (spell == 38 ? 70 : 80) && moved == 2);
    put(caster, 0xe8, 511);
    Execute execute = (Execute)m->execute;
    check(execute(task, 0, 0, 0) && !mana_calls && !cast_calls);
    check(execute(task, 0, 0, 0) && mana_calls == 1 && !cast_calls);
    put(caster, 0xe8, 512);
    check(execute(task, 0, 0, 0) && !allowed_calls && !cast_calls);
    put(caster, 8, 14);
    check(execute(task, 0, 0, 0) && !allowed_calls && !cast_calls);
    put(caster, 0x5fc, 0);
    can_cast = 0;
    check(execute(task, 0, 0, 0) && allowed_calls == 1 && !cast_calls);
    can_cast = 1;
    check(execute(task, 0, 0, 0) && task[issued] && allowed_calls == 2 && cast_calls == 1 && restore_calls == 1);
    check(execute(task, 0, 0, 0) && wait_calls == 6 && cast_calls == 1 && restore_calls == 1);
}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x440000, 0x450000, 0x460000, 0x490000,
                             0x4d0000, 0x500000, 0x510000, 0x520000, 0x570000, 0x590000};
    const uint32_t data[] = {0x5c0000, 0x650000, 0x6b0000, 0x6c0000, 0x6e0000};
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
    stub(0x410ea0, observe);
    stub(0x40fb30, prepare_context);
    stub(0x40fc40, filter);
    stub(0x4078a0, count);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x40eff0, deadline);
    stub(0x40b280, find_stand);
    stub(0x407600, budget_remaining);
    stub(0x407650, cleanup);
    stub(0x59bee0, truncate_travel);
    stub(0x411ab0, affected_allies);
    stub(0x412500, affected_allies);
    stub(0x461550, reset_scratch);
    stub(0x4df200, reset_scratch);
    stub(0x49f610, begin_effect);
    stub(0x4df6e0, begin_ray);
    stub(0x4df500, step_ray);
    stub(0x49f7e0, attenuate);
    stub(0x51fef0, protection);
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
    global(0x6c5494, 16);
    global(0x6c5498, 16);
    global(0x6c549c, 4);
    global(0x6c54a0, 16 * 16);
    global(0x6c54dc, (uintptr_t)tiles);
    global(0x65660c, (uintptr_t)terrain);
    global(0x6b7ecb, 60);
    global(0x6b7ecf, 5);
    global(0x6b8ce0, 60);
    global(0x6b8ce4, 5);
    global(0x6be2da, 100);
    global(0x6bd1f4, 20);
    global(0x6bee1e, 50);
    for (unsigned z = 0; z < 4; ++z)
        global(0x6cb8c2 + 4 * z, z * 16 * 16);
    for (unsigned y = 0; y < 16; ++y)
        global(0x6cb942 + 4 * y, y * 16);
    for (unsigned z = 0; z < 4; ++z)
        for (unsigned y = 0; y < 16; ++y)
            for (unsigned x = 0; x < 16; ++x)
                put(tiles[z][y][x], 4, 0xffff);
    for (unsigned z = 0; z < 4; ++z)
        tiles[z][8][10][11] = 0x40;
    tiles[2][3][1][11] = 0x40;
    put(terrain, 0xb8, 3);
    put(terrain, 0xbc, (uint32_t)-2);
    put(terrain, 0xc0, 5);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0, 1);
    put(caster, 0xc, 3);
    put(caster, 0x10, 2);
    put(caster, 0x174, 2);
    put(caster, 0x678, (uintptr_t)context);
    put(caster, 0x80d, 1);
    put(rejected, 8, 9);
    put(rejected, 0xc, 9);
    put(rejected, 0x10, 3);
    put(target, 8, 2);
    put(target, 0xc, 3);
    put(target, 0x10, 3);
    put(victim, 8, 2);
    put(victim, 0xc, 3);
    put(victim, 0x10, 3);
    put(victim, 0xac, (uintptr_t)victim_profile);
    put(victim_profile, 0, 5);
    put(victim_profile, 0xc, 2);
    put(victim, 0xe4, 80);
    put(victim, 0x84, 20);
    victim[0x90] = 1;
    victim[0x77c] = 1;
    put(ally, 8, 1);
    put(ally, 0xc, 3);
    put(ally, 0x10, 3);
    put(ally, 0xac, (uintptr_t)ally_profile);
    put(ally_profile, 0, 5);
    put(ally, 0x84, 20);
    ally[0x7c] = 1;
    const struct Methods burial = {38, 20, 0x6b7d6e, 0x6b7d76, 0x455790, 0x4558b0, 0x456400, 0x456420, 0x456510};
    const struct Methods disenchant = {43, 22, 0x6b8b83, 0x6b8b8b, 0x4570a0, 0x4571c0, 0x458050, 0x458070, 0x458160};
    verify(&burial);
    verify(&disenchant);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign terrain-spells: %u checks\n", checks);
    return 0;
}
