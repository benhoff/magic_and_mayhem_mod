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
#define MNM_PF_VERSION          1u
#define MNM_PF_WAKE_MAGIC       0x31574650u /* "PFW1" */
#define MNM_PF_WAKE_SUFFIX      ".request-wake-v1"
#define MNM_PF_WAKE_HINT_OFFSET 20u

#define MNM_PF_ROUTE_BYTES      0x20cu      /* 524-byte RouteSnapshot */
#define MNM_PF_REG_PATH_MAX     50u
#define MNM_PF_REG_EDGES        18u
#define MNM_PF_MAX_REGIONS      4096u
#define MNM_PF_MAX_TERRAIN_DEFS 4096u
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

    /* Telemetry counters (words 64..79; never own gameplay) */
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
} MnmPfHeaderV1;

typedef struct MnmPfChannelV1 {
    MnmPfHeaderV1 header;
    uint8_t route_snapshot[MNM_PF_ROUTE_BYTES];
    int32_t reg_path[MNM_PF_REG_PATH_MAX + 2u];
    uint8_t payload[MNM_PF_PAYLOAD_CAP];
} MnmPfChannelV1;

#define MNM_PF_CHANNEL_BYTES ((uint32_t)sizeof(MnmPfChannelV1))

#endif
