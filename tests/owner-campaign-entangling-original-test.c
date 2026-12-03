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

static unsigned char task[0x1c4], source[0x8d], caster[0xe4b], actors[3][0xe4b];
static unsigned char tiles[4][16][16][12], terrain[0x164], memory[8][0x30];
static unsigned char groups[8], group[32], context[8], opponents[8], safe_allies[8], result[64], path[64];
static unsigned char effect[0x22e];
static uint32_t budget[3] = {10,0,1}, order[5] = {2,UINT32_MAX,19,1,5};
static uint32_t queue_entry[5], start_record[9], neighbor_record[9], end_record[9], neighbor[9];
static int wait, prepared_count, blocked_effect, effect_filter, effect_index, unsafe, actor_yield, can_cast;
static int closeness, motion_expected, budget_expected;
static unsigned spell, kind, group_calls, actor_cursor, expansions, aim_calls, ground_stands, actor_stands;
static unsigned feature_calls, finals, moved, wait_calls, mana_calls, allowed_calls, casts, restores;
static const unsigned char *stand_tile;

static void put(void *base, unsigned offset, uint32_t value) {
    memcpy((char *)base + offset, &value, sizeof(value));
}

static uint32_t get(const void *base, unsigned offset) {
    uint32_t value;
    memcpy(&value, (const char *)base + offset, sizeof(value));
    return value;
}

static void global(uint32_t address, uint32_t value) { put((void *)address, 0, value); }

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

static void *THIS build_groups(void *receiver, void *record, int tick, unsigned mode) {
    check(receiver == task && record == memory[2] && tick == 8 && mode == 0);
    return groups;
}

static int THIS count(void *list) {
    if (list == groups)
        return prepared_count;
    check(list == context || list == safe_allies);
    return list == context ? unsafe : 0;
}

static unsigned THIS begin(void *list) {
    if (list == groups)
        return 9;
    check(list == group);
    actor_cursor = 0;
    return 10;
}

static void *THIS next_group(void *list, unsigned cursor) {
    check(list == groups && cursor == 9);
    return group_calls++ ? 0 : group;
}

static void *THIS next_actor(void *list, unsigned cursor) {
    check(list == group && cursor == 10);
    return actor_cursor < 2 ? actors[actor_cursor++] : 0;
}

static void *THIS opponent_context(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2);
    return opponents;
}

static int THIS deadline(void *receiver, int tick, unsigned id, void *task_source) {
    check(receiver == task && tick == 8 && id == kind && task_source == source);
    return 10;
}

static int THIS budget_remaining(void *copy) {
    check(get(copy, 0) == budget[0] && get(copy, 4) == budget[1] && get(copy, 8) == budget[2]);
    return get(copy, 8);
}

static uint32_t *THIS queue_front(void *receiver, uint32_t *out) {
    check(receiver == task + 0xa4 || receiver == task + 0xb4);
    *out = (uintptr_t)queue_entry;
    return out;
}

static void *THIS erase(void *receiver, void *out, uint32_t low, uint32_t high) {
    check((receiver == task + 0xa4 || receiver == task + 0xb4) &&
          low == (uintptr_t)queue_entry && high == get(receiver, 4));
    put(task, 0xb0, 0);
    start_record[0] = neighbor_record[0] = end_record[0] = INT32_MAX;
    return out;
}

static void *THIS push_queue(void *receiver, void *out, const uint32_t *key) {
    check(receiver == task + 0xa4);
    check((key[0] == 0 && key[1] == (uintptr_t)tiles[2][3][6]) ||
          (key[0] == 9 && key[1] == (uintptr_t)tiles[2][3][5]));
    queue_entry[3] = key[0];
    queue_entry[4] = key[1];
    put(task, 0xb0, 1);
    return out;
}

static uint32_t *THIS lookup(void *receiver, const uint32_t *node) {
    check(receiver == task + 0xb4);
    if (*node == (uintptr_t)tiles[2][3][6])
        return start_record;
    if (*node == (uintptr_t)tiles[2][3][5])
        return neighbor_record;
    check(*node == (uintptr_t)tiles[2][3][1]);
    return end_record;
}

static void THIS empty_range(void *receiver, void *first, void *last) {
    check(receiver == task + 0xc4 && first == (void *)get(task, 0xc8) && last == (void *)get(task, 0xcc));
    put(task, 0xc8, (uintptr_t)neighbor);
    put(task, 0xcc, (uintptr_t)neighbor);
}

