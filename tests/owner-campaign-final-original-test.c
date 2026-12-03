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
typedef unsigned char (THIS *Execute)(void *, unsigned, unsigned, uint32_t *);

static unsigned checks;
#define check(value) do { assert(value); ++checks; } while (0)

static unsigned char task[0x240], source[0x90], group[0x90], actors[3][0xe4b];
static unsigned char profile[0x1a0], context[8], enemies[8], region[0x294];
static unsigned char script[0x47c], binding[0x2c], effect[0x216], effect_head[12];
static uintptr_t installed_effects[1], groups[1], queued_groups[1], block[1024], blocks[2];
static uint32_t order[5] = {2,5,3,2,7}, budget[3] = {20,1,24};
static uint32_t feature_candidate[3] = {1,58,130}, feature_winner[3];
static unsigned kind, spell, cursor, modes, mode, waits, casts, inventory, finals, terms;
static unsigned draws, sights, stopped, moves, risk, busy, denied, funded, completed, restored;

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
static int THIS deadline(void *receiver, int tick, unsigned type, void *list) {
    check(receiver == task && tick == 9 && type == kind && list == source);
    return 10;
}
static unsigned THIS begin(void *list) {
    check(list == source || (kind == 37 && list == enemies) || (kind == 54 && list == group));
    cursor = 0;
    return 9;
}
static void *THIS next(void *list, unsigned token) {
    check(token == 9);
    if (kind == 54 && list == group)
        return cursor < 3 ? actors[cursor++] : 0;
    if (kind == 37 && list == enemies)
        return cursor++ == 0 ? actors[1] : 0;
    check(list == source && (kind == 28 || kind == 11));
    return cursor++ == 0 ? actors[0] : 0;
}
static unsigned char FAST available(void *a, void *b, unsigned selected, void *out) {
    check(a == source && b == source && selected == spell);
    put(out, 0, 7);
    return 1;
}
static const uint32_t *THIS snapshot(void *actor, void *scratch) {
    check(scratch && (actor == actors[0] || (kind == 54 && actor == actors[1])));
    return order;
}
static int THIS placement(void *receiver, unsigned id, void *footprint, int *x, int *y, int *z) {
    check(kind == 28 && receiver == (void *)0x6c5490 && id == 1 && get(footprint, 0) == 3);
    check(*x == 5 && *y == 3 && *z == 2);
    *x = 4;
    return 1;
}
static void *THIS observed_opponents(void *receiver, unsigned owner) {
    check(receiver == task && owner == 2);
    return enemies;
}
static void *THIS observed_context(void *receiver, void *id) {
    check(receiver == task && id);
    if (kind == 11)
        check(id == source);
    if (kind == 37)
        check(id == enemies);
    return context;
}
static int THIS count(void *list) {
    check(list == context || list == enemies);
    return kind == 37 && list == enemies;
}
static void THIS discard_list(void *address) { check(address); }
static void *THIS opposing_near(void *receiver, unsigned owner, int x, int y, int z, int range) {
    check(receiver == task && owner == 2 && x == 15 && y == 3 && z == 2);
    check(range == 6);
    return enemies;
}
static void *THIS teleported_near(void *receiver, unsigned owner, int x, int y, int z, int range) {
    check(kind == 28 && receiver == task && owner == 2 && x == 15 && y == 3 && z == 2 && range == 4);
    return context;
}
static void *THIS current_task(void *actor, unsigned installed) {
    check(actor == actors[0] && installed == (kind != 28));
    return 0;
}
static int THIS motion(void *receiver) {
    check(kind == 28 && receiver == actors[0] + 0xbf3);
    ++modes;
    return mode;
}
static int THIS departure(void *actor, unsigned mode_argument) {
    check(kind == 28 && actor == actors[0] && mode_argument == 1);
    return 3;
}
static int THIS arrival(void *actor, int x, int y, int z, unsigned mode_argument) {
    check(kind == 28 && actor == actors[0] && x == 4 && y == 3 && z == 2 && mode_argument == 1);
    return 5;
}
static void FAST measure(int feature, int value, float weight, float *input, float *score) {
    check(input && score);
    if (kind == 28) {
        static const int ids[] = {55,-55,128};
        static const int values[] = {3,5,5};
        check(terms < 3 && feature == ids[terms] && value == values[terms]);
        check(weight == (terms < 2 ? 2.0f : 1.0f) && *input == 1 && *score == -0.25f);
    } else {
        check(kind == 54 && feature == 128 && weight == 4 && value == 5 && *input == 2);
    }
    ++terms;
}
static float directional_features(void *left, void *right, float *input, float *score, unsigned n, ...) {
    static const int ids[] = {2,4,5,8,13,61};
    static const double weights[] = {2.5,2,2,1,1,2};
    check(kind == 54 && left == group && right == enemies && *input == 2 && n == 6);
    va_list args;
    va_start(args, n);
    for (unsigned i = 0; i < n; ++i)
        check(va_arg(args, double) == weights[i] && va_arg(args, int) == ids[i]);
    va_end(args);
    return *score;
}
static void THIS final_score(void *receiver, void *actor, unsigned selected, float *input, float *score, unsigned n) {
    check(receiver == task && actor == actors[0] && selected == spell);
    if (kind == 28)
        check(n == 1 && *input == 1 && *score == -0.25f);
    else
        check(kind == 54 && n == 2 && *input == 2 && *score > -0.167f && *score < -0.166f);
    ++finals;
}
static int THIS ready(void *actor, unsigned selected, unsigned n) {
    check(actor == actors[0] && selected == spell && n == 1);
    ++waits;
    return busy;
}
static void THIS top_up(void *actor) { check(actor == actors[0]); ++inventory; }
static int FAST allow_actor(void *actor, unsigned selected, int x, int y, int z, void *target) {
    check(actor == actors[0] && selected == spell && x == 15 && y == 3 && z == 2);
    check((kind == 37 && target == actors[1]) ||
          (kind == 54 && (target == actors[0] || target == actors[1])) ||
          (kind == 58 && target == actors[0]));
    return denied;
}
static int FAST allow_ground(void *actor, unsigned selected, int x, int y, int z, int ax, int ay, int az) {
    check(kind == 37 && selected == spell && actor == actors[0] && x == 15 && y == 3 && z == 2);
    check(ax == 5 && ay == 3 && az == 2);
    return denied;
}
static void THIS cast(void *descriptor) {
    check(get(descriptor, 0) == spell && get(descriptor, 0x1c) == 1);
    if (kind == 28) {
        check(get(descriptor, 0x20) == UINT32_MAX &&
              get(descriptor, 0x10) == 160 && get(descriptor, 0x14) == 96 && get(descriptor, 0x18) == 32);
    } else {
        unsigned target = kind == 37 ? 2 : (kind == 54 ? 2 : 1);
        check(get(descriptor, 0x20) == target);
    }
    ++casts;
}
static unsigned char THIS group_has(void *list, unsigned selected) {
    check(kind == 54 && list == group && selected == 3);
    return 1;
}
static void *FAST vector_shift(uintptr_t *first, uintptr_t *last, uintptr_t *dest) {
    check(kind == 54 && first == last && dest + 1 == last);
    return dest;
}
static void THIS vector_destroy(void *vector, uintptr_t *first, uintptr_t *last) {
    check(kind == 54 && vector == task + 0x156 && first + 1 == last);
}
static void THIS queue_scratch(void *scratch) { check(kind == 54 && scratch); }
static void *allocate(unsigned size) {
    check(kind == 54 && (size == sizeof(block) || size == sizeof(blocks)));
    return size == sizeof(block) ? block : blocks;
}
static void THIS queue_iterator(uintptr_t *iterator, uintptr_t *position, uintptr_t *slot) {
    check(kind == 54 && position == block + 512 && slot == blocks + 1);
    iterator[0] = *slot;
    iterator[1] = *slot + sizeof(block);
    iterator[2] = (uintptr_t)position;
    iterator[3] = (uintptr_t)slot;
}
static void *THIS script_binding(void *receiver, const void *key) {
    check(kind == 58 && receiver == (void *)0x6f37f8 && key == script + 0x2cc);
    return binding;
}
static int THIS script_condition(void *receiver, const void *request, int code, void *actor,
                                 int a, int b, int c, int d) {
    check(kind == 58 && receiver == (void *)0x6f3a70 && request == script && code == 4 && actor == actors[0]);
    check(a == -1 && b == 0 && c == -1 && d == -1);
    return 1;
}
static int THIS script_point(void *receiver, const void *key, int *x, int *y, int *z) {
    check(kind == 58 && receiver == (void *)0x6f3a70 && key == script + 0x37c);
    *x = 20;
    *y = -1;
    *z = 3;
    return 1;
}
static void THIS fund(void *actor, unsigned mana) {
    check(kind == 58 && actor == actors[0] && mana == 256 * 5);
    put(actor, 0xe8, mana);
    ++funded;
}
static void THIS complete(void *receiver, const void *request) {
    check(kind == 58 && receiver == (void *)0x6f3a70 && request == script);
    ++completed;
}
static void THIS restore(void *actor, unsigned command, int x, int y, int z, unsigned arg) {
    check(kind == 58 && actor == actors[0] && command == 2 && x == 5 && y == 3 && z == 2 && arg == 7);
    ++restored;
}
static int THIS region_enabled(void *receiver, unsigned selected, unsigned owner) {
    check(kind == 11 && receiver == task && selected == 11 && owner == 2);
    return 1;
}
static unsigned char THIS source_yes(void *list) { check(list == source); return 1; }
static unsigned char THIS source_no(void *list) { check(list == source); return 0; }
static void *THIS commander(void *receiver, unsigned owner) {
    check(kind == 11 && receiver == (void *)0x643a80 && owner == 2);
    return actors[0];
}
static int THIS commander_busy(void *actor) { check(actor == actors[0]); return 0; }
static unsigned THIS random_word(void *receiver) {
    check(kind == 11 && receiver == (void *)0x6a29d8);
    ++draws;
    return 0;
}
static void *THIS world_member(void *receiver) {
    check(kind == 11 && receiver == (void *)0x6def58);
    return actors[0];
}
static int THIS sight(void *scratch, int x, int y, int z, int aimX, int aimY, int aimZ, unsigned range) {
    check(kind == 11 && scratch == task + 0x47 && y == 3 && aimX == 5 && aimY == 3 && aimZ == 3);
    check(x == 15 && z == 4 && range == 64);
    ++sights;
    return 0;
}
static int THIS register_features(void *receiver, unsigned selected, const void *vector) {
    check(kind == 11 && receiver == (void *)0x6c3898 && selected == 11 && vector == task + 0x193);
    check(!memcmp(feature_candidate, feature_winner, sizeof(feature_candidate)));
    return 42;
}
static unsigned char THIS risk_above(void *actor, unsigned threshold) {
    check(kind == 11 && actor == actors[0] && threshold == 8);
    return risk;
}
static unsigned THIS move_mode(void *actor) { check(actor == actors[0]); return 3; }
static unsigned THIS movement_profile(void *list) {
    check(kind == 11 && list == source);
    return 1;
}
static void THIS stop(void *actor, unsigned selected) { check(actor == actors[0] && selected == 3); ++stopped; }
static void THIS move(void *actor, int x, int y, int z, unsigned selected, unsigned movement, unsigned mode_argument) {
    check(kind == 11 && actor == actors[0] && x == 5 && y == 3 && z == 2);
    check(selected == 3 && movement == 1 && mode_argument == 1);
    ++moves;
}

