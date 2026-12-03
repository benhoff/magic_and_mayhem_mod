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

static unsigned char task[0x1c0], source[0x8d], caster[0xe4b], targets[3][0xe4b], definitions[3][0x1a0];
static unsigned char tiles[4][16][16][12], merged[0x8d], opposition[8], local_allies[8], owner_allies[8];
static unsigned char context[8], memory[8], target_opponents[8];
static uint32_t path[8], budget[3] = {20,1,4}, order[5] = {2,UINT32_MAX,17,3,7};
static unsigned spell, next_calls, population_reads, threat_reads, sight_queries, merges, stand_calls;
static unsigned feature_calls, finals, moves, waits, inventory_calls, allowed_calls, casts, restores;
static unsigned seen, busy, allow_cast, exhaust, bonus, local_count, support_count, visible;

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

static void attach_exception_segment(void) {
    static uint32_t thread[1024];
    struct { uint32_t index, base, limit, flags; } descriptor = {~0u, (uintptr_t)thread, 0xfffff, 0x51};
    int result;
    __asm__ volatile("int $0x80" : "=a"(result) : "0"(243), "b"(&descriptor) : "memory");
    check(!result);
    const unsigned short selector = (unsigned short)((descriptor.index << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
}

static int lure(void) { return spell == 50; }

static unsigned char FAST available(void *a, void *b, unsigned selected, void *out) {
    check(a == source && b == source && selected == spell);
    put(out, 0, seen);
    return 1;
}

static void *THIS nearby_opponents(void *receiver, unsigned owner, int x, int y, int z, unsigned range) {
    check(receiver == task && x == 15 && y == 3 && z == 2 && range == 6 && owner == 2);
    return opposition;
}

static void *THIS nearby_allies(void *receiver, unsigned owner, int x, int y, int z, unsigned range) {
    check(!lure() && receiver == task && x == 15 && y == 3 && z == 2 && range == 6 && owner == 2);
    return local_allies;
}

static void *allocate(unsigned size) {
    check(!lure() && size == sizeof(merged));
    return merged;
}

static void THIS merge(void *receiver, void *list) {
    check(!lure() && receiver == merged && list == ((merges++ % 2) ? local_allies : opposition));
}

static int THIS count(void *list) {
    if (list == (lure() ? opposition : merged))
        return local_count;
    if (list == target_opponents)
        return 1;
    check(list == local_allies);
    return support_count;
}

static unsigned THIS begin(void *list) {
    if (list == source) {
        check(!lure());
        return 6;
    }
    if (list == owner_allies) {
        check(!lure());
        population_reads = 0;
        return 8;
    }
    check(list == (lure() ? opposition : merged));
    next_calls = 0;
    return 9;
}

static void *THIS next(void *list, unsigned cursor) {
    if (list == source) {
        check(!lure() && cursor == 6);
        return caster;
    }
    if (list == owner_allies) {
        check(!lure() && cursor == 8 && population_reads < 2);
        return targets[population_reads++ == 0 ? 0 : 2];
    }
    check(list == (lure() ? opposition : merged) && cursor == 9);
    const unsigned slot = next_calls++;
    return slot < 2 ? targets[slot] : 0;
}

static void *THIS owner_population(void *receiver, unsigned owner) {
    check(!lure() && receiver == task && owner == 2);
    return owner_allies;
}

static void *THIS begin_memory(void *receiver, int state, int tick, unsigned mode) {
    check(!lure() && receiver == task && state == 18 && tick == 9 && mode == 1);
    return memory;
}

static void *THIS caster_context(void *receiver, void *list) {
    check(!lure() && receiver == task && list == context);
    return context;
}

static int THIS deadline(void *receiver, int tick, unsigned kind, void *task_source) {
    check(receiver == task && tick == 9 && kind == (lure() ? 25u : 57u) && task_source == source);
    return 10;
}

static void *THIS next_threat(void *receiver) {
    check(lure() && receiver == (void *)0x6def58 && get(receiver, 0x10) == 0x412aa0);
    put(receiver, 0x8, get(receiver, 0x8) + 1);
    ++threat_reads;
    return get(receiver, 0x8) == 1 ? targets[2] : 0;
}

static int THIS sight(void *scratch, int x, int y, int z, int tx, int ty, int tz, unsigned width) {
    check(lure() && scratch && x == 5 && y == 3 && z == 3 && tx == 5 && ty == 3 && tz == 3 && width == 64);
    ++sight_queries;
    return visible;
}

static void *THIS target_opposition(void *receiver, void *target, unsigned owner, unsigned radius) {
    check(lure() && receiver == task && target == targets[1] && owner == 2 && radius == 20);
    return target_opponents;
}

static void *THIS target_support(void *receiver, void *target, unsigned owner, unsigned radius) {
    check(lure() && receiver == task && target == targets[1] && owner == 2 && radius == 20);
    return local_allies;
}

static unsigned char THIS find_stand(void *receiver, void *actor, unsigned selected, int x, int y, int z,
                                     void *target, uint32_t *visit, void *grant) {
    check(receiver == task && actor == caster && selected == spell && x == 15 && y == 3 && z == 2 &&
          target == targets[1] && visit == budget && grant == task + (lure() ? 0x183 : 0x194));
    check(get(grant, 0) == (stand_calls == 0 ? (lure() ? 100u : 50u) : 9u));
    check(task[0x8f] == (stand_calls == 0));
    ++stand_calls;
    put(grant, 0, 9);
    task[0x8f] = 0;
    if (exhaust) {
        budget[2] = 0;
        return 0;
    }
    path[0] = (uintptr_t)tiles[2][7][8];
    const float travel = 11.9f;
    memcpy(path + 5, &travel, sizeof(travel));
    put(task, 0xd8, (uintptr_t)path);
    put(task, 0xdc, (uintptr_t)(path + 8));
    return 1;
}

static int THIS remaining(void *copy) {
    check(copy != budget && !memcmp(copy, budget, sizeof(budget)));
    return (int)budget[2];
}

__attribute__((naked)) static void truncate_travel(void) {
    __asm__ volatile("subl $4, %esp\n\tfisttpl (%esp)\n\tpopl %eax\n\tret");
}

static float THIS illusion_baseline(void *receiver, void *actor, void *target, void *population,
                                    void *seen_memory, void *seen_context, float score) {
    check(!lure() && receiver == task && actor == caster && target == targets[1] && population == owner_allies &&
          seen_memory == memory && seen_context == context && score == 0.25f && budget[2] == 3);
    return -0.8f;
}

static float features(void *first, void *second, float *input, float *score, unsigned n, ...) {
    const int lure_first[] = {64,60,-71,70,78}, lure_empty[] = {59,60,62,-71};
    const int lure_with_allies[] = {-1,-2,-4,13,59,60,-71,62};
    const int illusion_pop[] = {-1,-4,-5,59,62,63}, illusion_target[] = {-57,-71};
    const int lure_first_weights[] = {3,3,2,2,2}, lure_empty_weights[] = {5,2,2,1};
    const int lure_allied_weights[] = {6,2,2,1,5,2,1,2};
    const int illusion_pop_weights[] = {4,2,2,4,2,2}, illusion_target_weights[] = {5,10};
    const int *ids, *weights;
    if (lure()) {
        check(*input == 0 && *score == 0 && budget[2] == 4);
        if ((feature_calls % 2) == 0) {
            check(first == context && get(second, 0x35) == (uintptr_t)targets[1] && *((char *)second + 0x25) == 1);
            check(n == 5);
            ids = lure_first;
            weights = lure_first_weights;
        } else {
            check(first == (support_count ? local_allies : context) && second == target_opponents);
            check(n == (support_count ? 8u : 4u));
            ids = support_count ? lure_with_allies : lure_empty;
            weights = support_count ? lure_allied_weights : lure_empty_weights;
        }
    } else {
        check(first == owner_allies && second == memory);
        if (n == 6) {
            check(*input == 0 && *score == 0);
            ids = illusion_pop;
            weights = illusion_pop_weights;
            *score = 0.25f;
        } else {
            check(n == 2 && *input == 25 && *score == -0.8f);
            ids = illusion_target;
            weights = illusion_target_weights;
        }
    }
    va_list args;
    va_start(args, n);
    for (unsigned i = 0; i < n; ++i) {
        const double weight = va_arg(args, double);
        const int id = va_arg(args, int);
        check(weight == weights[i] && id == ids[i]);
    }
    va_end(args);
    ++feature_calls;
    return *score;
}

static int THIS lure_bonus(void *actor) { check(lure() && actor == caster); return bonus; }

static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score, unsigned n) {
    check(receiver == task && actor == caster && selected == spell && n == 1);
    check(*input == (lure() ? 0 : 25) && *score == (lure() ? (bonus ? 0.1f : 0) : -1.0f));
    check(budget[2] == (lure() ? 4u : 3u));
    ++finals;
}

static void THIS scratch(void *address) { check(address != 0); }

static const uint32_t *THIS snapshot_order(void *actor, void *scratch_space) {
    check(actor == caster && scratch_space);
    return order;
}

static void THIS move(void *actor, int x, int y, int z, int a, int b, int c) {
    check(actor == caster && x == 8 && y == 7 && z == 2 && !a && !b && !c);
    check(!task[lure() ? 0x19b : 0x1b0]);
    put(caster, 8, x);
    put(caster, 0xc, y);
    put(caster, 0x10, z);
    put(caster, 0x5fc, 2);
    put(caster, 0xb63, 512);
    ++moves;
}

static int THIS ready(void *actor, unsigned selected, unsigned n) {
    check(actor == caster && selected == spell && n == 1);
    ++waits;
    return busy;
}

static void THIS inventory(void *actor) { check(actor == caster); ++inventory_calls; }

static int FAST allowed(void *actor, unsigned selected, int x, int y, int z, void *target) {
    check(actor == caster && selected == spell && x == 8 && y == 7 && z == 2 && target == targets[1]);
    ++allowed_calls;
    return !allow_cast;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == spell && get(descriptor, 0x1c) == 1 && get(descriptor, 0x20) == 12);
    check(!task[lure() ? 0x19b : 0x1b0]);
    ++casts;
}