static void THIS expand(unsigned node, void *receiver, const void *description, const void *movement, int *units) {
    check(receiver == task + 0xc4 && description && *units > 0 && (int)budget[2] == budget_expected);
    if (node == (uintptr_t)tiles[2][3][6]) {
        check(movement == start_record + 2);
        neighbor[0] = 10;
        neighbor[1] = (uintptr_t)tiles[2][3][5];
        neighbor[2] = 4;
        put(task, 0xcc, (uintptr_t)(neighbor + 9));
    } else {
        check(node == (uintptr_t)tiles[2][3][5] && movement == neighbor_record + 2 && neighbor_record[2] == 4);
    }
    --*units;
    ++expansions;
}

static void *THIS pop_queue(void *receiver, void *out, uint32_t position) {
    check(receiver == task + 0xa4 && position == (uintptr_t)queue_entry);
    put(task, 0xb0, 0);
    return out;
}

static int THIS heuristic(void *a, void *b) {
    check((a == tiles[2][3][6] || a == tiles[2][3][5]) && b == tiles[2][3][1]);
    return a == tiles[2][3][6] ? 5 : 4;
}

static void THIS append_path(void *receiver, void *end, const void *entry) {
    check(receiver == task + 0xd4 && end == (void *)get(task, 0xdc));
    const uintptr_t offset = (uintptr_t)end - get(task, 0xd8);
    const uint32_t node = get(entry, 0);
    check(offset == 0 ? node == (uintptr_t)tiles[2][3][5] || node == (uintptr_t)tiles[2][3][6]
                      : offset == 32 && node == (uintptr_t)tiles[2][3][6]);
    memcpy(end, entry, 32);
    put(task, 0xdc, (uintptr_t)end + 32);
}

struct RouteDescription { unsigned char bytes[84]; };
static unsigned char THIS choose_aim(void *receiver, struct RouteDescription description,
                                     int half_radius, int *x, int *y, int *z, int *distance) {
    check(receiver == task && half_radius == 1 && get(description.bytes, 4) == (uintptr_t)actors[1]);
    check(get(task, 0xe4) == get(task, 0xd8) + 64 &&
          get((void *)get(task, 0xd8), 0) == (uintptr_t)tiles[2][3][5] &&
          get((void *)get(task, 0xd8), 32) == (uintptr_t)tiles[2][3][6]);
    *x = 4;
    *y = 3;
    *z = 2;
    *distance = closeness;
    ++aim_calls;
    return 1;
}

static void *THIS nearby_allies(void *receiver, unsigned owner, int x, int y, int z, int radius) {
    check(spell == 33 && receiver == task && owner == 2 && (x == 4 || x == 6) && y == 3 && z == 2 && radius == 3);
    return x == 4 ? context : safe_allies;
}

static unsigned char THIS caster_in_effect(void *receiver, void *actor, int x, int y, int z, int radius) {
    check(spell == 33 && receiver == task && actor == caster && (x == 4 || x == 6) && y == 3 && z == 2 && radius == 3);
    return 0;
}

static void THIS select_effect(void *receiver, unsigned subtype) {
    check(receiver == (void *)0x689498 && (spell == 33 ? subtype == 25 || subtype == 26 : subtype == 56));
    effect_filter = subtype;
    effect_index = 0;
}

static void *THIS next_effect(void *receiver) {
    check(receiver == (void *)0x689498);
    return blocked_effect && (effect_filter == 25 || effect_filter == 56) && effect_index++ == 0 ? effect : 0;
}

static void set_stand_result(void) {
    put(task, 0xd8, (uintptr_t)result);
    put(task, 0xdc, (uintptr_t)(result + sizeof(result)));
    put(result, 0, (uintptr_t)stand_tile);
    put(result, 0x14, 0x41000000);
}

static unsigned char THIS find_stand(void *receiver, void *actor, unsigned selected, int x, int y, int z,
                                     int ax, int ay, int az, uint32_t *visit, void *grant) {
    check(receiver == task && actor == caster && selected == spell && visit == budget && grant == task + 0x1a7);
    check(x == 1 && y == 3 && z == 2 && ax == 4 && ay == 3 && az == 2 && get(grant, 0) == 100 && task[0x8f]);
    ++ground_stands;
    set_stand_result();
    return 1;
}

