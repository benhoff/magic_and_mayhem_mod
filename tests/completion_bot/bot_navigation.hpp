#pragma once

#include "bot_types.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::completion_bot {

std::string missionStateDigest(const enc::CampaignMissionSession &sess);

std::optional<cs::model::Cell> findStandInBox(const enc::CampaignMissionSession &session,
                                              unsigned actorSlot,
                                              const game::ScenarioAreaBox &box,
                                              bool allowAir,
                                              bool preferCenter = false);

// Full-map 3D walkable BFS over native geometry.
// When `ignoreCreatures == true`, checks static terrain passability + ground support
// (via reconstruction::MovementHelpers) without treating transient creature occupancy
// in 1-wide doorways or corridors as impenetrable walls.
std::vector<cs::model::Cell> findWalkablePath(const enc::CampaignMissionSession &session,
                                              unsigned actorSlot,
                                              cs::model::Cell start,
                                              cs::model::Cell goal,
                                              int maxVisited = 25000,
                                              bool *reachedGoalOut = nullptr,
                                              bool ignoreCreatures = false);

std::optional<cs::model::Cell> findWalkableWaypointToward(const enc::CampaignMissionSession &session,
                                                          unsigned actorSlot,
                                                          cs::model::Cell start,
                                                          cs::model::Cell goal,
                                                          int stepDist = 14,
                                                          int maxVisited = 15000,
                                                          bool *reachedGoalOut = nullptr,
                                                          bool ignoreCreatures = false);

std::optional<cs::model::Cell> findLegalStandNearCell(const enc::CampaignMissionSession &session,
                                                      unsigned actorSlot,
                                                      cs::model::Cell center,
                                                      int maxRadius,
                                                      bool allowAir,
                                                      int minRadius = 0);

// Roof-aware flight helpers: checks whether vertical clearance above `cell` has
// open sky (no solid terrain blocks overhead) and finds the nearest walkable open-sky
// takeoff tile when Cornelius is inside a temple/Stonehenge/castle chamber.
bool hasOpenSkyAbove(const enc::CampaignMissionSession &session,
                     cs::model::Cell cell,
                     int minClearance = 4);

std::optional<cs::model::Cell> findOpenSkyTakeoffCell(const enc::CampaignMissionSession &session,
                                                      unsigned actorSlot,
                                                      cs::model::Cell start,
                                                      int maxRadius = 14);

struct CriticalEventSets {
  std::set<std::uint32_t> critical;
  std::set<std::uint32_t> exitGate;
};

CriticalEventSets computePortalCriticalEvents(const assets::ScenarioScript &script,
                                              std::int32_t difficulty,
                                              std::string_view playerName,
                                              const game::ScenarioRunner *runner = nullptr);

// Structural Capability #1 (Terrain-Unlock Dependency Graph):
// When a critical trigger or open exit portal is unreachable by static terrain-only
// 3D BFS (e.g. Greek R9 sealed temple needing E23->E55->E56 Open window into Temple,
// Medieval R4 portal wall needing E92->E99->E100->E132, Medieval R15 Stonehenge doors
// E154/E156), trace all pending DESTRUCTION/COLLAPSE traps and pull them plus their
// upstream Complete1 / DIALOGUE / NULL / COMMAND prerequisites into `critical`.
std::size_t augmentCriticalEventsForTerrainUnlock(const assets::ScenarioScript &script,
                                                  std::int32_t difficulty,
                                                  std::string_view playerName,
                                                  const game::ScenarioRunner &runner,
                                                  std::set<std::uint32_t> &critical,
                                                  std::set<std::uint32_t> &addedOut);

} // namespace mnm::completion_bot