struct Methods {
    unsigned kind, spell, vtable;
    Prepare prepare;
    Candidate candidate;
    Save save;
    Lifetime lifetime;
    Execute execute;
};
#define METHODS(k, s, v, p, c, w, l, e) {k,s,v,(Prepare)p,(Candidate)c,(Save)w,(Lifetime)l,(Execute)e}

static void initialize(const struct Methods *methods) {
    kind = methods->kind;
    spell = methods->spell;
    const unsigned offsets[] = {0,8,12,16,20};
    const uintptr_t functions[] = {(uintptr_t)methods->prepare,(uintptr_t)methods->candidate,
                                  (uintptr_t)methods->save,(uintptr_t)methods->lifetime,
                                  (uintptr_t)methods->execute};
    for (unsigned i = 0; i < 5; ++i)
        check(get((void *)methods->vtable, offsets[i]) == (functions[i] ? functions[i] : 0x4181c0));
    memset(task, 0, sizeof(task));
    memset(source, 0, sizeof(source));
    memset(actors, 0, sizeof(actors));
    put(task, 4, kind);
    put(task, 8, (uintptr_t)source);
    put(task, 0x27, 2);
    put(source, 0, kind != 11);
    put(source, 0x35, (uintptr_t)actors[0]);
    put(profile, 0, 24);
    put(profile, 8, 2);
    put(profile, 0xc, 3);
    put(profile, 0x19c, 48);
    for (unsigned i = 0; i < 3; ++i) {
        put(actors[i], 0, i + 1);
        put(actors[i], 4, 1);
        put(actors[i], 8, i == 0 && kind != 58 ? UINT32_MAX : (i == 0 ? 15 : 3));
        put(actors[i], 0xc, 3);
        put(actors[i], 0x10, 2);
        put(actors[i], 0x1c, 16);
        put(actors[i], 0xac, (uintptr_t)profile);
        put(actors[i], 0xe4, 40);
        put(actors[i], 0xe8, 256);
        put(actors[i], 0x174, 2);
    }
    put(actors[2], 0x778, 1);
    if (kind == 54)
        put(actors[1], 8, UINT32_MAX);
    mode = modes = waits = casts = inventory = finals = terms = busy = denied = 0;
}

