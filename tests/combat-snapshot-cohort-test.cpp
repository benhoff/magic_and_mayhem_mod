#include "../compat/legacy/combat_approach.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace rec = mnm::reconstruction;
namespace legacy = mnm::legacy::combat_approach;
namespace cp = mnm::game::combat_positioning;
namespace ca = mnm::game::combat_approach;

static void check(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

// Encode the recovered object and movement-profile fields for this fixture.
static void put(void* object, unsigned offset, std::uint32_t word) {
    std::memcpy(static_cast<std::byte*>(object) + offset, &word, sizeof(word));
}

int main() {
    try {
        constexpr int side = 12;
        constexpr int layers = 6;
        constexpr int stride = side * side;
        const legacy::TargetSample enemy{{{2, 1}, {6, 6, 1}, {1, 2}}, 16};
        const std::array<cp::Cell, 5> starts{{
            {2, 4, 1}, {4, 2, 1}, {8, 2, 1}, {8, 8, 1}, {2, 8, 1},
        }};
        constexpr unsigned firstSlot = 10;

        rec::RouteWorldSnapshot flat;
        flat.dimensions = {side, side, layers};
        flat.plane_stride = stride;
        flat.boundary = 1;
        flat.budget = ca::maxRouteWork;
        flat.default_scalar = 720;
        flat.slope_global = .969F;
        const auto [targetX, targetY, targetZ] = enemy.target.position;
        flat.target = {targetX, targetY, targetZ};
        flat.cell_base = 0x1000000;
        flat.cells.resize(stride * layers);
        flat.terrain.resize(2);
        flat.terrain[1].classification_94 = 16;
        flat.terrain[1].flags_b0 = 8;
        for (int y = 0; y < side; ++y) flat.rows.push_back(y * side);
        for (int z = 0; z < layers; ++z) flat.layers.push_back(z * stride);
        for (int i = 0; i < stride; ++i) {
            const auto terrain = std::uint16_t{1};
            std::memcpy(&flat.cells[i], &terrain, sizeof(terrain));
        }
        const auto occupy = [&](cp::Cell p, unsigned width, unsigned height, std::uint16_t slot) {
            for (unsigned z = 0; z < height; ++z) {
                for (unsigned y = 0; y < width; ++y) {
                    for (unsigned x = 0; x < width; ++x) {
                        auto& cell = flat.cells[(p.z + z) * stride + (p.y + y) * side + p.x + x];
                        cell.flags_0a |= 3;
                        cell.occupant_04 = slot;
                    }
                }
            }
        };
        occupy(enemy.target.position, 1, 2, 2);
        for (unsigned i = 0; i < starts.size(); ++i) occupy(starts[i], 2, 2, firstSlot + i);
        put(&flat.object, 4, 1);
        put(&flat.object, 0xa8, 17);
        put(&flat.object, 0xe4, 100);
        put(&flat.object, 0x5ec, 3);
        put(flat.scalar_type.data(), 8, 2);
        put(flat.scalar_type.data(), 12, 2);
        put(flat.scalar_type.data(), 0x44, 1);

        std::vector<legacy::Provider> providers;
        std::vector<ca::Services> services;
        std::vector<cp::Attacker> attackers;
        for (unsigned i = 0; i < starts.size(); ++i) {
            auto world = flat;
            const auto p = starts[i];
            const unsigned slot = firstSlot + i;
            world.object_token = 0x1200000 + slot * 0xe4b;
            put(&world.object, 0, slot);
            put(&world.object, 8, p.x);
            put(&world.object, 12, p.y);
            put(&world.object, 16, p.z);
            put(&world.object, 0x1c, p.z * 16);
            attackers.push_back({{slot, 1}, 100 + i, p, {2, 2}});
            providers.emplace_back(std::move(world), attackers.back(), enemy);
            services.push_back(providers.back().services());
        }
        auto request = providers.front().request(1, 1);
        request.positions.attackers = attackers;
        const ca::Services cohort{
            [&](const auto& actor, const auto& target, auto goal) {
                return services.at(actor.identity.slot - firstSlot).standing(actor, target, goal);
            },
            [&](const auto& actor, const auto& target, auto goal) {
                return services.at(actor.identity.slot - firstSlot).attackReach(actor, target, goal);
            },
            [&](const auto& actor, const auto& target, auto goal, unsigned offer) {
                return services.at(actor.identity.slot - firstSlot).approach(actor, target, goal, offer);
            },
        };
        ca::Controller controller;
        const auto plan = controller.update(request, cohort);
        check(plan.intents.size() == starts.size(), "Every attacker must have an outcome");
        check(plan.routeWork <= request.routeBudget, "Shared route budget");
        std::set<std::tuple<int, int, int>> claimed;
        unsigned assigned = 0;
        unsigned waiting = 0;
        for (std::size_t i = 0; i < plan.intents.size(); ++i) {
            const auto& intent = plan.intents[i];
            check(intent.actor == attackers[i].identity && intent.order == attackers[i].order,
                  "Intent must retain the corresponding actor and attack order");
            if (!intent.destination) {
                check(intent.phase == ca::Phase::waitingForSpace, "No fighting space must produce a waiting result");
                ++waiting;
                continue;
            }
            const auto goal = *intent.destination;
            check(intent.phase == ca::Phase::approaching, "Expected a nontrivial approach");
            const auto path = providers[i].path(goal);
            check(path.size() >= 2 && path.front() == starts[i] && path.back() == goal,
                  "Complete route for each assignment");
            check(cohort.standing(attackers[i], enemy.target, goal) && cohort.attackReach(attackers[i], enemy.target, goal),
                  "Legal standing and reach");
            for (int z = 0; z < 2; ++z) {
                for (int y = 0; y < 2; ++y) {
                    for (int x = 0; x < 2; ++x) {
                        const auto inserted = claimed.emplace((goal.x + x) % side, (goal.y + y) % side, goal.z + z);
                        check(inserted.second, "Fighting footprints must be distinct");
                    }
                }
            }
            ++assigned;
        }
        check(assigned == 4 && waiting == 1, "Four large units get distinct fighting footprints and the fifth waits");
        const auto unchanged = controller.update(request, cohort);
        check(unchanged.reused && unchanged.routeWork == 0, "Stable assignment when inputs are identical");
        check(unchanged.intents.size() == plan.intents.size(), "Reuse must preserve every outcome");
        for (std::size_t i = 0; i < plan.intents.size(); ++i) {
            check(plan.intents[i].destination == unchanged.intents[i].destination, "No idle reassignment");
        }
        std::cout << "{\"success\":true,\"attackers\":5,\"assigned\":" << assigned
                  << ",\"waiting\":" << waiting << ",\"route_work\":" << plan.routeWork << "}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
