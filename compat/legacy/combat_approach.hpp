#pragma once
#include "../../game/combat-approach/approach.hpp"
#include "../../game/combat-approach/attacker_scope.h"
#include "../../reconstruction/pathfinding/route_world.hpp"
#include <memory>

namespace mnm::legacy::combat_approach {
namespace cp = game::combat_positioning;
namespace ca = game::combat_approach;
struct TargetSample { cp::Target target; int fineHeight = 0; };
bool supports_ground_attacker(const void* object, const void* profile, MnmCombatAttackerScope scope,
                              bool retainedAttackIntent = false);
// Immutable MNMWLD01 actor/map plus separately qualified stationary enemy.
// Identities/orders belong to the caller, not the legacy capture. Native BFS
// uses recovered movement/occupancy; it is not the original weighted search.
class Provider {
public:
    static constexpr std::size_t maxCells = 262144;
    // The default requires original attack behavior. A read-only shadow caller
    // may explicitly supply an independently observed accepted attack intent
    // when the original approach has fallen back to idle behavior 1.
    Provider(reconstruction::RouteWorldSnapshot, cp::Attacker, TargetSample,
             bool retainedAttackIntent = false,
             MnmCombatAttackerScope attackerScope = MNM_COMBAT_CROCODILES);
    ca::Services services() const;
    ca::Request request(std::uint64_t session, std::uint64_t environment,
                        unsigned routeBudget = ca::maxRouteWork) const;
    std::vector<cp::Cell> path(cp::Cell goal) const;
    std::size_t discovered() const;
    unsigned expanded() const;
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
}