static unsigned char THIS find_actor_stand(void *receiver, void *actor, unsigned selected, int x, int y, int z,
                                           void *target, uint32_t *visit, void *grant) {
    check(receiver == task && spell == 33 && actor == caster && selected == spell &&
          x == 1 && y == 3 && z == 2 && target == actors[2] && visit == budget && grant == task + 0x1a7);
    check(task[0x8f] ? get(grant, 0) == 100 : get(grant, 0) == 97);
    ++actor_stands;
    if (actor_yield) {
        put(grant, 0, 97);
        task[0x8f] = 0;
        budget[2] = 0;
    }
    set_stand_result();
    return 1;
}

__attribute__((naked)) static void truncate_travel(void) {
    __asm__ volatile("subl $4, %esp\n\tfisttpl (%esp)\n\tpopl %eax\n\tret");
}

static float features(void *first, void *second, float *input, float *score, unsigned n, ...) {
    static const int targets[] = {-2,-6,-7,60,64,65}, context_terms[] = {-2,-6,-7,59,60,64,65};
    const int later = feature_calls % 2;
    const int *expected = later ? context_terms : targets;
    check(first == context && second == (later ? opponents : group));
    check(n == (later ? 7u : 6u) && *input == later && *score == later * 0.25f);
    va_list args;
    va_start(args, n);
    for (unsigned i = 0; i < n; ++i)
        check(va_arg(args, double) == 1 && va_arg(args, int) == expected[i]);
    va_end(args);
    ++feature_calls;
    *input += 1;
    *score += 0.25f;
    return *score;
}

static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score, unsigned n) {
    check(receiver == task && actor == caster && selected == spell && n == 1 && *input == 2 && *score == 0.5f);
    ++finals;
}

static const uint32_t *THIS snapshot_order(void *actor, void *scratch) {
    check(actor == caster && scratch);
    return order;
}

static void THIS move(void *actor, int x, int y, int z, int a, int b, int c) {
    check(actor == caster && x == 2 && y == 3 && z == 2 && !a && !b && !c && !task[0x1bf]);
    put(caster, 0x5fc, 2);
    put(caster, 0xb63, 576);
    ++moved;
}

static int THIS ready(void *actor, unsigned selected, unsigned n) {
    check(actor == caster && selected == spell && n == 1);
    return wait_calls++ == 0 ? 2 : 0;
}

static void THIS inventory(void *actor) { check(actor == caster); ++mana_calls; }

static int FAST allowed(void *actor, unsigned selected, int x, int y, int z, int ax, int ay, int az) {
    check(actor == caster && selected == spell && x == 2 && y == 3 && z == 2 && ax == 4 && ay == 3 && az == 2);
    ++allowed_calls;
    return !can_cast;
}

static int FAST actor_allowed(void *actor, unsigned selected, int x, int y, int z, void *victim) {
    check(spell == 33 && actor == caster && selected == spell && x == 2 && y == 3 && z == 2 && victim == actors[2]);
    ++allowed_calls;
    return !can_cast;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == spell && get(descriptor, 0x1c) == 1 && task[0x1bf] == (spell == 33));
    if (motion_expected) {
        check(spell == 33 && get(descriptor, 0x20) == 2);
    } else {
        check(get(descriptor, 0x10) == 131 && get(descriptor, 0x14) == 94 &&
              get(descriptor, 0x18) == 37 && get(descriptor, 0x20) == UINT32_MAX);
    }
    ++casts;
}

static void THIS restore(void *actor, unsigned command, int x, int y, int z, unsigned argument) {
    check(actor == caster && command == 2 && x == 15 && y == 3 && z == 1 && argument == 5);
    check(casts == restores + 1);
    ++restores;
}

struct Methods {
    unsigned spell, kind, cost, margin;
    uint32_t vtable, prepare, candidate, save, lifetime, execute;
};

