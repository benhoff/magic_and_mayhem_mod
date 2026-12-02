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

static unsigned char task[0x1c0], source[0x8d], caster[0xe4b], rejected[0xe4b], target[0xe4b];
static unsigned char wizard_profile[4], other_profile[4], tiles[4][16][16][12], terrain[0x164];
static unsigned char observed[8], near_allies[8], opponents[8], allies[8], context[8], result[32];
static uint32_t budget[3], order[5] = {2, (uint32_t)-1, 19, 1, 5};
static unsigned spell, kind, next_calls, ally_preparations, area_calls, stand_calls, feature_calls, finals;
static unsigned wait_calls, mana_calls, cast_calls, allowed_calls, restore_calls, moved;
static int wait, available_count, remaining, area_count, ally_count, can_cast, stand_available;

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

static unsigned field(unsigned offset) {
    return offset + (spell == 76 ? 4 : 0);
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
    check(list == allies && spell == 77);
    return ally_count;
}

static unsigned THIS begin(void *list) {
    check(list == observed);
    return 9;
}

static void *THIS next(void *list, unsigned cursor) {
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
    check(receiver == task && owner == 2 && x == 15 && y == 3 && z == 2 && radius == 8);
    return observed;
}

static void *THIS observe_allies(void *receiver, unsigned owner, int x, int y, int z, unsigned radius) {
    check(spell == 76 && receiver == task && owner == 2 && x == 15 && y == 3 && z == 2 && radius == 6);
    ++ally_preparations;
    return near_allies;
}

static int THIS column(void *receiver, int x, int y, int z) {
    check(spell == 77 && receiver == (void *)0x6a49c0 && z == 4);
    check((x == 9 && y == 9) || (x == 2 && y == 3));
    return x == 9;
}

static unsigned char THIS find_stand(void *receiver, void *actor, unsigned selected,
                        int x, int y, int z, int ax, int ay, int az,
                        uint32_t *visit, void *grant) {
    check(receiver == task && actor == caster && selected == spell && visit == budget);
    check(grant == task + field(0x1a3) && x == 15 && y == 3 && z == 2 && ax == 1 && ay == 3 && az == 3);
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

static void *THIS affected_opponents(void *receiver, unsigned owner, int x, int y, int z, unsigned range) {
    check(receiver == task && owner == 2 && x == 1 && y == 3 && z == 3 && range == (spell == 77 ? 7u : 9u));
    ++area_calls;
    return opponents;
}

static void *THIS affected_allies(void *receiver, unsigned owner, int x, int y, int z, unsigned range) {
    check(spell == 77 && receiver == task && owner == 2 && x == 1 && y == 3 && z == 3 && range == 7);
    return allies;
}

struct Feature { int id; double weight; };
static const struct Feature mist_local[] = {
    {-1,8},{-2,2},{-4,2},{-5,1},{-12,6},{13,5},{59,7},{60,2},{62,2},{63,1},{70,5},{-71,4}
};
static const struct Feature mist_context[] = {{59,7},{60,2},{62,2},{63,1},{70,5},{-71,5}};
static const struct Feature terror_nearby[] = {{59,7},{60,2},{64,2},{65,1},{70,5},{-85,5},{-1,5},{-6,2},{-7,1}};

static float features(void *first, void *second, float *input, float *score, unsigned count, ...) {
    check(first == (spell == 76 ? near_allies : (ally_count ? allies : context)) && second == opponents);
    check(*input == 0 && *score == 0 && count == (spell == 76 ? 9u : (ally_count ? 12u : 6u)));
    const struct Feature *want = spell == 76 ? terror_nearby : (ally_count ? mist_local : mist_context);
    va_list args;
    va_start(args, count);
    for (unsigned i = 0; i < count; ++i)
        check(va_arg(args, double) == want[i].weight && va_arg(args, int) == want[i].id);
    va_end(args);
    *input = 4;
    *score = 0.25f;
    ++feature_calls;
    return *score;
}

static void FAST metric(int feature, int measurement, float weight, float *input, float *score) {
    check(spell == 76 && feature == -128 && measurement == 9 && weight == 2 && *input == 4 && *score == 0.25f);
    *score += 0.25f;
}

static int THIS pressure(void *actor) {
    check(actor == caster && spell == 76);
    return 0;
}

static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score,
                             unsigned count) {
    check(receiver == task && actor == caster && selected == spell && *input == 4 && count == 1);
    check(*score == (spell == 77 ? 0.25f : 0.6f));
    ++finals;
}

static const uint32_t *THIS snapshot_order(void *actor, void *scratch) {
    check(actor == caster && scratch);
    return order;
}

