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

static unsigned char task[0x1c0], source[0x8d], caster[0xe4b], rejected[0xe4b], target[0xe4b], helper[0xe4b];
static unsigned char profile[0x5c9], rejected_profile[4], tiles[4][16][16][12];
static unsigned char observed[8], prepared[8], filtered[8], allies[8], filtered_allies[8], context[8], result[32];
static unsigned char propagation_records[0x220], propagation_types[2][276];
static uint32_t budget[3], order[5] = {2, (uint32_t)-1, 19, 1, 5};
static unsigned spell, kind, next_calls, context_calls, stand_calls, feature_calls, population_calls, finals, cleanups;
static unsigned wait_calls, mana_calls, cast_calls, allowed_calls, restore_calls, moved, metric_calls;
static unsigned assist_next, assist_calls, propagation_stages, propagation_steps, remaining_steps;
static int wait, available_count, filtered_count, remaining, can_cast, stand_available, assist_damage, expected_damage;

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

static unsigned field(unsigned offset) {
    return offset + (spell == 54 ? 0x10 : 0);
}

static unsigned char FAST available(void *a, void *b, unsigned id, void *out) {
    check(a == source && b == source && id == spell);
    put(out, 0, wait);
    return 1;
}

static int THIS count(void *list) {
    if (list == observed)
        return available_count;
    check(list == filtered);
    return filtered_count;
}

static unsigned THIS begin(void *list) {
    if (list == filtered) {
        check(spell == 46);
        assist_next = 0;
        return 19;
    }
    check(list == observed);
    return 9;
}

static void *THIS next(void *list, unsigned cursor) {
    if (list == filtered) {
        check(spell == 46 && cursor == 19);
        return assist_next++ == 0 ? helper : 0;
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
    check(receiver == task && owner == 2 && x == 15 && y == 3 && z == 2 && radius == 8);
    return observed;
}

static void *THIS prepare_context(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2);
    ++context_calls;
    return prepared;
}

static void *THIS prepare_allies(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2 && spell == 54);
    return allies;
}

static void *THIS filter(void *receiver, void *list) {
    check(receiver == task && (list == prepared || (spell == 54 && list == context)));
    return list == prepared ? filtered : filtered_allies;
}

