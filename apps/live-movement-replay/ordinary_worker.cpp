#include "mnm/ordinary_route_v1.h"
#include "mnm/route_world_window.h"
#include "mnm/world_continuous_checksum.h"
#include "route_terrain_cache.hpp"
#include "route_world.hpp"

#include <array>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <limits>
#include <signal.h>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace {
namespace r = mnm::reconstruction;
using Word = std::uint32_t;
static_assert(__atomic_always_lock_free(sizeof(Word), nullptr));
static_assert(sizeof(r::RouteSnapshot) == MNM_OR_ROUTE_BYTES);

Word hash(const std::byte* data, std::size_t length) {
    Word h = 2166136261u;
    for (std::size_t i = 0; i < length; ++i)
        h = (h ^ std::to_integer<Word>(data[i])) * 16777619u;
    return h;
}

struct Pending {
    r::RouteSequenceReplay search;
    std::array<std::shared_ptr<r::RouteWorldSnapshot>, 2> storage;
    std::array<Word, 5> identity{};
    Word ticket = 0;
    Word tick = 0;
    mnm::movement::RouteTerrainInput terrain_input = mnm::movement::RouteTerrainInput::request;
    Word terrain_sequence = 0;
};

std::shared_ptr<r::RouteWorldSnapshot> owned_snapshot(Pending& pending, const std::byte* data,
                                                     Word size, bool automatic) {
    if (!automatic) return r::decode_route_world(data, size);
    for (const auto& slot : pending.storage) {
        if (slot.use_count() == 1) {
            r::decode_route_world_into(data, size, *slot, &pending.terrain_sequence);
            return slot;
        }
    }
    throw std::logic_error("ordinary route decoder lacks exclusive scratch storage");
}