static void verify(const struct Methods *m) {
    spell = m->spell;
    kind = m->kind;
    void *vtable = (void *)m->vtable;
    check(get(vtable, 0) == m->prepare && get(vtable, 8) == m->candidate && get(vtable, 12) == m->save &&
          get(vtable, 16) == m->lifetime && get(vtable, 20) == m->execute);
    memset(task, 0, sizeof(task));
    put(task, 4, kind);
    put(task, 0x27, 2);
    put(task, 0xd8, (uintptr_t)path);
    put(task, 0xdc, (uintptr_t)path);
    put(caster, 8, 1);
    put(caster, 0x5fc, 0);
    can_cast = unsafe = blocked_effect = actor_yield = motion_expected = 0;
    group_calls = expansions = aim_calls = ground_stands = actor_stands = feature_calls = finals = moved = 0;
    wait_calls = mana_calls = allowed_calls = casts = restores = 0;
    prepared_count = 0;
    closeness = 3;
    wait = INT32_MAX;
    global(m->cost, 2);
    Prepare prepare = (Prepare)m->prepare;
    Candidate candidate = (Candidate)m->candidate;
    prepare(task, source, memory, 8);
    check(!task[0x14d] && get(task, 0x149) == 3);
    wait = 7;
    prepare(task, source, memory, 8);
    check(!task[0x14d]);
    prepared_count = 1;
    if (spell == 35) {
        put(caster, 0x664, 1);
        prepare(task, source, memory, 8);
        check(!task[0x14d]);
        put(caster, 0x664, 0);
    }
    prepare(task, source, memory, 8);
    check(task[0x14d] && get(task, 0x14e) == (uintptr_t)caster && get(task, 0x16) == 10);
    float score = 13;
    budget[2] = 1;
    check(!candidate(task, &score, budget, 11) && group_calls == 1 && !expansions && score == 13);
    if (spell == 33) {
        put(actors[0], 0x108, 1);
        check(!candidate(task, &score, budget, 10) && group_calls == 1 && !expansions);
        put(actors[0], 0x108, 0);
    }
    budget_expected = 0;
    check(!candidate(task, &score, budget, 10) && group_calls == 1 && expansions == 1 && !aim_calls &&
          !budget[2] && get(task, 0x1a7) == 99 && !task[0x8f]);
    budget[2] = 4;
    check(candidate(task, &score, budget, 10) && score == 0.5f && expansions == 3 && budget[2] == 2 &&
          aim_calls == 1 && ground_stands == 1 && finals == 1);
    ((Save)m->save)(task);
    check(get(task, 0x17e) == 4 && get(task, 0x182) == 3 && get(task, 0x186) == 2 &&
          get(task, 0x18a) == 2 && get(task, 0x18e) == 3 && get(task, 0x192) == 2 && get(task, 0x196) == 8);
    if (spell == 33) {
        actor_yield = 1;
        check(!candidate(task, &score, budget, 10) && actor_stands == 1 && get(task, 0x1a7) == 97 && group_calls == 1);
        actor_yield = 0;
        budget[2] = 3;
        check(candidate(task, &score, budget, 10) && actor_stands == 2 && group_calls == 1 && get(task, 0x162) == 6);
        check(get(task, 0x17e) == 4);
        check(!candidate(task, &score, budget, 10) && group_calls == 2);
    } else {
        check(!candidate(task, &score, budget, 10) && group_calls == 2);
        group_calls = 0;
        blocked_effect = 1;
        budget[2] = 4;
        prepare(task, source, memory, 8);
        check(!candidate(task, &score, budget, 10) && finals == 1 && budget[2] == 2);
        group_calls = 0;
        closeness = 4;
        budget[2] = 4;
        prepare(task, source, memory, 8);
        check(candidate(task, &score, budget, 10) && finals == 2 && budget[2] == 2);
    }

    task[0x1bf] = 1;
    check(((Lifetime)m->lifetime)(task, 0) == (int)m->margin + 16 && !task[0x1bf] && moved == 1);
    put(task, 0x152, 20);
    check(((Lifetime)m->lifetime)(task, 0) == (int)m->margin + 20 && moved == 2);
    Execute execute = (Execute)m->execute;
    if (spell == 33)
        check(execute(task, 0, 0, 0) && !wait_calls);
    else {
        put(caster, 0x664, 1);
        check(!execute(task, 0, 0, 0) && !wait_calls);
        put(caster, 0x664, 0);
    }
    put(caster, 8, 2);
    put(caster, 0x5fc, 0);
    put(caster, 0xe8, 511);
    check(execute(task, 0, 0, 0) && !mana_calls && !casts);
    check(execute(task, 0, 0, 0) && mana_calls == 1 && allowed_calls == (spell == 33) && !casts);
    put(caster, 0xe8, 512);
    check(execute(task, 0, 0, 0) && allowed_calls == (spell == 33 ? 2u : 1u) && !casts);
    can_cast = 1;
    check(execute(task, 0, 0, 0) && task[0x1bf] && casts == 1 && restores == 1);
    check(execute(task, 0, 0, 0) && wait_calls == 4 && casts == 1);
    if (spell == 33) {
        task[0x1bf] = 0;
        motion_expected = 1;
        put(caster, 0xe8, 511);
        put(tiles[2][3][4], 4, 2);
        tiles[2][3][4][10] = 1;
        check(execute(task, 0, 0, 0) && task[0x1bf] && casts == 2 && restores == 2 && mana_calls == 2);
        put(tiles[2][3][4], 4, 0xffff);
        tiles[2][3][4][10] = 0;
    }
}

