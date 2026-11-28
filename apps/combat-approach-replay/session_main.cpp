#include "../../compat/legacy/combat_approach.hpp"
#include "../../protocols/include/mnm/combat_route_v2.h"

#include <charconv>
#include <chrono>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <csignal>
#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <thread>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace legacy = mnm::legacy::combat_approach;
namespace cp = mnm::game::combat_positioning;
namespace ca = mnm::game::combat_approach;

namespace {
static_assert(sizeof(unsigned) == 4);
static_assert(__atomic_always_lock_free(4, nullptr));

template<class T> T load(const void* source, unsigned offset) {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(source) + offset, sizeof(value));
    return value;
}

cp::Attacker sampled_attacker(const void* object, const void* profile,
                              unsigned slot, unsigned generation, unsigned order) {
    if (load<unsigned>(object, 0) != slot) throw std::invalid_argument("snapshot actor mismatch");
    return {{slot, generation}, order,
        {load<int>(object, 8), load<int>(object, 12), load<int>(object, 16)},
        {load<unsigned>(profile, 8), load<unsigned>(profile, 12)}};
}

cp::Attacker attacker(const mnm::reconstruction::RouteWorldSnapshot& snapshot,
                      unsigned slot, unsigned generation, unsigned order) {
    return sampled_attacker(&snapshot.object, snapshot.scalar_type.data(), slot, generation, order);
}

void publish(unsigned* words, const ca::Intent& intent, const legacy::Provider& provider,
             const cp::Attacker& actor, unsigned work) {
    words[MNM_CR_WORK] = work;
    if (intent.phase == ca::Phase::holding) {
        words[MNM_CR_RESULT] = MNM_CR_HOLD;
        return;
    }
    if (intent.phase != ca::Phase::approaching || !intent.destination) return;
    const auto goal = *intent.destination;
    const auto path = provider.path(goal);
    if (path.size() < 2 || path.front() != actor.position || path.back() != goal) return;
    words[MNM_CR_GOAL_X] = unsigned(goal.x);
    words[MNM_CR_GOAL_Y] = unsigned(goal.y);
    words[MNM_CR_GOAL_Z] = unsigned(goal.z);
    words[MNM_CR_PATH_NODES] = unsigned(path.size());
    words[MNM_CR_RESULT] = MNM_CR_APPROACH;
}

struct ReservedFootprint { cp::Cell cell; cp::Footprint shape; };

bool overlaps(cp::Cell cell, cp::Footprint shape, const ReservedFootprint& pin, cp::Cell dims) {
    if (cell.z + int(shape.height) <= pin.cell.z || pin.cell.z + int(pin.shape.height) <= cell.z)
        return false;
    const auto axis = [&](int first, int second, int size) {
        int delta = (first - second + size) % size;
        return delta < int(pin.shape.width) || delta > size - int(shape.width);
    };
    return axis(cell.x, pin.cell.x, dims.x) && axis(cell.y, pin.cell.y, dims.y);
}

