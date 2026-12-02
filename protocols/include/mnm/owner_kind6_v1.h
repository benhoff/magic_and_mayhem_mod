#ifndef MNM_OWNER_KIND6_V1_H
#define MNM_OWNER_KIND6_V1_H

#include <stdint.h>

#define MNM_KIND6_MAGIC UINT32_C(0x314b364d) /* M6K1 */
#define MNM_KIND6_VERSION UINT32_C(1)
#define MNM_KIND6_REQUEST_LIMIT 512
#define MNM_KIND6_REGIONS 2048
#define MNM_KIND6_EDGES 18
#define MNM_KIND6_CLEARANCE_WORDS 5
#define MNM_KIND6_ACTORS 17
#define MNM_KIND6_POINTS 15
#define MNM_KIND6_SPELLS 104
#define MNM_KIND6_WEIGHTS 18
#define MNM_KIND6_ITEMS 42
#define MNM_KIND6_FEATURES 72
#define MNM_KIND6_BINS 12
#define MNM_KIND6_LAYERS 3
#define MNM_KIND6_RANDOM 250

enum { MNM_KIND6_SHADOW = 1, MNM_KIND6_APPLY = 2 };
enum { MNM_KIND6_FALLBACK = 0, MNM_KIND6_CANDIDATE = 1 };

/* All fields are fixed-width little-endian words. Float fields contain the
 * binary32 bits. Dimensions, indices, counters and packed clearance bytes
 * are values rather than guest pointers. A single engine thread owns input. */
typedef struct {
    uint32_t left, right, words[MNM_KIND6_RANDOM];
} MnmKind6Random;

typedef struct {
    uint32_t kind, owner, xyz[3], speed, power, bravery, defense, factor_a, factor_b, danger;
    uint32_t values[5], obscured, grounded, blocked, health, max_health;
    uint32_t mana, max_mana, observed_mana, items[MNM_KIND6_ITEMS], observed_spells[MNM_KIND6_SPELLS];
} MnmKind6Actor;

typedef struct {
    uint32_t rate, period, point_count, producers[8];
    uint32_t points[MNM_KIND6_POINTS][2];
    uint32_t spells[MNM_KIND6_SPELLS][1 + MNM_KIND6_WEIGHTS];
} MnmKind6Resources;

typedef struct {
    uint32_t cost, destination, clearance[MNM_KIND6_CLEARANCE_WORDS];
} MnmKind6Edge;

typedef struct {
    uint32_t xyz[3], parameter, danger;
    MnmKind6Edge edges[MNM_KIND6_EDGES];
} MnmKind6Region;

typedef struct {
    uint32_t observations, outside;
    uint32_t nodes[MNM_KIND6_FEATURES][MNM_KIND6_BINS];
    uint32_t matrix[MNM_KIND6_FEATURES][MNM_KIND6_FEATURES];
} MnmKind6Layer;

typedef struct {
    uint32_t tick, deadline, budget, dimensions[3], region_count;
    uint32_t owner, actor_count, source_region, target_region, uncertainty;
    uint32_t movement[7], score_percent, score_weights[3];
    MnmKind6Random random;
    MnmKind6Resources resources;
    MnmKind6Actor actors[MNM_KIND6_ACTORS];
    MnmKind6Layer layers[MNM_KIND6_LAYERS];
    MnmKind6Region regions[MNM_KIND6_REGIONS];
} MnmKind6Request;

typedef struct {
    uint32_t ordinal, accepted, budget, remaining, risk, lifetime, score;
    uint32_t features[MNM_KIND6_FEATURES];
    MnmKind6Random random;
    uint32_t decode_ns, evaluate_ns;
} MnmKind6Reply;

typedef struct {
    uint32_t magic, version, bytes, ready, request, reply, mode;
    MnmKind6Request input;
    MnmKind6Reply output;
} MnmKind6Channel;

#define MNM_KIND6_BYTES UINT32_C(1167908)
#ifdef __cplusplus
static_assert(sizeof(MnmKind6Channel) == MNM_KIND6_BYTES);
#else
_Static_assert(sizeof(MnmKind6Channel) == MNM_KIND6_BYTES, "kind-6 channel size");
#endif
#endif
