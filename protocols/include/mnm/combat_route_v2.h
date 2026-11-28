#ifndef MNM_COMBAT_ROUTE_V2_H
#define MNM_COMBAT_ROUTE_V2_H
#include "combat_route_v1.h"

/* V2 retains the reply and request publication words from V1. ACTOR is
 * request-owned. The configured roster is immutable. Rows are in roster order.
 * The packet starts with the calling actor's MNMWLD01, then one fixed-size
 * actor/profile block per roster entry. PEER, REPAIR and WAITING rows use
 * those extra bytes.
 * CONTINUE is the calling actor's previously applied goal. It uses the
 * primary actor block, with a zero token/trailer block like PIN.
 * HOLDING is a planner reply bitset over the roster. Applied receipts capture
 * its value at the first application for the order. Receipts belong to the
 * game and are never planner inputs or engine pointers.
 * V3 uses the same extent, starts with an empty roster, and allows the game to
 * replace it with one accepted input batch after the previous reply. Request
 * publication binds the roster, rows and payload together.
 * V4 uses the same row and receipt formats with space for eight actors.
 * A V4 REPAIR row is a calling PEER whose XYZ names the failed destination.
 * Its token and profile block still bind the calling actor. Older workers
 * decline unfamiliar rows, allowing the original search to proceed.
 * OCCUPIED_REPAIR is a REPAIR whose excluded goal is the calling actor's
 * installed fighting reservation, physically overlapped by its cohort.
 * DEPARTURE_CONTINUE is a calling CONTINUE whose installed partial route
 * needs a fresh certificate after its known blocker has moved away. It can
 * recertify the caller even if every other cohort member has left.
 * WAITING is a calling PEER permitted to take a single step into waiting space.
 * STAGE_PIN is a peer's in-flight waiting position, encoded like PIN. It
 * excludes overlaps but supplies no evidence of a reserved fighting position. */
enum {
    MNM_CR_V2 = 2,
    MNM_CR_V3 = 3,
    MNM_CR_V4 = 4,
    MNM_CR_MAX_GROUP = 5,
    MNM_CR_MAX_LARGE_GROUP = 8,
    MNM_CR_GROUP_COUNT = MNM_CR_HEADER_WORDS,
    MNM_CR_GROUP_SLOTS,
    MNM_CR_GROUP_ROWS = MNM_CR_GROUP_SLOTS + MNM_CR_MAX_GROUP,
    MNM_CR_GROUP_ROW_WORDS = 10,
    MNM_CR_GROUP_RECEIPTS = MNM_CR_GROUP_ROWS + MNM_CR_MAX_GROUP * MNM_CR_GROUP_ROW_WORDS,
    MNM_CR_GROUP_RECEIPT_WORDS = 6,
    MNM_CR_GROUP_HOLDING = MNM_CR_GROUP_RECEIPTS + MNM_CR_MAX_GROUP * MNM_CR_GROUP_RECEIPT_WORDS,
    MNM_CR_GROUP_HEADER_WORDS = MNM_CR_GROUP_HOLDING + 1,
    MNM_CR_GROUP_BYTES = MNM_CR_GROUP_HEADER_WORDS * 4 + MNM_CR_CAPACITY,
    MNM_CR_LARGE_GROUP_HEADER_WORDS = MNM_CR_GROUP_SLOTS +
        MNM_CR_MAX_LARGE_GROUP * (1 + MNM_CR_GROUP_ROW_WORDS + MNM_CR_GROUP_RECEIPT_WORDS) + 1,
    MNM_CR_LARGE_GROUP_BYTES = MNM_CR_LARGE_GROUP_HEADER_WORDS * 4 + MNM_CR_CAPACITY,
    MNM_CR_GROUP_BUDGET = 2048,
    MNM_CR_ACTOR_BYTES = 0xd07 + 0x198 + 0x5c9
};
typedef struct {
    unsigned capacity, rows, receipts, holding, words;
} MnmCombatGroupLayout;

static inline MnmCombatGroupLayout mnm_combat_group_layout(unsigned capacity) {
    const unsigned rows = MNM_CR_GROUP_SLOTS + capacity;
    const unsigned receipts = rows + capacity * MNM_CR_GROUP_ROW_WORDS;
    const unsigned holding = receipts + capacity * MNM_CR_GROUP_RECEIPT_WORDS;
    const MnmCombatGroupLayout layout = {capacity, rows, receipts, holding, holding + 1};
    return layout;
}

enum MnmCombatGroupWord {
    MNM_CR_GROUP_KIND, MNM_CR_GROUP_GENERATION, MNM_CR_GROUP_ORDER,
    MNM_CR_GROUP_X, MNM_CR_GROUP_Y, MNM_CR_GROUP_Z, MNM_CR_GROUP_WIDTH,
    MNM_CR_GROUP_HEIGHT, MNM_CR_GROUP_TOKEN, MNM_CR_GROUP_RESERVED
};
enum MnmCombatGroupMember {
    MNM_CR_GROUP_ABSENT, MNM_CR_GROUP_PEER, MNM_CR_GROUP_PIN, MNM_CR_GROUP_CONTINUE,
    MNM_CR_GROUP_REPAIR, MNM_CR_GROUP_WAITING, MNM_CR_GROUP_STAGE_PIN, MNM_CR_GROUP_OCCUPIED_REPAIR,
    MNM_CR_GROUP_DEPARTURE_CONTINUE
};
/* V4-only reply: one reachable fighting position is reserved by a peer,
 * or, for OCCUPIED_REPAIR, is reachable if one live cohort body vacates.
 * The normal plan has exhausted its checks for a usable free approach.
 * Goal coordinates and path length are zero. Older clients decline it. */
enum MnmCombatGroupReply {
    MNM_CR_WAIT_SPACE = 3,
    /* Same-layer cardinal step, exactly two certified route nodes. */
    MNM_CR_STAGE = 4
};
enum MnmCombatAutoStatus {
    MNM_CR_CLICK_OBSERVED = 32,
    MNM_CR_BATCH_BOUND = 64,
    MNM_CR_BATCH_RETIRED = 128,
    MNM_CR_WAITED_FOR_SPACE = 256,
    MNM_CR_STAGED_FOR_SPACE = 512,
    MNM_CR_WAITED_FOR_DEPARTURE = 1024,
    MNM_CR_APPLIED_DEPARTURE_CONTINUATION = 2048
};
#endif
