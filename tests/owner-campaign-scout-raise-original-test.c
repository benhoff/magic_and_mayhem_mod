#include <stdarg.h>
#include <stdint.h>

#include "rts-controls-freestanding32.h"
#include "campaign-wizard-original.inc"

#define THIS __attribute__((thiscall))
#define FAST __attribute__((fastcall))
typedef void (THIS *Prepare)(void *, void *, void *, int);
typedef unsigned char (THIS *Candidate)(void *, float *, uint32_t *, int);
typedef void (THIS *Save)(void *);
typedef int (FAST *Lifetime)(void *, void *);
typedef unsigned char (THIS *Execute)(void *, unsigned, unsigned, unsigned);

static unsigned checks;
#define check(value) do { assert(value); ++checks; } while (0)

static unsigned char task[0x218], source[0x8d], caster[0xe4b], actors[7][0xe4b];
static unsigned char profiles[2][0x1a0], columns[3][0x294], tiles[5][16][16][12], terrains[2][0x164];
static unsigned char owned[8], opponents[8], context[8];
static uint32_t order[5] = {2,UINT32_MAX,17,3,7}, path[8], budget[3] = {20,1,6};
static uintptr_t dead[2];
static unsigned spell, issued, move_calls, wait_calls, inventory_calls, cast_calls, restore_calls;
static unsigned preparation_visible, scoring_eye, exhaust, busy, allow_cast, corpse_mode, synthetic_profile;
static unsigned begin_owned, begin_enemies, list_cursor, corpse_cursor, scans, stands, profiles_seen, finals;
static unsigned placement_calls, samples, feature_calls, sight_calls, probe_calls, stand_target;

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

static int is_eye(void) { return spell == 22; }

static unsigned char FAST available(void *a, void *b, unsigned selected, void *out) {
    check(a == source && b == source && selected == spell);
    put(out, 0, 7);
    return 1;
}

static void *THIS observed_opponents(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2);
    return opponents;
}

static void *THIS observed_owned(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2);
    return owned;
}

static void *THIS caster_context(void *receiver, void *id) {
    check(!is_eye() && receiver == task && id == context);
    return context;
}

static int THIS deadline(void *receiver, int tick, unsigned kind, void *task_source) {
    check(receiver == task && tick == 9 && kind == (is_eye() ? 16u : 26u) && task_source == source);
    return 10;
}

static unsigned THIS begin(void *list) {
    check(is_eye() && (list == owned || list == opponents));
    list_cursor = 0;
    if (list == owned)
        ++begin_owned;
    else
        ++begin_enemies;
    return 9;
}

static void *THIS next(void *list, unsigned cursor) {
    check(is_eye() && cursor == 9 && (list == owned || list == opponents));
    if (list == opponents)
        return list_cursor++ == 0 ? actors[4] : 0;
    return list_cursor < 4 ? actors[list_cursor++] : 0;
}

static int THIS eye_column(void *receiver, int x) {
    check(is_eye() && receiver == (void *)0x6eaf08 && (x == 9 || x == 6));
    return x == 9 ? 2 : 1;
}

static int THIS sight(void *scratch, int x, int y, int z, int tx, int ty, int tz, unsigned width) {
    check(is_eye() && scratch == task + 0x162 && y == 3 && ty == 3);
    ++sight_calls;
    if (!scoring_eye) {
        check(x == 15 && z == 4 && tx == 10 && tz == 3 && width == 64);
        return preparation_visible;
    }
    check(width == 32 && ((tx == 14 && tz == 4) || (tx == 5 && tz == 3)));
    if (x == 12) {
        check(z == 3);
        return 1;
    }
    check(x == 9 && z == 1);
    return 0;
}

static int THIS placement(void *receiver, int x, int y, int z, void *profile) {
    check(is_eye() && receiver == (void *)0x6c5490 && y == 3 && get(profile, 0) == 2);
    check((x == 14 && (z == 1 || z == 3)) || (x == 5 && z == 2));
    ++placement_calls;
    return 1;
}