// Probe one installed fighting cell with its sole occupying cohort body
// removed from a private snapshot. The result can authorize waiting only.
bool occupied_goal_can_open(unsigned* words, const MnmCombatGroupLayout& layout,
                            const mnm::reconstruction::RouteWorldSnapshot& primary,
                            const legacy::TargetSample& target, const cp::Attacker& actor,
                            cp::Cell goal, cp::Cell dims, unsigned budget) {
    const auto visit = [&](auto& world, cp::Cell position, cp::Footprint shape, auto check) {
        for (unsigned z = 0; z < shape.height; ++z)
            for (unsigned y = 0; y < shape.width; ++y)
                for (unsigned x = 0; x < shape.width; ++x) {
                    const auto index = world.layers[position.z+z] +
                        world.rows[(position.y+y)%dims.y] + (position.x+x)%dims.x;
                    check(world.cells[index]);
                }
    };
    unsigned blocker = 0xffff;
    bool multiple = false;
    visit(primary, goal, actor.footprint, [&](const auto& cell) {
        const unsigned slot = cell.occupant_04;
        if (!(cell.flags_0a & 3) || slot == 0xffff || slot == actor.identity.slot) return;
        if (blocker != 0xffff && blocker != slot) multiple = true;
        blocker = slot;
    });
    if (multiple || blocker == 0xffff) return false;
    const auto* slots = words + MNM_CR_GROUP_SLOTS;
    const auto* end = slots + words[MNM_CR_GROUP_COUNT];
    const auto* member = std::find(slots, end, blocker);
    if (member == end) return false;
    const auto* row = words + layout.rows + (member-slots)*MNM_CR_GROUP_ROW_WORDS;
    // A PEER row carries an actual validated body position. Logical pins
    // do not carry a snapshot of the peer's current footprint.
    if (row[MNM_CR_GROUP_KIND] != MNM_CR_GROUP_PEER) return false;
    const cp::Cell peer{int(row[MNM_CR_GROUP_X]), int(row[MNM_CR_GROUP_Y]), int(row[MNM_CR_GROUP_Z])};
    const cp::Footprint body{row[MNM_CR_GROUP_WIDTH], row[MNM_CR_GROUP_HEIGHT]};
    if (!overlaps(goal, actor.footprint, {peer, body}, dims)) return false;
    auto vacated = primary;
    visit(vacated, peer, body, [&](auto& cell) {
        if (cell.occupant_04 == blocker) cell.occupant_04 = 0xffff;
    });
    const legacy::Provider provider(std::move(vacated), actor, target, false, MNM_COMBAT_ORDINARY_GROUND_MELEE);
    const auto services = provider.services();
    if (!services.standing(actor, target.target, goal) || !services.attackReach(actor, target.target, goal))
        return false;
    const auto route = services.approach(actor, target.target, goal, budget);
    words[MNM_CR_WORK] += route.work;
    return route.verdict == ca::Verdict::reachable;
}

// Chebyshev separation of occupied XY cells on the wrapped map. Adjacent
// footprints have distance one, even for a broad attacker or target.
int footprint_distance(cp::Cell position, cp::Footprint shape, const cp::Target& target, cp::Cell dims) {
    const auto axis = [&](int source, int enemy, int size) {
        int closest = size;
        for (unsigned a = 0; a < shape.width; ++a) {
            for (unsigned b = 0; b < target.footprint.width; ++b) {
                const int delta = std::abs((source + int(a)) % size - (enemy + int(b)) % size);
                closest = std::min({closest, delta, size - delta});
            }
        }
        return closest;
    };
    return std::max(axis(position.x, target.position.x, dims.x),
                    axis(position.y, target.position.y, dims.y));
}

