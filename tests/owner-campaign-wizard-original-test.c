#include <stdint.h>

#include "rts-controls-freestanding32.h"
#include "campaign-wizard-original.inc"

#define THIS __attribute__((thiscall))
#define FAST __attribute__((fastcall))

typedef void (THIS *Prepare)(void *, void *, void *, int);
typedef unsigned char (THIS *Candidate)(void *, float *, void *, int);
typedef void (THIS *Save)(void *);
typedef int (THIS *Lifetime)(void *);

static unsigned check_count;
#define check(value) do { assert(value); ++check_count; } while (0)

static unsigned char cure[0x163], sphere[0x1a4], allocation[0x1a4];
static unsigned char source[0x8d], caster[0xe4b], target[0xe4b], profile[0x5c9];
static unsigned char list[0x8d], context[0x8d], expanded[0x8d], world[0x4a8];
static uint32_t order[5] = {2, 17, 15, 2, 1};
static int permit_allocation, wait, accessible, list_count, next_calls, count_calls;
static int assigned, propagated, position_calls;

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

static void attach_exception_segment(void) {
    static uint32_t thread[1024];
    struct { uint32_t index, base, limit, flags; } descriptor = {~0u, (uintptr_t)thread, 0xfffff, 0x51};
    int result;
    __asm__ volatile("int $0x80" : "=a"(result) : "0"(243), "b"(&descriptor) : "memory");
    assert(!result);
    const unsigned short selector = (unsigned short)((descriptor.index << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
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

static void *allocate(unsigned size) {
    check(size == 0x163 || size == 0x1a4);
    return permit_allocation ? allocation : 0;
}

static unsigned char FAST available(void *a, void *b, unsigned spell, void *out) {
    check(a == source && b == source && (spell == 41 || spell == 73));
    put(out, 0, wait);
    return accessible;
}

static void *THIS ally_list(void *task, unsigned owner) {
    check(task == cure && owner == 2);
    return list;
}

static void *THIS opponent_list(void *task, unsigned owner, int x, int y, int z, unsigned observer) {
    check(task == sphere && owner == 2 && x == 15 && y == 3 && z == 2 && observer == 4);
    return list;
}

static int THIS iterable_count(void *collection) {
    check(collection == list);
    return list_count;
}

static unsigned THIS begin(void *collection) {
    check(collection == list);
    return 9;
}

static void *THIS next(void *collection, unsigned cursor) {
    check(collection == list && cursor == 9);
    return ++next_calls & 1 ? target : 0;
}

static void *THIS opponent_context(void *task, unsigned owner) {
    check(task == sphere && owner == 2);
    return context;
}

static void *THIS expand_context(void *task, void *collection) {
    check(task == sphere && collection == context);
    return expanded;
}

static int THIS deadline(void *task, int tick, unsigned kind, void *task_source) {
    check(tick == 8 && task_source == source &&
          ((task == cure && kind == 21) || (task == sphere && kind == 38)));
    return 10;
}

static unsigned THIS probe(void *task, void *who, unsigned spell, int x, int y, int z,
                           void *aim, void *budget, int *grant) {
    check(task == sphere && who == caster && spell == 73 && aim == target &&
          x == 15 && y == 3 && z == 2 && get(budget, 8) == 12);
    check(get(task, 0x18b) == (count_calls ? 22u : 25u) && *grant == (count_calls ? 22 : 25));
    *grant -= count_calls ? 0 : 3;
    return 0;
}

static int THIS remain(void *budget) {
    check(get(budget, 8) == 12);
    return count_calls++ ? 5 : 0;
}

static void THIS propagation_list(void *scratch, void *entry) {
    check(scratch && entry == (void *)0x650000);
}

static void THIS propagation_start(void *scratch, unsigned key, int phase) {
    check(scratch && key == 17 && phase == 0);
}

static int THIS propagation_step(void *scratch) {
    check(scratch != 0);
    return ++propagated == 3;
}

static void *THIS snapshot(void *actor, void *temporary) {
    check(actor == caster && temporary);
    ++assigned;
    return order;
}

static void THIS move_to_stand(void *actor, int x, int y, int z, int a, int b, int c) {
    check(actor == caster && assigned == 1 && x == 15 && y == 3 && z == 2 && !a && !b && !c);
    put(caster, 0x5fc, 2);
    put(caster, 0xb63, 512);
    ++position_calls;
}

static int __attribute__((stdcall)) squared(int sx, int sy, int sz, int tx, int ty, int tz) {
    check(position_calls == 1 && sx == 496 && sy == 112 && sz == 32 &&
          tx == 502 && ty == 65 && tz == 54);
    return 2304;
}

static void *THIS identity(void *destination, int value) {
    put(destination, 0, value);
    return destination;
}

static int THIS word(void *coordinate) {
    return get(coordinate, 0);
}

static int truncate_distance(void) {
    int result;
    __asm__ volatile("fisttpl %0" : "=m"(result));
    return result;
}

static void verify_factory(void) {
    typedef void *(*Factory)(void);
    const uint32_t entries[] = {0x41bbf0, 0x41c880};
    const unsigned kinds[] = {21, 38};
    const uint32_t tables[] = {0x5c5480, 0x5c5528};
    for (unsigned i = 0; i < 2; ++i) {
        permit_allocation = 0;
        check(!((Factory)entries[i])());
        permit_allocation = 1;
        memset(allocation, 0, sizeof(allocation));
        check(((Factory)entries[i])() == allocation);
        check(get(allocation, 4) == kinds[i] && get(allocation, 0) == tables[i] &&
              get(allocation, 0x23) == UINT32_MAX);
    }
}

static void verify_preparation(void) {
    const uint32_t methods[] = {0x446150, 0x44a3e0};
    unsigned char *tasks[] = {cure, sphere};
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0x8, 15);
    put(caster, 0xc, 3);
    put(caster, 0x10, 2);
    put(caster, 0x174, 2);
    put(caster, 0x95a, 1);
    for (unsigned i = 0; i < 2; ++i) {
        Prepare prepare = (Prepare)methods[i];
        unsigned char *task = tasks[i];
        put(task, 4, i == 0 ? 21 : 38);
        put(source, 0, 1);
        put(source, 0x39, 1);
        task[0x149] = 1;
        prepare(task, source, 0, 8);
        check(!task[0x149]);
        put(source, 0x39, 0);
        accessible = 1;
        wait = 0x7fffffff;
        prepare(task, source, 0, 8);
        check(!task[0x149] && get(task, 0x14e) == 0x7fffffff);
        wait = 7;
        list_count = 0;
        prepare(task, source, 0, 8);
        check(!task[0x149] && get(task, 0x152) == (uintptr_t)list);
        list_count = 2;
        prepare(task, source, 0, 8);
        check(task[0x149] && get(task, 0x156) == 9 && get(task, 0x16) == 10);
    }
    check(sphere[0x18a] && get(sphere, 0x15a) == (uintptr_t)context &&
          get(sphere, 0x15e) == (uintptr_t)expanded);
}

static void verify_candidates(void) {
    float score = 13;
    uint32_t budget[] = {50, 0, 12};
    Candidate find_cure = (Candidate)0x446210, find_sphere = (Candidate)0x44a500;
    check(!find_cure(cure, &score, budget, 11) && get(cure, 0x15a) == (uintptr_t)target);
    put(target, 0x7c, 1);
    next_calls = 0;
    check(!find_cure(cure, &score, budget, 10) && !get(cure, 0x15a) && next_calls == 2);
    next_calls = 0;
    check(!find_sphere(sphere, &score, budget, 8) && !sphere[0x18a] &&
          get(sphere, 0x162) == (uintptr_t)target && get(sphere, 0x18b) == 22 && next_calls == 1);
    check(!find_sphere(sphere, &score, budget, 8) &&
          !get(sphere, 0x162) && get(sphere, 0x18b) == 25 && next_calls == 2);
    check(score == 13 && budget[2] == 12 && count_calls == 2);
}

static void verify_winner_and_lifetime(void) {
    const uint32_t winner[] = {(uintptr_t)target, 15, 3, 2, 7};
    put(cure, 0x15a, (uintptr_t)target);
    ((Save)0x4465f0)(cure);
    put(cure, 0x15a, 0);
    check(get(cure, 0x15e) == (uintptr_t)target);
    memcpy(sphere + 0x162, winner, sizeof(winner));
    ((Save)0x44aca0)(sphere);
    memset(sphere + 0x162, 0, sizeof(winner));
    check(!memcmp(sphere + 0x176, winner, sizeof(winner)));

    put(target, 0xac, (uintptr_t)profile);
    put(profile, 0x19c, 24);
    put(target, 0x1c, 18);
    global(0x6b873a, 3);
    global(0x6c549c, 4);
    global(0x5e147c, 9);
    cure[0x162] = 1;
    check(((Lifetime)0x446600)(cure) == 21 && !cure[0x162]);
    global(0x6b873a, 0);
    global(0x6898d0, (uintptr_t)world);
    global(0x6894a0, 0x650000);
    put(world, 0x4a0, 17);
    check(((Lifetime)0x446600)(cure) == 15 && propagated == 3);
    global(0x6898d0, 0u - 0x4a0u);
    check(((Lifetime)0x446600)(cure) == 12 && propagated == 3);

    put(profile, 0x198, 10);
    put(target, 0x14, 492);
    put(target, 0x18, 55);
    put(target, 0x1c, 30);
    global(0x6be156, 8);
    sphere[0x1a3] = 1;
    check(((Lifetime)0x44acc0)(sphere) == 22 && !sphere[0x1a3] &&
          !memcmp(sphere + 0x18f, order, sizeof(order)));
    assigned = 0;
    position_calls = 0;
    put(sphere, 0x14e, 30);
    check(((Lifetime)0x44acc0)(sphere) == 36);
}

int main(void) {
    const uint32_t code[] = {0x400000, 0x410000, 0x420000, 0x440000, 0x460000, 0x4d0000,
                             0x4e0000, 0x500000, 0x520000, 0x590000};
    const uint32_t data[] = {0x5e0000, 0x680000, 0x6b0000, 0x6c0000};
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i)
        check(mmap((void *)code[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)code[i]);
    for (unsigned i = 0; i < sizeof(data) / sizeof(data[0]); ++i)
        check(mmap((void *)data[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)data[i]);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        memcpy((void *)bodies[i].address, bodies[i].bytes, bodies[i].size);

    stub(0x597850, allocate);
    const uint32_t init[] = {0x4e1360, 0x41b2f0, 0x41b010, 0x461550, 0x4df200};
    for (unsigned i = 0; i < sizeof(init) / sizeof(init[0]); ++i)
        returning(init[i], 0);
    const uint32_t constructors[] = {0x429b60, 0x429c60, 0x429d70, 0x429e70};
    for (unsigned i = 0; i < sizeof(constructors) / sizeof(constructors[0]); ++i)
        returning(constructors[i], 12);
    returning(0x4296c0, 4);
    stub(0x40a950, available);
    stub(0x40f9e0, ally_list);
    stub(0x40ff50, opponent_list);
    stub(0x40fb30, opponent_context);
    stub(0x40fc40, expand_context);
    stub(0x4078a0, iterable_count);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x40eff0, deadline);
    stub(0x40b130, probe);
    stub(0x407600, remain);
    stub(0x464ca0, propagation_list);
    stub(0x464cb0, propagation_start);
    stub(0x464ec0, propagation_step);
    stub(0x520790, snapshot);
    stub(0x50fd50, move_to_stand);
    stub(0x40a710, squared);
    stub(0x59bee0, truncate_distance);
    const uint32_t constructors_for_coordinates[] = {
        0x40e290, 0x40e8a0, 0x40eeb0, 0x4114c0, 0x411500, 0x411530
    };
    for (unsigned i = 0; i < sizeof(constructors_for_coordinates) / sizeof(constructors_for_coordinates[0]); ++i)
        stub(constructors_for_coordinates[i], identity);
    stub(0x414860, word);
    stub(0x414870, word);
    stub(0x414880, word);
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i) {
        int result;
        __asm__ volatile("int $0x80" : "=a"(result) : "0"(125), "b"(code[i]), "c"(0x10000),
                          "d"(PROT_READ | PROT_EXEC) : "memory");
        check(result == 0);
    }
    attach_exception_segment();
    global(0x6be001, 4);
    verify_factory();
    verify_preparation();
    verify_candidates();
    verify_winner_and_lifetime();
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign wizard: %u checks\n", check_count);
    return 0;
}