static void THIS sample(void *receiver, int i, int *x, int *y, int *z) {
    check(is_eye() && receiver == (void *)0x6c5490 && i == 0);
    *x = 9;
    *y = 3;
    *z = 0;
    ++samples;
}

static int THIS remaining(void *copy) {
    check(!memcmp(copy, budget, sizeof(budget)));
    return exhaust ? 0 : (int)budget[2];
}

static float features(void *left, void *right, float *input, float *score, unsigned n, ...) {
    static const int eye_ids[] = {1,-59}, raise_ids[] = {-1,-4,-5,59,62,63};
    static const double eye_weights[] = {1.5,1}, raise_weights[] = {4,2,2,4,2,2};
    check(left == owned && right == opponents && n == (is_eye() ? 2u : 6u));
    check(*input == (is_eye() ? 4.0f : 0.0f));
    va_list args;
    va_start(args, n);
    for (unsigned i = 0; i < n; ++i)
        check(va_arg(args, double) == (is_eye() ? eye_weights[i] : raise_weights[i]) &&
              va_arg(args, int) == (is_eye() ? eye_ids[i] : raise_ids[i]));
    va_end(args);
    if (!is_eye())
        *score = 0.25f;
    ++feature_calls;
    return *score;
}

static int THIS corpse_count(void *receiver) {
    check(!is_eye() && receiver == (void *)0x6def58);
    return 2 * corpse_mode;
}

static void THIS begin_corpses(void *receiver) {
    check(!is_eye() && receiver == (void *)0x6def58 && corpse_mode);
    corpse_cursor = 0;
}

static void *THIS next_corpse(void *receiver) {
    check(!is_eye() && receiver == (void *)0x6def58 && corpse_mode);
    return corpse_cursor < 2 ? actors[5 + corpse_cursor++] : 0;
}

static void THIS insert_corpse(void *receiver, uintptr_t *end, unsigned count, const uintptr_t *element) {
    check(!is_eye() && receiver == task + 0x1c4 && end >= dead && end < dead + 2 && count == 1);
    check(*element == (uintptr_t)actors[5 + (end - dead)]);
    *end++ = *element;
    put(receiver, 8, (uintptr_t)end);
}

static int THIS ground_available(unsigned range, int x, int y, int z) {
    check(!is_eye() && range == 6 && x == 15 && y == 3 && z == 2);
    ++scans;
    return 0;
}

static int THIS corpse_blocked(void *receiver, int x, int y, int z, unsigned h, unsigned w, unsigned actorId) {
    check(!is_eye() && receiver == (void *)0x6c5490 && x == 5 && y == 3 && z == 2 &&
          h == 2 && w == 3 && (actorId & 0xffff) == 12);
    return 0;
}

static void set_stand(void) {
    path[0] = (uintptr_t)tiles[2][7][8];
    const float travel = 11.9f;
    memcpy(path + 5, &travel, sizeof(travel));
    put(task, 0xd8, (uintptr_t)path);
    put(task, 0xdc, (uintptr_t)(path + 8));
}

static unsigned char THIS find_corpse_stand(void *receiver, void *actor, unsigned selected, int x, int y, int z,
                                           void *target, uint32_t *visit, void *grant) {
    check(!is_eye() && receiver == task && actor == caster && selected == 52 && x == 15 && y == 3 && z == 2);
    check(target == actors[5] && visit == budget && grant == task + 0x1a7);
    check(get(grant, 0) == (stands == 0 ? 50u : 12u) && task[0x8f] == (stands == 0));
    ++stands;
    put(grant, 0, 12);
    task[0x8f] = 0;
    if (exhaust)
        return 0;
    set_stand();
    return 1;
}

static unsigned char THIS find_terrain_stand(void *receiver, void *actor, unsigned selected, int x, int y, int z,
                                            int ax, int ay, int az, uint32_t *visit, void *grant) {
    check(!is_eye() && receiver == task && actor == caster && selected == 52 && x == 15 && y == 3 && z == 2);
    check(ax == 5 && ay == 3 && az == 2 && visit == budget && grant == task + 0x1a7);
    check(get(grant, 0) == 50 && task[0x8f]);
    set_stand();
    return 1;
}

