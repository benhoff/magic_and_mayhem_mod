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

static unsigned char task[0x1e0], source[0x8d], owners[4*0x30], caster[0xe4b];
static unsigned char observer[7][0x19], tiles[5][16][16][12], terrain[0x164], feet[32];
static unsigned char regional[8], owned[8], enemies[8], friends[8], context[8], effects[6][0x216];
static uint32_t effect_list[5][3], budget[3], order[5] = {2, (uint32_t)-1, 19, 1, 5};
static unsigned spell, kind, reads, regional_cursor, owned_cursor, prep_lists, context_order, placements;
static unsigned searches, area_calls, features_seen, finals, metrics, ally_calls;
static unsigned wait_calls, mana_calls, cast_calls, allowed_calls, restore_calls, moved;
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

static unsigned grant_field(void) {
    return spell == 91 ? 0x1b3 : 0x1ab;
}

static unsigned issued(void) {
    return spell == 91 ? 0x1cb : 0x1c3;
}

static unsigned char FAST available(void *a, void *b, unsigned selected, void *out) {
    check(a == source && b == source && selected == spell && out == task + 0x14e);
    put(out, 0, wait);
    return 1;
}

static int THIS count(void *list) {
    if (list == regional || list == owned)
        return observation_count;
    check(list == enemies || list == friends);
    return !(x == 5 && y == 5) && (spell == 92 || list == friends) ? 3 : 0;
}

static unsigned THIS begin(void *list) {
    if (list == regional)
        return 17;
    check(spell == 91 && list == owned);
    return 18;
}

static void *THIS next_observation(void *list, unsigned cursor) {
    ++reads;
    if (list == regional) {
        check(cursor == 17);
        if (spell == 91) {
            static const unsigned indices[] = {0,1,3,4};
            return regional_cursor < 4 ? observer[indices[regional_cursor++]] : 0;
        }
        return regional_cursor < 7 ? observer[regional_cursor++] : 0;
    }
    check(list == owned && cursor == 18);
    return owned_cursor < 7 ? observer[owned_cursor++] : 0;
}

static int THIS deadline(void *receiver, int tick, unsigned id, void *task_source) {
    check(receiver == task && tick == 8 && id == kind && task_source == source);
    return 10;
}

static void *THIS build_regions(void *receiver, void *row, int tick, int mode) {
    check(receiver == task && row == owners + 0x60 && tick == 8 && !mode);
    return regional;
}

static void *THIS build_owned(void *receiver, unsigned owner) {
    check(spell == 91 && receiver == task && owner == 2);
    ++prep_lists;
    return owned;
}

static void *THIS prepare_context(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2 && context_order++ == (spell == 91));
    return context;
}

static void *THIS prepare_allied_context(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2 && context_order++ == (spell == 92));
    return friends;
}

static void THIS start_site(void *map, unsigned slot, int *x, int *y, int *z) {
    check(map == (void *)0x6c5490 && slot == 0 && spell == 92);
    *x = 1;
    *y = 3;
    *z = 3;
}

static int THIS placement(void *receiver, void *actor, int *px, int *py, int *pz, int *height,
                          unsigned selected) {
    check(receiver == task && actor == caster && selected == spell && *pz == 3 && *height == 3);
    x = *px;
    y = *py;
    z = *pz;
    check((x == 4 && y == 3) || (x == 5 && y >= 3 && y <= 5));
    ++placements;
    *height = 4;
    return y != 4;
}

static unsigned char THIS find_stand(void *receiver, void *actor, unsigned selected,
                        int cx, int cy, int cz, int ax, int ay, int az,
                        uint32_t *visit, void *grant) {
    check(receiver == task && actor == caster && selected == spell && visit == budget);
    check(grant == task + grant_field());
    check(cx == 15 && cy == 3 && cz == 2 && ax == x && ay == y && az == z);
    const unsigned old = get(grant, 0);
    check(searches == 1 ? old == 48 && !task[0x8f] : old == 50 && task[0x8f]);
    task[0x8f] = 0;
    put(grant, 0, old - 2);
    ++searches;
    put(task, 0xd8, (uintptr_t)feet);
    put(task, 0xdc, (uintptr_t)feet + sizeof(feet));
    put(feet, 0, (uintptr_t)tiles[2][3][14]);
    put(feet, 0x14, 0x41000000);
    return 1;
}

static int THIS budget_remaining(void *copy) {
    check(get(copy, 0) == budget[0] && get(copy, 4) == budget[1] && get(copy, 8) == budget[2]);
    return remaining;
}

__attribute__((naked)) static void truncate_travel(void) {
    __asm__ volatile("subl $4, %esp\n\tfisttpl (%esp)\n\tpopl %eax\n\tret");
}