void plan(Word* channel, Word request, Pending& pending, mnm::movement::RouteTerrainCache& terrain) {
    const auto previous = std::exchange(pending.ticket, 0);
    const bool automatic = channel[OR_VERSION] == MNM_OR_AUTOMATIC_VERSION;
    const bool resumed = channel[OR_VERSION] >= MNM_OR_RESUMED_VERSION;
    const Word init = resumed ? channel[OR_INIT] : 1;
    const Word actor = channel[automatic ? OR_ACTOR : OR_SLOT];
    const std::array<Word, 5> identity{
        channel[OR_EPOCH], channel[OR_GENERATION], channel[OR_ORDER], channel[OR_SUBMISSION], actor};
    const Word tick = channel[OR_TICK];
    if (actor >= MNM_OR_AUTOMATIC_SLOT || init > 1 || (resumed && ((init && channel[OR_PREVIOUS]) ||
        (!init && (!previous || channel[OR_PREVIOUS] != previous ||
                   identity != pending.identity || tick <= pending.tick))))) return;

    const auto length = channel[OR_BYTES];
    const auto budget = channel[OR_BUDGET];
    const auto* payload = reinterpret_cast<const std::byte*>(channel) + MNM_OR_WORLD_OFFSET;
    if (!length || length > MNM_OR_WORLD_CAP || !budget || budget > MNM_OR_MAX_BUDGET) return;
    const auto checksum = automatic ? mnm_cont_crc32c(reinterpret_cast<const unsigned char*>(payload), length)
                                    : hash(payload, length);
    if (checksum != channel[OR_WORLD_HASH]) return;
    auto world = owned_snapshot(pending, payload, length, automatic);
    if (!automatic && world->window.side) return;
    Word world_actor;
    std::memcpy(&world_actor, &world->object, sizeof(world_actor));
    if (automatic && world_actor != actor) return;
    const auto layers = world->dimensions.z;
    if (world->budget != static_cast<int>(budget) || world->unknown_argument != 1 ||
        world->dimensions.x != 100 || world->dimensions.y != 100 ||
        (automatic ? !mnm_route_window_supported_depth(layers)
                   : layers != MNM_ROUTE_WINDOW_MAX_LAYERS)) return;
    const auto cell_count = static_cast<Word>(layers) * 10000;
    if (automatic) {
        if (world->plane_stride != 10000 ||
            (!world->window.side && world->cells.size() != cell_count)) return;
        for (int y = 0; y < 100; ++y)
            if (world->rows[y] != y * 100) return;
        for (int z = 0; z < layers; ++z)
            if (world->layers[z] != z * 10000) return;
        pending.terrain_input = terrain.use(*world, pending.terrain_sequence);
        if (pending.terrain_sequence && pending.terrain_input == mnm::movement::RouteTerrainInput::request)
            return;
    }

    constexpr Word context = 1;
    const auto replay = r::replay_decoded_route_sequence_call(pending.search, context, init, world);
    if (!replay.replayed) return;
    const auto& session = pending.search.contexts.at(context);
    const auto& result = replay.search;
    const auto& state = session.state;
    const auto& scratch = session.context.route;
    const Word count = scratch.waypoint_count;
    const auto remaining = replay.budget_remaining;
    const bool more = resumed && result.stop == r::SearchStop::budget_exhausted &&
                      !remaining && !session.context.unknown_route_flag;
    if (remaining < 0 || result.expansions != budget - static_cast<Word>(remaining) ||
        !result.expansions || count > 16) return;
    if (!more) {
        if (result.stop != r::SearchStop::target_bound || session.context.unknown_route_flag != 1 ||
            remaining <= 0 || !count || result.path.size() != count + 1 || state.best_heuristic != 0) return;
        r::Coordinates last{};
        std::memcpy(&last, scratch.unknown_14.data() + (count - 1) * sizeof(r::Waypoint), sizeof(last));
        if (last.x != world->target.x || last.y != world->target.y || last.z != world->target.z) return;
    }

    auto* route = reinterpret_cast<std::byte*>(channel + MNM_OR_WORDS);
    std::memcpy(route, &scratch, MNM_OR_ROUTE_BYTES);
    channel[OR_REMAINING] = static_cast<Word>(remaining);
    channel[OR_PRIORITY] = static_cast<Word>(state.records.at(state.best_node).priority);
    channel[OR_ROUTE_HASH] = hash(route, MNM_OR_ROUTE_BYTES);
    if (automatic) {
        // The snapshot dimensions and original tables are canonical for this wire.
        if (state.best_node < world->cell_base || (state.best_node - world->cell_base) % 12)
            return;
        const auto ordinal = (state.best_node - world->cell_base) / 12;
        if (ordinal >= cell_count) return;
        channel[OR_BEST_CELL] = ordinal;
    } else if (resumed) {
        const auto cells = r::snapshot_neighbors(world);
        const auto best = cells.coordinates(state.best_node);
        channel[OR_BEST_CELL] = static_cast<Word>(best.x + 100*best.y + 10000*best.z);
    }
    if (resumed) channel[OR_HEURISTIC] = static_cast<Word>(state.best_heuristic);
    if (more) {
        pending.identity = identity;
        pending.tick = tick;
        pending.ticket = request;
    }
    channel[OR_RESULT] = more ? OR_PENDING : OR_COMPLETE;
}
}

