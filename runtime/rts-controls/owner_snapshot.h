/* Packed actor projection saved by the No-CD owner scheduler. */
#define OWNER_SNAPSHOT_REFRESH_SITE 0x428e40
#define OWNER_SNAPSHOT_SWAP_SITE 0x428f80
static const u8 owner_snapshot_refresh_bytes[] = {0x8b, 0x15, 0x58, 0xef, 0x6d, 0};
static const u8 owner_snapshot_swap_bytes[] = {0xa1, 0x58, 0xef, 0x6d, 0};
static const u32 owner_snapshot_refresh_resume __asm__("mnm_owner_snapshot_refresh_resume")
    __attribute__((used)) = OWNER_SNAPSHOT_REFRESH_SITE + sizeof(owner_snapshot_refresh_bytes);
static const u32 owner_snapshot_swap_resume __asm__("mnm_owner_snapshot_swap_resume")
    __attribute__((used)) = OWNER_SNAPSHOT_SWAP_SITE + sizeof(owner_snapshot_swap_bytes);

enum {
    SNAPSHOT_SLOTS = 125, SNAPSHOT_BEGIN = 0xce, SNAPSHOT_STRIDE = 0x244,
    SNAPSHOT_ACTION = 0x5ec, SNAPSHOT_SUBACTION = 0x5fc, SNAPSHOT_ROUTE_MODE = 0x618,
    SNAPSHOT_ACTOR_CURSOR = 0x977, SNAPSHOT_ACTOR_ROUTE = 0x97f,
    SNAPSHOT_SAVED_CURSOR = 0x40, SNAPSHOT_SAVED_ROUTE = 0x48,
    SNAPSHOT_ROUTE_COUNT = 18, SNAPSHOT_ROUTE_BYTES = 28,
    SNAPSHOT_NEXT_ACTIVE = 0x52a670, SNAPSHOT_CLEAR_TILE = 0x5093e0, SNAPSHOT_PLACE_TILE = 0x509230,
};
enum {
    SNAPSHOT_REFRESHED, SNAPSHOT_SWAPPED, SNAPSHOT_FORWARDED,
    SNAPSHOT_CLEARED, SNAPSHOT_PLACED, SNAPSHOT_SECOND_ROUTE, SNAPSHOT_COUNTS,
};
typedef u8* (THIS *SnapshotNextActive)(void*);
typedef void (THIS *SnapshotTile)(u8*, u32, u32, u32);

static int owner_snapshot_enabled;
static char owner_snapshot_result[2048];
static u32 owner_snapshot_counts[SNAPSHOT_COUNTS];

static u8* owner_snapshot_pool(void) {
    return (u8*)get((const void*)READINESS_POOL);
}

static int owner_snapshot_inputs(const u8* brain, const u8* pool, int swap) {
    if (!world() || get((const void*)(READINESS_POOL + 4)) < SNAPSHOT_SLOTS ||
        (swap && get((const void*)READINESS_POOL_SIZE) > SNAPSHOT_SLOTS) ||
        !readable(brain, SNAPSHOT_BEGIN + SNAPSHOT_SLOTS * SNAPSHOT_STRIDE) || get(brain) > 1 ||
        !readable(pool, SNAPSHOT_SLOTS * READINESS_ACTOR_BYTES))
        return 0;
    const u8* saved = brain + SNAPSHOT_BEGIN;
    for (u32 i = 0; i < SNAPSHOT_SLOTS; ++i) {
        if (get(saved + SNAPSHOT_SAVED_CURSOR) >= SNAPSHOT_ROUTE_COUNT ||
            get(pool + SNAPSHOT_ACTOR_CURSOR) >= SNAPSHOT_ROUTE_COUNT)
            return 0;
        saved += SNAPSHOT_STRIDE;
        pool += READINESS_ACTOR_BYTES;
    }
    return 1;
}

static void owner_snapshot_field(u8* saved, u8* live, int swap) {
    const u32 value = get(live);
    if (swap)
        put(live, get(saved));
    put(saved, value);
}

static void owner_snapshot_route(u8* saved, u8* live, u32 index, int swap) {
    saved += SNAPSHOT_SAVED_ROUTE + index * SNAPSHOT_ROUTE_BYTES;
    live += SNAPSHOT_ACTOR_ROUTE + index * SNAPSHOT_ROUTE_BYTES;
    if (!swap) {
        copy(saved, live, SNAPSHOT_ROUTE_BYTES);
        return;
    }
    for (u32 offset = 0; offset < SNAPSHOT_ROUTE_BYTES; offset += 4)
        owner_snapshot_field(saved + offset, live + offset, 1);
}