void offer_waiting_step(unsigned* words, const cp::Attacker& actor, const cp::Target& enemy,
                        cp::Cell dims, const std::vector<ReservedFootprint>& pins,
                        const ca::Services& services, const legacy::Provider& provider,
                        unsigned calls, unsigned budget) {
    const int distance = footprint_distance(actor.position, actor.footprint, enemy, dims);
    if (distance < 4 || distance > 6) return;
    constexpr std::array<cp::Cell, 4> steps{{{-1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {1, 0, 0}}};
    for (const auto step : steps) {
        if (calls < 3 || !budget) return;
        const cp::Cell candidate{(actor.position.x + step.x + dims.x) % dims.x,
                                 (actor.position.y + step.y + dims.y) % dims.y, actor.position.z};
        const int clearance = footprint_distance(candidate, actor.footprint, enemy, dims);
        if (clearance < 3 || clearance >= distance ||
            std::any_of(pins.begin(), pins.end(), [&](const auto& pin) {
                return overlaps(candidate, actor.footprint, pin, dims);
            })) continue;
        calls -= 3; // Reserve one standing, reach and route call per eligible candidate.
        if (!services.standing(actor, enemy, candidate) || services.attackReach(actor, enemy, candidate))
            continue;
        const auto route = services.approach(actor, enemy, candidate, budget);
        words[MNM_CR_WORK] += route.work;
        budget -= route.work;
        if (route.verdict != ca::Verdict::reachable) continue;
        const auto path = provider.path(candidate);
        if (path.size() != 2 || path.front() != actor.position || path.back() != candidate) continue;
        words[MNM_CR_GOAL_X] = unsigned(candidate.x);
        words[MNM_CR_GOAL_Y] = unsigned(candidate.y);
        words[MNM_CR_GOAL_Z] = unsigned(candidate.z);
        words[MNM_CR_PATH_NODES] = 2;
        words[MNM_CR_RESULT] = MNM_CR_STAGE;
        return;
    }
}

bool installed_partial_route(const mnm::reconstruction::RouteWorldSnapshot& primary, cp::Cell cell) {
    const unsigned cursor = load<unsigned>(&primary.object, 0x977);
    const unsigned steps = load<unsigned>(&primary.object, 0x97b);
    const cp::Cell destination{load<int>(&primary.object, 0x96b),
                              load<int>(&primary.object, 0x96f),
                              load<int>(&primary.object, 0x973)};
    return cursor && cursor < steps && steps <= 16 && destination == cell &&
        load<unsigned>(&primary.object, 0x688) == 1 && load<unsigned>(&primary.object, 0x694) == 1 &&
        !load<unsigned>(&primary.object, 0x618) && load<unsigned>(&primary.object, 0x5fc) == 15;
}

void continue_approach(unsigned* words, const mnm::reconstruction::RouteWorldSnapshot& primary,
                       const legacy::TargetSample& target, const ReservedFootprint& resume,
                       const std::vector<ReservedFootprint>& pins, cp::Cell dims,
                       MnmCombatAttackerScope attackerScope) {
    const auto actor = attacker(primary, words[MNM_CR_ACTOR], words[MNM_CR_ACTOR_GENERATION],
                                words[MNM_CR_ORDER]);
    if (!(actor.footprint == resume.shape) || actor.position == resume.cell ||
        std::any_of(pins.begin(), pins.end(), [&](const auto& pin) {
            return overlaps(resume.cell, actor.footprint, pin, dims);
        })) return;
    const legacy::Provider provider(primary, actor, target, false, attackerScope);
    const auto services = provider.services();
    if (services.attackReach(actor, target.target, actor.position) ||
        !services.standing(actor, target.target, resume.cell) ||
        !services.attackReach(actor, target.target, resume.cell)) return;
    const auto route = services.approach(actor, target.target, resume.cell, MNM_CR_GROUP_BUDGET);
    words[MNM_CR_WORK] = route.work;
    if (route.verdict == ca::Verdict::reachable)
        publish(words, {actor.identity, actor.order, ca::Phase::approaching, resume.cell},
                provider, actor, route.work);
}

void group_plan(unsigned* words, unsigned sequence,
                const mnm::reconstruction::RouteWorldSnapshot& primary,
                const std::byte* profiles, const legacy::TargetSample& target,
                const MnmCombatGroupLayout& layout) {
    const cp::Cell dims{primary.dimensions.x, primary.dimensions.y, primary.dimensions.z};
    if (dims.x < 4 || dims.x > 256 || dims.y < 4 || dims.y > 256 ||
        dims.z < 1 || dims.z > 32 || primary.cells.size() > legacy::Provider::maxCells) return;
    std::vector<cp::Attacker> actors;
    std::vector<legacy::Provider> providers;
    std::vector<ca::Services> services;
    std::vector<ReservedFootprint> pins, stage_pins;
    std::optional<ReservedFootprint> resume;
    std::optional<cp::Cell> failed_goal;
    const unsigned count = words[MNM_CR_GROUP_COUNT];
    const bool plan_caller = count > MNM_CR_MAX_GROUP;
    const auto attackerScope = layout.capacity == MNM_CR_MAX_LARGE_GROUP
        ? MNM_COMBAT_ORDINARY_GROUND_MELEE : MNM_COMBAT_CROCODILES;
    unsigned other_peers = 0;
    bool allow_waiting_step = false;
    bool occupied_repair = false;
    bool departure_continue = false;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned slot = words[MNM_CR_GROUP_SLOTS+i];
        const auto* row = words + layout.rows + i*MNM_CR_GROUP_ROW_WORDS;
        const unsigned kind = row[MNM_CR_GROUP_KIND];
        if (kind == MNM_CR_GROUP_ABSENT) {
            if (std::any_of(row+1, row+MNM_CR_GROUP_ROW_WORDS, [](unsigned x) { return x; })) return;
            continue;
        }
        if (slot >= 256 || slot == words[MNM_CR_TARGET] || !row[MNM_CR_GROUP_GENERATION] ||
            !row[MNM_CR_GROUP_ORDER] || row[MNM_CR_GROUP_RESERVED] ||
            row[MNM_CR_GROUP_X] >= unsigned(dims.x) || row[MNM_CR_GROUP_Y] >= unsigned(dims.y) ||
            row[MNM_CR_GROUP_Z] >= unsigned(dims.z) || row[MNM_CR_GROUP_WIDTH] < 1 ||
            row[MNM_CR_GROUP_WIDTH] > 2 || row[MNM_CR_GROUP_HEIGHT] < 1 ||
            row[MNM_CR_GROUP_HEIGHT] > 5 ||
            row[MNM_CR_GROUP_Z] + row[MNM_CR_GROUP_HEIGHT] > unsigned(dims.z)) return;
        const cp::Cell cell{int(row[MNM_CR_GROUP_X]), int(row[MNM_CR_GROUP_Y]), int(row[MNM_CR_GROUP_Z])};
        const cp::Footprint shape{row[MNM_CR_GROUP_WIDTH], row[MNM_CR_GROUP_HEIGHT]};
        const bool stage_pin = kind == MNM_CR_GROUP_STAGE_PIN;
        const bool departed = kind == MNM_CR_GROUP_DEPARTURE_CONTINUE;
        if (kind == MNM_CR_GROUP_PIN || kind == MNM_CR_GROUP_CONTINUE || stage_pin || departed) {
            if (row[MNM_CR_GROUP_TOKEN] || (stage_pin && layout.capacity != MNM_CR_MAX_LARGE_GROUP)) return;
            if (kind == MNM_CR_GROUP_CONTINUE || departed) {
                if (departed && (layout.capacity != MNM_CR_MAX_LARGE_GROUP || !installed_partial_route(primary, cell)))
                    return;
                departure_continue = departed;
                if (slot != words[MNM_CR_ACTOR] || row[MNM_CR_GROUP_GENERATION] != words[MNM_CR_ACTOR_GENERATION] ||
                    row[MNM_CR_GROUP_ORDER] != words[MNM_CR_ORDER]) return;
                resume = ReservedFootprint{cell, shape};
            } else {
                if (slot == words[MNM_CR_ACTOR]) return;
                (stage_pin ? stage_pins : pins).push_back({cell, shape});
            }
            continue;
        }
        const bool occupied = kind == MNM_CR_GROUP_OCCUPIED_REPAIR;
        const bool repair = occupied || kind == MNM_CR_GROUP_REPAIR;
        const bool waiting = kind == MNM_CR_GROUP_WAITING;
        if ((kind != MNM_CR_GROUP_PEER && !repair && !waiting) || !row[MNM_CR_GROUP_TOKEN] ||
            ((repair || waiting) && (layout.capacity != MNM_CR_MAX_LARGE_GROUP || slot != words[MNM_CR_ACTOR])))
            return;
        const auto* body = profiles + i*MNM_CR_ACTOR_BYTES;
        static_assert(sizeof(primary.object) + sizeof(primary.scalar_type) + sizeof(primary.generator_type) ==
                      MNM_CR_ACTOR_BYTES);
        const auto* profile = body + sizeof(primary.object);
        auto actor = sampled_attacker(body, profile, slot,
                                      row[MNM_CR_GROUP_GENERATION], row[MNM_CR_GROUP_ORDER]);
        if ((!repair && actor.position != cell) || !(actor.footprint == shape) ||
            !legacy::supports_ground_attacker(body, profile, attackerScope)) return;
        // Larger batches keep every accepted reservation. Spend the bounded
        // route work on the one creature whose original call is executing.
        if (plan_caller && slot != words[MNM_CR_ACTOR]) {
            ++other_peers;
            continue;
        }
        auto world = primary;
        std::memcpy(&world.object, body, sizeof(world.object));
        body += sizeof(world.object);
        std::memcpy(world.scalar_type.data(), body, world.scalar_type.size());
        body += world.scalar_type.size();
        std::memcpy(world.generator_type.data(), body, world.generator_type.size());
        world.object_token = row[MNM_CR_GROUP_TOKEN];
        if (slot == words[MNM_CR_ACTOR] &&
            (actor.identity.generation != words[MNM_CR_ACTOR_GENERATION] ||
             actor.order != words[MNM_CR_ORDER] || world.object_token != primary.object_token ||
             std::memcmp(&world.object, &primary.object, sizeof(world.object)) ||
             world.scalar_type != primary.scalar_type || world.generator_type != primary.generator_type))
            return;
        if (repair) failed_goal = cell;
        if (occupied) {
            // The special row must name the actor's installed partial route
            // in the primary captured World as well as in the live adapter.
            if (!installed_partial_route(primary, cell) || actor.position == cell) return;
            occupied_repair = true;
        }
        if (waiting) allow_waiting_step = true;
        actors.push_back(actor);
        providers.emplace_back(std::move(world), actor, target, false, attackerScope);
        services.push_back(providers.back().services());
    }
    auto reservations = pins;
    reservations.insert(reservations.end(), stage_pins.begin(), stage_pins.end());
    if (resume) {
        if (departure_continue || !actors.empty() || !reservations.empty() || other_peers)
            continue_approach(words, primary, target, *resume, reservations, dims, attackerScope);
        return;
    }
    const auto selected = std::find_if(actors.begin(), actors.end(), [&](const auto& a) {
        return a.identity.slot == words[MNM_CR_ACTOR];
    });
    if (selected == actors.end() || actors.size()+reservations.size()+other_peers < 2) return;
    auto request = providers.front().request(words[MNM_CR_EPOCH], sequence, MNM_CR_GROUP_BUDGET);
    request.positions.attackers = actors;
    request.positions.largeTargetAdjacentLayers = layout.capacity == MNM_CR_MAX_LARGE_GROUP;
    const auto index = [&](const auto& actor) {
        return std::find_if(actors.begin(), actors.end(), [&](const auto& a) {
            return a.identity == actor.identity;
        }) - actors.begin();
    };
    // Bound each peer's share as well as the total. One unreachable peer
    // cannot consume the work needed to evaluate the calling creature.
    std::vector<unsigned> remaining(actors.size(), MNM_CR_GROUP_BUDGET/actors.size());
    const auto reserved = [&](const auto& claims, const auto& actor, auto goal) {
        return std::any_of(claims.begin(), claims.end(), [&](const auto& pin) {
            return overlaps(goal, actor.footprint, pin, dims);
        });
    };
    const ca::Services group{
        [&](const auto& actor, const auto& enemy, auto goal) {
            // A creature already in contact can hold its occupied cell.
            // The old pin still excludes new approaches to that footprint.
            if (goal != actor.position) {
                if (failed_goal && actor.identity.slot == words[MNM_CR_ACTOR] && goal == *failed_goal)
                    return false;
                if (reserved(reservations, actor, goal)) return false;
            }
            return services[index(actor)].standing(actor, enemy, goal);
        },
        [&](const auto& actor, const auto& enemy, auto goal) {
            return services[index(actor)].attackReach(actor, enemy, goal);
        },
        [&](const auto& actor, const auto& enemy, auto goal, unsigned offer) {
            const auto i = index(actor);
            const auto budget = std::min(offer, remaining[i]);
            const auto result = services[i].approach(actor, enemy, goal, budget);
            remaining[i] -= result.work;
            return result;
        }
    };
    ca::Controller controller;
    const auto result = controller.update(request, group);
    for (const auto& intent : result.intents) {
        if (intent.phase != ca::Phase::holding) continue;
        const auto* roster = words + MNM_CR_GROUP_SLOTS;
        const auto* entry = std::find(roster, roster+count, intent.actor.slot);
        if (entry != roster+count) words[layout.holding] |= 1u << (entry-roster);
    }
    const auto current = selected - actors.begin();
    const auto& intent = result.intents[current];
    publish(words, intent, providers[current], *selected, result.routeWork);
    if (layout.capacity != MNM_CR_MAX_LARGE_GROUP || intent.phase != ca::Phase::blocked ||
        !remaining[current] || result.providerCalls == request.positions.providerBudget)
        return;
    if (occupied_repair && request.positions.providerBudget-result.providerCalls >= 4 &&
        !reserved(reservations, *selected, *failed_goal) &&
        occupied_goal_can_open(words, layout, primary, target, *selected, *failed_goal, dims, remaining[current])) {
        words[MNM_CR_RESULT] = MNM_CR_WAIT_SPACE;
        return;
    }
    // The physical release probe uses a separate snapshot and may spend
    // route work. Its reply cannot be combined with a reservation probe.
    if (occupied_repair || pins.empty()) return;

    // Check only accepted peer reservations. Provisional assignments, pending
    // searches and terrain refusals cannot authorize waiting. Reuse the same
    // snapshot provider and spend only what remains of both original budgets.
    request.positions.attackers = {*selected};
    request.positions.providerBudget -= result.providerCalls;
    request.routeBudget = remaining[current];
    const auto& calling = services[current];
    const ca::Services capacity{
        [&](const auto& actor, const auto& enemy, auto goal) {
            return goal != actor.position && (!failed_goal || goal != *failed_goal) &&
                reserved(pins, actor, goal) && !reserved(stage_pins, actor, goal) &&
                calling.standing(actor, enemy, goal);
        },
        calling.attackReach, calling.approach
    };
    const auto certificate = ca::Controller{}.update(request, capacity);
    words[MNM_CR_WORK] += certificate.routeWork;
    if (certificate.intents.front().phase != ca::Phase::approaching) return;
    words[MNM_CR_RESULT] = MNM_CR_WAIT_SPACE;
    if (allow_waiting_step)
        offer_waiting_step(words, *selected, target.target, dims, reservations, calling, providers[current],
                           request.positions.providerBudget - certificate.providerCalls,
                           request.routeBudget - certificate.routeWork);
}