__attribute__((naked)) static void truncate_travel(void) {
    __asm__ volatile("subl $4, %esp\n\tfisttpl (%esp)\n\tpopl %eax\n\tret");
}

static uint32_t THIS random_word(void *receiver) {
    (void)receiver;
    check(!is_eye());
    ++synthetic_profile;
    return 0x80000001u;
}

static void THIS creature_features(void *scratch, unsigned profile, unsigned owner, unsigned mode) {
    check(!is_eye() && scratch && profile == (synthetic_profile ? 14u : 7u) && owner == 2 && mode == 1);
    ++profiles_seen;
}

static float THIS baseline(void *receiver, void *actor, void *scratch, void *seen_owned,
                           void *seen_opponents, void *seen_context, float population) {
    check(!is_eye() && receiver == task && actor == caster && scratch);
    check(seen_owned == owned && seen_opponents == opponents && seen_context == context && population == 0.25f);
    check(budget[2] == (synthetic_profile ? 2u : 3u));
    return synthetic_profile ? 0.5f : 0.75f;
}

static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score, unsigned n) {
    check(receiver == task && actor == caster && selected == spell && n == 1);
    if (is_eye()) {
        check(*input == 4);
        check(finals ? (*score > -0.540001f && *score < -0.539999f) : (*score > 0.009999f && *score < 0.010001f));
        check(budget[2] == (finals ? 4u : 6u));
    } else {
        check(*input == 55 && *score == (synthetic_profile ? 0.5f : 0.75f));
    }
    ++finals;
}

static void THIS scratch(void *address) { check(!is_eye() && address); }

static const uint32_t *THIS snapshot(void *actor, void *scratch_space) {
    check(actor == caster && scratch_space);
    return order;
}

static void THIS move(void *actor, int x, int y, int z, int a, int b, int c) {
    check(actor == caster && x == (is_eye() ? 15 : 8) && y == (is_eye() ? 3 : 7) &&
          z == 2 && !a && !b && !c && !task[issued]);
    put(caster, 8, x);
    put(caster, 0xc, y);
    put(caster, 0x10, z);
    put(caster, 0x5fc, 2);
    put(caster, 0xb63, 512);
    ++move_calls;
}

static int THIS ready(void *actor, unsigned selected, unsigned n) {
    check(actor == caster && selected == spell && n == 1);
    ++wait_calls;
    return busy;
}

static void THIS inventory(void *actor) { check(actor == caster); ++inventory_calls; }

static int FAST allow_ground(void *actor, unsigned selected, int x, int y, int z, int ax, int ay, int az) {
    check(actor == caster && selected == spell && z == 2 && ay == 3);
    if (is_eye()) {
        check(x == 15 && y == 3 && ((ax == 14 && az == 3) || (ax == 5 && az == 2)));
        if (move_calls == 0) {
            ++probe_calls;
            return 0;
        }
        check(ax == 14 && az == 3);
    } else {
        check(x == 8 && y == 7 && ax == 5 && az == 2);
    }
    return !allow_cast;
}

static int FAST allow_corpse(void *actor, unsigned selected, int x, int y, int z, void *target) {
    check(!is_eye() && actor == caster && selected == spell && x == 8 && y == 7 && z == 2 && target == actors[5]);
    return !allow_cast;
}

static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == spell && get(descriptor, 0x1c) == 1 && !task[issued]);
    if (stand_target) {
        check(!is_eye() && get(descriptor, 0x20) == 12);
    } else {
        check(get(descriptor, 0x20) == UINT32_MAX);
        check(get(descriptor, 0x10) == (is_eye() ? 449u : 161u) &&
              get(descriptor, 0x14) == 94 && get(descriptor, 0x18) == (is_eye() ? 51u : 35u));
    }
    ++cast_calls;
}

