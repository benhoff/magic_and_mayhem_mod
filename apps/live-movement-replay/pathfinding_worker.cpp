#include "mnm/pathfinding_v1.h"
#include "route_boundary.hpp"
#include "route_cell_support.hpp"
#include "route_clearance.hpp"
#include "route_neighbors.hpp"
#include "route_search.hpp"
#include "route_world.hpp"
#include "spell_stand_search.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <errno.h>
#include <fcntl.h>
#include <iostream>
#include <limits>
#include <memory>
#include <poll.h>
#include <queue>
#include <signal.h>
#include <stdexcept>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
namespace r = mnm::reconstruction;
using Word = std::uint32_t;

static_assert(__atomic_always_lock_free(sizeof(Word), nullptr));
static_assert(sizeof(r::RouteSnapshot) == MNM_PF_ROUTE_BYTES);
static_assert(sizeof(r::OccupancyCell) == MNM_PF_CELL_BYTES);
static_assert(sizeof(r::ObjectPrefix) == MNM_PF_ACTOR_BYTES);

std::int32_t signed_bits(std::uint32_t bits) {
    return bits <= 0x7fffffffu ? static_cast<std::int32_t>(bits)
                               : -1 - static_cast<std::int32_t>(~bits);
}
std::int32_t wrap_add(std::int32_t a, std::int32_t b) {
    return signed_bits(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b));
}
std::int32_t wrap_sub(std::int32_t a, std::int32_t b) {
    return signed_bits(static_cast<std::uint32_t>(a) - static_cast<std::uint32_t>(b));
}
std::int32_t wrap_mul(std::int32_t a, std::uint32_t b) {
    return signed_bits(static_cast<std::uint32_t>(a) * b);
}

template <class T>
T load_at(const void* base, std::size_t offset) {
    T v{};
    std::memcpy(&v, static_cast<const std::uint8_t*>(base) + offset, sizeof(v));
    return v;
}

/* Blocking request-wake sidecar (same proven inotify+poll pattern as ai-energy-request-wake.h). */
struct PfRequestWake {
    int fd = -1;
    int wd = -1;
    std::uint32_t* state = nullptr;

    ~PfRequestWake() { disable(); }