static void *THIS affected_enemies(void *receiver, unsigned owner, int ax, int ay, int az,
                                   unsigned radius) {
    check(receiver == task && owner == 2 && ax == x && ay == y && az == 3 && radius == 1);
    ++area_calls;
    return enemies;
}

static void *THIS affected_friends(void *receiver, unsigned owner, int ax, int ay, int az,
                                   unsigned radius) {
    check(receiver == task && owner == 2 && ax == x && ay == y && az == 3 && radius == 1);
    ++ally_calls;
    return friends;
}

static int THIS pressured(void *actor) {
    check(actor == caster);
    return 1;
}

struct Feature { int id; double weight; };
static const struct Feature fear_region[] = {{1,1},{-6,1},{7,2},{12,10},{59,2},{64,1},{65,1},{85,3},{70,9}};
static const struct Feature fear_owned[] = {{1,1},{-6,1},{7,1},{12,10},{59,1},{64,1},{-65,2},{85,3},{70,9}};
static const struct Feature lorelei[] = {{-1,3},{-6,1},{7,2},{12,5},{59,4},{64,1},{65,1},{71,3},{70,8}};

static int near(float actual, float expected) {
    return actual > expected - 0.000001f && actual < expected + 0.000001f;
}

static float features(void *first, void *second, float *input, float *score, unsigned count, ...) {
    check(first == friends && second == enemies && *input == 0 && *score == 0 && count == 9);
    const struct Feature *want = spell == 92 ? lorelei : x == 4 ? fear_region : fear_owned;
    va_list args;
    va_start(args, count);
    for (unsigned i = 0; i < count; ++i)
        check(va_arg(args, double) == want[i].weight && va_arg(args, int) == want[i].id);
    va_end(args);
    *input = 4;
    *score = 0.25f;
    ++features_seen;
    return *score;
}

static void FAST metric(int feature, int measurement, float weight, float *input, float *score) {
    check(*input == 4);
    check(feature == 125 && measurement == 5 && weight == 0.4f);
    check(near(*score, spell == 91 ? 0.25f : 0.60f));
    *score += 0.125f;
    ++metrics;
}

static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score,
                             unsigned count) {
    check(receiver == task && actor == caster && selected == spell && *input == 4 && count == 1);
    check(near(*score, spell == 91 ? 0.475f : 0.725f) && budget[2] == 5);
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
    check(actor == caster && selected == spell && x == 14 && y == 3 && z == 2 && ax == 4 && ay == 3 && az == 3);
    ++allowed_calls;
    return !can_cast;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == spell && get(descriptor, 0x10) == 131 && get(descriptor, 0x14) == 94 &&
          get(descriptor, 0x18) == 53 && get(descriptor, 0x1c) == 1 && get(descriptor, 0x20) == UINT32_MAX);
    check(!restore_calls && !task[issued()]);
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

