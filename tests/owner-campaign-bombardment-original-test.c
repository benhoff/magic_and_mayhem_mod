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

static unsigned char task[0x190], source[0x8d], caster[0xe4b], owners[4*0x30];
static unsigned char effects[2][0x216], regional[7][0x19], tiles[5][16][16][12], profile[16];
static unsigned char opponent[2][0x600], ally[0x600];
static unsigned char observations[8], enemies[8], friends[8], context[8];
static uint32_t watched[2][3], centers[2][3], center_effect[12];
static uint32_t pending[2], budget[3];
static unsigned spell, kind, index_in_region, copies, observed_in_range, regional_count;
static unsigned waits, inventories, casts, attempts, finals, metrics, enemy_counts, checkpoints;
static int wait, executing, x, y, z;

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
    check(a == source && b == source && selected == spell && out == task + 0x14e);
    put(out, 0, wait);
    return 1;
}

static void *THIS build_regions(void *receiver, void *owner_row, int tick, int mode) {
    check(receiver == task && owner_row == owners + 0x60 && tick == 8 && mode == 0);
    return observations;
}

static int THIS count(void *list) {
    if (list == observations)
        return regional_count;
    if (list == enemies) {
        check(index_in_region >= 5 && budget[2] == (index_in_region == 5 ? 3u : index_in_region == 6 ? 2u : 1u));
        ++enemy_counts;
        return index_in_region == 5 ? 0 : 2;
    }
    check(list == friends);
    return index_in_region == 6;
}

static unsigned THIS begin(void *list) {
    if (list == observations)
        return 17;
    if (list == enemies) {
        checkpoints = 0;
        return 18;
    }
    check(list == friends && checkpoints == 3);
    checkpoints = 0;
    return 19;
}

static void *THIS next(void *list, unsigned cursor) {
    if (list == enemies) {
        check(cursor == 18);
        return checkpoints < 2 ? opponent[checkpoints++] : (++checkpoints, (void *)0);
    }
    check(list == friends && cursor == 19);
    return checkpoints++ == 0 && index_in_region == 6 ? ally : 0;
}

static void *THIS next_region(void *list, unsigned cursor) {
    check(list == observations && cursor == 17);
    return index_in_region < 7 ? regional[index_in_region++] : 0;
}

static void THIS append(void *vector, uint32_t *end, unsigned count, uint32_t *effect) {
    check(vector == task + 0x17b && count == 1 && end == pending + (copies % 2));
    check(*effect == (uintptr_t)effects[copies++ % 2]);
    *end = *effect;
    put(vector, 8, (uintptr_t)(end + 1));
}

static int THIS deadline(void *receiver, int tick, unsigned id, void *task_source) {
    check(receiver == task && tick == 8 && id == kind && task_source == source);
    return 10;
}

static int THIS count_effects(void *receiver, int cx, int cy, int cz, unsigned owner,
                              unsigned radius, unsigned opposing) {
    check(receiver == task && owner == 2 && opposing < 2);
    if (radius == 8) {
        check(cx == 15 && cy == 3 && cz == 2 && opposing);
        return observed_in_range;
    }
    check(radius == 5 && cx == x && cy == y && cz == z);
    return opposing ? 3 : 1;
}

static int FAST allowed(void *actor, unsigned selected, int cx, int cy, int cz, int ax, int ay, int az) {
    check(actor == caster && selected == spell && cx == 15 && cy == 3 && cz == 2);
    x = ax;
    y = ay;
    z = az;
    if (executing) {
        check(ax == 2 && ay == 3 && az == 2);
        return attempts++ == 0;
    }
    return ax == 4 && ay == 3;
}

static unsigned char THIS caster_in_effect(void *receiver, void *actor, int ax, int ay, int az, unsigned radius) {
    check(receiver == task && actor == caster && ax == x && ay == y && az == z && radius == 5);
    check(ax != 3 && !(ax == 1 && ay == 8));
    return ax == 4 && ay == 7;
}