static void THIS restore(void *actor, unsigned command, int x, int y, int z, unsigned argument) {
    check(actor == caster && command == 2 && x == 15 && y == 1 && z == 3 && argument == 7);
    ++restore_calls;
}

struct Methods {
    unsigned spell, kind, vtable;
    uintptr_t prepare, candidate, save, lifetime, execute;
};

static void initialize(const struct Methods *methods) {
    spell = methods->spell;
    issued = is_eye() ? 0x213 : 0x1c3;
    const unsigned offsets[] = {0,8,12,16,20};
    const uintptr_t functions[] = {methods->prepare,methods->candidate,methods->save,methods->lifetime,methods->execute};
    for (unsigned i = 0; i < 5; ++i)
        check(get((void *)methods->vtable, offsets[i]) == functions[i]);
    memset(task, 0, sizeof(task));
    put(task, 4, methods->kind);
    put(caster, 8, UINT32_MAX);
    put(caster, 0xc, 3);
    put(caster, 0x10, 2);
    put(caster, 0x5fc, 0);
    put(caster, 0xe8, 255);
    finals = move_calls = wait_calls = inventory_calls = cast_calls = restore_calls = 0;
    busy = allow_cast = stand_target = 0;
}

static void verify_eye(const struct Methods *entry) {
    initialize(entry);
    const Prepare prepare = (Prepare)entry->prepare;
    const Candidate candidate = (Candidate)entry->candidate;
    const Save save = (Save)entry->save;
    const Lifetime lifetime = (Lifetime)entry->lifetime;
    const Execute execute = (Execute)entry->execute;
    put(caster, 0x8f5, 5);
    put(caster, 0x8f1, 9);
    prepare(task, source, 0, 9);
    check(!task[0x149] && !task[0x1ea]);
    put(caster, 0x8f1, 10);
    prepare(task, source, 0, 9);
    check(!task[0x149] && task[0x1ea] && begin_enemies == 1 && begin_owned == 1);
    preparation_visible = 1;
    prepare(task, source, 0, 9);
    check(task[0x149] && task[0x1ea] && get(task, 0x1aa) == 2 && get(task, 0x1ae) == 1);
    float score = 123;
    scoring_eye = 1;
    budget[2] = 6;
    check(!candidate(task, &score, budget, 11) && !task[0x1ea] && !placement_calls && get(task, 0x1f3) == 2);
    exhaust = 1;
    check(!candidate(task, &score, budget, 10) && !probe_calls && get(task, 0x1f3) == 2 && score == 123);
    exhaust = 0;
    check(candidate(task, &score, budget, 10) && probe_calls == 1 && budget[2] == 4 && get(task, 0x1ba) == 3);
    save(task);
    check(!memcmp(task + 0x1b2, task + 0x1ce, 28));
    check(candidate(task, &score, budget, 10) && probe_calls == 2 && budget[2] == 2 &&
          get(task, 0x1ef) == 1 && get(task, 0x1b2) == 5);
    check(!candidate(task, &score, budget, 10) && get(task, 0x1ef) == 2 && feature_calls == 2 && samples == 2);
    check(get(task, 0x1ce) == 14 && get(task, 0x1d6) == 3);
    check(lifetime(task, 0) == 39 && move_calls == 1);
    busy = 1;
    check(execute(task, 0, 0, 0) && wait_calls == 1 && inventory_calls == 0);
    busy = 0;
    check(execute(task, 0, 0, 0) && inventory_calls == 1);
    put(caster, 0xe8, 256);
    check(execute(task, 0, 0, 0) && cast_calls == 0);
    put(caster, 0x5fc, 0);
    allow_cast = 1;
    check(execute(task, 0, 0, 0) && task[issued] && cast_calls == 1 && restore_calls == 1);
    check(execute(task, 0, 0, 0) && cast_calls == 1);
}

