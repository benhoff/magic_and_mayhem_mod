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

static unsigned char task[0x1d4], source[0x8d], caster[0xe4b], target[0xe4b];
static unsigned char victim[0xe4b], ally[0xe4b], victim_profile[16], ally_profile[16];
static unsigned char tiles[4][16][16][12], terrain[0x164];
static unsigned char observed[8], prepared[8], filtered[8], opponents[8], allies[8], context[8], result[32];
static uint32_t effect_head[3], effect_nodes[2][3], pending[2];
static unsigned char effect[0x216], ignored_effect[0x216];
static uint32_t budget[3], order[5] = {2, (uint32_t)-1, 19, 1, 5};
static unsigned spell, kind, next_calls, context_calls, area_calls, stand_calls, feature_calls, finals;
static unsigned wait_calls, mana_calls, cast_calls, allowed_calls, restore_calls, moved, metric_calls, cleanups;
static unsigned effects, rays, steps, opposing_cursor, allied_cursor;
static int wait, available_count, remaining, area_count, filtered_count, benefit, can_cast, stand_available;
static int effect_only, threaten, include_ally, expected_rays;
static float initial_score, initial_input;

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
        return opposing_cursor++ || !area_count ? 0 : victim;
    }
    if (list == allies) {
        check(cursor == 11);
        return allied_cursor++ || !include_ally ? 0 : ally;
    }
    check(list == observed && cursor == 9);
    return next_calls++ || !available_count ? 0 : target;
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
    check(radius == 3 && x == 4 && y == 3 && z == 3);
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
    check(grant == task + 0x1ab && x == 15 && y == 3 && z == 2 && ax == 4 && ay == 3 && az == 3);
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
    check(receiver == task && owner == 2 && x == 4 && y == 3 && z == 3 && range == 3);
    return allies;
}

static void THIS reset_scratch(void *scratch) {
    check(scratch);
}

static void THIS begin_effect(void *scratch, int x, int y, int z, unsigned power, unsigned falloff,
                              int extra, int mode) {
    check(scratch && x == 4 && y == 3 && z == 3 && power == 60 && falloff == 20 && !extra && mode == (spell == 58));
    ++effects;
    rays = steps = 0;
}

static int ray_height;
static void THIS begin_ray(void *line, int x, int y, int z, int gx, int gy, int gz, void *error) {
    check(line && error && x == 9 && y == 9 && z == 9 && gy == 9);
    if (!rays && area_count) {
        check(gx == 10 && gz == 10);
        ray_height = 10;
    } else if (include_ally && rays == (unsigned)(area_count != 0)) {
        check(gx == 9 && gz == 9);
        ray_height = 0;
    } else {
        check(spell == 62 && effect_only && gx == 10 && gz == 9);
        ray_height = 9;
    }
    ++rays;
}

static void THIS step_ray(void *line, int *x, int *y, int *z, void *error) {
    check(line && error && ray_height && *y == 9 && *z == 9);
    if (*x == 9)
        *x = 10;
    else {
        check(*x == 10 && ray_height == 10);
        *z = 10;
    }
    ++steps;
}

static int THIS attenuate(void *scratch, int x, int y, int z, int nx, int ny, int nz, int power) {
    check(scratch && y == 9 && z == 9 && nx == 10 && ny == 9);
    check(x == 9 ? nz == 9 && power == 60 : x == 10 && nz == 10 && power == 50);
    return power - 10;
}

static unsigned char THIS caster_in_effect(void *receiver, void *actor, int x, int y, int z, unsigned radius) {
    check(receiver == task && actor == caster && x == 4 && y == 3 && z == 3 && radius == 4);
    return threaten;
}

static void THIS append_effect(void *vector, uint32_t *end, unsigned count, const uint32_t *value) {
    check(vector == task + 0x1c4 && end == (uint32_t *)get(task, 0x1cc) && count == 1);
    check(end == pending || end == pending + 1);
    *end = *value;
    put(task, 0x1cc, (uintptr_t)(end + 1));
}