bool valid_roster(const unsigned* words, unsigned capacity) {
    const unsigned count = words[MNM_CR_GROUP_COUNT];
    if (count < 2 || count > capacity) return false;
    const unsigned* slots = words + MNM_CR_GROUP_SLOTS;
    for (unsigned i = 0; i < count; ++i)
        if (slots[i] >= 256 || (i && slots[i] <= slots[i-1])) return false;
    return std::all_of(slots+count, slots+capacity, [](unsigned slot) { return !slot; });
}

void plan(unsigned* words, unsigned sequence, const MnmCombatGroupLayout& layout) {
    const bool group = layout.capacity != 0;
    words[MNM_CR_RESULT] = MNM_CR_DECLINED;
    words[MNM_CR_GOAL_X] = words[MNM_CR_GOAL_Y] = words[MNM_CR_GOAL_Z] = 0;
    words[MNM_CR_WORK] = words[MNM_CR_PATH_NODES] = 0;
    if (group) {
        words[layout.holding] = 0;
        if (!valid_roster(words, layout.capacity)) return;
    }
    const unsigned trailer = group ? words[MNM_CR_GROUP_COUNT]*MNM_CR_ACTOR_BYTES : 0;
    if (words[MNM_CR_PAYLOAD] > MNM_CR_CAPACITY || words[MNM_CR_PAYLOAD] <= trailer ||
        !words[MNM_CR_EPOCH] || !words[MNM_CR_ORDER] || !words[MNM_CR_ACTOR_GENERATION] ||
        words[MNM_CR_TARGET] >= 256 || words[MNM_CR_TARGET] == words[MNM_CR_ACTOR] ||
        !words[MNM_CR_TARGET_GENERATION] || words[MNM_CR_X] > 255 ||
        words[MNM_CR_Y] > 255 || words[MNM_CR_Z] > 31 ||
        words[MNM_CR_WIDTH] < 1 || words[MNM_CR_WIDTH] > 2 ||
        words[MNM_CR_HEIGHT] < 1 || words[MNM_CR_HEIGHT] > 5 ||
        words[MNM_CR_FINE] > 527) return;

    const auto* bytes = reinterpret_cast<const std::byte*>(
        words + (group ? layout.words : MNM_CR_HEADER_WORDS));
    const unsigned primarySize = words[MNM_CR_PAYLOAD]-trailer;
    auto snapshot = mnm::reconstruction::decode_route_world(bytes, primarySize);
    const legacy::TargetSample target{
        {{words[MNM_CR_TARGET], words[MNM_CR_TARGET_GENERATION]},
         {int(words[MNM_CR_X]), int(words[MNM_CR_Y]), int(words[MNM_CR_Z])},
         {words[MNM_CR_WIDTH], words[MNM_CR_HEIGHT]}}, int(words[MNM_CR_FINE])};
    if (group) {
        group_plan(words, sequence, *snapshot, bytes + primarySize, target, layout);
        return;
    }
    const auto actor = attacker(*snapshot, words[MNM_CR_ACTOR], words[MNM_CR_ACTOR_GENERATION],
                                words[MNM_CR_ORDER]);
    legacy::Provider provider(std::move(*snapshot), actor, target, true);
    ca::Controller controller;
    const auto result = controller.update(
        provider.request(words[MNM_CR_EPOCH], sequence, MNM_CR_BUDGET), provider.services());
    publish(words, result.intents.at(0), provider, actor, result.routeWork);
}

}

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::invalid_argument("Usage: combat-approach-session CHANNEL PARENT_PID");
        pid_t parent = 0;
        const char* end = argv[2] + std::strlen(argv[2]);
        const auto parsed = std::from_chars(argv[2], end, parent);
        if (parsed.ec != std::errc{} || parsed.ptr != end || parent <= 1 || getppid() != parent ||
            prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || getppid() != parent)
            throw std::runtime_error("cannot bind planner lifetime to launcher");
        static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__);
        const int fd = open(argv[1], O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) throw std::runtime_error("cannot open combat route channel");
        struct stat info{};
        const bool valid = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
            (info.st_size == MNM_CR_BYTES || info.st_size == MNM_CR_GROUP_BYTES ||
             info.st_size == MNM_CR_LARGE_GROUP_BYTES);
        const bool large = valid && info.st_size == MNM_CR_LARGE_GROUP_BYTES;
        const bool group = large || (valid && info.st_size == MNM_CR_GROUP_BYTES);
        const auto layout = mnm_combat_group_layout(large ? MNM_CR_MAX_LARGE_GROUP :
                                                   group ? MNM_CR_MAX_GROUP : 0);
        auto* words = valid ? static_cast<unsigned*>(mmap(nullptr, info.st_size,
            PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) : static_cast<unsigned*>(MAP_FAILED);
        close(fd);
        const bool automatic = large || (words != MAP_FAILED && group && words[MNM_CR_SCHEMA] == MNM_CR_V3);
        const unsigned schema = large ? unsigned(MNM_CR_V4) : automatic ? unsigned(MNM_CR_V3) :
            group ? unsigned(MNM_CR_V2) : unsigned(MNM_CR_VERSION);
        if (words == MAP_FAILED || words[MNM_CR_SIGNATURE] != MNM_CR_MAGIC || words[MNM_CR_SCHEMA] != schema ||
            words[MNM_CR_LENGTH] != unsigned(info.st_size) ||
            words[MNM_CR_ACTOR] >= 256 || words[MNM_CR_READY] || words[MNM_CR_REQUEST] ||
            words[MNM_CR_REPLY]) throw std::runtime_error("invalid combat route channel");
        if (group) {
            const unsigned* roster = words + MNM_CR_GROUP_COUNT;
            if (words[MNM_CR_ACTOR] || (automatic ?
                std::any_of(roster, roster+1+layout.capacity, [](unsigned word) { return word != 0; }) :
                !valid_roster(words, layout.capacity)))
                throw std::runtime_error("invalid combat route roster");
        }
        __atomic_store_n(words + MNM_CR_READY, 1u, __ATOMIC_RELEASE);
        unsigned previous = 0;
        for (;;) {
            const unsigned sequence = __atomic_load_n(words + MNM_CR_REQUEST, __ATOMIC_ACQUIRE);
            if (sequence == previous) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            if (sequence != previous + 1) throw std::runtime_error("invalid combat route sequence");
            try {
                plan(words, sequence, layout);
            } catch (const std::exception&) {
                words[MNM_CR_RESULT] = MNM_CR_DECLINED;
            }
            previous = sequence;
            __atomic_store_n(words + MNM_CR_REPLY, sequence, __ATOMIC_RELEASE);
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
