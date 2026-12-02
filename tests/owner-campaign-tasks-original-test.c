#include <stdint.h>

#include "rts-controls-freestanding32.h"
#include "campaign-task-original.inc"

static void protect_page(uint32_t address) {
    int status;
    __asm__ volatile("int $0x80"
                     : "=a"(status)
                     : "a"(125), "b"(address), "c"(0x10000), "d"(PROT_READ | PROT_EXEC)
                     : "memory");
    assert(status == 0);
}

static void put(void *block, unsigned offset, uint32_t value) {
    memcpy((char *)block + offset, &value, sizeof(value));
}

static uint32_t get(const void *block, unsigned offset) {
    uint32_t result;
    memcpy(&result, (const char *)block + offset, sizeof(result));
    return result;
}

static int keys[15];

static int compare_id(const void *a, const void *b) {
    return keys[*(const unsigned *)a] - keys[*(const unsigned *)b];
}

static void verify_sort(void) {
    typedef void (*Sort)(void *, unsigned, unsigned, int (*)(const void *, const void *));
    uint32_t signature = 2166136261u;
    for (unsigned seed = 0; seed < 32; ++seed) {
        for (unsigned count = 0; count <= 15; ++count) {
            unsigned ids[15];
            for (unsigned i = 0; i < count; ++i) {
                ids[i] = i;
                keys[i] = (int)((i * (seed + 3) + i * i + seed) % 11);
            }
            ((Sort)0x59c02f)(ids, count, sizeof(unsigned), compare_id);
            for (unsigned i = 0; i < count; ++i)
                signature = (signature ^ ids[i]) * 16777619u;
        }
    }
    printf("cell ordering signature %u\n", signature);
}

static unsigned __attribute__((thiscall))
register_features(void *manager, unsigned kind, const void *features) {
    assert((uintptr_t)manager == 0x6c3898 &&
           (kind == 8 || kind == 9 || kind == 12 || kind == 13 || kind == 14));
    uint32_t *words = (void *)get(features, 4);
    assert(words[0] == 7 && words[1] == 12 && words[2] == 17);
    return 115;
}

static void verify_winner(uint32_t address, unsigned scratch, unsigned winner,
                          unsigned words, unsigned kind, uint32_t lifetime) {
    unsigned char task[0x240];
    uint32_t input[] = {7, 12, 17}, saved[4] = {0, 0, 0, 0};
    memset(task, 0, sizeof(task));
    put(task, 4, kind);
    for (unsigned i = 0; i < words; ++i)
        put(task, scratch + i * 4, i == words - 1 ? 74 : 8 + i);
    const unsigned source_vector = scratch + words * 4;
    const unsigned winner_vector = winner + words * 4;
    put(task, source_vector + 4, (uintptr_t)input);
    put(task, source_vector + 8, (uintptr_t)(input + 3));
    put(task, source_vector + 12, (uintptr_t)(input + 3));
    put(task, winner_vector + 4, (uintptr_t)saved);
    put(task, winner_vector + 8, (uintptr_t)(saved + 4));
    put(task, winner_vector + 12, (uintptr_t)(saved + 4));
    typedef void (__attribute__((thiscall)) *Save)(void *);
    ((Save)address)(task);
    for (unsigned i = 0; i < words; ++i) {
        assert(get(task, winner + i * 4) == get(task, scratch + i * 4));
        put(task, scratch + i * 4, 0);
    }
    assert(get(task, winner_vector + 8) == (uintptr_t)(saved + 3));
    assert(memcmp(saved, input, sizeof(input)) == 0);
    input[0] = 0;
    assert(saved[0] == 7);
    if (lifetime) {
        typedef int (__attribute__((thiscall)) *Lifetime)(void *);
        assert(((Lifetime)lifetime)(task) == 74);
        assert(get(task, 0x23) == 115);
    }
}

static void verify_summon_winner(void) {
    unsigned char task[0x280];
    memset(task, 0, sizeof(task));
    put(task, 0x255, 12);
    put(task, 0x259, 74);
    typedef void (__attribute__((thiscall)) *Save)(void *);
    ((Save)0x442660)(task);
    put(task, 0x255, 4);
    put(task, 0x259, 3);
    assert(get(task, 0x25d) == 12 && get(task, 0x261) == 74);
}

static unsigned char interaction_source[0x80], interaction_actor_source[0x80];
static unsigned char interaction_actor[0xe4b];
static unsigned read_actor, interaction_moves, interaction_stops;

static unsigned __attribute__((thiscall)) interaction_begin(void *source) {
    assert(source == interaction_source || source == interaction_actor_source);
    read_actor = 0;
    return 9;
}

static void *__attribute__((thiscall)) interaction_next(void *source, unsigned cursor) {
    assert((source == interaction_source || source == interaction_actor_source) && cursor == 9);
    return read_actor++ ? 0 : interaction_actor;
}

static void __attribute__((thiscall)) interaction_move(void *actor, int x, int y, int z) {
    assert(actor == interaction_actor && x == 62 && y == 7 && z == 2);
    ++interaction_moves;
}

static void __attribute__((thiscall)) interaction_stop(void *actor) {
    assert(actor == interaction_actor);
    ++interaction_stops;
}

static int __attribute__((thiscall)) interaction_remember(void *actor) {
    assert(actor == interaction_actor);
    return 1;
}

static void jump_stub(uint32_t address, uintptr_t replacement) {
    unsigned char *stub = (void *)address;
    stub[0] = 0xe9;
    put(stub, 1, replacement - (uintptr_t)(stub + 5));
}

