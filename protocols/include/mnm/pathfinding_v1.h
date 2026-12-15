#ifndef MNM_PATHFINDING_V1_H
#define MNM_PATHFINDING_V1_H
#include <stdint.h>

/* Versioned shared-memory wire contract for native ARM64 pathfinding takeover
 * covering 0x54b800 (cached 0x6c4bd0 & fixed 0x690148), 0x53e5e0 regional A*,
 * and strategic AI regional A* probes (k6/k8/k9/k13).
 *
 * Ownership: request/reply sequence numbers use release/acquire. The single
 * engine simulation thread blocks synchronously until reply == request or
 * deadline expiry. No host pointers or C++ object layouts cross this wire. */

#define MNM_PF_MAGIC            0x3146504du /* "MPF1" */
#define MNM_PF_VERSION          2u
#define MNM_PF_WAKE_MAGIC       0x31574650u /* "PFW1" */
#define MNM_PF_WAKE_SUFFIX      ".request-wake-v1"
#define MNM_PF_WAKE_HINT_OFFSET 20u

#define MNM_PF_ROUTE_BYTES      0x20cu      /* 524-byte RouteSnapshot */
#define MNM_PF_REG_PATH_MAX     50u
#define MNM_PF_REG_EDGES        18u
#define MNM_PF_MAX_REGIONS      4096u
#define MNM_PF_MAX_TERRAIN_DEFS 4096u
#define MNM_PF_MAX_SPELLS       104u
#define MNM_PF_MAX_SPECIES      64u
#define MNM_PF_MAX_CREATURES    125u
#define MNM_PF_MAX_EFFECTS      2048u
#define MNM_PF_STAND_PATH_MAX   1024u
#define MNM_PF_RNG_WORDS        252u        /* idx1, idx2, state[250] at 0x6a29d8 */
#define MNM_PF_ACTOR_BYTES      0xd07u
#define MNM_PF_ACTOR_PADDED     0xd08u
#define MNM_PF_SCALAR_BYTES     0x198u
#define MNM_PF_GENERATOR_BYTES  0x5c9u
#define MNM_PF_GENERATOR_PADDED 0x5ccu
#define MNM_PF_ACTOR_BLOCK      (MNM_PF_ACTOR_PADDED + MNM_PF_SCALAR_BYTES + MNM_PF_GENERATOR_PADDED)
#define MNM_PF_CELL_BYTES       12u
#define MNM_PF_PAYLOAD_CAP      (5u * 1024u * 1024u)
#define MNM_PF_DEADLINE_US      20000u

enum MnmPfMode {
    MNM_PF_MODE_SHADOW = 1u,
    MNM_PF_MODE_APPLY  = 2u,
};

enum MnmPfOp {
    MNM_PF_OP_NONE            = 0u,
    MNM_PF_OP_TILE_SEARCH     = 1u, /* 0x54b800 (0x5131b3 & 0x51284d) */
    MNM_PF_OP_REGIONAL_SEARCH = 2u, /* 0x53e5e0 (0x512f5c, 0x521bfd, 0x523825) */
    MNM_PF_OP_EVAL_REGIONAL   = 3u, /* strategic AI k6/k8/k9/k13 regional search */
    MNM_PF_OP_STAND_SEARCH    = 4u, /* 0x42ed60 via 0x40b130 / 0x40b280 */
    MNM_PF_OP_STAND_LOS       = 5u, /* direct 0x40ad00 / 0x40af00 / 0x57c730 probe */
};

enum MnmPfReply {
    MNM_PF_DECLINED      = 0u,
    MNM_PF_COMPLETE      = 1u, /* target_bound or queue_empty; init_out == 1 */
    MNM_PF_PENDING       = 2u, /* budget_exhausted; init_out == 0; worker retains state */
    MNM_PF_NEED_FULL_MAP = 3u, /* tight cell window exceeded on init==1; retry full map */
};