static void verify_teleport(const struct Methods *m) {
    initialize(m);
    m->prepare(task, source, 0, 9);
    check(task[0x149] && get(task, 0x152) == 4 && get(task, 0x16) == 10);
    float score = 99;
    mode = 9;
    check(!m->candidate(task, &score, budget, 10) && modes == 1 && score == 99);
    mode = 0;
    check(m->candidate(task, &score, budget, 10) && !task[0x149] && finals == 1 && terms == 3);
    check(!m->candidate(task, &score, budget, 10));
    check(m->lifetime(task, 0) == 32);
    put(actors[0], 0xe8, 255);
    check(m->execute(task, 0, 0, budget) && inventory == 1 && !casts);
    put(actors[0], 0xe8, 256);
    check(m->execute(task, 0, 0, budget) && task[0x166] && casts == 1 && get(task, 0x152) == 5);
    check(m->execute(task, 0, 0, budget) && casts == 1 && waits == 2);
}

static void verify_lightning(const struct Methods *m) {
    initialize(m);
    put(effect_head, 0, (uintptr_t)effect_head);
    global(0x6898e4, (uintptr_t)effect_head);
    m->prepare(task, source, 0, 9);
    check(task[0x149] && get(task, 0x14e) == 7 && get(task, 0x16) == 10);
    float score = 99;
    check(m->candidate(task, &score, budget, 10) && score == 1 && get(task, 0x162) == (uintptr_t)actors[1]);
    m->save(task);
    check(get(task, 0x16a) == (uintptr_t)actors[1] && get(task, 0x16e) == 0);
    check(m->lifetime(task, 0) == 23);
    busy = 1;
    check(m->execute(task, 0, 0, budget) && !casts);
    busy = 0;
    check(m->execute(task, 0, 0, budget) && task[0x172] && casts == 1);
    put(actors[1], 0xe4, 0);
    check(!m->execute(task, 0, 0, budget) && casts == 1);
    put(effect, 4, 1);
    put(effect, 8, 5);
    put(effect, 0xc, 3);
    put(effect, 0x10, 2);
    put(effect, 0x4c, 69);
    put(effect, 0x212, 1);
    installed_effects[0] = (uintptr_t)effect;
    put(task, 0x177, (uintptr_t)installed_effects);
    put(task, 0x17b, (uintptr_t)(installed_effects + 1));
    denied = 1;
    check(!m->candidate(task, &score, budget, 10) && get(task, 0x17b) == (uintptr_t)installed_effects);
    put(task, 0x166, (uintptr_t)effect);
    m->save(task);
    check(!get(task, 0x16a) && get(task, 0x16e) == (uintptr_t)effect);
    check(m->lifetime(task, 0) == 23 && m->execute(task, 0, 0, budget) && casts == 1);
    put(effect, 4, 0);
    check(!m->execute(task, 0, 0, budget));
}