static void verify_interaction(void) {
    typedef void (__attribute__((thiscall)) *Save)(void *);
    typedef int (__attribute__((thiscall)) *Lifetime)(void *);
    typedef void (__attribute__((thiscall)) *Prepare)(void *, void *, void *, int);
    typedef unsigned (__attribute__((thiscall)) *Execute)(void *, void *, int, void *);
    typedef void (__attribute__((thiscall)) *Complete)(void *, void *);
    unsigned char task[0x19f] = {0}, record[0x47c] = {0}, manager[0x40] = {0};
    const uint32_t words[] = {62, 7, 2, 165, (uintptr_t)interaction_actor,
                              (uintptr_t)interaction_actor_source, (uintptr_t)record};
    put(task, 8, (uintptr_t)interaction_source);
    put(interaction_actor, 0x8e5, 1);
    ((Prepare)0x4408e0)(task, interaction_source, 0, 10);
    assert(task[0x149] == 1 && task[0x192] == 1 && get(task, 0x19b) == 9 && !read_actor);
    put(interaction_source, 0, 1);
    ((Prepare)0x4408e0)(task, interaction_source, 0, 10);
    assert(task[0x149] == 0);
    put(interaction_source, 0, 0);

    memcpy(task + 0x152, words, sizeof(words));
    ((Save)0x4415e0)(task);
    memset(task + 0x152, 0, sizeof(words));
    assert(memcmp(task + 0x16e, words, sizeof(words)) == 0);

    put(record, 0x14, 3);
    put(record, 0x344, 1);
    put(interaction_actor, 0x5fc, 2);
    put(interaction_actor, 0xb63, 512);
    assert(((Lifetime)0x441600)(task) == 267);
    assert(get(task, 0x18a) == (uint32_t)-3 && get(task, 0x18e) == (uint32_t)-1);
    assert(get(record, 8) == 1 && get(interaction_actor, 0x698) == 1);
    assert(get(interaction_actor, 0xbcf) == 62 && interaction_stops == 1 && interaction_moves == 0);
    assert(((Execute)0x441770)(task, 0, 50, 0) & 255);
    assert(get(task, 0x18a) == (uint32_t)-2 && get(task, 0x18e) == 50);
    assert(((Execute)0x441770)(task, 0, 52, 0) & 255);
    assert(get(task, 0x18a) == 0 && get(task, 0x18e) == 52 && interaction_moves == 1);

    put(record, 0x1c, 8);
    put(record, 0x34, 12);
    put(record, 0x24, 19);
    ((Save)0x442040)(task);
    assert(get(record, 8) == 0 && get(record, 0x10) == 3 && get(record, 0x18) == 8 &&
           get(record, 0x30) == 12 && get(record, 0x24) == 0);
    put(record, 8, 2);
    ((Save)0x442040)(task);
    assert(get(record, 8) == 2 && get(record, 0x18) == 8);

    ((Complete)0x564d60)(manager, record);
    assert(get(record, 8) == 1);
    put(record, 0x18, 0);
    put(record, 0x30, 0);
    put(record, 0xc, 2);
    ((Complete)0x564d60)(manager, record);
    assert(get(record, 0xc) == 1 && get(record, 8) == 0 && get(record, 0x18) == 8);
    put(record, 0x18, 0);
    put(record, 0x30, 0);
    ((Complete)0x564d60)(manager, record);
    assert(get(record, 0xc) == 0 && get(record, 8) == 2);
    printf("original interaction methods %u\n", 6);
}

int main(void) {
    const uint32_t pages[] = {0x400000, 0x420000, 0x430000, 0x440000, 0x470000,
                              0x500000, 0x510000, 0x560000, 0x590000, 0x6c0000, 0x6e0000};
    for (unsigned i = 0; i < sizeof(pages) / sizeof(pages[0]); ++i) {
        void *page = (void *)pages[i];
        assert(mmap(page, 0x10000, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == page);
    }
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        memcpy((void *)bodies[i].address, bodies[i].bytes, bodies[i].size);
    // The copy cases fit in the existing winner allocation. Register features
    // through a supplied endpoint outside the original bodies being compared.
    jump_stub(0x476e30, (uintptr_t)register_features);
    jump_stub(0x407920, (uintptr_t)interaction_begin);
    jump_stub(0x4079f0, (uintptr_t)interaction_next);
    jump_stub(0x50fae0, (uintptr_t)interaction_move);
    jump_stub(0x50ab30, (uintptr_t)interaction_stop);
    jump_stub(0x51e790, (uintptr_t)interaction_remember);
    put((void *)0x6c4830, 0, 21);
    for (unsigned i = 0; i < sizeof(pages) / sizeof(pages[0]); ++i)
        protect_page(pages[i]);
    verify_sort();
    verify_winner(0x4269b0, 0x193, 0x1bb, 6, 8, 0x435a90);
    verify_winner(0x426dc0, 0x152, 0x172, 4, 9, 0x437650);
    verify_winner(0x427b30, 0x153, 0x177, 5, 12, 0x43b260);
    verify_winner(0x427f40, 0x153, 0x173, 4, 13, 0x43c390);
    verify_winner(0x428350, 0x158, 0x170, 2, 14, 0x43d410);
    verify_summon_winner();
    verify_interaction();
    for (unsigned i = 0; i < sizeof(bodies) / sizeof(bodies[0]); ++i)
        assert(memcmp((void *)bodies[i].address, bodies[i].bytes, bodies[i].size) == 0);
    printf("original winner and lifetime cases %u\n", 11);
    return 0;
}