enum MnmPfContextId {
    MNM_PF_CTX_CACHED_TILE = 0u,  /* 0x6c4bd0 */
    MNM_PF_CTX_FIXED_TILE  = 1u,  /* 0x690148 */
    MNM_PF_CTX_REGIONAL    = 2u,  /* 0x6eaf08 (0x53e5e0) */
    MNM_PF_CTX_EVAL_BASE   = 3u,  /* 3..18 for strategic AI evaluator slots */
    MNM_PF_CTX_EVAL_COUNT  = 16u,
    MNM_PF_REG_CTX_COUNT   = 17u, /* 1 for 0x53e5e0 + 16 for evaluators */
    MNM_PF_CTX_STAND_BASE  = 19u, /* 19..34 for tactical spell stand-search slots */
    MNM_PF_CTX_STAND_COUNT = 16u,
};

enum MnmPfRegFlags {
    MNM_PF_RF_HAS_CREATURE    = 1u << 0,
    MNM_PF_RF_DANGER_PENALTY  = 1u << 1,
    MNM_PF_RF_TRAFFIC_PENALTY = 1u << 2,
    MNM_PF_RF_GRAPH_CACHED    = 1u << 3,
    MNM_PF_RF_RECORD_METRICS  = 1u << 4, /* return accumulated cost/danger for evals */
    MNM_PF_RF_DYN_ZERO        = 1u << 5, /* no dynamic danger/traffic needed (0 bytes) */
    MNM_PF_RF_DYN_CACHED      = 1u << 6, /* reuse worker's cached MnmPfRegionDynamicV1[] */
};

typedef struct MnmPfTerrainDefV1 {
    int32_t classification_94;
    uint32_t flags_b0;
} MnmPfTerrainDefV1;

/* Extended terrain record for stand-search voxel/ballistic LOS (cached once per map). */
typedef struct MnmPfStandTerrainV1 {
    uint8_t voxels[32];        /* +0x00..0x1f: 8x8x4 solid voxel bitmask */
    int32_t classification_94; /* +0x94 */
    uint32_t flags_b0;         /* +0xb0 */
    int32_t aim_ox;            /* +0xb8 */
    int32_t aim_oy;            /* +0xbc */
    int32_t aim_oz;            /* +0xc0 */
} MnmPfStandTerrainV1;

/* Static spell LOS parameters from 0x6b126c + id * 721 (cached once per session). */
typedef struct MnmPfStandSpellV1 {
    int32_t range;             /* +0x000 */
    int32_t speed;             /* +0x151 */
    int32_t lof_type;          /* +0x155: 0=NONE, 1=STRAIGHT, 2=THROW */
    uint32_t target_mask;      /* +0x150 (low byte) */
} MnmPfStandSpellV1;

/* Static creature generator fine offsets from 0x6a5f80 + species * 0x5c9. */
typedef struct MnmPfStandSpeciesV1 {
    int32_t off_198;           /* +0x198 */
    int32_t off_19c;           /* +0x19c */
    int32_t dir_off[8][3];     /* +0x520..+0x57f (8 directions x {dx, dy, dz}) */
} MnmPfStandSpeciesV1;

/* Compact active creature record from 0x6def58 + slot * 0xe4b for ray collision. */
typedef struct MnmPfStandCreatureV1 {
    int32_t id;                /* +0x000 */
    int32_t alive;             /* +0x0e4 */
    int32_t owner;             /* +0x174 */
    int32_t species;           /* +0x0a8 */
    int32_t fine_x;            /* +0x014 */
    int32_t fine_y;            /* +0x018 */
    int32_t fine_z;            /* +0x01c */
    int32_t width_08;          /* profile +0x08 */
    int32_t height_0c;         /* profile +0x0c */
    int32_t voxel_height_bb7;  /* +0xbb7 */
    uint16_t voxel_mask[16];   /* +0xb97..+0xbb6 */
} MnmPfStandCreatureV1;

/* Compact effect node from 0x689498 + id * 0x22e for Mode 1 cloud attenuation. */
typedef struct MnmPfStandEffectV1 {
    uint16_t next;             /* +0x1a0 */
    uint8_t is_cloud;          /* (+0x28 == 0xa) ? 1 : 0 */
    uint8_t pad;
} MnmPfStandEffectV1;

/* Exact 32-byte path entry pushed to stand_ctx+0x45 vector (cell_ptr + 28-byte payload). */
typedef struct MnmPfStandPathEntryV1 {
    uint32_t cell_ptr;
    uint32_t payload[7];
} MnmPfStandPathEntryV1;