static void record_effect(unsigned index, unsigned type, unsigned px, unsigned allied) {
    put(effects[index], 8, px);
    put(effects[index], 0xc, 3);
    put(effects[index], 0x10, 3);
    put(effects[index], 0x4c, type);
    put(effects[index], 0x212, allied ? 0 : 1);
    effect_list[index + 1][0] = (uintptr_t)effect_list[index + 2];
    effect_list[index + 1][2] = (uintptr_t)effects[index];
}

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
    reads = regional_cursor = prep_lists = context_order = placements = searches = area_calls = features_seen = finals = metrics = ally_calls = 0;
    owned_cursor = 5;
    wait_calls = mana_calls = cast_calls = allowed_calls = restore_calls = moved = 0;
    put(observer[3], 0xd, spell == 91 ? 4 : 3);
    record_effect(0, spell, 0, 0);
    put(effects[0], 0xc, 14);
    record_effect(1, 70, 4, 1);
    record_effect(2, 70, 4, 0);
    put(effects[2], 0xc, 8);
    put(effects[3], 8, 4);
    put(effects[3], 0xc, 3);
    put(effects[3], 0x10, 3);
    put(effects[3], 0x4c, 65);
    effect_list[4][2] = (uintptr_t)effects[3];
    effect_list[4][0] = (uintptr_t)effect_list[0];
    global(0x6c5c84, 1);
    global(0x6c5828, 59);
    global(0x6c5648, 2);
    global(0x6bd61e, 1);
    put(caster, 0x56c, 3);
    put(caster, 0x570, 1);
    put(caster, 0x574, 57);
    put(caster, 0x578, 58);
    Prepare prepare = (Prepare)m->prepare;
    Candidate candidate = (Candidate)m->candidate;
    wait = 7;
    put(source, 0x39, 1);
    prepare(task, source, owners, 8);
    check(!task[0x149]);
    put(source, 0x39, 0);
    wait = INT32_MAX;
    prepare(task, source, owners, 8);
    check(!task[0x149] && !prep_lists);
    wait = 7;
    observation_count = 0;
    prepare(task, source, owners, 8);
    check(!task[0x149] && prep_lists == (spell == 91));
    observation_count = 1;
    prepare(task, source, owners, 8);
    check(task[0x149] && prep_lists == (spell == 91 ? 2 : 0) && get(task, 0x16) == 10 && get(task, 0x14e) == 7 && context_order == 2 &&
          get(task, 0x15a) == (uintptr_t)context && get(task, 0x15e) == (uintptr_t)friends);

    check(get(task, 0x162) == (spell == 91 ? (uintptr_t)owned : 1));

    budget[0] = 10;
    budget[1] = 0;
    budget[2] = 5;
    float score = 13;
    remaining = 0;
    check(!candidate(task, &score, budget, 11) && reads == 1 && !placements && score == 13);
    check(!candidate(task, &score, budget, 10) && reads == (spell == 91 ? 3 : 4) && searches == 1 && !area_calls);
    check(!task[0x8f] && get(task, grant_field()) == 48);
    remaining = 1;
    check(candidate(task, &score, budget, 10) && finals == 1 && searches == 2);
    check(reads == 4);
    ((Save)m->save)(task);
    const unsigned saved = spell == 91 ? 0x186 : 0x182;
    check(get(task, saved) == 4 && get(task, saved + 4) == 3 && get(task, saved + 8) == 3);
    check(get(task, saved + 12) == 14 && get(task, saved + 16) == 3 && get(task, saved + 20) == 2 &&
          get(task, saved + 24) == 8);
    check(candidate(task, &score, budget, 10) && x == 5 && y == 3 && finals == 2 && placements == 5 && searches == 4);
    check(!candidate(task, &score, budget, 10) && budget[2] == 5 && get(task, saved) == 4 && area_calls == 3);
    check(features_seen == 2 && metrics == 2 && ally_calls == (spell == 91 ? 3 : 2));
    task[issued()] = 1;
    check(((Lifetime)m->lifetime)(task, 0) == 66 && !task[issued()] && moved == 1);
    put(task, 0x14e, 20);
    check(((Lifetime)m->lifetime)(task, 0) == 70 && moved == 2);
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
    check(execute(task, 0, 0, 0) && task[issued()] && allowed_calls == 2 && cast_calls == 1 && restore_calls == 1);
    check(execute(task, 0, 0, 0) && wait_calls == 6 && cast_calls == 1 && restore_calls == 1);
}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x440000, 0x450000, 0x460000, 0x4f0000,
                             0x500000, 0x510000, 0x520000, 0x570000, 0x590000};
    const uint32_t data[] = {0x5c0000, 0x5f0000, 0x640000, 0x650000, 0x680000, 0x6b0000, 0x6c0000};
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
    stub(0x413940, build_owned);
    stub(0x40fb30, prepare_context);
    stub(0x40f910, prepare_allied_context);
    stub(0x4f3840, start_site);
    stub(0x4078a0, count);
    stub(0x407920, begin);
    stub(0x407990, next_observation);
    stub(0x40eff0, deadline);
    stub(0x412fc0, placement);
    stub(0x40b280, find_stand);
    stub(0x407600, budget_remaining);
    stub(0x59bee0, truncate_travel);
    stub(0x40ff50, affected_enemies);
    stub(0x411ab0, affected_friends);
    stub(0x51e470, pressured);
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
    global(0x6c549c, 5);
    global(0x6c54a0, 16 * 16);
    global(0x6c54dc, (uintptr_t)tiles);
    global(0x65660c, (uintptr_t)terrain);
    global(0x5f8454, 0x41000000);
    global(0x6898e4, (uintptr_t)effect_list[0]);
    effect_list[0][0] = (uintptr_t)effect_list[1];
    *(unsigned char *)0x643a9a = 1;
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

    static const unsigned cells[7][3] = {{7,10,3},{0,12,3},{4,8,3},{0,3,3},{5,4,3},{5,5,3},{5,3,3}};
    for (unsigned i = 0; i < 7; ++i)
        for (unsigned axis = 0; axis < 3; ++axis)
            put(observer[i], 0xd + 4 * axis, cells[i][axis]);
    const struct Methods fear = {91,55,0x6c12b3,0x6c1414,0x6c12bb,0x5c588c,
                                 0x45fe10,0x45ff50,0x4605d0,0x4605f0,0x4606e0};
    const struct Methods entrancement = {92,56,0x6c1584,0x6c16e5,0x6c158c,0x5c58a8,
                                         0x460920,0x460ad0,0x4615a0,0x4615c0,0x4616b0};
    verify(&fear);
    verify(&entrancement);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign totem-lorelei: %u checks\n", checks);
    return 0;
}