static void THIS cleanup(void *descriptor) {
    check(get(descriptor, 0x35) == (uintptr_t)target);
    ++cleanups;
}

struct Feature { int id; double weight; };
static const struct Feature fire_target[] = {{-6,0.5},{-7,0.5},{-61,0.5},{64,0.5},{65,0.5},{60,1},{70,3}};
static const struct Feature fireball_target[] = {{-6,0.5},{-7,0.5},{64,0.5},{65,0.5},{60,1},{-66,1},{70,3}};
static const struct Feature fire_filtered[] = {{-1,0.5},{-2,0.5},{-6,0.5},{-7,0.5},{-61,0.5},
                                                {59,0.5},{60,0.5},{64,0.5},{65,0.5}};
static const struct Feature fireball_filtered[] = {{-1,0.5},{-2,0.5},{-6,0.5},{-7,0.5},{59,0.5},{60,0.5},{64,0.5},{65,0.5}};
static const struct Feature fire_fallback[] = {{-61,0.5},{59,0.5},{60,0.5},{64,0.5},{65,0.5}};

static float features(void *first, void *second, float *input, float *score, unsigned count, ...) {
    const struct Feature *want;
    check(*input == 4);
    if (second != prepared) {
        check(!effect_only && first == context && get(second, 0x35) == (uintptr_t)target &&
              count == 7 && *score == 0.5f);
        if (spell == 58)
            check(((unsigned char *)second)[0x25] == 1);
        want = spell == 58 ? fire_target : fireball_target;
    } else if (filtered_count) {
        check(first == filtered && count == (spell == 58 ? 9u : 8u));
        check(*score == (effect_only ? 0.5f : 0.75f));
        want = spell == 58 ? fire_filtered : fireball_filtered;
    } else {
        check(first == context && count == (spell == 58 ? 5u : 4u));
        check(*score == (effect_only ? 0.5f : 0.75f));
        want = fire_fallback + (spell == 62);
    }
    va_list args;
    va_start(args, count);
    for (unsigned i = 0; i < count; ++i)
        check(va_arg(args, double) == want[i].weight && va_arg(args, int) == want[i].id);
    va_end(args);
    *score += 0.25f;
    ++feature_calls;
    return *score;
}

static void FAST metric(int feature, int measurement, float weight, float *input, float *score) {
    check(feature == 129 && measurement == benefit && weight == (spell == 58 ? 4 : 5));
    check(*input == initial_input && *score == initial_score && rays == (unsigned)expected_rays);
    *input = 4;
    *score = 0.5f;
    ++metric_calls;
}

static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score,
                             unsigned count) {
    check(receiver == task && actor == caster && selected == spell && *input == 4 && count == 1);
    check(*score == (effect_only ? 0.75f : 1.0f));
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
    check(actor == caster && selected == spell && x == 14 && y == 3 && z == 2 && ax == 4 && ay == 3 && az == 3);
    ++allowed_calls;
    return !can_cast;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == spell && get(descriptor, 0x10) == 131 && get(descriptor, 0x14) == 94 &&
          get(descriptor, 0x18) == 53 && get(descriptor, 0x1c) == 1 && get(descriptor, 0x20) == UINT32_MAX);
    check(!restore_calls);
    ++cast_calls;
}

static void THIS restore(void *actor, unsigned command, int x, int y, int z, unsigned argument) {
    check(actor == caster && command == 2 && argument == 5 && x == 15 && y == 3 && z == 1 && cast_calls == 1);
    ++restore_calls;
}

struct Methods {
    unsigned spell, kind, range, cost;
    uint32_t prepare, candidate, save, lifetime, execute;
};

static void reset_visit(void) {
    next_calls = 0;
    rays = steps = 0;
}