static void verify_raise(const struct Methods *entry) {
    initialize(entry);
    const Prepare prepare = (Prepare)entry->prepare;
    const Candidate candidate = (Candidate)entry->candidate;
    const Save save = (Save)entry->save;
    const Lifetime lifetime = (Lifetime)entry->lifetime;
    const Execute execute = (Execute)entry->execute;
    put(task, 0x1c8, (uintptr_t)dead);
    put(task, 0x1cc, (uintptr_t)dead);
    put(task, 0x1d0, (uintptr_t)(dead + 2));
    prepare(task, source, 0, 9);
    check(!task[0x149] && !task[0x1a6] && scans == 1);
    corpse_mode = 1;
    prepare(task, source, 0, 9);
    check(task[0x149] && task[0x1a6] && get(task, 0x1cc) == (uintptr_t)(dead + 2));
    float score = 123;
    budget[2] = 4;
    check(!candidate(task, &score, budget, 11) && !task[0x1a6] && !stands);
    exhaust = 1;
    check(!candidate(task, &score, budget, 10) && get(task, 0x1cc) == (uintptr_t)(dead + 1) &&
          get(task, 0x1a7) == 12 && !task[0x8f] && score == 123);
    exhaust = 0;
    check(candidate(task, &score, budget, 10) && score == 0.75f && budget[2] == 3 &&
          get(task, 0x1cc) == (uintptr_t)dead && get(task, 0x166) == (uintptr_t)actors[5]);
    save(task);
    check(!memcmp(task + 0x166, task + 0x186, 32));
    check(candidate(task, &score, budget, 10) && score == 0.5f && budget[2] == 2 &&
          get(task, 0x1ab) == 100 && get(task, 0x166) == 0 && get(task, 0x16a) == 5);
    check(!candidate(task, &score, budget, 10) && get(task, 0x186) == (uintptr_t)actors[5]);
    check(profiles_seen == 2 && finals == 2);
    check(lifetime(task, 0) == 50 && move_calls == 1);
    check(execute(task, 0, 0, 0) && wait_calls == 0 && !inventory_calls);
    put(caster, 0x5fc, 0);
    check(execute(task, 0, 0, 0) && wait_calls == 1 && inventory_calls == 1);
    put(caster, 0xe8, 256);
    put(actors[5], 4, 0);
    check(execute(task, 0, 0, 0) && !cast_calls && !restore_calls);
    put(actors[5], 4, 1);
    check(execute(task, 0, 0, 0) && !cast_calls && !restore_calls);
    allow_cast = 1;
    stand_target = 1;
    check(execute(task, 0, 0, 0) && task[issued] && cast_calls == 1 && restore_calls == 1);
    check(execute(task, 0, 0, 0) && cast_calls == 1);
    save(task);
    check(lifetime(task, 0) == 50 && move_calls == 2 && !task[issued]);
    put(caster, 0x5fc, 0);
    stand_target = 0;
    check(execute(task, 0, 0, 0) && task[issued] && cast_calls == 2 && restore_calls == 2);
}

