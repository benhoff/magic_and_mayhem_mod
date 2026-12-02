#include "rts-controls-freestanding32.h"
#include "hostile-original-image.h"

typedef unsigned u32;
typedef unsigned char u8;
typedef void* HANDLE;
#define THIS __attribute__((thiscall))
static int selection_only, world_ready;
static u32 last_error;
static u32 GetLastError(void) { return last_error; }
static void SetLastError(u32 error) { last_error = error; }
static int world(void) { last_error = 17; return world_ready; }
static int same(u32 p, const u8* bytes, u32 size) {
    return !memcmp((const void*)p, bytes, size);
}

static u32 get(const void* value) {
    const u8* p = value;
    return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static void put(void* value, u32 n) {
    u8* p = value;
    p[0] = n;
    p[1] = n >> 8;
    p[2] = n >> 16;
    p[3] = n >> 24;
}

extern u32 GetEnvironmentVariableA(const char*, char*, u32);
extern HANDLE CreateFileA(const char*, u32, u32, void*, u32, u32, HANDLE);
extern int WriteFile(HANDLE, const void*, u32, u32*, void*);
extern int CloseHandle(HANDLE);
#include "../runtime/rts-controls/spell_readiness.h"

enum { CASES = 8192, POOL_LIMIT = 125, CURSOR_BYTES = 16 };
static u8 actor[READINESS_ACTOR_BYTES], saved_actor[READINESS_ACTOR_BYTES];
static u8 pool[POOL_LIMIT][READINESS_ACTOR_BYTES], saved_pool[sizeof(pool)];
static u32 definition;
static u32 seed = 173;

static u32 sample(void) {
    seed = seed * 1664525u + 1013904223u;
    return seed;
}

static u8* inventory_item(u32 i) {
    return actor + READINESS_INVENTORY + i * READINESS_ITEM_BYTES;
}

static u32 set_up(u32 n, u32 spell, u32* pool_size) {
    const u32 variant = n % 16;
    const u32 kinds[] = {0, 24, 25, 26, 17, 1, 27, ~0u};
    definition = kinds[n / 16 % 8];
    const u32 owner = n / 128 % 8;
    u32 cost = sample() % 201, maximum = sample() % 240;
    u32 count = n / 16 % 6, mana = sample() >> 16;
    u32 rate = sample() % 9 - 2, period = (sample() >> 24) + 1;
    *pool_size = n % 97 == 0 ? POOL_LIMIT : n % 10;
    if (variant >= 11) {
        cost = sample();
        maximum = sample();
        count = sample();
        mana = sample();
        rate = sample();
        period = sample();
    } else {
        switch (variant) {
        case 0:
            cost = 0x80000000u;
            maximum = 0x7fffffffu;
            break;
        case 1:
            cost = maximum = 51;
            count = 1;
            mana = cost << 8;
            break;
        case 2:
        case 3:
        case 4:
        case 5:
            cost = maximum = 12;
            count = 1;
            mana = 1;
            rate = 3;
            period = 5;
            definition = variant == 4 ? 17 : kinds[n / 16 % 4];
            *pool_size = variant == 5 ? 0 : 3;
            break;
        case 6:
        case 8:
        case 10:
            cost = maximum = 0x7fffff;
            count = 1;
            mana = 0;
            rate = variant == 8 ? 0x800000u : 5;
            period = variant == 10 ? 0x80000001u : 5;
            definition = kinds[n / 16 % 4];
            *pool_size = 3;
            break;
        case 7:
            cost = maximum = 0x80000000u;
            count = 1;
            mana = 0;
            break;
        }
    }

    memset(actor, 0x4b, sizeof(actor));
    put(actor + READINESS_DEFINITION, (u32)&definition);
    put(actor + READINESS_OWNER, owner);
    put(actor + READINESS_MANA, mana);
    put(actor + READINESS_MAX_MANA, maximum);
    for (u32 j = 0; j < READINESS_ITEM_COUNT; ++j) {
        u8* item = inventory_item(j);
        put(item, sample() % 3 ? 19 : 18);
        put(item + READINESS_ITEM_MAGNITUDE, variant >= 11 ? sample() : sample() % 6);
        put(item + 0xc, sample());
        put(item + READINESS_ITEM_AVAILABLE, variant == 9 || variant >= 11 ? sample() >> 30 : 0);
    }
    if (variant == 2) {
        u8* item = inventory_item(READINESS_ITEM_COUNT - 1);
        put(item, READINESS_MANA_ITEM);
        put(item + READINESS_ITEM_AVAILABLE, 0xffffffffu);
        put(item + READINESS_ITEM_MAGNITUDE, 12);
        put(item + 0xc, 0); /* Availability alone admits the last item's mana. */
    }
    const u32 bytes = *pool_size * READINESS_ACTOR_BYTES;
    memset(pool, 0x72, bytes);
    for (u32 i = 0; i < *pool_size; ++i) {
        u8* producer = pool[i];
        const u32 v = sample();
        put(producer + READINESS_ACTIVE, v & 0x8000u);
        put(producer + READINESS_HEALTH, v & 0x80000000u);
        put(producer + READINESS_PRODUCING, v & 0x20000u);
        put(producer + READINESS_OWNER, (v >> 19) % 8);
        if ((variant >= 3 && variant <= 6) || variant == 8 || variant == 10) {
            put(producer + READINESS_ACTIVE, i != 0);
            put(producer + READINESS_HEALTH, i == 2 ? ~0u : 0);
            put(producer + READINESS_PRODUCING, 1);
            put(producer + READINESS_OWNER, owner);
        }
    }
    put((void*)(READINESS_COST_TABLE + spell * READINESS_SPELL_BYTES), cost);
    put((void*)READINESS_RATE, rate);
    put((void*)READINESS_PERIOD, period);
    put((void*)READINESS_POOL, (u32)pool);
    put((void*)READINESS_POOL_SIZE, *pool_size);
    put((void*)0x6def5c, POOL_LIMIT);
    return count;
}

static void patch(int native) {
    u8* site = (u8*)SPELL_READINESS_SITE;
    if (native) {
        assert(same(SPELL_READINESS_SITE, spell_readiness_bytes, sizeof(spell_readiness_bytes)));
        site[0] = 0xe9;
        put(site + 1, (u32)spell_readiness_entry - SPELL_READINESS_SITE - 5);
    } else {
        memcpy(site, spell_readiness_bytes, sizeof(spell_readiness_bytes));
    }
}

int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    assert(same(SPELL_READINESS_SITE, spell_readiness_bytes, sizeof(spell_readiness_bytes)));
    assert(same(READINESS_LIVING, spell_readiness_living_bytes, sizeof(spell_readiness_living_bytes)));
    typedef int (THIS *Wait)(const u8*, u32, u32);
    const Wait wait = (Wait)SPELL_READINESS_SITE;
    /* Match the native worker's exact two-item and one-fixed-point-short cases. */
    memset(actor, 0, sizeof(actor));
    definition = 24;
    put(actor + READINESS_DEFINITION, (u32)&definition);
    put(actor + READINESS_OWNER, 1);
    put(actor + READINESS_MAX_MANA, 20);
    put((void*)(READINESS_COST_TABLE + 15 * READINESS_SPELL_BYTES), 6);
    put((void*)READINESS_RATE, 0);
    for (u32 i = 0; i < READINESS_ITEM_COUNT; i += READINESS_ITEM_COUNT - 1) {
        u8* item = inventory_item(i);
        put(item, READINESS_MANA_ITEM);
        put(item + READINESS_ITEM_AVAILABLE, 1);
        put(item + READINESS_ITEM_MAGNITUDE, i == 0 ? 2 : 3);
    }
    memset((void*)READINESS_POOL_INDEX, 0xa5, CURSOR_BYTES);
    put(actor + READINESS_MANA, 256);
    memcpy(saved_actor, actor, sizeof(actor));
    assert(wait(actor, 15, 1) == 0);
    assert(!memcmp(saved_actor, actor, sizeof(actor)));
    put(actor + READINESS_MANA, 255);
    memcpy(saved_actor, actor, sizeof(actor));
    assert(wait(actor, 15, 1) == READINESS_NEVER);
    assert(!memcmp(saved_actor, actor, sizeof(actor)));
    for (u32 word = 0; word < CURSOR_BYTES; word += 4)
        assert(get((const void*)(READINESS_POOL_INDEX + word)) == 0xa5a5a5a5u);

    const u32 spells[] = {1, 7, 33, 41, 73, 85};
    u32 ready = 0, finite = 0, impossible = 0, wrapped_waits = 0, cursor_scans = 0;
    for (u32 n = 0; n < CASES; ++n) {
        const u32 spell = spells[n % (sizeof(spells) / sizeof(*spells))];
        u32 pool_size;
        const u32 count = set_up(n, spell, &pool_size);
        const u32 bytes = pool_size * READINESS_ACTOR_BYTES;
        memcpy(saved_actor, actor, sizeof(actor));
        memcpy(saved_pool, pool, bytes);
        u8 expected_cursor[CURSOR_BYTES];
        memset((void*)READINESS_POOL_INDEX, 0xa5, CURSOR_BYTES);
        last_error = 96 + n;
        const int expected = wait(actor, spell, count);
        assert(last_error == 96 + n);
        assert(!memcmp(saved_actor, actor, sizeof(actor)));
        assert(!memcmp(saved_pool, pool, bytes));
        memcpy(expected_cursor, (const void*)READINESS_POOL_INDEX, CURSOR_BYTES);
        if (get(expected_cursor) != 0xa5a5a5a5u) {
            assert(get(expected_cursor) == pool_size);
            assert(get(expected_cursor + 4) == (u32)pool + bytes);
            assert(get(expected_cursor + 8) == READINESS_LIVING);
            assert(!get(expected_cursor + 12));
            ++cursor_scans;
        }
        ready += expected == 0;
        finite += expected != 0 && expected != READINESS_NEVER;
        impossible += expected == READINESS_NEVER;
        wrapped_waits += expected < 0;
        if (n % 16 == 2)
            assert(expected == 0);
        if (n % 16 == 3)
            assert(expected == 20);

        patch(1);
        world_ready = n % 17 != 0;
        memset((void*)READINESS_POOL_INDEX, 0xa5, CURSOR_BYTES);
        assert(wait(actor, spell, count) == expected);
        assert(last_error == 96 + n);
        assert(!memcmp(expected_cursor, (const void*)READINESS_POOL_INDEX, CURSOR_BYTES));
        assert(!memcmp(saved_actor, actor, sizeof(actor)));
        assert(!memcmp(saved_pool, pool, bytes));
        patch(0);
    }
    assert(ready && finite && impossible && wrapped_waits && cursor_scans);
    for (u32 i = 0; i < READINESS_COUNTS; ++i)
        assert(spell_readiness_counts[i]);
    printf("{\"calls\":%u", CASES);
    printf(",\"native\":%u", spell_readiness_counts[READINESS_CALLS]);
    printf(",\"forwarded\":%u", spell_readiness_counts[READINESS_FORWARDED]);
    printf(",\"item_boundary_cases\":%u", 2);
    printf(",\"ready\":%u", ready);
    printf(",\"finite\":%u", finite);
    printf(",\"impossible\":%u", impossible);
    printf(",\"wrapped_waits\":%u", wrapped_waits);
    printf(",\"cursor_scans\":%u", cursor_scans);
    printf(",\"inventory_scans\":%u", spell_readiness_counts[READINESS_INVENTORY_SCANS]);
    printf(",\"calculated_wait\":%u}\n", spell_readiness_counts[READINESS_CALCULATED_WAIT]);
    return 0;
}