static void verify_haste(const struct Methods *m) {
    initialize(m);
    groups[0] = (uintptr_t)group;
    global(0x69061e, (uintptr_t)groups);
    global(0x690622, (uintptr_t)(groups + 1));
    put(task, 0x15a, (uintptr_t)queued_groups);
    put(task, 0x15e, (uintptr_t)(queued_groups + 1));
    put(task, 0x162, (uintptr_t)(queued_groups + 1));
    m->prepare(task, source, 0, 9);
    check(task[0x149] && queued_groups[0] == (uintptr_t)group && get(task, 0x16) == 10);
    float score = 99;
    check(m->candidate(task, &score, budget, 10) && get(task, 0x166) == (uintptr_t)group && finals == 1);
    check(!m->candidate(task, &score, budget, 10) && terms == 1);
    m->save(task);
    check(get(task, 0x196) == 2 && block[512] == (uintptr_t)actors[0] && block[513] == (uintptr_t)actors[1]);
    check(m->lifetime(task, 0) == 43);
    put(actors[0], 0xe8, 5 * 256);
    denied = 1;
    check(m->execute(task, 0, 0, budget) && !casts && get(task, 0x196) == 2 && block[514] == (uintptr_t)actors[0]);
    denied = 0;
    check(m->execute(task, 0, 0, budget) && task[0x19e] && casts == 1 && get(task, 0x19a) == 10);
    check(m->execute(task, 0, 0, budget) && casts == 1 && get(task, 0x19a) == 9 && waits == 2);
}