int main(int argc, char** argv) try {
    if (argc<3 || argc>5 || (argc==5 && std::string(argv[4])!="--terrain-log"))
        throw std::invalid_argument("usage: mnm-ordinary-route-worker CHANNEL OWNER_PID [TERRAIN_CHANNEL [--terrain-log]]");
    const auto owner = std::stol(argv[2]);
    if (owner <= 1 || prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() != owner)
        throw std::invalid_argument("original session owner is absent");
    const int fd = open(argv[1], O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (fd == -1) throw std::runtime_error("cannot open ordinary route channel");
    struct stat info{};
    const auto valid = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size == MNM_OR_SIZE;
    void* data = valid ? mmap(nullptr, MNM_OR_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    close(fd);
    if (data == MAP_FAILED) throw std::runtime_error("invalid ordinary route channel mapping");
    auto* words = static_cast<Word*>(data);
    const auto version = words[OR_VERSION];
    const bool automatic = version == MNM_OR_AUTOMATIC_VERSION;
    if (words[OR_MAGIC] != MNM_OR_MAGIC ||
        (version != MNM_OR_VERSION && version != MNM_OR_RESUMED_VERSION && !automatic) ||
        words[OR_SIZE] != MNM_OR_SIZE ||
        (automatic ? words[OR_SLOT] != MNM_OR_AUTOMATIC_SLOT : words[OR_SLOT] >= MNM_OR_AUTOMATIC_SLOT))
        throw std::invalid_argument("invalid ordinary route header");
    for (int i = OR_READY; i < MNM_OR_WORDS; ++i)
        if (words[i]) throw std::invalid_argument("ordinary route channel was already used");
    Pending pending;
    mnm::movement::RouteTerrainCache terrain(automatic && argc>=4 ? argv[3] : nullptr);
    if (automatic) {
        // Fault the read side of the shared payload before publishing readiness.
        const auto* payload = static_cast<const volatile std::byte*>(data) + MNM_OR_WORLD_OFFSET;
        for (Word offset = 0; offset < MNM_OR_WORLD_CAP; offset += 4096)
            static_cast<void>(payload[offset]);
        static_cast<void>(payload[MNM_OR_WORLD_CAP - 1]);
        for (auto& slot : pending.storage) {
            slot = std::make_shared<r::RouteWorldSnapshot>();
            // Allocate and touch the normal World storage before starting the game.
            slot->cells.resize(MNM_ROUTE_WINDOW_SIDE*MNM_ROUTE_WINDOW_SIDE*MNM_ROUTE_WINDOW_MAX_LAYERS);
            slot->terrain.resize(4096);
        }
    }
    __atomic_store_n(words + OR_READY, 1, __ATOMIC_RELEASE);
    Word last = 0;
    while (getppid() == owner) {
        const auto request = __atomic_load_n(words + OR_REQUEST, __ATOMIC_ACQUIRE);
        if (request == last) {
            std::this_thread::sleep_for(std::chrono::microseconds(250));
            continue;
        }
        if (request != last + 1) break;
        words[OR_RESULT] = OR_DECLINED;
        pending.terrain_input = mnm::movement::RouteTerrainInput::request;
        pending.terrain_sequence = 0;
        words[OR_REMAINING] = words[OR_PRIORITY] = words[OR_ROUTE_HASH] = 0;
        if (version >= MNM_OR_RESUMED_VERSION)
            words[OR_BEST_CELL] = words[OR_HEURISTIC] = 0;
        const auto started = automatic ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        try {
            plan(words, request, pending, terrain);
        } catch (const std::exception&) {
            words[OR_RESULT] = OR_DECLINED;
        }
        if (automatic) {
            const auto time = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - started).count();
            const auto total = words[OR_WORKER_US] + static_cast<std::uint64_t>(time);
            words[OR_WORKER_US] = total > std::numeric_limits<Word>::max()
                ? std::numeric_limits<Word>::max() : static_cast<Word>(total);
        }
        __atomic_store_n(words + OR_REPLY, request, __ATOMIC_RELEASE);
        if (automatic && argc==5 && request<=64) {
            const bool full_projection = pending.terrain_input == mnm::movement::RouteTerrainInput::projection;
            const bool bound = pending.terrain_input != mnm::movement::RouteTerrainInput::request;
            std::cout<<"Navigation terrain request "<<request<<" cache "<<full_projection
                     <<" generation "<<(bound ? terrain.generation() : 0)
                     <<" revision "<<(bound ? terrain.revision() : 0)
                     <<" result "<<words[OR_RESULT];
            if (pending.terrain_sequence) std::cout<<" catalog reference "<<pending.terrain_sequence<<" bound "<<bound;
            std::cout<<std::endl;
        }
        last = request;
    }
    munmap(data, MNM_OR_SIZE);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