enum MnmPfStandFlags {
    MNM_PF_SF_IS_ACTOR_TARGET = 1u << 0, /* 1 = 0x40b130/0x40ad00, 0 = 0x40b280/0x40af00 */
    MNM_PF_SF_STATIC_INCLUDED = 1u << 1, /* spells[] + species[] follow after dynamic arrays */
    MNM_PF_SF_EXT_TERRAIN_INC = 1u << 2, /* MnmPfStandTerrainV1[] follows */
};

/* Placed at ch->payload[0] for MNM_PF_OP_STAND_SEARCH and MNM_PF_OP_STAND_LOS.
 * Followed in payload by:
 *   1. Actor block (MNM_PF_ACTOR_BLOCK bytes: caster object + scalar_type + generator_type)
 *   2. Occupancy cells (cell_count * 12 bytes)
 *   3. creature_count * sizeof(MnmPfStandCreatureV1)
 *   4. effect_count   * sizeof(MnmPfStandEffectV1)
 *   5. [if EXT_TERRAIN_INC] terrain_count * sizeof(MnmPfStandTerrainV1)
 *   6. [if STATIC_INCLUDED] spell_count * sizeof(MnmPfStandSpellV1)
 *                           + species_count * sizeof(MnmPfStandSpeciesV1)
 */
typedef struct MnmPfStandReqV1 {
    uint32_t flags;
    uint32_t spell_id;
    uint32_t stand_ctx_token;  /* stand_ctx pointer for continuation slot binding */
    uint32_t static_generation;
    uint32_t ext_terrain_generation;
    uint32_t spell_count;
    uint32_t species_count;
    uint32_t creature_count;
    uint32_t effect_count;
    int32_t start_x;
    int32_t start_y;
    int32_t start_z;
    int32_t aim_x;             /* tile aim (pos target) or target->x (actor target) */
    int32_t aim_y;
    int32_t aim_z;
    int32_t max_z_px;          /* [0x5e1784] */
    int32_t pad_6e267c;        /* [0x6e267c] */
    int32_t fog_atten_6becc6;  /* [0x6becc6] */
    uint32_t gravity_bits;     /* [0x5e15f0] (float bits) */
    /* Target actor fields (valid when MNM_PF_SF_IS_ACTOR_TARGET is set) */
    int32_t target_id;         /* target +0x000 */
    int32_t target_flag_04;    /* target +0x004 */
    int32_t target_alive_e4;   /* target +0x0e4 */
    int32_t target_owner_174;  /* target +0x174 */
    int32_t target_status_7c;  /* target +0x07c */
    int32_t target_species_00; /* *(int*)(target->profile + 0x00) */
    int32_t target_fine_x;     /* target +0x014 */
    int32_t target_fine_y;     /* target +0x018 */
    int32_t target_fine_z;     /* target +0x01c */
    int32_t target_prof_198;   /* target->profile +0x198 */
    int32_t target_prof_19c;   /* target->profile +0x19c */
    uint32_t target_vis[8];    /* target +0x024..0x043 */
    /* Diplomacy matrix [ownerA][ownerB] = *(u8*)(0x643a80 + ownerA*0x154 + ownerB + 0x18) */
    uint8_t diplomacy[8][8];
    /* Owner commander creature IDs from 0x466870(0x643a80, owner) (or -1 if null) */
    int32_t owner_commander_id[8];
    /* Global R250 RNG state at 0x6a29d8 (idx1, idx2, state[250]) */
    uint32_t rng_words[MNM_PF_RNG_WORDS];
} MnmPfStandReqV1;

/* Written to ch->payload[0] on reply to MNM_PF_OP_STAND_SEARCH.
 * Followed by path_len * sizeof(MnmPfStandPathEntryV1). */
typedef struct MnmPfStandReplyV1 {
    uint32_t found;            /* 0x42ed60 return value (1 iff best_cell!=0 && rem_budget>0) */
    int32_t best_cost;         /* stand_ctx+0x0d and +0x59 */
    uint32_t best_cell_ptr;    /* stand_ctx+0x11 (0 if none) */
    uint32_t path_len;         /* entries following this struct */
    int32_t los_code;          /* for MNM_PF_OP_STAND_LOS: exact 0x57c730 return code */
    uint32_t rng_words[MNM_PF_RNG_WORDS];
} MnmPfStandReplyV1;