int main(void) {
    const uint32_t code[] = {0x400000,0x410000,0x420000,0x430000,0x440000,0x460000,0x490000,0x4e0000,
                             0x500000,0x510000,0x520000,0x570000,0x590000};
    const uint32_t data[] = {0x5c0000,0x650000,0x6b0000,0x6c0000,0x6d0000};
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i)
        check(mmap((void *)code[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)code[i]);
    for (unsigned i = 0; i < sizeof(data) / sizeof(data[0]); ++i)
        check(mmap((void *)data[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)data[i]);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        memcpy((void *)bodies[i].address, bodies[i].bytes, bodies[i].size);
    stub(0x40a950, available);
    stub(0x413330, build_groups);
    stub(0x4078a0, count);
    stub(0x407920, begin);
    stub(0x407990, next_group);
    stub(0x4079f0, next_actor);
    stub(0x40fb30, opponent_context);
    stub(0x40eff0, deadline);
    stub(0x407600, budget_remaining);
    stub(0x43ff50, queue_front);
    stub(0x43ff60, queue_front);
    stub(0x429b90, erase);
    stub(0x4400f0, erase);
    stub(0x440040, push_queue);
    stub(0x440080, lookup);
    stub(0x440140, empty_range);
    stub(0x4ebae0, expand);
    stub(0x462ac0, pop_queue);
    stub(0x4ec780, heuristic);
    stub(0x440260, append_path);
    stub(0x414180, choose_aim);
    stub(0x411ab0, nearby_allies);
    stub(0x414cc0, caster_in_effect);
    stub(0x49cf90, select_effect);
    stub(0x49cfb0, next_effect);
    stub(0x40b280, find_stand);
    stub(0x40b130, find_actor_stand);
    stub(0x59bee0, truncate_travel);
    stub(0x40eba0, features);
    stub(0x40ec70, final_score);
    stub(0x520790, snapshot_order);
    stub(0x50fd50, move);
    stub(0x51e530, ready);
    stub(0x51d570, inventory);
    stub(0x40af00, allowed);
    stub(0x40ad00, actor_allowed);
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
    global(0x6def58, (uintptr_t)actors);
    global(0x6def5c, 3);
    global(0x6b70ba, 12);
    global(0x6b6f65, 4);
    global(0x6b767c, 2);
    for (unsigned z = 0; z < 4; ++z)
        global(0x6cb8c2 + 4 * z, z * 16 * 16);
    for (unsigned y = 0; y < 16; ++y)
        global(0x6cb942 + 4 * y, y * 16);
    put(tiles[2][3][6], 4, 2);
    tiles[2][3][6][10] = 1;
    put(tiles[2][3][4], 4, 0xffff);
    stand_tile = tiles[2][3][2];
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
    put(group, 0xd, 6);
    put(group, 0x11, 3);
    put(group, 0x15, 2);
    put(effect, 8, 4);
    put(effect, 0xc, 3);
    put(effect, 0x10, 2);
    for (unsigned i = 0; i < 3; ++i) {
        put(actors[i], 8, i == 0 ? 8 : 6);
        put(actors[i], 0xc, 3);
        put(actors[i], 0x10, 2);
    }
    const struct Methods blob = {33,17,0x6b6f61,50,0x5c542c,0x443800,0x443900,0x4445a0,0x4445c0,0x4446b0};
    const struct Methods vine = {35,19,0x6b7503,12,0x5c55d0,0x44e4d0,0x44e5e0,0x44f030,0x44f050,0x44f140};
    verify(&blob);
    verify(&vine);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign entangling: %u checks\n", checks);
    return 0;
}