static unsigned char THIS find_stand(void *receiver, void *actor, unsigned selected,
                        int x, int y, int z, void *candidate, uint32_t *visit, void *grant) {
    check(receiver == task && actor == caster && selected == spell && visit == budget);
    check(grant == task + field(0x187) && x == 15 && y == 3 && z == 2 && candidate == target);
    const unsigned old = get(grant, 0);
    check(task[0x8f] ? old == 100 : old == 98);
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

static void THIS cleanup(void *descriptor) {
    check(get(descriptor, 0x35) == (uintptr_t)target);
    ++cleanups;
}

__attribute__((naked)) static void truncate_travel(void) {
    __asm__ volatile("subl $4, %esp\n\tfisttpl (%esp)\n\tpopl %eax\n\tret");
}

struct Feature { int id; double weight; };
static const struct Feature population[] = {{-1,4},{-4,2},{-5,2},{59,4},{62,2},{63,2}};
static const struct Feature stare_target[] = {{-66,1},{60,2},{64,3},{65,3}};
static const struct Feature stare_context[] = {{-59,1},{60,1},{64,1},{65,1}};
static const struct Feature subversion_target[] = {{-6,1},{-7,1},{64,1},{65,1},{-66,11},{70,2}};
static const struct Feature subversion_context[] = {
    {-1,0.5},{-2,0.5},{-6,0.5},{-7,0.5},{59,0.5},{60,0.5},{64,0.5},{65,0.5}
};
static const struct Feature subversion_fallback[] = {{-59,0.5},{60,0.5},{64,0.5},{65,0.5}};

static float features(void *first, void *second, float *input, float *score, unsigned count, ...) {
    const struct Feature *want;
    const int preparing = first == allies;
    if (preparing) {
        check(spell == 54 && count == 6 && second == prepared);
        check(*input == 0 && *score == (float)population_calls);
        want = population;
    } else if (second != prepared) {
        check(first == context && get(second, 0x35) == (uintptr_t)target);
        check(count == (spell == 46 ? 4u : 6u));
        if (spell == 54)
            check(*((unsigned char *)second + 0x25) == 1);
        want = spell == 46 ? stare_target : subversion_target;
    } else if (spell == 54 && filtered_count) {
        check(first == filtered && count == 8);
        want = subversion_context;
    } else {
        check(first == context && count == 4);
        want = spell == 46 ? stare_context : subversion_fallback;
    }
    check(*input == (preparing || spell == 46 ? 0.0f : 20.0f));
    va_list args;
    va_start(args, count);
    for (unsigned i = 0; i < count; ++i)
        check(va_arg(args, double) == want[i].weight && va_arg(args, int) == want[i].id);
    va_end(args);
    if (preparing) {
        *score += 1;
        ++population_calls;
    } else {
        *score += 0.25f;
        ++feature_calls;
    }
    return *score;
}

static int THIS prospective_damage(void *actor, unsigned stance, unsigned combat_value) {
    check(spell == 46 && actor == helper && stance == 0 && combat_value == 9);
    ++assist_calls;
    return assist_damage;
}

static unsigned THIS mode(void *actor) {
    check(spell == 54 && actor == target);
    return 2;
}

static float THIS baseline(void *receiver, void *actor, void *victim, void *own,
                           void *enemy, void *filtered_own, float population_score) {
    check(spell == 54 && receiver == task && actor == caster && victim == target &&
          own == allies && enemy == prepared && filtered_own == filtered_allies);
    check(population_score == (float)population_calls && budget[2] == 4 - finals);
    return 0.5f;
}

static void FAST metric(int feature, int measurement, float weight, float *input, float *score) {
    check(*input == (spell == 46 ? 0 : 20));
    switch (feature) {
    case 129: check(measurement == (spell == 46 ? expected_damage : 114) && weight == (spell == 46 ? 1 : 5)); break;
    case -128:
    case 128: check(feature == (spell == 46 ? -128 : 128) && measurement == 13 && weight == 1); break;
    case 130: check(spell == 54 && measurement == 80 && weight == 3); break;
    case 125: check(spell == 54 && measurement == 3 && weight == 2.5f); break;
    default: check(0);
    }
    *score += 0.25f;
    ++metric_calls;
}

static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score,
                             unsigned count) {
    check(receiver == task && actor == caster && selected == spell && count == 1);
    check(*input == (spell == 46 ? 0 : 20));
    check(*score == (spell == 46 ? 1.0f : (get(caster, 0xe8) < 1024 ? 2.0f : 1.75f)));
    ++finals;
}

static void THIS configure_propagation(void *state, void *type) {
    check(spell == 46 && state && !remaining_steps);
    check(type == propagation_types[propagation_stages % 2]);
}

static void THIS start_propagation(void *state, unsigned id, unsigned flags) {
    check(spell == 46 && state && !flags && id == (propagation_stages % 2 ? 23u : 17u));
    remaining_steps = 2 + propagation_stages++ % 2;
}

static unsigned THIS step_propagation(void *state) {
    check(spell == 46 && state && remaining_steps);
    ++propagation_steps;
    return --remaining_steps == 0;
}

static const uint32_t *THIS snapshot_order(void *actor, void *scratch) {
    check(actor == caster && scratch);
    return order;
}

static void THIS move(void *actor, int x, int y, int z, int delay, int b, int c) {
    check(actor == caster && x == 14 && y == 3 && z == 2 && !b && !c && !task[field(0x19f)]);
    check(delay == 0);
    put(caster, 0x5fc, 2);
    put(caster, 0xb63, 576);
    ++moved;
}

static int THIS ready(void *actor, unsigned selected, unsigned count) {
    check(actor == caster && count == 1);
    if (spell == 46 && selected == 72)
        return 0;
    check(selected == spell);
    return wait_calls++ == 0 ? 2 : 0;
}

static void THIS inventory(void *actor) {
    check(actor == caster);
    ++mana_calls;
}