    bool open_path(const char* path) {
        const int file_fd = open(path, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
        if (file_fd < 0) return false;
        struct stat st{};
        const bool ok = fstat(file_fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 24;
        void* map = ok ? mmap(nullptr, 24, PROT_READ | PROT_WRITE, MAP_SHARED, file_fd, 0) : MAP_FAILED;
        close(file_fd);
        if (map == MAP_FAILED) return false;
        auto* words = static_cast<std::uint32_t*>(map);
        if (words[0] != MNM_PF_WAKE_MAGIC || words[1] != 1u ||
            words[2] || words[3] || words[4] || words[5]) {
            munmap(map, 24);
            return false;
        }
        const int ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (ifd < 0) {
            munmap(map, 24);
            return false;
        }
        const int iwd = inotify_add_watch(ifd, path, IN_MODIFY);
        if (iwd < 0) {
            close(ifd);
            munmap(map, 24);
            return false;
        }
        fd = ifd;
        wd = iwd;
        state = words;
        return true;
    }

    int wait_ms(int timeout_ms) {
        struct pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        for (;;) {
            const int rc = poll(&pfd, 1, timeout_ms);
            if (rc < 0) {
                if (errno == EINTR) continue;
                return -1;
            }
            if (rc == 0) return 0;
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;
            if (pfd.revents & POLLIN) {
                alignas(struct inotify_event) char buf[512];
                bool saw_modify = false;
                for (;;) {
                    const ssize_t n = read(fd, buf, sizeof(buf));
                    if (n < 0) {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                        if (errno == EINTR) continue;
                        return -1;
                    }
                    if (n == 0) break;
                    ssize_t off = 0;
                    while (off + static_cast<ssize_t>(sizeof(struct inotify_event)) <= n) {
                        struct inotify_event ev{};
                        std::memcpy(&ev, buf + off, sizeof(ev));
                        if (ev.mask & (IN_IGNORED | IN_Q_OVERFLOW)) return -1;
                        if (ev.mask & IN_MODIFY) saw_modify = true;
                        off += static_cast<ssize_t>(sizeof(struct inotify_event) + ev.len);
                    }
                }
                if (saw_modify) {
                    if (state) ++state[2];
                    return 1;
                }
            }
        }
    }

    void disable(bool missed = false) {
        if (state) {
            if (missed) ++state[3];
            state[4] = 1u;
            munmap(state, 24);
            state = nullptr;
        }
        if (fd >= 0) {
            close(fd);
            fd = -1;
            wd = -1;
        }
    }
};

/* O(1)-indexed flat tile search state matching route_search.cpp bit-for-bit.
 * Signed priority order + monotonic seq preserves exact MSVC6 std::multimap FIFO tie-breaking. */
struct FastOpenNode {
    std::int32_t priority;
    std::uint64_t seq;
    std::uint32_t ord;
    bool operator>(const FastOpenNode& o) const noexcept {
        return priority != o.priority ? priority > o.priority : seq > o.seq;
    }
};

struct FastTileContext {
    std::vector<std::int32_t> rows;
    std::vector<std::int32_t> layers;
    r::ObjectPrefix object{};
    std::array<std::byte, 0x198> scalar_type{};
    std::array<std::byte, 0x5c9> generator_type{};
    std::vector<r::NodeRecord> records;
    std::vector<std::uint32_t> stamp;
    std::uint32_t current_stamp = 0;
    std::priority_queue<FastOpenNode, std::vector<FastOpenNode>, std::greater<FastOpenNode>> open;
    std::uint64_t next_seq = 0;
    std::uint32_t start_ord = 0;
    std::uint32_t dest_ord = 0;
    std::uint32_t best_ord = 0;
    std::int32_t best_heuristic = 0;
    bool initialized = false;
    std::uint32_t cell_count = 0;
    std::uint32_t cell_base = 0;
    r::MapDimensions dims{};
    std::uint32_t object_token = 0;
    std::uint32_t unknown_arg = 0;
    r::Coordinates target{};

    void ensure_capacity(std::uint32_t count) {
        if (records.size() < count) {
            records.resize(count);
            stamp.resize(count, 0);
        }
    }

    void clear_state(std::uint32_t count) {
        ensure_capacity(count);
        if (++current_stamp == 0) {
            std::fill(stamp.begin(), stamp.end(), 0u);
            current_stamp = 1;
        }
        while (!open.empty()) open.pop();
        next_seq = 0;
        initialized = false;
    }

    r::NodeRecord& record_of(std::uint32_t ord) {
        if (stamp[ord] != current_stamp) {
            stamp[ord] = current_stamp;
            records[ord] = r::NodeRecord{};
        }
        return records[ord];
    }

    bool has_record(std::uint32_t ord) const {
        return ord < stamp.size() && stamp[ord] == current_stamp;
    }
};

struct FastRegOpenNode {
    std::int32_t priority;
    std::uint64_t seq;
    std::int32_t node;
    bool operator>(const FastRegOpenNode& o) const noexcept {
        return priority != o.priority ? priority > o.priority : seq > o.seq;
    }
};

struct FastRegRecord {
    std::int32_t priority = std::numeric_limits<std::int32_t>::max();
    std::int32_t predecessor = -1;
    std::int32_t acc_cost = 0;
    std::int32_t acc_danger = 0;
};

struct FastRegionalContext {
    std::array<FastRegRecord, MNM_PF_MAX_REGIONS> records{};
    std::array<std::uint32_t, MNM_PF_MAX_REGIONS> stamp{};
    std::uint32_t current_stamp = 0;
    std::priority_queue<FastRegOpenNode, std::vector<FastRegOpenNode>, std::greater<FastRegOpenNode>> open;
    std::uint64_t next_seq = 0;
    std::int32_t start = -1;
    std::int32_t dest = -1;
    std::int32_t best = -1;
    std::int32_t best_heuristic = 0;
    bool initialized = false;

    void clear_state() {
        if (++current_stamp == 0) {
            stamp.fill(0u);
            current_stamp = 1;
        }
        while (!open.empty()) open.pop();
        next_seq = 0;
        initialized = false;
    }

    FastRegRecord& record_of(std::int32_t node) {
        const auto idx = static_cast<std::size_t>(node);
        if (stamp[idx] != current_stamp) {
            stamp[idx] = current_stamp;
            records[idx] = FastRegRecord{};
        }
        return records[idx];
    }
};

struct WorkerState {
    std::array<FastTileContext, 2> tile_ctx;
    std::array<FastRegionalContext, MNM_PF_REG_CTX_COUNT> reg_ctx;
    std::array<mnm::stand_search::FastStandContext, MNM_PF_CTX_STAND_COUNT> stand_ctx;
    std::vector<r::TerrainValidityRecord> terrain_cache;
    std::uint32_t terrain_generation = 0;
    std::vector<MnmPfStandTerrainV1> ext_terrain_cache;
    std::vector<r::TerrainValidityRecord> ext_terrain_validity;
    std::uint32_t ext_terrain_generation = 0;
    std::vector<MnmPfStandSpellV1> spell_cache;
    std::vector<MnmPfStandSpeciesV1> species_cache;
    std::uint32_t static_generation = 0;
    std::vector<std::uint8_t> arc_blocked_scratch;
    std::vector<MnmPfStandPathEntryV1> stand_path_scratch;
    std::vector<MnmPfRegionStaticV1> region_static_cache;
    std::vector<MnmPfRegionDynamicV1> region_dyn_cache;
    std::uint32_t graph_generation = 0;
    std::vector<std::uint32_t> path_scratch;
    std::vector<std::uint8_t> seen_scratch;
};

bool region_edge_admitted(const MnmPfRegionEdgeV1& edge, const MnmPfHeaderV1& h) {
    if (!edge.cost) return false;
    if (h.move_type_08 < 0 || h.move_type_08 > 2) return false;
    const auto w = static_cast<unsigned>(h.move_type_08);
    const auto cap = [&](unsigned base) -> bool {
        return edge.clearance[base] != 0 && static_cast<int>(edge.clearance[base + w]) >= h.move_type_0c;
    };
    if (cap(0) || (h.move_object_104 && cap(3))) return true;
    if (h.move_type_44 == 1)
        return cap(12) && h.move_type_0c >= static_cast<int>(edge.clearance[14 + w]);
    if (h.move_type_44 == 2) return cap(6);
    return h.move_type_44 == 3 && cap(9);
}

std::int32_t region_heuristic(const MnmPfRegionStaticV1& a, const MnmPfRegionStaticV1& b,
                              r::MapDimensions d) {
    return wrap_mul(
        r::distance_metric(2 * r::wrapped_difference(a.x, b.x, d.x),
                           2 * r::wrapped_difference(a.y, b.y, d.y), a.z - b.z),
        4u);
}

void handle_tile_search(MnmPfChannelV1* ch, WorkerState& ws) {
    auto& h = ch->header;
    h.result = MNM_PF_DECLINED;
    if (h.context_id > 1u || h.init > 1u || h.budget <= 0 || h.budget > 4096 ||
        h.dim_x <= 0 || h.dim_x > 256 || h.dim_y <= 0 || h.dim_y > 256 ||
        h.dim_z <= 0 || h.dim_z > 32 || h.plane_stride != h.dim_x * h.dim_y ||
        h.boundary < 0 || h.boundary > h.dim_z || !h.object_token || !h.cell_base ||
        h.target_x < 0 || h.target_x >= h.dim_x || h.target_y < 0 || h.target_y >= h.dim_y ||
        h.target_z < 0 || h.target_z >= h.dim_z ||
        !h.terrain_count || h.terrain_count > MNM_PF_MAX_TERRAIN_DEFS) {
        return;
    }
    const std::uint32_t total_cells = static_cast<std::uint32_t>(h.plane_stride) * static_cast<std::uint32_t>(h.dim_z);
    if (static_cast<std::uint64_t>(h.cell_base) + static_cast<std::uint64_t>(total_cells) * 12u > 0x100000000ull)
        return;

    const std::uint32_t cell_area = h.win_side ? h.win_side * h.win_side : static_cast<std::uint32_t>(h.plane_stride);
    if (h.win_side && (h.win_side > static_cast<std::uint32_t>(h.dim_x) ||
                       h.win_side > static_cast<std::uint32_t>(h.dim_y) ||
                       h.win_left >= static_cast<std::uint32_t>(h.dim_x) ||
                       h.win_top >= static_cast<std::uint32_t>(h.dim_y))) {
        return;
    }
    const std::uint32_t cell_count = cell_area * static_cast<std::uint32_t>(h.dim_z);
    const std::uint32_t cell_bytes = cell_count * MNM_PF_CELL_BYTES;
    const std::uint32_t terrain_bytes = h.terrain_included ? h.terrain_count * sizeof(MnmPfTerrainDefV1) : 0u;
    const std::uint32_t expected_bytes = MNM_PF_ACTOR_BLOCK + cell_bytes + terrain_bytes;
    if (h.payload_bytes != expected_bytes || expected_bytes > MNM_PF_PAYLOAD_CAP) return;

    if (h.terrain_included) {
        ws.terrain_cache.assign(h.terrain_count, r::TerrainValidityRecord{});
        const auto* src = reinterpret_cast<const MnmPfTerrainDefV1*>(
            ch->payload + MNM_PF_ACTOR_BLOCK + cell_bytes);
        for (std::uint32_t i = 0; i < h.terrain_count; ++i) {
            ws.terrain_cache[i].classification_94 = src[i].classification_94;
            ws.terrain_cache[i].flags_b0 = static_cast<std::uint8_t>(src[i].flags_b0 & 0xffu);
        }
        ws.terrain_generation = h.terrain_generation;
    } else if (!h.terrain_generation || h.terrain_generation != ws.terrain_generation ||
               ws.terrain_cache.size() != h.terrain_count) {
        return;
    }

    auto& ctx = ws.tile_ctx[h.context_id];
    const r::MapDimensions dims{h.dim_x, h.dim_y, h.dim_z};
    const r::Coordinates target{h.target_x, h.target_y, h.target_z};

    if (!h.init) {
        if (!ctx.initialized || ctx.dims.x != dims.x || ctx.dims.y != dims.y || ctx.dims.z != dims.z ||
            ctx.cell_base != h.cell_base || ctx.object_token != h.object_token ||
            ctx.unknown_arg != h.unknown_arg || ctx.target.x != target.x ||
            ctx.target.y != target.y || ctx.target.z != target.z) {
            return;
        }
    }

    if (ctx.rows.size() != static_cast<std::size_t>(dims.y)) {
        ctx.rows.resize(static_cast<std::size_t>(dims.y));
        for (int y = 0; y < dims.y; ++y) ctx.rows[static_cast<std::size_t>(y)] = y * dims.x;
    }
    if (ctx.layers.size() != static_cast<std::size_t>(dims.z)) {
        ctx.layers.resize(static_cast<std::size_t>(dims.z));
        for (int z = 0; z < dims.z; ++z) ctx.layers[static_cast<std::size_t>(z)] = z * h.plane_stride;
    }
    const r::RouteCellWindow window = h.win_side
        ? r::RouteCellWindow{static_cast<int>(h.win_left), static_cast<int>(h.win_top),
                             static_cast<int>(h.win_side)}
        : r::RouteCellWindow{0, 0, 0};

    std::memcpy(&ctx.object, ch->payload, MNM_PF_ACTOR_BYTES);
    std::memcpy(ctx.scalar_type.data(), ch->payload + MNM_PF_ACTOR_PADDED, MNM_PF_SCALAR_BYTES);
    std::memcpy(ctx.generator_type.data(),
                ch->payload + MNM_PF_ACTOR_PADDED + MNM_PF_SCALAR_BYTES,
                MNM_PF_GENERATOR_BYTES);
    const auto* cells_ptr = reinterpret_cast<const r::OccupancyCell*>(ch->payload + MNM_PF_ACTOR_BLOCK);

    const r::Coordinates start_pos{load_at<std::int32_t>(&ctx.object, 8),
                                   load_at<std::int32_t>(&ctx.object, 12),
                                   load_at<std::int32_t>(&ctx.object, 16)};
    if (start_pos.x < 0 || start_pos.x >= dims.x || start_pos.y < 0 || start_pos.y >= dims.y ||
        start_pos.z < 0 || start_pos.z >= dims.z) {
        return;
    }
    const std::uint32_t start_ord =
        static_cast<std::uint32_t>(start_pos.x + start_pos.y * dims.x + start_pos.z * h.plane_stride);
    const std::uint32_t dest_ord =
        static_cast<std::uint32_t>(target.x + target.y * dims.x + target.z * h.plane_stride);
    if (!h.init && (ctx.start_ord != start_ord || ctx.dest_ord != dest_ord)) return;

    const auto ord_to_coords = [&](std::uint32_t ord) -> r::Coordinates {
        const int o = static_cast<int>(ord);
        return {o % dims.x, (o % h.plane_stride) / dims.x, o / h.plane_stride};
    };
    const auto heuristic = [&](std::uint32_t ord) -> std::int32_t {
        return r::route_heuristic(ord_to_coords(ord), target, dims);
    };

    try {
        /* Build zero-copy NeighborHelpers directly over shared payload cells and cached terrain. */
        const r::OccupancyMapView map{dims, cells_ptr, cell_count, ctx.rows.data(), ctx.rows.size(),
                                      ctx.layers.data(), ctx.layers.size(), h.plane_stride, dims.z, window};
        const r::CellValidityMapView view{map, ws.terrain_cache.data(), ws.terrain_cache.size()};
        r::MovementHelpers movement;
        movement.dimensions = dims;
        const auto boundary = h.boundary;
        movement.boundary = [boundary] { return boundary; };
        movement.layer_count = [dz = dims.z] { return dz; };
        r::RecordQueryHelpers query;
        query.dimensions = dims;
        query.boundary = movement.boundary;
        movement = r::with_clearance_tests(movement, view);
        movement = r::with_record_query(movement, r::with_cell_support(query, view));
        r::ValidityHelpers validity;
        validity.dimensions = dims;
        movement = r::with_validity_test(movement, r::with_cell_validity_test(validity, view));
        movement = r::with_boundary_test(movement);

        const auto obj_token = h.object_token;
        const auto acc_state = r::CreatureAcceptanceState{
            load_at<std::int32_t>(&ctx.object, 0), load_at<std::int32_t>(&ctx.object, 0xa8),
            load_at<std::int32_t>(&ctx.object, 0x104), load_at<std::int32_t>(&ctx.object, 0x5ec),
            load_at<std::uint8_t>(&ctx.object, 0x723),
            load_at<std::int32_t>(ctx.scalar_type.data(), 8),
            load_at<std::int32_t>(ctx.scalar_type.data(), 12),
            load_at<std::int32_t>(ctx.scalar_type.data(), 0x44)};
        r::CreatureAcceptanceHelpers acceptance;
        acceptance.dimensions = dims;
        acceptance.object_state = [obj_token, acc_state](std::uint32_t token) {
            if (token != obj_token) throw std::invalid_argument("unexpected creature token");
            return acc_state;
        };
        acceptance = r::with_movement_test(acceptance, movement);
        r::CellHelpers cell_helpers;
        cell_helpers.dimensions = dims;
        acceptance = r::with_cell_test(acceptance, r::with_occupancy_test(cell_helpers, map));

        r::NeighborHelpers nh;
        nh.dimensions = dims;
        const auto base = h.cell_base;
        const auto plane = h.plane_stride;
        nh.node_at = [base, dims, plane](r::Coordinates p) {
            if (p.x < 0 || p.x >= dims.x || p.y < 0 || p.y >= dims.y || p.z < 0 || p.z >= dims.z)
                throw std::invalid_argument("out-of-bounds coordinates");
            return static_cast<r::NodeId>(base + static_cast<std::uint32_t>(p.x + p.y * dims.x + p.z * plane) * 12u);
        };
        nh.coordinates = [base, total_cells, plane, width = dims.x](r::NodeId token) {
            if (token < base || (token - base) % 12u != 0 || (token - base) / 12u >= total_cells)
                throw std::out_of_range("invalid cell token");
            const int o = static_cast<int>((token - base) / 12u);
            return r::Coordinates{o % width, (o % plane) / width, o / plane};
        };
        const auto terrain_sz = ws.terrain_cache.size();
        nh.cell = [base, map, terrain_sz](r::NodeId token) {
            if (token < base || (token - base) % 12u != 0) throw std::invalid_argument("invalid cell token");
            const auto& cell = r::occupancy_cell(map, (token - base) / 12u);
            const auto tid = load_at<std::uint16_t>(&cell, 0);
            if (tid >= terrain_sz) throw std::invalid_argument("terrain index out of bounds");
            return r::NeighborCell{tid, load_at<std::uint16_t>(&cell, 8), cell.flags_0a};
        };
        const r::NeighborRecord nrec{load_at<std::int32_t>(ctx.generator_type.data(), 0x589),
                                     load_at<std::uint32_t>(ctx.generator_type.data(), 0x5ad) != 0, 0};
        nh.record = [obj_token, nrec](const r::NeighborDescriptor& desc, r::Coordinates) {
            if (desc.mode || desc.object != obj_token) throw std::invalid_argument("unexpected descriptor");
            return nrec;
        };
        const auto d03 = load_at<std::int32_t>(&ctx.object, 0xd03);
        nh.object_d03 = [obj_token, d03](std::uint32_t token) {
            if (token != obj_token) throw std::invalid_argument("unexpected object_d03 token");
            return d03;
        };
        nh = r::with_creature_acceptance(nh, acceptance);
        r::CreatureScalarState scalar_state;
        scalar_state.type_3c = load_at<std::int32_t>(ctx.scalar_type.data(), 0x3c);
        scalar_state.type_10 = load_at<std::int32_t>(ctx.scalar_type.data(), 0x10);
        std::memcpy(scalar_state.type_d8.data(), ctx.scalar_type.data() + 0xd8, sizeof(scalar_state.type_d8));
        scalar_state.object_778 = load_at<std::int32_t>(&ctx.object, 0x778);
        scalar_state.object_77c = load_at<std::int32_t>(&ctx.object, 0x77c);
        scalar_state.default_scalar = h.default_scalar;
        std::memcpy(&scalar_state.slope_global, &h.slope_bits, sizeof(float));
        nh = r::with_creature_scalar(nh, [obj_token, scalar_state](std::uint32_t token) {
            if (token != obj_token) throw std::invalid_argument("unexpected scalar token");
            return scalar_state;
        });

        const auto world = r::neighbor_search_world(std::move(nh), target, h.object_token);
        const auto expand = [&](std::uint32_t ord, const r::MovementPayload& prior) {
            return world.expand(static_cast<r::NodeId>(h.cell_base + ord * 12u), prior,
                                ctx.object, h.unknown_arg);
        };

        if (h.init) {
            ctx.clear_state(total_cells);
            ctx.cell_count = total_cells;
            ctx.cell_base = h.cell_base;
            ctx.dims = dims;
            ctx.object_token = h.object_token;
            ctx.unknown_arg = h.unknown_arg;
            ctx.target = target;
            ctx.start_ord = start_ord;
            ctx.dest_ord = dest_ord;
            ctx.best_ord = start_ord;
            ctx.best_heuristic = heuristic(start_ord);
            ctx.open.push({0, ctx.next_seq++, start_ord});
            ctx.record_of(start_ord).priority = 0;
            ctx.initialized = true;
        }

        struct UndoRec {
            std::uint32_t ord;
            std::uint32_t old_stamp;
            r::NodeRecord old_rec;
        };
        const bool track_undo = (!h.init && h.win_side != 0u);
        decltype(ctx.open) saved_open;
        std::uint64_t saved_next_seq = ctx.next_seq;
        std::uint32_t saved_best_ord = ctx.best_ord;
        std::int32_t saved_best_heuristic = ctx.best_heuristic;
        std::vector<UndoRec> undo_recs;
        if (track_undo) {
            saved_open = ctx.open;
            undo_recs.reserve(256);
        }

        std::int32_t remaining = h.budget;
        std::uint32_t expansions = 0;
        bool budget_exit = false;

        try {
            while (!ctx.open.empty()) {
                const auto front = ctx.open.top();
                const auto dest_prio = ctx.has_record(dest_ord)
                                           ? ctx.records[dest_ord].priority
                                           : std::numeric_limits<std::int32_t>::max();
                if (front.priority >= dest_prio) {
                    break;
                }
                std::vector<r::Candidate> candidates;
                if (remaining > 0) {
                    const auto prior_mov = ctx.record_of(front.ord).movement;
                    candidates = expand(front.ord, prior_mov);
                    --remaining;
                    ++expansions;
                }
                if (remaining <= 0) {
                    budget_exit = true;
                    break;
                }
                ctx.open.pop();
                const auto cur_h = heuristic(front.ord);
                const auto cur_token = static_cast<r::NodeId>(h.cell_base + front.ord * 12u);
                for (const auto& cand : candidates) {
                    if (cand.node < h.cell_base || (cand.node - h.cell_base) % 12u != 0)
                        throw std::runtime_error("invalid candidate node token");
                    const std::uint32_t next_ord = (cand.node - h.cell_base) / 12u;
                    if (next_ord >= total_cells) throw std::runtime_error("candidate ordinal out of range");
                    const auto next_h = heuristic(next_ord);
                    const auto tentative = wrap_add(wrap_add(wrap_sub(cand.edge_cost, cur_h), next_h), front.priority);
                    const auto old_stamp = ctx.stamp[next_ord];
                    const auto old_rec = ctx.records[next_ord];
                    auto& rec = ctx.record_of(next_ord);
                    if (tentative < rec.priority) {
                        if (track_undo) {
                            undo_recs.push_back({next_ord, old_stamp, old_rec});
                        }
                        rec.priority = tentative;
                        rec.predecessor = cur_token;
                        rec.movement = cand.movement;
                        ctx.open.push({tentative, ctx.next_seq++, next_ord});
                        if (next_h < ctx.best_heuristic) {
                            ctx.best_heuristic = next_h;
                            ctx.best_ord = next_ord;
                        }
                    } else if (track_undo && old_stamp != ctx.current_stamp) {
                        undo_recs.push_back({next_ord, old_stamp, old_rec});
                    }
                }
            }
        } catch (const std::out_of_range&) {
            if (track_undo) {
                for (auto it = undo_recs.rbegin(); it != undo_recs.rend(); ++it) {
                    ctx.stamp[it->ord] = it->old_stamp;
                    ctx.records[it->ord] = it->old_rec;
                }
                ctx.open = std::move(saved_open);
                ctx.next_seq = saved_next_seq;
                ctx.best_ord = saved_best_ord;
                ctx.best_heuristic = saved_best_heuristic;
                h.result = MNM_PF_NEED_FULL_MAP;
                return;
            }
            throw;
        }

        /* Reconstruct path from best_ord back to start_ord, matching route_search.cpp. */
        ws.path_scratch.clear();
        if (ws.seen_scratch.size() < total_cells) ws.seen_scratch.assign(total_cells, 0u);
        for (std::uint32_t cur = ctx.best_ord;;) {
            if (cur >= total_cells || ws.seen_scratch[cur]) {
                for (auto u : ws.path_scratch) ws.seen_scratch[u] = 0u;
                ctx.initialized = false;
                return;
            }
            ws.seen_scratch[cur] = 1u;
            ws.path_scratch.push_back(cur);
            if (cur == start_ord) break;
            const auto pred = ctx.record_of(cur).predecessor;
            if (pred < h.cell_base || (pred - h.cell_base) % 12u != 0) {
                for (auto u : ws.path_scratch) ws.seen_scratch[u] = 0u;
                ctx.initialized = false;
                return;
            }
            cur = (pred - h.cell_base) / 12u;
        }
        for (auto u : ws.path_scratch) ws.seen_scratch[u] = 0u;
        std::reverse(ws.path_scratch.begin(), ws.path_scratch.end());

        /* Emit exact 524-byte RouteSnapshot preserving trailing bytes from object.route. */
        r::RouteSnapshot route{};
        std::memcpy(&route, &ctx.object.route, sizeof(route));
        route.target_x = target.x;
        route.target_y = target.y;
        route.target_z = target.z;
        route.unknown_0c = 0;
        route.waypoint_count = 0;

        auto prev = start_pos;
        auto direction = load_at<std::int32_t>(&ctx.object, 0x608);
        static constexpr std::array<std::int32_t, 9> kDirections{7, 0, 1, 6, 0, 2, 5, 4, 3};
        for (std::size_t idx = 1; idx < ws.path_scratch.size() && idx <= 16; ++idx) {
            const auto ord = ws.path_scratch[idx];
            const auto pos = ord_to_coords(ord);
            std::int32_t vdelta = 0;
            if (pos.x == prev.x && pos.y == prev.y) {
                vdelta = pos.z - prev.z;
            } else {
                const auto dx = r::wrapped_difference(pos.x, prev.x, dims.x);
                const auto dy = r::wrapped_difference(pos.y, prev.y, dims.y);
                if (dx < -1 || dx > 1 || dy < -1 || dy > 1) {
                    ctx.initialized = false;
                    return;
                }
                direction = kDirections[static_cast<std::size_t>(dx + 3 * dy + 4)];
            }
            const auto cat = ctx.record_of(ord).movement.category;
            const r::Waypoint wp{pos.x, pos.y, pos.z, direction, vdelta,
                                 static_cast<std::uint32_t>(cat == 1 || cat == 2 || cat == 3), cat};
            std::memcpy(route.unknown_14.data() + (idx - 1) * sizeof(r::Waypoint), &wp, sizeof(wp));
            ++route.waypoint_count;
            prev = pos;
        }

        std::memcpy(ch->route_snapshot, &route, MNM_PF_ROUTE_BYTES);
        h.remaining_budget = remaining;
        h.expansions = expansions;
        h.best_cell_ordinal = ctx.best_ord;
        h.best_heuristic = ctx.best_heuristic;
        h.best_priority = ctx.record_of(ctx.best_ord).priority;
        h.init_out = budget_exit ? 0u : 1u;
        h.next_win_left = 0u;
        h.next_win_top = 0u;
        h.next_win_side = 0u;
        if (budget_exit && !ctx.open.empty() && dims.x == dims.y) {
            const auto focus = ord_to_coords(ctx.open.top().ord);
            const auto best_p = ord_to_coords(ctx.best_ord);
            const int dx = std::abs(r::wrapped_difference(best_p.x, focus.x, dims.x));
            const int dy = std::abs(r::wrapped_difference(best_p.y, focus.y, dims.y));
            const int rad = std::clamp(std::max(dx, dy) + 12, 14, 24);
            const int side = rad * 2 + 1;
            if (side < dims.x) {
                h.next_win_left = static_cast<std::uint32_t>((focus.x + dims.x - rad) % dims.x);
                h.next_win_top = static_cast<std::uint32_t>((focus.y + dims.y - rad) % dims.y);
                h.next_win_side = static_cast<std::uint32_t>(side);
            }
        }
        if (!budget_exit) ctx.initialized = false;
        h.result = budget_exit ? MNM_PF_PENDING : MNM_PF_COMPLETE;
    } catch (const std::out_of_range&) {
        ctx.initialized = false;
        if (h.win_side && h.init) {
            h.result = MNM_PF_NEED_FULL_MAP;
        } else {
            h.result = MNM_PF_DECLINED;
        }
    } catch (const std::exception&) {
        ctx.initialized = false;
        h.result = MNM_PF_DECLINED;
    }
}

void handle_regional_search(MnmPfChannelV1* ch, WorkerState& ws) {
    auto& h = ch->header;
    h.result = MNM_PF_DECLINED;
    if (h.context_id < MNM_PF_CTX_REGIONAL || h.context_id >= MNM_PF_CTX_REGIONAL + MNM_PF_REG_CTX_COUNT ||
        h.region_count == 0 || h.region_count > MNM_PF_MAX_REGIONS ||
        h.start_region < 0 || static_cast<std::uint32_t>(h.start_region) >= h.region_count ||
        h.end_region < 0 || static_cast<std::uint32_t>(h.end_region) >= h.region_count ||
        h.dim_x <= 0 || h.dim_x > 256 || h.dim_y <= 0 || h.dim_y > 256 ||
        h.dim_z <= 0 || h.dim_z > 32 || h.budget <= 0 || h.budget > 4096) {
        return;
    }

    const bool cached = (h.reg_flags & MNM_PF_RF_GRAPH_CACHED) != 0;
    const bool dyn_zero = (h.reg_flags & MNM_PF_RF_DYN_ZERO) != 0;
    const bool dyn_cached = (h.reg_flags & MNM_PF_RF_DYN_CACHED) != 0;
    const std::uint32_t static_bytes = cached ? 0u : h.region_count * sizeof(MnmPfRegionStaticV1);
    const std::uint32_t dyn_bytes = (dyn_zero || dyn_cached) ? 0u : h.region_count * sizeof(MnmPfRegionDynamicV1);
    if (h.payload_bytes != static_bytes + dyn_bytes || h.payload_bytes > MNM_PF_PAYLOAD_CAP) return;

    if (!cached) {
        ws.region_static_cache.resize(h.region_count);
        std::memcpy(ws.region_static_cache.data(), ch->payload, static_bytes);
        ws.graph_generation = h.graph_generation;
    } else if (!h.graph_generation || h.graph_generation != ws.graph_generation ||
               ws.region_static_cache.size() != h.region_count) {
        return;
    }

    const MnmPfRegionDynamicV1* dyn = nullptr;
    if (dyn_zero) {
        dyn = nullptr;
    } else if (dyn_cached) {
        if (ws.region_dyn_cache.size() != h.region_count) return;
        dyn = ws.region_dyn_cache.data();
    } else {
        ws.region_dyn_cache.resize(h.region_count);
        std::memcpy(ws.region_dyn_cache.data(), ch->payload + static_bytes, dyn_bytes);
        dyn = ws.region_dyn_cache.data();
    }
    auto& ctx = ws.reg_ctx[h.context_id - MNM_PF_CTX_REGIONAL];
    const r::MapDimensions dims{h.dim_x, h.dim_y, h.dim_z};

    if (h.init) {
        ctx.clear_state();
        ctx.start = h.start_region;
        ctx.dest = h.end_region;
        ctx.best = h.start_region;
        ctx.best_heuristic = region_heuristic(ws.region_static_cache[h.start_region],
                                              ws.region_static_cache[h.end_region], dims);
        ctx.open.push({0, ctx.next_seq++, h.start_region});
        ctx.record_of(h.start_region).priority = 0;
        ctx.initialized = true;
    } else if (!ctx.initialized || ctx.start != h.start_region || ctx.dest != h.end_region) {
        return;
    }

    const bool has_creature = (h.reg_flags & MNM_PF_RF_HAS_CREATURE) != 0;
    const bool danger_pen = (h.reg_flags & MNM_PF_RF_DANGER_PENALTY) != 0;
    const bool traffic_pen = (h.reg_flags & MNM_PF_RF_TRAFFIC_PENALTY) != 0;

    std::int32_t remaining = h.budget;
    std::uint32_t expansions = 0;
    bool budget_exit = false;

    struct RegCand {
        std::int32_t edge_cost;
        std::int32_t dest;
        std::int32_t acc_cost;
        std::int32_t acc_danger;
    };
    std::array<RegCand, MNM_PF_REG_EDGES> admitted{};

    while (!ctx.open.empty()) {
        const auto front = ctx.open.top();
        const auto dest_prio = ctx.stamp[static_cast<std::size_t>(ctx.dest)] == ctx.current_stamp
                                   ? ctx.records[static_cast<std::size_t>(ctx.dest)].priority
                                   : std::numeric_limits<std::int32_t>::max();
        if (front.priority >= dest_prio) {
            break;
        }
        std::uint32_t admitted_n = 0;
        if (remaining > 0) {
            const auto& node_static = ws.region_static_cache[static_cast<std::size_t>(front.node)];
            const auto& prior = ctx.record_of(front.node);
            const auto prior_cost = prior.acc_cost;
            const auto prior_danger = prior.acc_danger;
            const auto node_traffic = dyn ? dyn[front.node].traffic : 0;
            for (std::uint32_t e = 0; e < MNM_PF_REG_EDGES; ++e) {
                const auto& edge = node_static.edges[e];
                if (!region_edge_admitted(edge, h)) continue;
                if (edge.destination < 0 || static_cast<std::uint32_t>(edge.destination) >= h.region_count)
                    return;
                std::int32_t cost = edge.cost;
                const std::int32_t acc_cost = wrap_add(prior_cost, edge.cost);
                std::int32_t acc_danger = 0;
                if (has_creature) {
                    const std::int32_t d = dyn ? dyn[edge.destination].danger : 0;
                    acc_danger = wrap_add(prior_danger, d);
                    if (danger_pen) {
                        cost = wrap_mul(cost, static_cast<std::uint32_t>(wrap_add(wrap_mul(d, 10u), 1)));
                    }
                }
                if (traffic_pen) {
                    cost = wrap_mul(wrap_mul(cost, static_cast<std::uint32_t>(node_traffic + 1)), 2u);
                }
                admitted[admitted_n++] = {cost, edge.destination, acc_cost, acc_danger};
            }
            --remaining;
            ++expansions;
        }
        if (remaining <= 0) {
            budget_exit = true;
            break;
        }
        ctx.open.pop();
        const auto cur_h = region_heuristic(ws.region_static_cache[static_cast<std::size_t>(front.node)],
                                            ws.region_static_cache[static_cast<std::size_t>(ctx.dest)], dims);
        for (std::uint32_t i = 0; i < admitted_n; ++i) {
            const auto& c = admitted[i];
            const auto nh = region_heuristic(ws.region_static_cache[static_cast<std::size_t>(c.dest)],
                                             ws.region_static_cache[static_cast<std::size_t>(ctx.dest)], dims);
            const auto prio = wrap_add(wrap_add(wrap_sub(c.edge_cost, cur_h), nh), front.priority);
            auto& rec = ctx.record_of(c.dest);
            if (prio < rec.priority) {
                rec.priority = prio;
                rec.predecessor = front.node;
                rec.acc_cost = c.acc_cost;
                rec.acc_danger = c.acc_danger;
                ctx.open.push({prio, ctx.next_seq++, c.dest});
                if (nh < ctx.best_heuristic) {
                    ctx.best_heuristic = nh;
                    ctx.best = c.dest;
                }
            }
        }
    }

    std::array<std::int32_t, MNM_PF_MAX_REGIONS> chain{};
    std::array<std::uint8_t, MNM_PF_MAX_REGIONS> seen{};
    std::uint32_t chain_len = 0;
    for (std::int32_t cur = ctx.best;;) {
        if (cur < 0 || static_cast<std::uint32_t>(cur) >= h.region_count ||
            seen[static_cast<std::size_t>(cur)] || chain_len >= MNM_PF_MAX_REGIONS) {
            ctx.initialized = false;
            return;
        }
        seen[static_cast<std::size_t>(cur)] = 1u;
        chain[chain_len++] = cur;
        if (cur == ctx.start) break;
        cur = ctx.record_of(cur).predecessor;
    }
    const auto& best_rec = ctx.record_of(ctx.best);
    if (h.op == MNM_PF_OP_EVAL_REGIONAL) {
        /* Strategic AI evaluators store path_vec in best -> ... -> start order. */
        if (chain_len * sizeof(std::int32_t) > MNM_PF_PAYLOAD_CAP) {
            ctx.initialized = false;
            return;
        }
        std::memcpy(ch->payload, chain.data(), chain_len * sizeof(std::int32_t));
        h.reg_path_len = chain_len;
        h.reg_reached = (ctx.best == ctx.dest && !budget_exit && remaining > 0) ? 1u : 0u;
    } else {
        std::reverse(chain.begin(), chain.begin() + chain_len);
        const std::uint32_t out_n = std::min<std::uint32_t>(chain_len, MNM_PF_REG_PATH_MAX);
        for (std::uint32_t i = 0; i < out_n; ++i) ch->reg_path[i] = chain[i];
        if (out_n < MNM_PF_REG_PATH_MAX) ch->reg_path[out_n] = -1;
        h.reg_path_len = out_n;
        h.reg_reached = (ctx.best == ctx.dest) ? 1u : 0u;
    }

    h.remaining_budget = remaining;
    h.expansions = expansions;
    h.init_out = budget_exit ? 0u : 1u;
    h.reg_best_node = ctx.best;
    h.reg_best_cost = best_rec.acc_cost;
    h.reg_best_danger = best_rec.acc_danger;
    h.best_heuristic = ctx.best_heuristic;
    h.best_priority = best_rec.priority;
    if (!budget_exit) ctx.initialized = false;
    h.result = budget_exit ? MNM_PF_PENDING : MNM_PF_COMPLETE;
}

void handle_stand_op(MnmPfChannelV1* ch, WorkerState& ws) {
    namespace ss = mnm::stand_search;
    auto& h = ch->header;
    h.result = MNM_PF_DECLINED;
    const bool is_los_only = (h.op == MNM_PF_OP_STAND_LOS);

    if ((!is_los_only && (h.context_id < MNM_PF_CTX_STAND_BASE ||
                          h.context_id >= MNM_PF_CTX_STAND_BASE + MNM_PF_CTX_STAND_COUNT)) ||
        h.init > 1u || (!is_los_only && (h.budget < -4096 || h.budget > 4096)) ||
        h.dim_x <= 0 || h.dim_x > 256 || h.dim_y <= 0 || h.dim_y > 256 ||
        h.dim_z <= 0 || h.dim_z > 32 || h.plane_stride != h.dim_x * h.dim_y ||
        h.boundary < 0 || h.boundary > h.dim_z || !h.object_token || !h.cell_base ||
        !h.terrain_count || h.terrain_count > MNM_PF_MAX_TERRAIN_DEFS ||
        h.payload_bytes < sizeof(MnmPfStandReqV1) + MNM_PF_ACTOR_BLOCK ||
        h.payload_bytes > MNM_PF_PAYLOAD_CAP) {
        return;
    }

    const std::uint32_t total_cells =
        static_cast<std::uint32_t>(h.plane_stride) * static_cast<std::uint32_t>(h.dim_z);
    if (static_cast<std::uint64_t>(h.cell_base) + static_cast<std::uint64_t>(total_cells) * 12u >
        0x100000000ull) {
        return;
    }

    const std::uint32_t cell_area =
        h.win_side ? h.win_side * h.win_side : static_cast<std::uint32_t>(h.plane_stride);
    if (h.win_side && (h.win_side > static_cast<std::uint32_t>(h.dim_x) ||
                       h.win_side > static_cast<std::uint32_t>(h.dim_y) ||
                       h.win_left >= static_cast<std::uint32_t>(h.dim_x) ||
                       h.win_top >= static_cast<std::uint32_t>(h.dim_y))) {
        return;
    }

    MnmPfStandReqV1 req{};
    std::memcpy(&req, ch->payload, sizeof(req));
    if (req.creature_count > MNM_PF_MAX_CREATURES || req.effect_count > MNM_PF_MAX_EFFECTS ||
        req.spell_count == 0u || req.spell_count > MNM_PF_MAX_SPELLS ||
        req.species_count == 0u || req.species_count > MNM_PF_MAX_SPECIES ||
        req.spell_id >= req.spell_count ||
        req.start_x < 0 || req.start_x >= h.dim_x ||
        req.start_y < 0 || req.start_y >= h.dim_y ||
        req.start_z < 0 || req.start_z >= h.dim_z ||
        req.aim_x < 0 || req.aim_x >= h.dim_x ||
        req.aim_y < 0 || req.aim_y >= h.dim_y ||
        req.aim_z < 0 || req.aim_z >= h.dim_z ||
        req.max_z_px <= 0 || req.max_z_px > 1024) {
        return;
    }

    const std::uint32_t cell_count = cell_area * static_cast<std::uint32_t>(h.dim_z);
    const std::uint32_t cell_bytes = cell_count * MNM_PF_CELL_BYTES;
    const std::uint32_t creature_bytes = req.creature_count * sizeof(MnmPfStandCreatureV1);
    const std::uint32_t effect_bytes = req.effect_count * sizeof(MnmPfStandEffectV1);
    const bool ext_terrain_inc = (req.flags & MNM_PF_SF_EXT_TERRAIN_INC) != 0u;
    const bool static_inc = (req.flags & MNM_PF_SF_STATIC_INCLUDED) != 0u;
    const std::uint32_t ext_terrain_bytes =
        ext_terrain_inc ? h.terrain_count * sizeof(MnmPfStandTerrainV1) : 0u;
    const std::uint32_t static_bytes =
        static_inc ? (req.spell_count * sizeof(MnmPfStandSpellV1) +
                      req.species_count * sizeof(MnmPfStandSpeciesV1)) : 0u;

    std::uint64_t expected = static_cast<std::uint64_t>(sizeof(MnmPfStandReqV1)) +
                             MNM_PF_ACTOR_BLOCK + cell_bytes + creature_bytes + effect_bytes +
                             ext_terrain_bytes + static_bytes;
    if (expected != h.payload_bytes || expected > MNM_PF_PAYLOAD_CAP) return;

    const std::uint8_t* p = ch->payload + sizeof(MnmPfStandReqV1);
    const std::uint8_t* actor_block = p;
    p += MNM_PF_ACTOR_BLOCK;
    const auto* cells_ptr = reinterpret_cast<const r::OccupancyCell*>(p);
    p += cell_bytes;
    const auto* creatures_ptr = reinterpret_cast<const MnmPfStandCreatureV1*>(p);
    p += creature_bytes;
    const auto* effects_ptr = reinterpret_cast<const MnmPfStandEffectV1*>(p);
    p += effect_bytes;

    if (ext_terrain_inc) {
        ws.ext_terrain_cache.resize(h.terrain_count);
        std::memcpy(ws.ext_terrain_cache.data(), p, ext_terrain_bytes);
        ws.ext_terrain_validity.assign(h.terrain_count, r::TerrainValidityRecord{});
        for (std::uint32_t i = 0; i < h.terrain_count; ++i) {
            ws.ext_terrain_validity[i].classification_94 = ws.ext_terrain_cache[i].classification_94;
            ws.ext_terrain_validity[i].flags_b0 =
                static_cast<std::uint8_t>(ws.ext_terrain_cache[i].flags_b0 & 0xffu);
        }
        ws.ext_terrain_generation = req.ext_terrain_generation;
        p += ext_terrain_bytes;
    } else if (!req.ext_terrain_generation ||
               req.ext_terrain_generation != ws.ext_terrain_generation ||
               ws.ext_terrain_cache.size() != h.terrain_count) {
        return;
    }

    if (static_inc) {
        const std::uint32_t sp_bytes = req.spell_count * sizeof(MnmPfStandSpellV1);
        const std::uint32_t spec_bytes = req.species_count * sizeof(MnmPfStandSpeciesV1);
        ws.spell_cache.resize(req.spell_count);
        std::memcpy(ws.spell_cache.data(), p, sp_bytes);
        p += sp_bytes;
        ws.species_cache.resize(req.species_count);
        std::memcpy(ws.species_cache.data(), p, spec_bytes);
        ws.static_generation = req.static_generation;
    } else if (!req.static_generation || req.static_generation != ws.static_generation ||
               ws.spell_cache.size() != req.spell_count ||
               ws.species_cache.size() != req.species_count) {
        return;
    }

    const r::MapDimensions dims{h.dim_x, h.dim_y, h.dim_z};
    const r::RouteCellWindow window = h.win_side
        ? r::RouteCellWindow{static_cast<int>(h.win_left), static_cast<int>(h.win_top),
                             static_cast<int>(h.win_side)}
        : r::RouteCellWindow{0, 0, 0};

    float gravity_f = 0.969f;
    std::memcpy(&gravity_f, &req.gravity_bits, sizeof(gravity_f));

    ss::StandEvalEnv env;
    env.dims = dims;
    env.plane_stride = h.plane_stride;
    env.cells = cells_ptr;
    env.cell_count = cell_count;
    env.window = window;
    env.ext_terrain = ws.ext_terrain_cache.data();
    env.terrain_count = h.terrain_count;
    env.spells = ws.spell_cache.data();
    env.spell_count = req.spell_count;
    env.species = ws.species_cache.data();
    env.species_count = req.species_count;
    env.creatures = creatures_ptr;
    env.creature_count = req.creature_count;
    env.effects = effects_ptr;
    env.effect_count = req.effect_count;
    env.req = &req;
    env.caster_id = load_at<std::int32_t>(actor_block, 0x000);
    env.caster_owner = load_at<std::int32_t>(actor_block, 0x174);
    env.caster_species = load_at<std::int32_t>(actor_block, 0x0a8);
    env.gravity = gravity_f;
    env.arc_blocked = &ws.arc_blocked_scratch;

    if (is_los_only) {
        try {
            const std::int32_t rc = env.evaluate_stand_cell(req.start_x, req.start_y, req.start_z);
            MnmPfStandReplyV1 rep{};
            rep.found = (rc == 0) ? 1u : 0u;
            rep.los_code = rc;
            std::memcpy(ch->payload, &rep, sizeof(rep));
            h.result = MNM_PF_COMPLETE;
            h.init_out = 1u;
            h.remaining_budget = h.budget;
            h.expansions = 0u;
        } catch (const ss::WindowOverflowException&) {
            h.result = MNM_PF_NEED_FULL_MAP;
        } catch (const std::exception&) {
            h.result = MNM_PF_DECLINED;
        }
        return;
    }

    auto& ctx = ws.stand_ctx[h.context_id - MNM_PF_CTX_STAND_BASE];
    const std::uint32_t start_ord = static_cast<std::uint32_t>(
        req.start_x + req.start_y * dims.x + req.start_z * h.plane_stride);
    const std::int32_t target_id_key = (req.flags & MNM_PF_SF_IS_ACTOR_TARGET) ? req.target_id : -1;

    if (!h.init) {
        const bool is_actor = (req.flags & MNM_PF_SF_IS_ACTOR_TARGET) != 0u;
        if (!ctx.initialized || ctx.dims.x != dims.x || ctx.dims.y != dims.y || ctx.dims.z != dims.z ||
            ctx.cell_base != h.cell_base || ctx.stand_ctx_token != req.stand_ctx_token ||
            ctx.object_token != h.object_token || ctx.start_ord != start_ord ||
            ctx.spell_id != req.spell_id ||
            ((ctx.flags & MNM_PF_SF_IS_ACTOR_TARGET) != 0u) != is_actor ||
            (!is_actor && (ctx.aim_x != req.aim_x || ctx.aim_y != req.aim_y || ctx.aim_z != req.aim_z)) ||
            ctx.target_id != target_id_key) {
            return;
        }
        ctx.aim_x = req.aim_x;
        ctx.aim_y = req.aim_y;
        ctx.aim_z = req.aim_z;
    }

    if (ctx.rows.size() != static_cast<std::size_t>(dims.y)) {
        ctx.rows.resize(static_cast<std::size_t>(dims.y));
        for (int y = 0; y < dims.y; ++y) ctx.rows[static_cast<std::size_t>(y)] = y * dims.x;
    }
    if (ctx.layers.size() != static_cast<std::size_t>(dims.z)) {
        ctx.layers.resize(static_cast<std::size_t>(dims.z));
        for (int z = 0; z < dims.z; ++z) ctx.layers[static_cast<std::size_t>(z)] = z * h.plane_stride;
    }

    std::memcpy(&ctx.object, actor_block, MNM_PF_ACTOR_BYTES);
    std::memcpy(ctx.scalar_type.data(), actor_block + MNM_PF_ACTOR_PADDED, MNM_PF_SCALAR_BYTES);
    std::memcpy(ctx.generator_type.data(),
                actor_block + MNM_PF_ACTOR_PADDED + MNM_PF_SCALAR_BYTES,
                MNM_PF_GENERATOR_BYTES);

    ss::R250State rng;
    rng.load(req.rng_words);
    if (rng.idx1 >= 250u || rng.idx2 >= 250u) return;

    const auto ord_to_coords = [&](std::uint32_t ord) -> r::Coordinates {
        const int o = static_cast<int>(ord);
        return {o % dims.x, (o % h.plane_stride) / dims.x, o / h.plane_stride};
    };

    struct UndoRec {
        std::uint32_t ord;
        std::uint32_t old_stamp;
        ss::StandNodeRecord old_rec;
    };
    const bool track_undo = (!h.init && h.win_side != 0u);
    decltype(ctx.open) saved_open;
    std::uint64_t saved_next_seq = ctx.next_seq;
    std::int32_t saved_best_cost = ctx.best_cost;
    std::uint32_t saved_best_ord = ctx.best_ord;
    bool saved_has_best = ctx.has_best;
    std::vector<UndoRec> undo_recs;
    if (track_undo) {
        saved_open = ctx.open;
    }
    const auto restore_on_window_overflow = [&]() {
        if (h.init) {
            ctx.initialized = false;
        } else if (track_undo) {
            for (std::size_t i = undo_recs.size(); i--;) {
                const auto& u = undo_recs[i];
                ctx.stamp[u.ord] = u.old_stamp;
                ctx.records[u.ord] = u.old_rec;
            }
            ctx.open = std::move(saved_open);
            ctx.next_seq = saved_next_seq;
            ctx.best_cost = saved_best_cost;
            ctx.best_ord = saved_best_ord;
            ctx.has_best = saved_has_best;
        }
    };

    try {
        const r::OccupancyMapView map{dims, cells_ptr, cell_count, ctx.rows.data(), ctx.rows.size(),
                                      ctx.layers.data(), ctx.layers.size(), h.plane_stride, dims.z, window};
        const r::CellValidityMapView view{map, ws.ext_terrain_validity.data(), ws.ext_terrain_validity.size()};
        r::MovementHelpers movement;
        movement.dimensions = dims;
        const auto boundary = h.boundary;
        movement.boundary = [boundary] { return boundary; };
        movement.layer_count = [dz = dims.z] { return dz; };
        r::RecordQueryHelpers query;
        query.dimensions = dims;
        query.boundary = movement.boundary;
        movement = r::with_clearance_tests(movement, view);
        movement = r::with_record_query(movement, r::with_cell_support(query, view));
        r::ValidityHelpers validity;
        validity.dimensions = dims;
        movement = r::with_validity_test(movement, r::with_cell_validity_test(validity, view));
        movement = r::with_boundary_test(movement);

        const auto obj_token = h.object_token;
        const auto acc_state = r::CreatureAcceptanceState{
            load_at<std::int32_t>(&ctx.object, 0), load_at<std::int32_t>(&ctx.object, 0xa8),
            load_at<std::int32_t>(&ctx.object, 0x104), load_at<std::int32_t>(&ctx.object, 0x5ec),
            load_at<std::uint8_t>(&ctx.object, 0x723),
            load_at<std::int32_t>(ctx.scalar_type.data(), 8),
            load_at<std::int32_t>(ctx.scalar_type.data(), 12),
            load_at<std::int32_t>(ctx.scalar_type.data(), 0x44)};
        r::CreatureAcceptanceHelpers acceptance;
        acceptance.dimensions = dims;
        acceptance.object_state = [obj_token, acc_state](std::uint32_t token) {
            if (token != obj_token) throw std::invalid_argument("unexpected creature token");
            return acc_state;
        };
        acceptance = r::with_movement_test(acceptance, movement);
        r::CellHelpers cell_helpers;
        cell_helpers.dimensions = dims;
        acceptance = r::with_cell_test(acceptance, r::with_occupancy_test(cell_helpers, map));

        r::NeighborHelpers nh;
        nh.dimensions = dims;
        const auto base = h.cell_base;
        const auto plane = h.plane_stride;
        nh.node_at = [base, dims, plane](r::Coordinates p) {
            if (p.x < 0 || p.x >= dims.x || p.y < 0 || p.y >= dims.y || p.z < 0 || p.z >= dims.z)
                throw std::invalid_argument("out-of-bounds coordinates");
            return static_cast<r::NodeId>(
                base + static_cast<std::uint32_t>(p.x + p.y * dims.x + p.z * plane) * 12u);
        };
        nh.coordinates = [base, total_cells, plane, width = dims.x](r::NodeId token) {
            if (token < base || (token - base) % 12u != 0 || (token - base) / 12u >= total_cells)
                throw std::out_of_range("invalid cell token");
            const int o = static_cast<int>((token - base) / 12u);
            return r::Coordinates{o % width, (o % plane) / width, o / plane};
        };
        const auto terrain_sz = ws.ext_terrain_validity.size();
        nh.cell = [base, map, terrain_sz](r::NodeId token) {
            if (token < base || (token - base) % 12u != 0) throw std::invalid_argument("invalid cell token");
            const auto& cell = r::occupancy_cell(map, (token - base) / 12u);
            const auto tid = load_at<std::uint16_t>(&cell, 0);
            if (tid >= terrain_sz) throw std::invalid_argument("terrain index out of bounds");
            return r::NeighborCell{tid, load_at<std::uint16_t>(&cell, 8), cell.flags_0a};
        };
        const r::NeighborRecord nrec{load_at<std::int32_t>(ctx.generator_type.data(), 0x589),
                                     load_at<std::uint32_t>(ctx.generator_type.data(), 0x5ad) != 0, 0};
        nh.record = [obj_token, nrec](const r::NeighborDescriptor& desc, r::Coordinates) {
            if (desc.mode || desc.object != obj_token) throw std::invalid_argument("unexpected descriptor");
            return nrec;
        };
        const auto d03 = load_at<std::int32_t>(&ctx.object, 0xd03);
        nh.object_d03 = [obj_token, d03](std::uint32_t token) {
            if (token != obj_token) throw std::invalid_argument("unexpected object_d03 token");
            return d03;
        };
        nh = r::with_creature_acceptance(nh, acceptance);
        r::CreatureScalarState scalar_state;
        scalar_state.type_3c = load_at<std::int32_t>(ctx.scalar_type.data(), 0x3c);
        scalar_state.type_10 = load_at<std::int32_t>(ctx.scalar_type.data(), 0x10);
        std::memcpy(scalar_state.type_d8.data(), ctx.scalar_type.data() + 0xd8, sizeof(scalar_state.type_d8));
        scalar_state.object_778 = load_at<std::int32_t>(&ctx.object, 0x778);
        scalar_state.object_77c = load_at<std::int32_t>(&ctx.object, 0x77c);
        scalar_state.default_scalar = h.default_scalar;
        std::memcpy(&scalar_state.slope_global, &h.slope_bits, sizeof(float));
        nh = r::with_creature_scalar(nh, [obj_token, scalar_state](std::uint32_t token) {
            if (token != obj_token) throw std::invalid_argument("unexpected scalar token");
            return scalar_state;
        });

        const r::Coordinates start_coords{req.start_x, req.start_y, req.start_z};
        const auto world = r::neighbor_search_world(std::move(nh), start_coords, h.object_token);
        const auto expand = [&](std::uint32_t ord, const r::MovementPayload& prior) {
            return world.expand(static_cast<r::NodeId>(h.cell_base + ord * 12u), prior,
                                ctx.object, 0u);
        };

        if (h.init) {
            ctx.clear_state(total_cells);
            ctx.cell_count = total_cells;
            ctx.cell_base = h.cell_base;
            ctx.dims = dims;
            ctx.stand_ctx_token = req.stand_ctx_token;
            ctx.object_token = h.object_token;
            ctx.spell_id = req.spell_id;
            ctx.flags = req.flags;
            ctx.aim_x = req.aim_x;
            ctx.aim_y = req.aim_y;
            ctx.aim_z = req.aim_z;
            ctx.target_id = target_id_key;
            ctx.start_ord = start_ord;

            ctx.open.push({0, ctx.next_seq++, start_ord});
            ctx.record_of(start_ord).cost = 0;

            if (env.evaluate_stand_cell(req.start_x, req.start_y, req.start_z) == 0) {
                ctx.best_cost = 0;
                ctx.best_ord = start_ord;
                ctx.has_best = true;
            }
            ctx.initialized = true;
        }

        std::int32_t remaining = h.budget;
        std::uint32_t expansions = 0;
        bool budget_exit = false;

        while (!ctx.open.empty() && ctx.open.top().cost < ctx.best_cost) {
            if (remaining <= 0) {
                budget_exit = true;
                break; /* 0x4ebae0 returns immediately without decrementing when *budget <= 0 */
            }
            const auto current = ctx.open.top();
            const r::MovementPayload prior = ctx.record_of(current.ord).payload;
            auto nbs = expand(current.ord, prior);
            --remaining;
            ++expansions;
            if (remaining <= 0) {
                budget_exit = true;
                break; /* do NOT pop current — matches 0x42ef50 -> 0x42f1b4 */
            }
            ctx.open.pop();

            while (!nbs.empty()) {
                const std::uint32_t n = static_cast<std::uint32_t>(nbs.size());
                const std::uint32_t pick = (rng.next() & 0x7fffffffu) % n;
                const auto nb = nbs[pick];
                const std::int32_t new_cost = wrap_add(current.cost, nb.edge_cost);
                const std::uint32_t nb_ord = (nb.node - h.cell_base) / 12u;

                if (track_undo) {
                    undo_recs.push_back({nb_ord, ctx.stamp[nb_ord], ctx.records[nb_ord]});
                }
                auto& rec = ctx.record_of(nb_ord);
                if (new_cost < rec.cost) {
                    rec.cost = new_cost;
                    rec.predecessor = current.ord;
                    rec.has_predecessor = true;
                    rec.payload = nb.movement;
                    ctx.open.push({new_cost, ctx.next_seq++, nb_ord});
                    if (new_cost < ctx.best_cost) {
                        const auto nc = ord_to_coords(nb_ord);
                        if (env.evaluate_stand_cell(nc.x, nc.y, nc.z) == 0) {
                            ctx.best_cost = new_cost;
                            ctx.best_ord = nb_ord;
                            ctx.has_best = true;
                        }
                    }
                }
                if (pick + 1u != n) {
                    nbs[pick] = nbs.back();
                }
                nbs.pop_back();
            }
        }

        /* Reconstruct path from best_ord back to start_ord (matching 0x42f127..0x42f1b2). */
        ws.stand_path_scratch.clear();
        if (ctx.has_best) {
            std::uint32_t cur = ctx.best_ord;
            for (std::uint32_t guard = 0; guard < MNM_PF_STAND_PATH_MAX; ++guard) {
                if (!ctx.has_record(cur)) throw std::runtime_error("missing stand path record");
                const auto& rec = ctx.records[cur];
                MnmPfStandPathEntryV1 entry{};
                entry.cell_ptr = h.cell_base + cur * 12u;
                std::memcpy(entry.payload, &rec.payload, sizeof(entry.payload));
                ws.stand_path_scratch.push_back(entry);
                if (cur == ctx.start_ord) break;
                if (!rec.has_predecessor) throw std::runtime_error("broken stand predecessor");
                cur = rec.predecessor;
            }
        }

        MnmPfStandReplyV1 rep{};
        rep.found = (ctx.has_best && remaining > 0) ? 1u : 0u;
        rep.best_cost = ctx.best_cost;
        rep.best_cell_ptr = ctx.has_best ? (h.cell_base + ctx.best_ord * 12u) : 0u;
        rep.path_len = static_cast<std::uint32_t>(ws.stand_path_scratch.size());
        rng.store(rep.rng_words);

        std::memcpy(ch->payload, &rep, sizeof(rep));
        if (!ws.stand_path_scratch.empty()) {
            std::memcpy(ch->payload + sizeof(rep), ws.stand_path_scratch.data(),
                        ws.stand_path_scratch.size() * sizeof(MnmPfStandPathEntryV1));
        }

        h.remaining_budget = remaining;
        h.expansions = expansions;
        h.init_out = budget_exit ? 0u : 1u;
        h.best_cell_ordinal = ctx.has_best ? ctx.best_ord : 0u;
        h.best_priority = ctx.best_cost;
        if (!budget_exit) ctx.initialized = false;
        h.result = budget_exit ? MNM_PF_PENDING : MNM_PF_COMPLETE;
    } catch (const ss::WindowOverflowException&) {
        restore_on_window_overflow();
        h.result = MNM_PF_NEED_FULL_MAP;
    } catch (const std::out_of_range&) {
        if (h.win_side) {
            restore_on_window_overflow();
            h.result = MNM_PF_NEED_FULL_MAP;
        } else {
            ctx.initialized = false;
            h.result = MNM_PF_DECLINED;
        }
    } catch (const std::exception&) {
        ctx.initialized = false;
        h.result = MNM_PF_DECLINED;
    }
}

std::uint64_t now_us() {
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 3 && argc != 4) {
        std::cerr << "usage: mnm-pathfinding-worker CHANNEL OWNER_PID [WAKE_FILE]\n";
        return 2;
    }
    char* end = nullptr;
    errno = 0;
    const long owner = std::strtol(argv[2], &end, 10);
    if (errno || end == argv[2] || *end || owner <= 1 || owner > std::numeric_limits<int>::max() ||
        prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() != owner) {
        return 2;
    }
    const int fd = open(argv[1], O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return 2;
    struct stat st{};
    const bool valid = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
                       static_cast<std::uint64_t>(st.st_size) == MNM_PF_CHANNEL_BYTES;
    void* mem = valid ? mmap(nullptr, MNM_PF_CHANNEL_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)
                      : MAP_FAILED;
    close(fd);
    if (mem == MAP_FAILED) return 2;

    auto* ch = static_cast<MnmPfChannelV1*>(mem);
    auto& h = ch->header;
    if (h.magic != MNM_PF_MAGIC || h.version != MNM_PF_VERSION || h.size != MNM_PF_CHANNEL_BYTES ||
        (h.mode != MNM_PF_MODE_SHADOW && h.mode != MNM_PF_MODE_APPLY) ||
        h.ready || h.request || h.reply) {
        munmap(mem, MNM_PF_CHANNEL_BYTES);
        return 2;
    }

    PfRequestWake wake;
    if (argc == 4 && !wake.open_path(argv[3])) {
        munmap(mem, MNM_PF_CHANNEL_BYTES);
        return 2;
    }

    /* Pre-fault payload pages so the first live request pays zero minor page faults. */
    const volatile auto* touch = ch->payload;
    for (std::uint32_t off = 0; off < MNM_PF_PAYLOAD_CAP; off += 4096u) {
        static_cast<void>(touch[off]);
    }
    static_cast<void>(touch[MNM_PF_PAYLOAD_CAP - 1]);

    WorkerState ws;
    ws.path_scratch.reserve(256);
    ws.terrain_cache.reserve(512);
    ws.region_static_cache.reserve(512);

    Word last = 0;
    __atomic_store_n(&h.ready, 1u, __ATOMIC_RELEASE);

    for (;;) {
        const Word req = __atomic_load_n(&h.request, __ATOMIC_ACQUIRE);
        if (req == last) {
            if (wake.fd >= 0) {
                int got = wake.wait_ms(20);
                const bool pending = !got && __atomic_load_n(&h.request, __ATOMIC_ACQUIRE) != last;
                if (pending) got = wake.wait_ms(1);
                if (got < 0 || (pending && !got)) wake.disable(pending && !got);
            } else {
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
            continue;
        }
        if (req != last + 1u || !req) {
            munmap(mem, MNM_PF_CHANNEL_BYTES);
            return 2;
        }
        const auto t0 = now_us();
        if (h.op == MNM_PF_OP_TILE_SEARCH) {
            handle_tile_search(ch, ws);
        } else if (h.op == MNM_PF_OP_REGIONAL_SEARCH || h.op == MNM_PF_OP_EVAL_REGIONAL) {
            handle_regional_search(ch, ws);
        } else if (h.op == MNM_PF_OP_STAND_SEARCH || h.op == MNM_PF_OP_STAND_LOS) {
            handle_stand_op(ch, ws);
        } else {
            h.result = MNM_PF_DECLINED;
        }
        const auto t1 = now_us();
        if (t1 >= t0) h.worker_us_total += static_cast<Word>(t1 - t0);
        __atomic_store_n(&h.reply, req, __ATOMIC_RELEASE);
        last = req;
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