static void *THIS affected_enemies(void *receiver, unsigned owner, int ax, int ay, int az, unsigned radius) {
    check(receiver == task && owner == 2 && ax == x && ay == y && az == z && radius == 5);
    return enemies;
}

static void *THIS affected_friends(void *receiver, unsigned owner, int ax, int ay, int az, unsigned radius) {
    check(receiver == task && owner == 2 && ax == x && ay == y && az == z && radius == 5);
    return friends;
}

__attribute__((naked)) static void truncate_value(void) {
    __asm__ volatile("subl $4, %esp\n\tfisttpl (%esp)\n\tpopl %eax\n\tret");
}

struct Feature { int id; double weight; };
static const struct Feature context_terms[] = {{78,3},{59,3},{60,1},{62,1},{63,1},{70,3}};
static const struct Feature meteor_context[] = {{78,3},{59,3},{60,1},{62,1},{63,1},{70,3},{-61,2}};
static const struct Feature ally_terms[] = {
    {-20,3},{-1,3},{-2,1},{-6,1},{-7,1},{-12,3},{78,3},{59,3},{60,1},{64,1},{65,1},{70,3}
};
static const struct Feature meteor_allies[] = {
    {-20,3},{-1,3},{-2,1},{-6,1},{-7,1},{-12,3},{3,1},{78,3},{59,3},{60,1},{64,1},{65,1},{70,3},{-61,1}
};

static float features(void *first, void *second, float *input, float *score, unsigned count, ...) {
    check(second == enemies && *input == 4 && *score == 0.5f);
    const unsigned regional_meteor = spell == 34 && index_in_region > 1;
    const struct Feature *want;
    if (index_in_region == 6) {
        check(first == friends && count == (regional_meteor ? 14 : 12));
        want = regional_meteor ? meteor_allies : ally_terms;
    } else {
        check(first == context && count == (regional_meteor ? 7 : 6));
        want = regional_meteor ? meteor_context : context_terms;
    }
    va_list args;
    va_start(args, count);
    for (unsigned i = 0; i < count; ++i)
        check(va_arg(args, double) == want[i].weight && va_arg(args, int) == want[i].id);
    va_end(args);
    *score = index_in_region == 1 ? 0.75f : 1.05f;
    return *score;
}

static void FAST metric(int feature, int amount, float weight, float *input, float *score) {
    check(feature == 129 && amount == (index_in_region == 1 ? 15 : 35) &&
          weight == (spell == 34 && index_in_region > 1 ? 3 : 5));
    check(*input == 0 && *score == 0);
    check(budget[2] == (index_in_region == 1 ? 5u : index_in_region == 6 ? 2u : 1u));
    *input = 4;
    *score = 0.5f;
    ++metrics;
}

static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score,
                             unsigned count) {
    check(receiver == task && actor == caster && selected == spell && *input == 4 && count == 1);
    check(budget[2] == (index_in_region == 1 ? 4u : index_in_region == 6 ? 2u : 1u));
    if (index_in_region == 1)
        check(*score == 0.75f && get(task, 0x183) == (uintptr_t)(pending + 1));
    else if (spell == 34)
        check(*score == 1.0f);
    else
        check(*score > 1.0f && *score < 1.12f);
    ++finals;
}

static int THIS ready(void *actor, unsigned selected, unsigned count) {
    check(actor == caster && selected == spell && count == 1);
    return waits++ == 0 ? 1 : 0;
}

static void THIS inventory(void *actor) {
    check(actor == caster);
    ++inventories;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == spell && get(descriptor, 0x10) == 80 && get(descriptor, 0x14) == 112 &&
          get(descriptor, 0x18) == 40 && get(descriptor, 0x1c) == 1 && get(descriptor, 0x20) == UINT32_MAX);
    check(!task[0x17a]);
    ++casts;
}

struct Methods {
    unsigned spell, kind, range, cost, damage, profile;
    uint32_t prepare, candidate, save, lifetime, execute;
};