static void verify_script(const struct Methods *m) {
    initialize(m);
    global(0x6f3a70, (uintptr_t)script);
    global(0x6f3a74, 1);
    global(0x6f3a78, 1);
    put(script, 4, 1);
    const float priority = 0.625f;
    memcpy(script + 0x2f4, &priority, sizeof(priority));
    put(script, 0x354, spell);
    put(script, 0x358, 2);
    put(binding, 0x28, 1);
    put(actors[0], 0x56c, 2);
    put(actors[0], 0x570, spell);
    put(actors[0], 0x574, spell);
    m->prepare(task, source, 0, 9);
    check(!task[0x149]);
    put(actors[0], 0x8e5, 1);
    m->prepare(task, source, 0, 9);
    check(task[0x149] && task[0x19e]);
    float score = 99;
    check(m->candidate(task, &score, budget, 10) && score == priority && waits == 2);
    check(get(task, 0x17e) == 4 && get(task, 0x182) == 15 && get(task, 0x176) == (uintptr_t)script);
    m->save(task);
    check(get(task, 0x17e) == 0 && get(task, 0x19a) == (uintptr_t)script);
    put(script, 0x358, 3);
    put(script, 0x3a0, 1);
    m->prepare(task, source, 0, 9);
    check(m->candidate(task, &score, budget, 10) && score == priority && waits == 2);
    check(!m->candidate(task, &score, budget, 10));
    m->save(task);
    check(get(task, 0x17a) == (uintptr_t)actors[0] && get(task, 0x18a) == 15);
    check(m->lifetime(task, 0) == 20);
    check(m->execute(task, 0, 0, budget) && task[0x1bb] && funded == 1 && completed == 1 && restored == 1);
    check(m->execute(task, 0, 0, budget) && casts == 1 && waits == 3);
}

static void verify_region(const struct Methods *m) {
    initialize(m);
    m->prepare(task, source, 0, 9);
    check(task[0x149] && task[0x1a3] && get(task, 0x14a) == 5 && get(task, 0x16) == 10);
    float score = 99;
    check(!m->candidate(task, &score, budget, 11) && !draws);
    check(!m->candidate(task, &score, budget, 10) && draws == 5 && sights == 5 && score == 99);
    check(get(task, 0x14a) == 0 && get(task, 0x1c0) == 0);
    put(task, 0x153, 0);
    put(task, 0x157, 5);
    put(task, 0x15b, 3);
    put(task, 0x15f, 2);
    put(task, 0x163, 8);
    put(task, 0x167, 31);
    put(task, 0x16f, (uintptr_t)feature_candidate);
    put(task, 0x173, (uintptr_t)(feature_candidate + 3));
    put(task, 0x177, (uintptr_t)(feature_candidate + 3));
    put(task, 0x197, (uintptr_t)feature_winner);
    put(task, 0x19b, (uintptr_t)(feature_winner + 3));
    put(task, 0x19f, (uintptr_t)(feature_winner + 3));
    m->save(task);
    check(get(task, 0x17f) == 5 && get(task, 0x187) == 2 && get(task, 0x18b) == 8);
    check(m->lifetime(task, 0) == 31 && get(task, 0x23) == 42);
    risk = 1;
    check(!m->execute(task, 0, 0, budget) && stopped == 1 && budget[2] == 16);
    risk = 0;
    order[0] = 0;
    check(m->execute(task, 0, 0, budget) && moves == 1 && budget[2] == 8);
}