static int FAST allowed(void *actor, unsigned selected, int x, int y, int z, void *victim) {
    check(actor == caster && selected == spell && x == 14 && y == 3 && z == 2 && victim == target);
    ++allowed_calls;
    return !can_cast;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == spell && get(descriptor, 0x1c) == 1 && get(descriptor, 0x20) == 3 &&
          get(descriptor, 0x24) == 1 && get(descriptor, 0x28) == UINT32_MAX && get(descriptor, 0x2c) == 0);
    check(!restore_calls && !task[field(0x19f)]);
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
    put(caster, 8, UINT32_MAX);
    put(caster, 0x5fc, 0);
    put(caster, 0xe8, 3 * 256);
    put(caster, 0x8f1, 2);
    put(caster, 0x8f5, 1);
    put(target, 0xe4, 60);
    put(target, 0xa0, 0);
    put(target, 0x108, 1);
    next_calls = context_calls = stand_calls = feature_calls = finals = cleanups = metric_calls = 0;
    wait_calls = mana_calls = cast_calls = allowed_calls = restore_calls = moved = 0;
    assist_next = assist_calls = population_calls = propagation_stages = propagation_steps = 0;
    stand_available = filtered_count = 1;
    assist_damage = 5;
    expected_damage = 60;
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
    if (spell == 54) {
        put(caster, 0x8f5, 2);
        prepare(task, source, 0, 8);
        check(!task[0x149] && !context_calls && !population_calls);
        put(caster, 0x8f5, 1);
    }
    available_count = 0;
    prepare(task, source, 0, 8);
    check(!task[0x149] && !context_calls);
    available_count = 2;
    prepare(task, source, 0, 8);
    check(task[0x149] && get(task, 0x14a) == (uintptr_t)caster && get(task, 0x16) == 10 &&
          get(task, spell == 46 ? 0x156 : 0x162) == 9 && context_calls == 1);

    budget[0] = 10;
    budget[2] = 5;
    float score = 13;
    remaining = 0;
    check(!candidate(task, &score, budget, 11) && next_calls == 1 && !stand_calls && score == 13);
    check(!candidate(task, &score, budget, 10) && next_calls == 2 && stand_calls == 1 && budget[2] == 5);
    check(get(task, field(0x15e)) == (uintptr_t)target && get(task, field(0x187)) == 98);
    remaining = 1;
    check(candidate(task, &score, budget, 10) && next_calls == 2 && stand_calls == 2 && finals == 1 && cleanups == 1);
    check(budget[2] == (spell == 46 ? 5u : 4u) && feature_calls == 2 && metric_calls == (spell == 46 ? 2u : 4u));
    ((Save)m->save)(task);
    const unsigned saved = field(0x172);
    check(get(task, saved) == (uintptr_t)target && get(task, saved + 4) == 14 && get(task, saved + 8) == 3 &&
          get(task, saved + 12) == 2 && get(task, saved + 16) == 8);
    check(!candidate(task, &score, budget, 10) && next_calls == 3);
    next_calls = 0;
    stand_available = 0;
    prepare(task, source, 0, 8);
    check(!candidate(task, &score, budget, 10) && finals == 1 && task[0x8f] && get(task, field(0x187)) == 100);
    next_calls = 0;
    stand_available = 1;
    if (spell == 46) {
        put(target, 0x108, 0);
        expected_damage = 45;
    } else {
        filtered_count = 0;
        put(caster, 0xe8, 4 * 256);
    }
    prepare(task, source, 0, 8);
    check(candidate(task, &score, budget, 10) && finals == 2);
    if (spell == 46) {
        check(assist_calls == 1);
        next_calls = 0;
        assist_damage = 7;
        expected_damage = 60;
        prepare(task, source, 0, 8);
        check(candidate(task, &score, budget, 10) && finals == 3 && assist_calls == 2);
    } else {
        check(budget[2] == 3 && population_calls == 3);
    }

    const unsigned issued = field(0x19f);
    task[issued] = 1;
    check(((Lifetime)m->lifetime)(task, 0) == (spell == 46 ? 50 : 52) && !task[issued] && moved == 1);
    put(task, 0x14e, 20);
    check(((Lifetime)m->lifetime)(task, 0) == (spell == 46 ? 54 : 56) && moved == 2);
    check(propagation_steps == (spell == 46 ? 10u : 0u));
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
    check(execute(task, 0, 0, 0) && wait_calls == 6 && cast_calls == 1);
    if (spell == 46) {
        put(target, 0xa0, 1);
        check(!execute(task, 0, 0, 0) && restore_calls == 2 && wait_calls == 6);
    }
    put(target, 0xe4, 0);
    check(!execute(task, 0, 0, 0) && restore_calls == (spell == 46 ? 3u : 2u) && wait_calls == 6);
}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x440000, 0x460000, 0x4e0000, 0x500000,
                             0x510000, 0x520000, 0x570000, 0x590000};
    const uint32_t data[] = {0x5c0000, 0x680000, 0x6b0000, 0x6c0000};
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
    stub(0x40f910, prepare_allies);
    stub(0x40fc40, filter);
    stub(0x4078a0, count);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x40eff0, deadline);
    stub(0x40b130, find_stand);
    stub(0x407600, budget_remaining);
    stub(0x407650, cleanup);
    stub(0x59bee0, truncate_travel);
    stub(0x524ce0, prospective_damage);
    stub(0x51fef0, mode);
    stub(0x40f1b0, baseline);
    stub(0x40eba0, features);
    stub(0x40ea00, metric);
    stub(0x40ec70, final_score);
    stub(0x520790, snapshot_order);
    stub(0x50fd50, move);
    stub(0x464ca0, configure_propagation);
    stub(0x464cb0, start_propagation);
    stub(0x464ec0, step_propagation);
    stub(0x51e530, ready);
    stub(0x51d570, inventory);
    stub(0x40ad00, allowed);
    stub(0x57c6e0, cast);
    stub(0x520b30, restore);
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i) {
        int result_value;
        __asm__ volatile("int $0x80" : "=a"(result_value) : "0"(125), "b"(code[i]),
                          "c"(0x10000), "d"(PROT_READ | PROT_EXEC) : "memory");
        check(result_value == 0);
    }

    global(0x6c5494, 16);
    global(0x6c5498, 16);
    global(0x6c549c, 4);
    global(0x6c54a0, 16 * 16);
    global(0x6c54dc, (uintptr_t)tiles);
    global(0x6b954b, 4);
    global(0x6babd3, 4);
    global(0x6b9577, 10);
    global(0x6bde8d, 15);
    global(0x6baa8a, 40);
    global(0x6be2da, 5);
    global(0x6bf962, 7);
    global(0x6bee1e, 9);
    global(0x6898d0, (uintptr_t)propagation_records);
    global(0x6894a0, (uintptr_t)propagation_types);
    put(propagation_records, 0x200, 17);
    put(propagation_records, 0x210, 23);
    put(propagation_records, 0x214, 1);
    for (unsigned z = 0; z < 4; ++z)
        global(0x6cb8c2 + 4 * z, z * 16 * 16);
    for (unsigned y = 0; y < 16; ++y)
        global(0x6cb942 + 4 * y, y * 16);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0, 1);
    put(caster, 0xc, 3);
    put(caster, 0x10, 2);
    put(caster, 0xec, 8);
    put(caster, 0x174, 2);
    put(caster, 0x56c, 1);
    put(caster, 0x570, 72);
    put(caster, 0x678, (uintptr_t)context);
    put(rejected, 0xa0, 1);
    put(rejected, 0xac, (uintptr_t)rejected_profile);
    put(rejected_profile, 0, 25);
    put(target, 0, 3);
    put(target, 8, 2);
    put(target, 0xc, 3);
    put(target, 0x10, 3);
    put(target, 0x14, 510);
    put(target, 0x18, 94);
    put(target, 0x1c, 39);
    put(target, 0x84, 10);
    put(target, 0x90, 1);
    put(target, 0xf8, 9);
    put(target, 0x778, 1);
    put(target, 0xac, (uintptr_t)profile);
    put(profile, 0, 5);
    put(profile, 0x198, 6);
    put(profile, 0x19c, 60);
    const struct Methods stare = {46, 24, 0x6b93f6, 0x6b93fe, 0x4455f0, 0x445700, 0x445cb0, 0x445cd0, 0x445f20};
    const struct Methods subversion = {54, 27, 0x6baa7e, 0x6baa86, 0x44b080, 0x44b260, 0x44b8c0, 0x44b8e0, 0x44ba90};
    verify(&stare);
    verify(&subversion);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign control-spells: %u checks\n", checks);
    return 0;
}