typedef struct MnmPfRegionEdgeV1 {
    int32_t cost;
    int32_t destination;
    int8_t clearance[17];
    uint8_t pad[3];
} MnmPfRegionEdgeV1;

typedef struct MnmPfRegionStaticV1 {
    int32_t x;
    int32_t y;
    int32_t z;
    uint32_t parameter;
    MnmPfRegionEdgeV1 edges[MNM_PF_REG_EDGES];
} MnmPfRegionStaticV1;

typedef struct MnmPfRegionDynamicV1 {
    int32_t danger;
    int32_t traffic;
} MnmPfRegionDynamicV1;

typedef struct MnmPfHeaderV1 {
    /* Control & handshake (words 0..7) */
    uint32_t magic;
    uint32_t version;
    uint32_t size;
    uint32_t mode;
    uint32_t ready;
    uint32_t request;
    uint32_t reply;
    uint32_t fault;

    /* Common request metadata (words 8..15) */
    uint32_t op;
    uint32_t context_id;
    uint32_t init;
    int32_t budget;
    uint32_t unknown_arg;
    uint32_t object_token;
    uint32_t cell_base;
    uint32_t payload_bytes;

    /* Tile search parameters (words 16..31) */
    int32_t dim_x;
    int32_t dim_y;
    int32_t dim_z;
    int32_t plane_stride;
    int32_t boundary;
    uint32_t default_scalar;
    uint32_t slope_bits;
    int32_t target_x;
    int32_t target_y;
    int32_t target_z;
    uint32_t win_left;
    uint32_t win_top;
    uint32_t win_side;
    uint32_t terrain_generation; /* non-zero: cached in worker if unchanged */
    uint32_t terrain_count;
    uint32_t terrain_included;   /* 1 if MnmPfTerrainDefV1[] follows cells */

    /* Regional search parameters (words 32..47) */
    int32_t start_region;
    int32_t end_region;
    uint32_t region_count;
    uint32_t graph_generation;   /* non-zero: static graph cached if unchanged */
    uint32_t reg_flags;
    int32_t move_type_08;
    int32_t move_type_0c;
    int32_t move_type_44;
    uint32_t move_object_104;
    uint32_t reserved_req[7];

    /* Reply fields (words 48..63) */
    uint32_t result;
    int32_t remaining_budget;
    uint32_t expansions;
    uint32_t best_cell_ordinal;
    int32_t best_heuristic;
    int32_t best_priority;
    uint32_t init_out;
    uint32_t reg_reached;
    uint32_t reg_path_len;
    int32_t reg_best_node;
    int32_t reg_best_cost;
    int32_t reg_best_danger;
    uint32_t next_win_left;      /* suggested wrapped window for init==0 tile resume */
    uint32_t next_win_top;
    uint32_t next_win_side;
    uint32_t reserved_rep[1];

    /* Telemetry counters (words 64..83; never own gameplay) */
    uint32_t tile_applied;
    uint32_t tile_pending;
    uint32_t tile_resumed;
    uint32_t tile_full_retries;
    uint32_t tile_declined;
    uint32_t tile_timeouts;
    uint32_t reg_applied;
    uint32_t reg_declined;
    uint32_t eval_reg_applied;
    uint32_t shadow_matched;
    uint32_t shadow_mismatched;
    uint32_t fallback_resets;
    uint32_t worker_us_total;
    uint32_t guest_capture_ticks;
    uint32_t guest_wait_ticks;
    uint32_t guest_freq;
    uint32_t stand_applied;
    uint32_t stand_pending;
    uint32_t stand_declined;
    uint32_t stand_full_retries;
} MnmPfHeaderV1;

typedef struct MnmPfChannelV1 {
    MnmPfHeaderV1 header;
    uint8_t route_snapshot[MNM_PF_ROUTE_BYTES];
    int32_t reg_path[MNM_PF_REG_PATH_MAX + 2u];
    uint8_t payload[MNM_PF_PAYLOAD_CAP];
} MnmPfChannelV1;

#define MNM_PF_CHANNEL_BYTES ((uint32_t)sizeof(MnmPfChannelV1))

#endif