int main(void) {
    const uintptr_t code[] = {0x400000,0x410000,0x440000,0x450000,0x460000,0x4e0000,0x4f0000,0x500000,
                              0x510000,0x520000,0x530000,0x540000,0x570000,0x590000};
    const uintptr_t data[] = {0x5c0000,0x650000,0x6a0000,0x6b0000,0x6c0000,0x6d0000,0x6e0000};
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
    stub(0x40eff0, deadline);
    stub(0x40fb30, observed_opponents);
    stub(0x40f910, observed_owned);
    stub(0x40fc40, caster_context);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x53e520, eye_column);
    stub(0x4e3660, sight);
    stub(0x4f4900, placement);
    stub(0x4f3840, sample);
    stub(0x407600, remaining);
    stub(0x40eba0, features);
    stub(0x52b210, corpse_count);
    stub(0x52b190, begin_corpses);
    stub(0x52b1a0, next_corpse);
    stub(0x4627e0, insert_corpse);
    stub(0x448f70, ground_available);
    stub(0x4f13f0, corpse_blocked);
    stub(0x40b130, find_corpse_stand);
    stub(0x40b280, find_terrain_stand);
    stub(0x59bee0, truncate_travel);
    stub(0x54e200, random_word);
    stub(0x522250, creature_features);
    stub(0x40f1b0, baseline);
    stub(0x40ec70, final_score);
    stub(0x505db0, scratch);
    stub(0x505f70, scratch);
    stub(0x520790, snapshot);
    stub(0x50fd50, move);
    stub(0x51e530, ready);
    stub(0x51d570, inventory);
    stub(0x40af00, allow_ground);
    stub(0x40ad00, allow_corpse);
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
    global(0x65660c, (uintptr_t)terrains);
    global(0x6eaf08, (uintptr_t)columns);
    global(0x6eaf0c, 3);
    global(0x6eaf10, 3);
    global(0x6b505e, 6);
    global(0x6b5066, 1);
    global(0x6ba4dc, 12);
    global(0x6ba4e4, 1);
    global(0x6aded2, 2);
    global(0x6adefe, 1);
    global(0x6c5c84, 1);
    global(0x6a5fb8 + 0x5c9, 2);
    global(0x6581a4, 1);
    global(0x6581a8, 5);
    global(0x6581ac, 3);
    global(0x6581b0, 2);
    for (unsigned z = 0; z < 5; ++z)
        global(0x6cb8c2 + 4 * z, z * 16 * 16);
    for (unsigned y = 0; y < 16; ++y)
        global(0x6cb942 + 4 * y, y * 16);
    put(terrains[1], 0xb0, 4);
    put(terrains[1], 0xb8, 1);
    put(terrains[1], 0xbc, (uint32_t)-2);
    put(terrains[1], 0xc0, 3);
    put(tiles[2][3][5], 0, 1);
    put(tiles[2][3][14], 0, 1);
    // The high candidate's empty cell is used for placement, then its cast uses the terrain offset.
    put(terrains[0], 0xb8, 1);
    put(terrains[0], 0xbc, (uint32_t)-2);
    put(terrains[0], 0xc0, 3);
    put(tiles[3][3][14], 0, 0);
    put(columns[0], 4, 5);
    put(columns[0], 8, 3);
    put(columns[0], 0xc, 2);
    put(columns[0], 0x10 + 12 * 0x1c, 1);
    columns[0][0x18 + 12 * 0x1c] = 1;
    put(columns[2], 4, 14);
    put(columns[2], 8, 3);
    put(columns[2], 0xc, 1);
    put(columns[2], 0x20c, 1);
    put(source, 0, 1);
    put(source, 0x35, (uintptr_t)caster);
    put(caster, 0, 1);
    put(caster, 0x174, 2);
    put(caster, 0x678, (uintptr_t)context);
    put(caster, 0xa8, 1);
    put(caster, 0xac, (uintptr_t)profiles[0]);
    put(profiles[0], 0xc, 3);
    put(profiles[1], 8, 3);
    put(profiles[1], 0xc, 2);
    for (unsigned i = 0; i < 7; ++i) {
        put(actors[i], 0, i + 7);
        put(actors[i], 4, 1);
        put(actors[i], 8, i == 3 ? 12 : (i == 4 ? 10 : 5));
        put(actors[i], 0xc, 3);
        put(actors[i], 0x10, 2);
        put(actors[i], 0x24 + 2 * 4, 1);
        put(actors[i], 0xa8, i == 3 ? 22 : (i == 6 ? 11 : 7));
        put(actors[i], 0xac, (uintptr_t)profiles[1]);
    }
    const struct Methods eye = {22,16,0x5c56cc,0x4534a0,0x453750,0x453f00,0x453f20,0x454010};
    const struct Methods raise = {52,26,0x5c54f0,0x449020,0x449310,0x449c10,0x449c30,0x449d20};
    verify_eye(&eye);
    verify_raise(&raise);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign scout-raise: %u checks\n", checks);
    return 0;
}