static void verify(const struct Methods *m) {
    spell = m->spell;
    kind = m->kind;
    memset(task, 0, sizeof(task));
    put(task, 4, kind);
    put(task, 0x17f, (uintptr_t)pending);
    put(task, 0x183, (uintptr_t)pending);
    put(task, 0x187, (uintptr_t)(pending + 2));
    global(m->range, 8);
    global(m->cost, 2);
    global(m->damage, 5);
    global(m->profile, 0);
    casts = waits = inventories = attempts = copies = index_in_region = finals = metrics = enemy_counts = 0;
    observed_in_range = regional_count = 0;
    executing = 0;
    Prepare prepare = (Prepare)m->prepare;
    Candidate candidate = (Candidate)m->candidate;

    wait = 7;
    put(source, 0x39, 1);
    prepare(task, source, owners, 8);
    check(!task[0x149]);
    put(source, 0x39, 0);
    wait = INT32_MAX;
    prepare(task, source, owners, 8);
    check(!task[0x149]);
    wait = 7;
    prepare(task, source, owners, 8);
    check(!task[0x149] && !copies);
    observed_in_range = 1;
    prepare(task, source, owners, 8);
    check(task[0x149] && get(task, 0x156) == 17 && get(task, 0x16) == 10 && copies == 2);
    regional_count = 1;
    prepare(task, source, owners, 8);
    check(task[0x149] && copies == 4 && get(task, 0x183) == (uintptr_t)(pending + 2));

    float score = 13;
    budget[2] = 5;
    check(!candidate(task, &score, budget, 11));
    check(index_in_region == 1 && score == 13 && budget[2] == 5);
    check(candidate(task, &score, budget, 10));
    check(score == 0.75f && finals == 1 && get(task, 0x183) == (uintptr_t)pending);
    ((Save)m->save)(task);
    check(get(task, 0x16e) == 2 && get(task, 0x172) == 3 && get(task, 0x176) == 2);
    check(candidate(task, &score, budget, 10) && index_in_region == 6 && budget[2] == 2 && enemy_counts == 2);
    check(candidate(task, &score, budget, 10) && index_in_region == 7 && budget[2] == 1 && enemy_counts == 3);
    check(!candidate(task, &score, budget, 10) && metrics == 3 && finals == 3);
    check(get(task, 0x162) == 7 && get(task, 0x166) == 3 && get(task, 0x16a) == 3);
    check(get(task, 0x16e) == 2 && get(task, 0x172) == 3 && get(task, 0x176) == 2);

    task[0x17a] = 1;
    check(((Lifetime)m->lifetime)(task, 0) == 17 && !task[0x17a]);
    put(caster, 0xe8, 511);
    Execute execute = (Execute)m->execute;
    executing = 1;
    check(execute(task, 0, 0, 0) && !inventories && !casts);
    check(execute(task, 0, 0, 0) && inventories == 1 && !casts);
    put(caster, 0xe8, 512);
    check(execute(task, 0, 0, 0) && !casts && attempts == 1 && !task[0x17a]);
    check(execute(task, 0, 0, 0) && casts == 1 && attempts == 2 && task[0x17a]);
    check(execute(task, 0, 0, 0) && waits == 4 && casts == 1);
}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x420000, 0x440000, 0x460000, 0x510000, 0x570000, 0x590000};
    const uint32_t data[] = {0x5c0000, 0x640000, 0x680000, 0x6b0000, 0x6c0000, 0x6d0000};
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i)
        check(mmap((void *)code[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)code[i]);
    for (unsigned i = 0; i < sizeof(data) / sizeof(data[0]); ++i)
        check(mmap((void *)data[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)data[i]);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        memcpy((void *)bodies[i].address, bodies[i].bytes, bodies[i].size);
    stub(0x40a950, available);
    stub(0x413330, build_regions);
    stub(0x4078a0, count);
    stub(0x407920, begin);
    stub(0x407990, next_region);
    stub(0x4079f0, next);
    stub(0x4625d0, append);
    stub(0x40eff0, deadline);
    stub(0x414bc0, count_effects);
    stub(0x40af00, allowed);
    stub(0x414cc0, caster_in_effect);
    stub(0x4100b0, affected_enemies);
    stub(0x411be0, affected_friends);
    stub(0x59bee0, truncate_value);
    stub(0x40eba0, features);
    stub(0x40ea00, metric);
    stub(0x40ec70, final_score);
    stub(0x51e530, ready);
    stub(0x51d570, inventory);
    stub(0x57c6e0, cast);
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i) {
        int result;
        __asm__ volatile("int $0x80" : "=a"(result) : "0"(125), "b"(code[i]), "c"(0x10000),
                          "d"(PROT_READ | PROT_EXEC) : "memory");
        check(!result);
    }

    global(0x6c5494, 16);
    global(0x6c5498, 16);
    global(0x6c549c, 5);
    global(0x6c54a0, 16 * 16);
    global(0x6c54dc, (uintptr_t)tiles);
    global(0x6db79a, (uintptr_t)profile);
    put(profile, 12, 5);
    for (unsigned level = 0; level < 5; ++level) {
        global(0x6cb8c2 + 4 * level, level * 16 * 16);
        for (unsigned row = 0; row < 16; ++row)
            for (unsigned col = 0; col < 16; ++col)
                put(tiles[level][row][col], 4, 0xffff);
    }
    for (unsigned row = 0; row < 16; ++row)
        global(0x6cb942 + 4 * row, row * 16);
    put(tiles[3][3][3], 4, 1);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0, 1);
    put(caster, 8, UINT32_MAX);
    put(caster, 0xc, 3);
    put(caster, 0x10, 2);
    put(caster, 0x174, 2);
    put(caster, 0x678, (uintptr_t)context);
    put(caster, 0x5ec, 2);

    static uint32_t sentinel[3];
    global(0x6898e4, (uintptr_t)sentinel);
    sentinel[0] = (uintptr_t)watched[0];
    watched[0][0] = (uintptr_t)watched[1];
    watched[0][2] = (uintptr_t)effects[0];
    watched[1][0] = (uintptr_t)sentinel;
    watched[1][2] = (uintptr_t)effects[1];
    for (unsigned i = 0; i < 2; ++i) {
        put(effects[i], 4, 1);
        put(effects[i], 8, i + 2);
        put(effects[i], 0xc, 3);
        put(effects[i], 0x10, 2);
        put(effects[i], 0x4c, 69 + i);
    }
    for (unsigned i = 0; i < 2; ++i) {
        global(i ? 0x6898fc : 0x6898f0, (uintptr_t)centers[i]);
        centers[i][0] = (uintptr_t)centers[1-i];
        centers[i][2] = (uintptr_t)center_effect;
    }
    center_effect[2] = 15;
    center_effect[3] = 8;
    center_effect[4] = 4;

    static const unsigned region_cells[][3] = {{8,3,2},{4,3,2},{1,8,2},{4,7,2},{2,8,2},{6,3,3},{7,3,3}};
    for (unsigned i = 0; i < sizeof(region_cells) / sizeof(region_cells[0]); ++i)
        for (unsigned axis = 0; axis < 3; ++axis)
            put(regional[i], 0xd + 4*axis, region_cells[i][axis]);
    put(opponent[0], 0x5ec, 6);
    put(opponent[1], 0x5ec, 1);
    put(ally, 0x5ec, 6);

    const struct Methods storm = {88,50,0x6c0a40,0x6c0a48,0x6bde8d,0x6c0bb9,
                                 0x447350,0x4474d0,0x447f30,0x447f50,0x447f70};
    const struct Methods meteor = {34,18,0x6b722a,0x6b7232,0x6b7387,0x6b73a3,
                                  0x4480b0,0x448230,0x448ce0,0x448d00,0x448d20};
    verify(&storm);
    verify(&meteor);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign bombardment: %u checks\n", checks);
    return 0;
}