static void owner_snapshot_transfer(u8* brain, u8* live, int swap) {
    static const unsigned short fields[] = {
        4, 8, 0xc, 0x10, 0xa8, 0xac, 0xe4, 0x174,
        SNAPSHOT_ACTION, SNAPSHOT_SUBACTION, SNAPSHOT_ROUTE_MODE, 0x678, 0x67c,
    };
    u8* saved = brain + SNAPSHOT_BEGIN;
    for (u32 i = 0; i < SNAPSHOT_SLOTS; ++i) {
        for (u32 field = 0; field < sizeof(fields) / sizeof(fields[0]); ++field) {
            if (swap || fields[field] != SNAPSHOT_SUBACTION)
                owner_snapshot_field(saved + 4 * field, live + fields[field], swap);
        }
        const u32 current = get(live + SNAPSHOT_ACTOR_CURSOR);
        const u32 previous = get(saved + SNAPSHOT_SAVED_CURSOR);
        owner_snapshot_route(saved, live, current, swap);
        if (current != previous) {
            owner_snapshot_route(saved, live, previous, swap);
            ++owner_snapshot_counts[SNAPSHOT_SECOND_ROUTE];
        }
        owner_snapshot_field(saved + SNAPSHOT_SAVED_CURSOR, live + SNAPSHOT_ACTOR_CURSOR, swap);
        owner_snapshot_field(saved + 0x44, live + 0x97b, swap);
        owner_snapshot_field(saved + 0x240, live + 0xde7, swap);
        saved += SNAPSHOT_STRIDE;
        live += READINESS_ACTOR_BYTES;
    }
}

static void owner_snapshot_tiles(SnapshotTile tile, u32 counter) {
    put((void*)READINESS_POOL_INDEX, 0);
    put((void*)READINESS_POOL_CURSOR, (u32)owner_snapshot_pool());
    const SnapshotNextActive next = (SnapshotNextActive)SNAPSHOT_NEXT_ACTIVE;
    for (u8* actor; (actor = next((void*)READINESS_POOL));) {
        if (get(actor + SNAPSHOT_ACTION) == 5 && get(actor + SNAPSHOT_SUBACTION) != 0x13)
            continue;
        const u8* position = actor + 8;
        if (get(actor + SNAPSHOT_ROUTE_MODE))
            position = actor + SNAPSHOT_ACTOR_ROUTE + get(actor + SNAPSHOT_ACTOR_CURSOR) * SNAPSHOT_ROUTE_BYTES;
        tile(actor, get(position), get(position + 4), get(position + 8));
        ++owner_snapshot_counts[counter];
    }
}

static void THIS __attribute__((naked)) owner_snapshot_original_refresh(u8* brain) {
    __asm__ volatile("movl 0x6def58, %edx\n jmp *mnm_owner_snapshot_refresh_resume");
}

static void THIS __attribute__((naked)) owner_snapshot_original_swap(u8* brain) {
    __asm__ volatile("movl 0x6def58, %eax\n jmp *mnm_owner_snapshot_swap_resume");
}

static void THIS owner_snapshot_refresh_entry(u8* brain) {
    const u32 error = GetLastError();
    u8* pool = owner_snapshot_pool();
    const int admitted = owner_snapshot_inputs(brain, pool, 0);
    SetLastError(error);
    if (!admitted) {
        ++owner_snapshot_counts[SNAPSHOT_FORWARDED];
        owner_snapshot_original_refresh(brain);
        return;
    }
    ++owner_snapshot_counts[SNAPSHOT_REFRESHED];
    owner_snapshot_transfer(brain, pool, 0);
}

static void THIS owner_snapshot_swap_entry(u8* brain) {
    const u32 error = GetLastError();
    const int admitted = owner_snapshot_inputs(brain, owner_snapshot_pool(), 1);
    SetLastError(error);
    if (!admitted) {
        ++owner_snapshot_counts[SNAPSHOT_FORWARDED];
        owner_snapshot_original_swap(brain);
        return;
    }
    ++owner_snapshot_counts[SNAPSHOT_SWAPPED];
    owner_snapshot_tiles((SnapshotTile)SNAPSHOT_CLEAR_TILE, SNAPSHOT_CLEARED);
    owner_snapshot_transfer(brain, owner_snapshot_pool(), 1);
    owner_snapshot_tiles((SnapshotTile)SNAPSHOT_PLACE_TILE, SNAPSHOT_PLACED);
}

static void owner_snapshot_configure(void) {
    owner_snapshot_enabled = source_queue_configure_site(
        "MNM_OWNER_SNAPSHOT_ACTIVE", "MNM_OWNER_SNAPSHOT_RESULT", owner_snapshot_result,
        sizeof(owner_snapshot_result), OWNER_SNAPSHOT_REFRESH_SITE, owner_snapshot_refresh_bytes,
        sizeof(owner_snapshot_refresh_bytes)) && source_queue_configure_site(
        "MNM_OWNER_SNAPSHOT_ACTIVE", "MNM_OWNER_SNAPSHOT_RESULT", owner_snapshot_result,
        sizeof(owner_snapshot_result), OWNER_SNAPSHOT_SWAP_SITE, owner_snapshot_swap_bytes,
        sizeof(owner_snapshot_swap_bytes));
}

static void owner_snapshot_close(void) {
    if (owner_snapshot_enabled)
        source_queue_write(owner_snapshot_result, "MNMOSN01", owner_snapshot_counts, SNAPSHOT_COUNTS);
}