static void THIS move(void *actor, int x, int y, int z, int a, int b, int c) {
    check(actor == caster && x == 14 && y == 3 && z == 2 && !a && !b && !c && !task[field(0x1bb)]);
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

static void verify(const struct Methods *m) {
    spell = m->spell;
    kind = m->kind;
    memset(task, 0, sizeof(task));
    put(task, 4, kind);
    put(caster, 8, 15);
    put(caster, 0x5fc, 0);
    next_calls = ally_preparations = stand_calls = area_calls = feature_calls = finals = 0;
    wait_calls = mana_calls = cast_calls = allowed_calls = restore_calls = moved = 0;
    stand_available = area_count = ally_count = 1;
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
    check(!task[0x149] && !ally_preparations);
    available_count = 2;
    prepare(task, source, 0, 8);
    check(task[0x149] && get(task, 0x14a) == (uintptr_t)caster && get(task, 0x16) == 10 &&
          get(task, 0x156) == 9 && ally_preparations == (spell == 76));

    budget[0] = 10;
    budget[1] = 0;
    budget[2] = 5;
    float score = 13;
    remaining = 0;
    check(!candidate(task, &score, budget, 11) && next_calls == 1 && !stand_calls && score == 13);
    check(!candidate(task, &score, budget, 10) && next_calls == 2 && stand_calls == 1 && budget[2] == 5);
    check(get(task, 0x15a) == (uintptr_t)target && get(task, field(0x1a3)) == 48);
    remaining = 1;
    check(candidate(task, &score, budget, 10) && next_calls == 2 && stand_calls == 2 &&
          budget[2] == 4 && feature_calls == 1 && finals == 1);
    ((Save)m->save)(task);
    const unsigned saved = field(0x17a);
    check(get(task, saved) == 1 && get(task, saved + 4) == 3 && get(task, saved + 8) == 3);
    check(get(task, saved + 12) == 14 && get(task, saved + 16) == 3 && get(task, saved + 20) == 2 &&
          get(task, saved + 24) == 8);
    check(!candidate(task, &score, budget, 10) && next_calls == 3 && budget[2] == 4);
    next_calls = 0;
    area_count = 0;
    prepare(task, source, 0, 8);
    check(!candidate(task, &score, budget, 10) && budget[2] == 3 && finals == 1 &&
          task[0x8f] && get(task, field(0x1a3)) == 50);
    next_calls = 0;
    area_count = 1;
    stand_available = 0;
    prepare(task, source, 0, 8);
    check(!candidate(task, &score, budget, 10) && budget[2] == 3 && finals == 1 &&
          task[0x8f] && get(task, field(0x1a3)) == 50);
    if (spell == 77) {
        next_calls = 0;
        ally_count = 0;
        stand_available = 1;
        prepare(task, source, 0, 8);
        check(candidate(task, &score, budget, 10) && budget[2] == 2 && finals == 2);
    }
    const unsigned issued = field(0x1bb);
    task[issued] = 1;
    check(((Lifetime)m->lifetime)(task, 0) == 46 && !task[issued] && moved == 1);
    put(task, 0x14e, 20);
    check(((Lifetime)m->lifetime)(task, 0) == 50 && moved == 2);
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
    const uint32_t code[] = {0x400000, 0x410000, 0x440000, 0x450000, 0x460000,
                             0x4e0000, 0x500000, 0x510000, 0x520000, 0x530000, 0x570000, 0x590000};
    const uint32_t data[] = {0x5c0000, 0x650000, 0x6b0000, 0x6c0000};
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i)
        check(mmap((void *)code[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)code[i]);
    for (unsigned i = 0; i < sizeof(data) / sizeof(data[0]); ++i)
        check(mmap((void *)data[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)data[i]);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        memcpy((void *)bodies[i].address, bodies[i].bytes, bodies[i].size);
    returning(0x40e250, 28);
    stub(0x40a950, available);
    stub(0x40ff50, observe);
    stub(0x411ab0, observe_allies);
    stub(0x4078a0, count);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x40eff0, deadline);
    stub(0x534490, column);
    stub(0x40b280, find_stand);
    stub(0x407600, budget_remaining);
    stub(0x59bee0, truncate_travel);
    stub(0x410860, affected_opponents);
    stub(0x410bc0, affected_opponents);
    stub(0x4121c0, affected_allies);
    stub(0x40eba0, features);
    stub(0x40ea00, metric);
    stub(0x51e470, pressure);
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
    global(0x6beca2, 39);
    global(0x6be9d5, 9);
    for (unsigned z = 0; z < 4; ++z)
        global(0x6cb8c2 + 4 * z, z * 16 * 16);
    for (unsigned y = 0; y < 16; ++y)
        global(0x6cb942 + 4 * y, y * 16);
    for (unsigned z = 0; z < 4; ++z)
        for (unsigned y = 0; y < 16; ++y)
            for (unsigned x = 0; x < 16; ++x)
                put(tiles[z][y][x], 4, 0xffff);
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
    put(rejected, 0xac, (uintptr_t)wizard_profile);
    put(target, 8, 2);
    put(target, 0xc, 3);
    put(target, 0x10, 3);
    put(target, 0xac, (uintptr_t)other_profile);
    put(wizard_profile, 0, 25);
    put(other_profile, 0, 5);
    const struct Methods mist = {77, 42, 0x6beb45, 0x6beb4d, 0x454250, 0x454350, 0x454970, 0x454990, 0x454a80};
    const struct Methods terror = {76, 41, 0x6be874, 0x6be87c, 0x454cc0, 0x454e10, 0x455440, 0x455460, 0x455550};
    verify(&mist);
    verify(&terror);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign area: %u checks\n", checks);
    return 0;
}
