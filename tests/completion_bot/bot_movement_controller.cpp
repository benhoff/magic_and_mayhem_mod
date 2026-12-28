#include "bot_movement_controller.hpp"

#include <algorithm>
#include <cmath>

namespace mnm::completion_bot {

void pruneExpiredCellBlacklists(BotRuntimeState &state) {
  auto &bl = state.telemetry.blacklistedMoveCells;
  for (auto it = bl.begin(); it != bl.end();) {
    if (state.tick >= it->second)
      it = bl.erase(it);
    else
      ++it;
  }
}

void recordStuckCellBlacklist(BotRuntimeState &state,
                              cs::model::Cell cell,
                              std::uint32_t cooldownTicks) {
  auto &bl = state.telemetry.blacklistedMoveCells;
  bl[packCellKey(cell)] = state.tick + cooldownTicks;
  if (bl.size() > 64u) {
    pruneExpiredCellBlacklists(state);
    if (bl.size() > 64u)
      bl.erase(bl.begin());
  }
}

bool isCellBlacklisted(const BotRuntimeState &state, cs::model::Cell cell) {
  const auto it = state.telemetry.blacklistedMoveCells.find(packCellKey(cell));
  return it != state.telemetry.blacklistedMoveCells.end() && state.tick < it->second;
}

TransportPlan evaluateTransportPlan(const enc::CampaignMissionSession &session,
                                    const BotRuntimeState &state,
                                    const BotPolicy &policy,
                                    cs::model::Cell wizPos,
                                    cs::model::Cell goalCell,
                                    bool portalGoal,
                                    bool hasFlightSpell,
                                    unsigned curMana,
                                    unsigned flightCost) {
  TransportPlan plan;
  const auto &c = session.continuation();
  if (c.world.creatures.empty())
    return plan;
  const auto &wiz = c.world.creatures[0];
  const auto dims = c.world.dimensions;
  const bool alreadyFlying = (wiz.ai.flying != 0 || wiz.flag104 != 0u);
  const int dXY = chebDistXY(wizPos, goalCell, dims);
  const int dz = std::abs(wizPos.z - goalCell.z);
  const int waterLevel = int(session.profile().waterLevel);

  if (alreadyFlying) {
    // Provide clean direct air/water-crossing waypoint toward distant goal
    if (dXY > 16) {
      int dx = goalCell.x - wizPos.x;
      if (dx > dims.x / 2)
        dx -= dims.x;
      if (dx < -dims.x / 2)
        dx += dims.x;
      int dy = goalCell.y - wizPos.y;
      if (dy > dims.y / 2)
        dy -= dims.y;
      if (dy < -dims.y / 2)
        dy += dims.y;
      const double len = std::max(1.0, std::hypot(double(dx), double(dy)));
      const int step = std::min(16, dXY);
      const int wx = ((wizPos.x + int(std::lround(double(dx) * step / len))) % dims.x + dims.x) % dims.x;
      const int wy = ((wizPos.y + int(std::lround(double(dy) * step / len))) % dims.y + dims.y) % dims.y;
      const int wz = std::clamp(std::max({wizPos.z, goalCell.z, waterLevel + 2}), 2,
                                std::max(2, dims.z - 2));
      if (auto wp = findLegalStandNearCell(session, 0u, {wx, wy, wz}, 3, /*allowAir=*/true)) {
        plan.useAirWaypoint = true;
        plan.waypoint = *wp;
      }
    }
    return plan;
  }

  if (!hasFlightSpell || curMana < flightCost + 10u)
    return plan;

  const bool blockedHeightOrWater = (dz >= 3 || wizPos.z <= waterLevel || goalCell.z <= waterLevel);
  const bool stuckTryingToReach = (state.stagnantMoveTicks >= 32u || state.goalStallTicks >= 96u);
  const bool wantsFlight =
      (policy.flyToRechargePoP || policy.enableRoofAwareFlight || policy.enableGoalDagPlanner) &&
      (blockedHeightOrWater || (portalGoal && stuckTryingToReach) ||
       (dXY >= 16 && stuckTryingToReach));
  if (!wantsFlight)
    return plan;

  if (!hasOpenSkyAbove(session, wizPos, 4)) {
    if (auto takeoff = findOpenSkyTakeoffCell(session, 0u, wizPos, 18)) {
      if (!isCellBlacklisted(state, *takeoff)) {
        plan.shouldWalkToOpenSky = true;
        plan.waypoint = *takeoff;
      }
    }
    return plan;
  }

  if (state.lastOrnithopterTick == 0u || state.tick >= state.lastOrnithopterTick + 120u)
    plan.shouldCastFlight = true;
  return plan;
}

std::optional<cs::model::Cell> selectSafeUnstickWaypoint(
    const enc::CampaignMissionSession &session,
    const BotRuntimeState &state,
    const BotPolicy &policy,
    cs::model::Cell wizPos,
    cs::model::Cell goalCell,
    bool allowAir,
    bool lowerFloorOscillating,
    bool popCliffRidgeStuck) {
  const auto dims = session.continuation().world.dimensions;
  // When stuck on a cliff edge or canyon rim (e.g. Greek R4 Delphi (69,15,8) -> Gaea (50,46,6)),
  // prefer a concrete waypoint along a static walkable BFS detour around the cliff before trying
  // radial ring guesses.
  const auto &scMove = session.continuation();
  const unsigned wizMaxMana =
      (scMove.native.wizards && !scMove.native.wizards->controllers.empty())
          ? scMove.native.wizards->controllers[0].maximumMana
          : 100u;
  if (!allowAir && policy.enableStaticTerrainBfsFallback &&
      (wizMaxMana <= 600u || policy.overlordFlyKite) && state.stagnantMoveTicks >= 32u) {
    bool staticOk = false;
    auto path = findWalkablePath(session, 0u, wizPos, goalCell, 20000, &staticOk, true);
    if (staticOk && path.size() >= 3u) {
      const std::size_t stepIdx = std::min<std::size_t>(path.size() - 1u, 10u);
      const auto cand = path[stepIdx];
      if (!(cand == wizPos) &&
          !(policy.enableStuckCellBlacklist && isCellBlacklisted(state, cand))) {
        return cand;
      }
    }
  }
  static constexpr int kDirs[8][2] = {
      {0, -8}, {8, 0}, {0, 8}, {-8, 0}, {6, -6}, {6, 6}, {-6, 6}, {-6, -6}};
  const int scale = lowerFloorOscillating ? 3 : (popCliffRidgeStuck ? 2 : 1);
  const unsigned startDi = (state.tick / 24u) % 8u;

  for (unsigned attempt = 0u; attempt < 8u; ++attempt) {
    const unsigned di = (startDi + attempt) % 8u;
    const int wx = ((wizPos.x + kDirs[di][0] * scale) % dims.x + dims.x) % dims.x;
    const int wy = ((wizPos.y + kDirs[di][1] * scale) % dims.y + dims.y) % dims.y;
    auto wp = findLegalStandNearCell(session, 0u, {wx, wy, wizPos.z}, 3, allowAir);
    if (!wp)
      continue;
    if (policy.enableStuckCellBlacklist && isCellBlacklisted(state, *wp))
      continue;
    if (wizPos.z >= 14 || wp->z >= wizPos.z - 1 ||
        (wizPos.z > goalCell.z + 1 && wp->z >= goalCell.z - 1)) {
      return wp;
    }
  }
  return std::nullopt;
}

} // namespace mnm::completion_bot