static void THIS restore(void *actor, unsigned command, int x, int y, int z, unsigned argument) {
    check(actor == caster && command == 2 && x == 15 && y == 1 && z == 3 && argument == 7);
    ++restores;
}

struct Methods {
    unsigned spell, vtable;
    uintptr_t prepare, candidate, save, lifetime, execute;
};

static void verify(const struct Methods *methods) {
    spell = methods->spell;
    const Prepare prepare = (Prepare)methods->prepare;
    const Candidate candidate = (Candidate)methods->candidate;
    const Save save = (Save)methods->save;
    const Lifetime lifetime = (Lifetime)methods->lifetime;
    const Execute execute = (Execute)methods->execute;
    const unsigned advance = lure() ? 0x182 : 0x193, current = lure() ? 0x15a : 0x16b;
    const unsigned winner = lure() ? 0x16e : 0x17f, issued = lure() ? 0x19b : 0x1b0;
    const unsigned grant = lure() ? 0x183 : 0x194;
    const uintptr_t table = methods->vtable;
    const uintptr_t slots[] = {methods->prepare,methods->candidate,methods->save,methods->lifetime,methods->execute};
    const unsigned offsets[] = {0,8,12,16,20};
    for (unsigned i = 0; i < 5; ++i)
        check(get((void *)table, offsets[i]) == slots[i]);
    memset(task, 0, sizeof(task));
    put(task, 4, lure() ? 25 : 57);
    stand_calls = feature_calls = finals = moves = waits = inventory_calls = allowed_calls = casts = restores = 0;
    busy = allow_cast = local_count = support_count = 0;
    visible = 1;
    put(caster, 8, UINT32_MAX);
    put(caster, 0xc, 3);
    put(caster, 0x10, 2);
    put(caster, 0x5fc, 0);
    put(caster, 0xe8, 255);
    put(targets[0], 0x780, 1);
    put(targets[1], 4, 1);
    put(targets[1], 0xe4, 30);
    seen = INT32_MAX;
    prepare(task, source, (void *)18, 9);
    check(!task[0x149] && !task[advance]);
    seen = 7;
    if (!lure()) {
        put(caster, 0x8f5, 3);
        prepare(task, source, (void *)18, 9);
        check(!task[0x149] && !task[advance]);
        put(caster, 0x8f5, 2);
    }
    prepare(task, source, (void *)18, 9);
    check(!task[0x149] && !task[advance]);
    local_count = 2;
    prepare(task, source, (void *)18, 9);
    check(task[0x149] && task[advance] && get(task, 0x16) == 10);
    check(lure() || (!task[0x14a] && population_reads == 2 && merges == 4));
    float score = 27;
    budget[2] = 4;
    check(!candidate(task, &score, budget, 11) && !task[advance] && next_calls == 1 && score == 27);
    exhaust = 1;
    check(!candidate(task, &score, budget, 10) && !task[advance] && next_calls == 2 &&
          get(task, current) == (uintptr_t)targets[1] && get(task, grant) == 9 && !task[0x8f]);
    budget[2] = 4;
    exhaust = 0;
    bonus = 1;
    check(candidate(task, &score, budget, 10) && task[advance] && budget[2] == 3);
    check(score == (lure() ? 0.1f : -1.0f) && stand_calls == 2 && feature_calls == 2 && finals == 1);
    check(get(task, current + 4) == 8 && get(task, current + 8) == 7 &&
          get(task, current + 12) == 2 && get(task, current + 16) == 11);
    save(task);
    check(!memcmp(task + current, task + winner, 20));
    check(!candidate(task, &score, budget, 10) && !task[advance] && next_calls == (lure() ? 3u : 4u));
    if (lure()) {
        check(sight_queries == 2 && threat_reads == 4);
        support_count = 1;
        bonus = 0;
        stand_calls = 0;
        budget[2] = 4;
        prepare(task, source, (void *)18, 9);
        check(candidate(task, &score, budget, 10) && score == 0 && feature_calls == 4 && finals == 2);
        visible = 0;
        prepare(task, source, (void *)18, 9);
        check(!candidate(task, &score, budget, 10) && finals == 2 && budget[2] == 3);
    }
    task[issued] = 1;
    check(lifetime(task, 0) == (lure() ? 44 : 50) && !task[issued] && moves == 1);
    busy = 1;
    check(execute(task, 0, 0, 0) && waits == 1 && !inventory_calls);
    busy = 0;
    check(execute(task, 0, 0, 0) && inventory_calls == 1 && !task[issued]);
    put(caster, 0xe8, 256);
    check(execute(task, 0, 0, 0) && !allowed_calls);
    put(caster, 0x5fc, 0);
    if (!lure()) {
        put(targets[1], 4, 0);
        check(execute(task, 0, 0, 0) && !allowed_calls);
        put(targets[1], 4, 1);
    }
    check(execute(task, 0, 0, 0) && allowed_calls == 1 && !casts && !restores);
    allow_cast = 1;
    check(execute(task, 0, 0, 0) && task[issued] && allowed_calls == 2 && casts == 1 && restores == 1);
    check(execute(task, 0, 0, 0) && casts == 1 && restores == 1);
    put(targets[1], 0xe4, 0);
    check(execute(task, 0, 0, 0) != lure() && casts == 1 && restores == (lure() ? 2u : 1u));
}