int main(void) {
    const uintptr_t code[] = {0x400000,0x410000,0x420000,0x430000,0x440000,0x450000,
                              0x460000,0x470000,0x4e0000,0x4f0000,0x500000,0x510000,
                              0x520000,0x540000,0x560000,0x570000,0x590000};
    const uintptr_t data[] = {0x5c0000,0x5e0000,0x640000,0x680000,0x690000,0x6a0000,
                              0x6b0000,0x6c0000,0x6d0000,0x6e0000,0x6f0000};
    attach_exception_segment();
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i)
        check(mmap((void *)code[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)code[i]);
    for (unsigned i = 0; i < sizeof(data) / sizeof(data[0]); ++i)
        check(mmap((void *)data[i], 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE |
                   MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void *)data[i]);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        memcpy((void *)bodies[i].address, bodies[i].bytes, bodies[i].size);
    stub(0x40eff0, deadline);
    stub(0x407920, begin);
    stub(0x4079f0, next);
    stub(0x40a950, available);
    stub(0x520790, snapshot);
    stub(0x4f5230, placement);
    stub(0x40fb30, observed_opponents);
    stub(0x40fc40, observed_context);
    stub(0x4078a0, count);
    stub(0x407650, discard_list);
    stub(0x4100b0, opposing_near);
    stub(0x40ff50, teleported_near);
    stub(0x411ab0, teleported_near);
    stub(0x522770, current_task);
    stub(0x54de10, motion);
    stub(0x523240, departure);
    stub(0x523360, arrival);
    stub(0x40ea00, measure);
    stub(0x40eba0, directional_features);
    stub(0x40ec70, final_score);
    stub(0x51e530, ready);
    stub(0x51d570, top_up);
    stub(0x40ad00, allow_actor);
    stub(0x40af00, allow_ground);
    stub(0x57c6e0, cast);
    stub(0x407bc0, group_has);
    stub(0x42f220, vector_shift);
    stub(0x42a590, vector_destroy);
    stub(0x42d0f0, queue_scratch);
    stub(0x597850, allocate);
    stub(0x462a60, queue_iterator);
    stub(0x56cfe0, script_binding);
    stub(0x5654e0, script_condition);
    stub(0x56ba90, script_point);
    stub(0x507f00, fund);
    stub(0x564d60, complete);
    stub(0x520b30, restore);
    stub(0x40eed0, region_enabled);
    stub(0x40aa40, source_yes);
    stub(0x40aa90, source_yes);
    stub(0x40ab60, source_no);
    stub(0x466870, commander);
    stub(0x52a3a0, commander_busy);
    stub(0x54e200, random_word);
    stub(0x52a710, world_member);
    stub(0x4e3660, sight);
    stub(0x476e30, register_features);
    stub(0x52a430, risk_above);
    stub(0x52a410, move_mode);
    stub(0x40ac70, movement_profile);
    stub(0x50fef0, stop);
    stub(0x50fd50, move);
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i) {
        int result;
        __asm__ volatile("int $0x80" : "=a"(result) : "0"(125), "b"(code[i]), "c"(0x10000),
                          "d"(PROT_READ | PROT_EXEC) : "memory");
        check(result == 0);
    }
    global(0x6c5494, 16);
    global(0x6c5498, 16);
    global(0x6c549c, 5);
    global(0x6c1855, 4);
    global(0x6bad57, 1);
    global(0x6bdd30, 6);
    global(0x6bdd38, 1);
    global(0x6bdd3c, 2);
    global(0x6bde8d, 40);
    global(0x6bde91, 3);
    global(0x6bf962, 1);
    global(0x6bfab3, 3);
    global(0x5e147c, 5);
    global(0x6b1270 + 82 * 0x2d1, 5);
    global(0x6eaf08, (uintptr_t)region);
    global(0x6eaf0c, 1);
    global(0x6eaf10, 1);
    global(0x6a5fb8, 2);
    put(region, 4, 5);
    put(region, 8, 3);
    put(region, 0xc, 2);
    const struct Methods teleport = METHODS(28,55,0x5c565c,0x451010,0x4511a0,0,0x451730,0x451750);
    const struct Methods lightning = METHODS(37,72,0x5c5448,0x444990,0x444b70,0x445350,0x445370,0x445390);
    const struct Methods haste = METHODS(54,82,0x5c5838,0x45d980,0x45db60,0x45df20,0x45e1e0,0x45e2c0);
    const struct Methods scripted = METHODS(58,82,0x5c549c,0x446820,0x4468a0,0x446f60,0x446f80,0x447070);
    const struct Methods regional = METHODS(11,0,0x5c59f8,0x438b90,0x438c70,0x427650,0x439b40,0x439b70);
    verify_teleport(&teleport);
    verify_lightning(&lightning);
    verify_haste(&haste);
    verify_script(&scripted);
    verify_region(&regional);
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        check(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original campaign final: %u checks\n", checks);
    return 0;
}
