#pragma once

#include "bot_driver.hpp"
#include "bot_navigation.hpp"
#include "bot_types.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace mnm::completion_bot {

enum class GoalNodeKind : std::uint8_t {
  EnterPortal = 0,
  OpenPortal = 1,
  EscortAlly = 2,
  KillActor = 3,
  CollectArtefact = 4,
  InteractSwitch = 5,
  TriggerLocation = 6,
  TerrainUnlock = 7,
  CommandGate = 8,
  DiplomacyWait = 9,
};

enum class TransportMode : std::uint8_t {
  Walk = 0,
  Flight = 1,
  WaterCrossing = 2,
};

struct GoalNode {
  std::uint32_t eventId = 0u;
  GoalNodeKind kind = GoalNodeKind::TriggerLocation;
  std::string requiredActor;
  std::string targetLocationName;
  std::int32_t targetArtefactId = 0;
  std::vector<std::uint32_t> prereqIds;
  std::vector<std::uint32_t> unlocksIds;
  int stageDepth = 0; // 0 = terminal portal/exit, higher = earlier prerequisite
  bool completed = false;
  bool ready = false;
  bool isExitGate = false;
};

struct MissionGoalGraph {
  std::map<std::uint32_t, GoalNode> nodes;
  std::vector<std::uint32_t> topoOrder; // Ordered from earliest prerequisite to terminal portal

  static MissionGoalGraph build(const assets::ScenarioScript &script,
                                std::int32_t difficulty,
                                std::string_view playerName,
                                const game::ScenarioRunner &runner,
                                const std::set<std::uint32_t> &criticalEvents,
                                const std::set<std::uint32_t> &exitGateEvents);
};

struct PlannedSubgoal {
  std::uint32_t eventId = 0u;
  GoalNodeKind kind = GoalNodeKind::TriggerLocation;
  std::optional<cs::model::Cell> targetCell;
  std::string targetActorName;
  std::int32_t targetArtefactId = 0;
  TransportMode recommendedTransport = TransportMode::Walk;
  bool reachableOnFoot = true;
  std::uint32_t blockingUnlockEventId = 0u;
  int stageDepth = 0;
};

// Selects the highest-priority actionable subgoal from the explicit mission DAG,
// checking 3D static terrain reachability and surfacing blocking unlock traps or
// Flight/WaterCrossing transport modes automatically when foot routes are sealed.
std::optional<PlannedSubgoal> selectNextActionableSubgoal(
    const enc::CampaignMissionSession &session,
    const BotMissionContext &ctx,
    const BotRuntimeState &state,
    const MissionGoalGraph &graph,
    cs::model::Cell wizPos);

} // namespace mnm::completion_bot