int main(void) {
    const uintptr_t code[] = {0x400000,0x410000,0x440000,0x450000,0x460000,0x4e0000,
                              0x500000,0x510000,0x520000,0x570000,0x590000};
    const uintptr_t data[] = {0x5c0000,0x5e0000,0x640000,0x6a0000,0x6b0000,0x6c0000,0x6d0000};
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
    stub(0x40ff50, nearby_opponents);
    stub(0x411ab0, nearby_allies);
    stub(0x597850, allocate);
    stub(0x407710, merge);
    stub(0x4078a0, count);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x40f910, owner_population);
    stub(0x413330, begin_memory);
    stub(0x40fc40, caster_context);
    stub(0x40eff0, deadline);
    stub(0x52a710, next_threat);
    stub(0x4e3660, sight);
    stub(0x410500, target_opposition);
    stub(0x411e70, target_support);
    stub(0x40b130, find_stand);
    stub(0x407600, remaining);
    stub(0x59bee0, truncate_travel);
    stub(0x40f1b0, illusion_baseline);
    stub(0x40eba0, features);
    stub(0x51e470, lure_bonus);
    stub(0x40ec70, final_score);
    stub(0x4e1360, scratch);
    stub(0x505db0, scratch);
    stub(0x505f70, scratch);
    stub(0x407650, scratch);
    stub(0x520790, snapshot_order);
    stub(0x50fd50, move);
    stub(0x51e530, ready);
    stub(0x51d570, inventory);
    stub(0x40ad00, allowed);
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
    global(0x6b9f3a, 6);
    global(0x6c049e, 6);
    global(0x6b9f42, 1);
    global(0x6c04a6, 1);
    global(0x5e147c, 5);
    global(0x6a5fb8, 2);
    global(0x643a80, 1);
    global(0x6b8d08 + (2 * 8) * 4, 1);
    for (unsigned z = 0; z < 4; ++z)
        global(0x6cb8c2 + 4 * z, z * 16 * 16);
    for (unsigned y = 0; y < 16; ++y)
        global(0x6cb942 + 4 * y, y * 16);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0, 1);
    put(caster, 0x174, 2);
    put(caster, 0x678, (uintptr_t)context);
    put(caster, 0x8f1, 5);
    for (unsigned i = 0; i < 3; ++i) {
        put(targets[i], 0, 11 + i);
        put(targets[i], 8, 5);
        put(targets[i], 0xc, 3);
        put(targets[i], 0x10, 2);
        put(targets[i], 0x24 + 2 * 4, 1);
        put(targets[i], 0x7c, 1);
        put(targets[i], 0xac, (uintptr_t)definitions[i]);
        put(definitions[i], 0xc, 2);
    }
    put(targets[1], 0x1c, 4);
    put(definitions[1], 0x19c, 24);
    put(definitions[0], 0, 24);
    put(definitions[1], 0, 1);
    put(definitions[2], 0, 25);
    put(targets[2], 0x780, 1);
    const struct Methods lure_methods = {50,0x5c56b0,0x452aa0,0x452ba0,0x453140,0x453160,0x453290};
    const struct Methods illusion_methods = {86,0x5c58c4,0x4618f0,0x461c10,0x462090,0x4620b0,0x4621a0};
    verify(&lure_methods);
    verify(&illusion_methods);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign actor-utility: %u checks\n", checks);
    return 0;
}
