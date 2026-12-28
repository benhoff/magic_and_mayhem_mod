#pragma once

#include "bot_navigation.hpp"
#include "bot_types.hpp"

#include <cstdint>
#include <optional>

namespace mnm::completion_bot {

inline std::uint32_t packCellKey(cs::model::Cell c) {
  return (static_cast<std::uint32_t>(std::max(0, c.z) & 0xff) << 16u) |
         (static_cast<std::uint32_t>(std::max(0, c.y) & 0xff) << 8u) |
         static_cast<std::uint32_t>(std::max(0, c.x) & 0xff);
}

void pruneExpiredCellBlacklists(BotRuntimeState &state);

void recordStuckCellBlacklist(BotRuntimeState &state,
                              cs::model::Cell cell,
                              std::uint32_t cooldownTicks = 240u);

bool isCellBlacklisted(const BotRuntimeState &state, cs::model::Cell cell);

struct TransportPlan {
  bool shouldWalkToOpenSky = false;
  bool shouldCastFlight = false;
  bool useAirWaypoint = false;
  std::optional<cs::model::Cell> waypoint;
};

// Evaluates walking vs roof-aware open-sky takeoff vs Ornithopter flight vs
// water-crossing air waypoints in one reusable movement controller.
TransportPlan evaluateTransportPlan(const enc::CampaignMissionSession &session,
                                    const BotRuntimeState &state,
                                    const BotPolicy &policy,
                                    cs::model::Cell wizPos,
                                    cs::model::Cell goalCell,
                                    bool portalGoal,
                                    bool hasFlightSpell,
                                    unsigned curMana,
                                    unsigned flightCost);

// Chooses a legal unstick waypoint that avoids recently blacklisted stuck cells/ledges.
std::optional<cs::model::Cell> selectSafeUnstickWaypoint(
    const enc::CampaignMissionSession &session,
    const BotRuntimeState &state,
    const BotPolicy &policy,
    cs::model::Cell wizPos,
    cs::model::Cell goalCell,
    bool allowAir,
    bool lowerFloorOscillating,
    bool popCliffRidgeStuck);

} // namespace mnm::completion_bot