static void verify(const struct Methods *m, uintptr_t vtable) {
    spell = m->spell;
    kind = m->kind;
    check(get((void *)vtable, 0) == m->prepare && get((void *)vtable, 8) == m->candidate &&
          get((void *)vtable, 12) == m->save && get((void *)vtable, 16) == m->lifetime &&
          get((void *)vtable, 20) == m->execute);
    memset(task, 0, sizeof(task));
    put(task, 4, kind);
    put(task, 0x1c8, (uintptr_t)pending);
    put(task, 0x1cc, (uintptr_t)pending);
    put(caster, 8, 15);
    put(caster, 0x5fc, 0);
    put(caster, 0xe8, 0);
    put(victim_profile, 0, 5);
    put(victim, 0xe4, 80);
    put(victim, 0x104, 0);
    put(ally, 0xe4, 20);
    reset_visit();
    context_calls = stand_calls = area_calls = feature_calls = finals = 0;
    metric_calls = cleanups = effects = 0;
    filtered_count = 1;
    benefit = spell == 58 ? 50 : 40;
    expected_rays = 1;
    include_ally = effect_only = threaten = 0;
    initial_score = initial_input = 0;
    put(effect_head, 0, (uintptr_t)effect_head);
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
    check(!candidate(task, &score, budget, 10) && next_calls == 1 && stand_calls == 1 && budget[2] == 5);
    check(get(task, 0x15a) == (uintptr_t)target && get(task, 0x1ab) == 48);
    remaining = 1;
    check(candidate(task, &score, budget, 10) && next_calls == 1 && stand_calls == 2 &&
          budget[2] == 5 && feature_calls == 2 && finals == 1 && effects == 1 && cleanups == 1);
    ((Save)m->save)(task);
    const unsigned saved = 0x182;
    check(get(task, saved) == 4 && get(task, saved + 4) == 3 && get(task, saved + 8) == 3);
    check(get(task, saved + 12) == 14 && get(task, saved + 16) == 3 && get(task, saved + 20) == 2 &&
          get(task, saved + 24) == 8);
    check(!candidate(task, &score, budget, 10) && next_calls == 2 && budget[2] == 5);

    reset_visit();
    area_count = 0;
    prepare(task, source, 0, 8);
    check(!candidate(task, &score, budget, 10) && budget[2] == 5 && finals == 1 &&
          task[0x8f] && get(task, 0x1ab) == 50);
    area_count = 1;
    if (spell == 58) {
        reset_visit();
        put(target, 8, 2);
        prepare(task, source, 0, 8);
        check(!candidate(task, &score, budget, 10) && area_calls == 2 && effects == 1);
        put(target, 8, 5);
        reset_visit();
        threaten = 1;
        prepare(task, source, 0, 8);
        check(!candidate(task, &score, budget, 10) && area_calls == 2 && effects == 1);
        threaten = 0;
        reset_visit();
        put(target, 0x744, 1);
        prepare(task, source, 0, 8);
        check(!candidate(task, &score, budget, 10) && effects == 1);
        put(target, 0x744, 0);
        reset_visit();
        put(victim_profile, 0, 24);
        put(caster, 0xe8, 512);
        prepare(task, source, 0, 8);
        check(candidate(task, &score, budget, 10) && score == 1 && metric_calls == 1 && finals == 1);

        reset_visit();
        filtered_count = 0;
        put(victim, 0x104, 1);
        put(caster, 0xe8, 511);
        benefit = 45;
        initial_input = 1;
        initial_score = 0.2f;
        prepare(task, source, 0, 8);
        check(candidate(task, &score, budget, 10) && metric_calls == 2 && finals == 2 && cleanups == 2);
    } else {
        reset_visit();
        include_ally = 1;
        expected_rays = 2;
        put(victim, 0xe4, 30);
        benefit = 20;
        prepare(task, source, 0, 8);
        check(candidate(task, &score, budget, 10) && rays == 2 && steps == 2 && metric_calls == 2);
        expected_rays = 1;
        include_ally = 0;
        reset_visit();
        available_count = area_count = 0;
        filtered_count = 0;
        effect_only = 1;
        put(effect_head, 0, (uintptr_t)effect_nodes[0]);
        put(effect_nodes[0], 0, (uintptr_t)effect_nodes[1]);
        put(effect_nodes[1], 0, (uintptr_t)effect_head);
        put(effect_nodes[0], 8, (uintptr_t)effect);
        put(effect_nodes[1], 8, (uintptr_t)ignored_effect);
        benefit = 75;
        prepare(task, source, 0, 8);
        check(task[0x149] && get(task, 0x1cc) == (uintptr_t)(pending + 2));
        remaining = 0;
        check(!candidate(task, &score, budget, 10) && get(task, 0x1cc) == (uintptr_t)(pending + 1) && !next_calls);
        remaining = 1;
        check(candidate(task, &score, budget, 10) && score == 0.75f && get(task, 0x1cc) == (uintptr_t)pending &&
              !next_calls && metric_calls == 3 && finals == 3 && cleanups == 2);
        check(!candidate(task, &score, budget, 10) && next_calls == 1);
    }

    const unsigned issued = 0x1c3;
    task[issued] = 1;
    check(((Lifetime)m->lifetime)(task, 0) == 76 && !task[issued] && moved == 1);
    put(task, 0x14e, 20);
    check(((Lifetime)m->lifetime)(task, 0) == 80 && moved == 2);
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
    const uint32_t data[] = {0x5c0000, 0x640000, 0x650000, 0x680000, 0x6a0000, 0x6b0000, 0x6c0000};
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
    stub(0x414cc0, caster_in_effect);
    stub(0x4625d0, append_effect);
    stub(0x461550, reset_scratch);
    stub(0x4df200, reset_scratch);
    stub(0x49f610, begin_effect);
    stub(0x4df6e0, begin_ray);
    stub(0x4df500, step_ray);
    stub(0x49f7e0, attenuate);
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
    global(0x6bb73b, 0);
    global(0x6bb743, 100);
    global(0x6bc263, 60);
    global(0x6bc267, 20);
    global(0x6a6529, 50);
    global(0x6a652d, 40);
    global(0x6c5c80, 1);
    global(0x6898e4, (uintptr_t)effect_head);
    put(effect, 4, 1);
    put(effect, 8, 5);
    put(effect, 0xc, 3);
    put(effect, 0x10, 6);
    put(effect, 0x4c, 69);
    put(ignored_effect, 4, 1);
    put(ignored_effect, 0x4c, 75);
    for (unsigned z = 0; z < 4; ++z)
        global(0x6cb8c2 + 4 * z, z * 16 * 16);
    for (unsigned y = 0; y < 16; ++y)
        global(0x6cb942 + 4 * y, y * 16);
    for (unsigned z = 0; z < 4; ++z)
        for (unsigned y = 0; y < 16; ++y)
            for (unsigned x = 0; x < 16; ++x)
                put(tiles[z][y][x], 4, 0xffff);
    tiles[2][3][4][11] = 0x40;
    put(terrain, 0xb8, 3);
    put(terrain, 0xbc, (uint32_t)-2);
    put(terrain, 0xc0, 5);
    put(terrain, 0xc4, 1);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0, 1);
    put(caster, 0xc, 3);
    put(caster, 0x10, 2);
    put(caster, 0x174, 2);
    put(caster, 0x678, (uintptr_t)context);
    put(caster, 0x80d, 1);
    put(target, 8, 5);
    put(target, 0xc, 3);
    put(target, 0x10, 3);
    put(victim, 8, 5);
    put(victim, 0xc, 3);
    put(victim, 0x10, 3);
    put(victim, 0xac, (uintptr_t)victim_profile);
    put(victim_profile, 0xc, 2);
    put(ally, 8, 4);
    put(ally, 0xc, 3);
    put(ally, 0x10, 3);
    put(ally, 0xac, (uintptr_t)ally_profile);
    const struct Methods fire = {58, 29, 0x6bb5c2, 0x6bb5ca, 0x4583b0, 0x458610, 0x4592a0, 0x4592c0, 0x4593b0};
    const struct Methods super = {62, 31, 0x6bc106, 0x6bc10e, 0x4595f0, 0x4597e0, 0x45a670, 0x45a690, 0x45a780};
    verify(&fire, 0x5c5774);
    verify(&super, 0x5c5790);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign fire-spells: %u checks\n", checks);
    return 0;
}
