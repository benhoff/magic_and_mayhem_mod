#include "bot_planner.hpp"

#include <algorithm>
#include <queue>

namespace mnm::completion_bot {

namespace {

bool depsSatisfied(const assets::ScenarioEvent &ev, const game::ScenarioRunner &runner) {
  if (!ev.completeIds.empty()) {
    const bool reqAll = ev.allComplete.value_or(false);
    if (reqAll) {
      for (std::uint32_t d : ev.completeIds) {
        if (d != 0u && !runner.isCompleted(d))
          return false;
      }
    } else {
      bool any = false;
      for (std::uint32_t d : ev.completeIds) {
        if (d != 0u && runner.isCompleted(d)) {
          any = true;
          break;
        }
      }
      if (!any)
        return false;
    }
  }
  if (!ev.incompleteIds.empty()) {
    const bool reqAll = ev.allIncomplete.value_or(false);
    if (reqAll) {
      for (std::uint32_t d : ev.incompleteIds) {
        if (d != 0u && runner.isCompleted(d))
          return false;
      }
    } else {
      bool anyInc = false;
      for (std::uint32_t d : ev.incompleteIds) {
        if (d != 0u && !runner.isCompleted(d)) {
          anyInc = true;
          break;
        }
      }
      if (!anyInc)
        return false;
    }
  }
  return true;
}

GoalNodeKind classifyEventKind(const assets::ScenarioEvent &ev, const std::string &playerLow) {
  using assets::ScenarioEventType;
  if (ev.type == ScenarioEventType::portal)
    return GoalNodeKind::OpenPortal;
  if (ev.type == ScenarioEventType::trap && !ev.trap.trapSpell.has_value() &&
      ev.trap.terrainEvent) {
    const std::string te = toLower(*ev.trap.terrainEvent);
    if (te == "collapse" || te == "destruction" || te == "creation")
      return GoalNodeKind::TerrainUnlock;
    return GoalNodeKind::InteractSwitch;
  }
  if (ev.conditions.dependentArtefact && *ev.conditions.dependentArtefact > 0)
    return GoalNodeKind::CollectArtefact;
  if (ev.conditions.dependentCharacter && !ev.conditions.dependentCharacter->empty()) {
    const std::string ch = toLower(*ev.conditions.dependentCharacter);
    const std::string st =
        ev.conditions.dependentCharacterStatus ? toLower(*ev.conditions.dependentCharacterStatus)
                                               : std::string{};
    if (st == "dead_in_battle" || st == "not_alive_in_battle" || st == "dead")
      return GoalNodeKind::KillActor;
    if (ch != playerLow && (st == "exited_from_battle" || ev.conditions.dependentLocation))
      return GoalNodeKind::EscortAlly;
  }
  if (ev.conditions.triggerLocation && !ev.conditions.triggerLocation->empty())
    return GoalNodeKind::TriggerLocation;
  if (ev.conditions.dependentLocation && !ev.conditions.dependentLocation->empty() &&
      !ev.conditions.notAtLocation.value_or(false))
    return GoalNodeKind::TriggerLocation;
  if (ev.type == ScenarioEventType::command)
    return GoalNodeKind::CommandGate;
  if (ev.type == ScenarioEventType::diplomacy)
    return GoalNodeKind::DiplomacyWait;
  return GoalNodeKind::TriggerLocation;
}

} // namespace

MissionGoalGraph MissionGoalGraph::build(const assets::ScenarioScript &script,
                                         std::int32_t difficulty,
                                         std::string_view playerName,
                                         const game::ScenarioRunner &runner,
                                         const std::set<std::uint32_t> &criticalEvents,
                                         const std::set<std::uint32_t> &exitGateEvents) {
  MissionGoalGraph graph;
  const std::string playerLow = toLower(playerName);

  std::map<std::uint32_t, const assets::ScenarioEvent *> byId;
  for (const auto &ev : script.events) {
    if (!ev.valid || !isDifficultyAllowed(ev, difficulty))
      continue;
    if (criticalEvents.count(ev.id) == 0u && exitGateEvents.count(ev.id) == 0u)
      continue;
    byId[ev.id] = &ev;

    GoalNode node;
    node.eventId = ev.id;
    node.kind = classifyEventKind(ev, playerLow);
    node.completed = runner.isCompleted(ev.id);
    node.ready = !node.completed && depsSatisfied(ev, runner);
    node.isExitGate = exitGateEvents.count(ev.id) > 0u;
    if (ev.conditions.dependentCharacter)
      node.requiredActor = *ev.conditions.dependentCharacter;
    if (ev.conditions.triggerLocation && !ev.conditions.triggerLocation->empty())
      node.targetLocationName = *ev.conditions.triggerLocation;
    else if (ev.conditions.dependentLocation && !ev.conditions.dependentLocation->empty() &&
             !ev.conditions.notAtLocation.value_or(false))
      node.targetLocationName = *ev.conditions.dependentLocation;
    if (ev.conditions.dependentArtefact && *ev.conditions.dependentArtefact > 0)
      node.targetArtefactId = *ev.conditions.dependentArtefact;
    for (std::uint32_t dep : ev.completeIds) {
      if (dep != 0u && (criticalEvents.count(dep) > 0u || exitGateEvents.count(dep) > 0u))
        node.prereqIds.push_back(dep);
    }
    graph.nodes.emplace(ev.id, std::move(node));
  }

  for (auto &[id, node] : graph.nodes) {
    for (std::uint32_t dep : node.prereqIds) {
      if (auto it = graph.nodes.find(dep); it != graph.nodes.end())
        it->second.unlocksIds.push_back(id);
    }
  }

  // BFS backwards from terminal nodes (OpenPortal / nodes with no downstream unlocks)
  // to assign stageDepth (higher stageDepth = earlier prerequisite in the DAG).
  std::queue<std::uint32_t> q;
  for (auto &[id, node] : graph.nodes) {
    if (node.kind == GoalNodeKind::OpenPortal || node.unlocksIds.empty()) {
      node.stageDepth = 0;
      q.push(id);
    } else {
      node.stageDepth = -1;
    }
  }
  while (!q.empty()) {
    const std::uint32_t cur = q.front();
    q.pop();
    const int d = graph.nodes[cur].stageDepth;
    for (std::uint32_t dep : graph.nodes[cur].prereqIds) {
      auto it = graph.nodes.find(dep);
      if (it == graph.nodes.end())
        continue;
      if (it->second.stageDepth < d + 1 && d < 32) {
        it->second.stageDepth = d + 1;
        q.push(dep);
      }
    }
  }

  graph.topoOrder.reserve(graph.nodes.size());
  for (const auto &[id, _] : graph.nodes)
    graph.topoOrder.push_back(id);
  std::sort(graph.topoOrder.begin(), graph.topoOrder.end(), [&](std::uint32_t a, std::uint32_t b) {
    const auto &na = graph.nodes.at(a);
    const auto &nb = graph.nodes.at(b);
    if (na.stageDepth != nb.stageDepth)
      return na.stageDepth > nb.stageDepth;
    return a < b;
  });
  return graph;
}

std::optional<PlannedSubgoal> selectNextActionableSubgoal(
    const enc::CampaignMissionSession &session,
    const BotMissionContext &ctx,
    const BotRuntimeState &state,
    const MissionGoalGraph &graph,
    cs::model::Cell wizPos) {
  const auto &c = session.continuation();
  const auto dims = c.world.dimensions;
  const int waterLevel = int(ctx.loaded.profile.waterLevel);

  auto resolveNodeCell = [&](const GoalNode &node) -> std::optional<cs::model::Cell> {
    if (!node.targetLocationName.empty()) {
      for (const auto &box : ctx.loaded.areas.findAreas(node.targetLocationName)) {
        if (auto stand = findStandInBox(session, 0u, box, false))
          return stand;
        if (auto standAir = findStandInBox(session, 0u, box, true))
          return standAir;
      }
    }
    if (!node.requiredActor.empty()) {
      const std::string lowName = toLower(node.requiredActor);
      for (const auto &act : session.actors()) {
        if (toLower(act.name) == lowName && act.slot < c.world.creatures.size() &&
            isLiving(c.world.creatures[act.slot])) {
          return c.world.creatures[act.slot].ai.position;
        }
      }
    }
    return std::nullopt;
  };

  std::optional<PlannedSubgoal> best;
  int bestRank = INT32_MAX;

  for (std::uint32_t id : graph.topoOrder) {
    const auto &node = graph.nodes.at(id);
    if (node.completed || !node.ready)
      continue;
    if (const auto cdIt = state.triggerCooldownUntil.find(id);
        cdIt != state.triggerCooldownUntil.end() && state.tick < cdIt->second)
      continue;

    const auto cellOpt = resolveNodeCell(node);
    if (!cellOpt && node.kind != GoalNodeKind::CollectArtefact)
      continue;

    PlannedSubgoal cand;
    cand.eventId = node.eventId;
    cand.kind = node.kind;
    cand.targetCell = cellOpt;
    cand.targetActorName = node.requiredActor;
    cand.targetArtefactId = node.targetArtefactId;
    cand.stageDepth = node.stageDepth;

    int dist = cellOpt ? dist3D(wizPos, *cellOpt, dims) : 20;
    if (cellOpt) {
      struct ReachCacheKey {
        std::size_t realmLen = 0u;
        char realm0 = 0;
        int regionId = -1;
        std::size_t completedEv = 0u;
        std::size_t doorsOpened = 0u;
        cs::model::Cell from{-1, -1, -1};
        cs::model::Cell to{-1, -1, -1};
        bool operator==(const ReachCacheKey &o) const {
          return realmLen == o.realmLen && realm0 == o.realm0 && regionId == o.regionId &&
                 completedEv == o.completedEv && doorsOpened == o.doorsOpened &&
                 from == o.from && to == o.to;
        }
      };
      struct ReachCacheSlot {
        bool valid = false;
        ReachCacheKey key;
        bool reached = false;
      };
      thread_local std::vector<ReachCacheSlot> reachCache(1024u);
      const ReachCacheKey key{ctx.spec.realm.size(),
                              ctx.spec.realm.empty() ? '\0' : ctx.spec.realm[0],
                              ctx.spec.regionId,
                              session.runner().completedEventCount(),
                              state.doorsOpened,
                              wizPos,
                              *cellOpt};
      std::size_t h = std::size_t(key.regionId * 131 + key.realm0);
      h ^= key.completedEv * 2654435761ull;
      h ^= key.doorsOpened * 2246822519ull;
      h ^= std::size_t((key.from.z << 20) | (key.from.y << 10) | key.from.x) * 3266489917ull;
      h ^= std::size_t((key.to.z << 20) | (key.to.y << 10) | key.to.x) * 668265263ull;
      auto &slot = reachCache[h & 1023u];
      bool reached = false;
      if (slot.valid && slot.key == key) {
        reached = slot.reached;
      } else {
        (void)findWalkablePath(session, 0u, wizPos, *cellOpt, 12000, &reached, true);
        slot.valid = true;
        slot.key = key;
        slot.reached = reached;
      }
      cand.reachableOnFoot = reached;
      if (!reached) {
        // Check if any ready TerrainUnlock trap can open the sealed path first
        for (const auto &ev : ctx.loaded.script.events) {
          if (!ev.valid || !isDifficultyAllowed(ev, ctx.opts.difficulty) ||
              session.runner().isCompleted(ev.id))
            continue;
          if (ev.type != assets::ScenarioEventType::trap || ev.trap.trapSpell.has_value() ||
              !ev.trap.terrainEvent)
            continue;
          const std::string te = toLower(*ev.trap.terrainEvent);
          if (te != "collapse" && te != "destruction")
            continue;
          if (!depsSatisfied(ev, session.runner()))
            continue;
          if (const auto cd2 = state.triggerCooldownUntil.find(ev.id);
              cd2 != state.triggerCooldownUntil.end() && state.tick < cd2->second)
            continue;
          cand.blockingUnlockEventId = ev.id;
          break;
        }
        // Recommend Flight or WaterCrossing when foot path is blocked
        if (cellOpt->z <= waterLevel || wizPos.z <= waterLevel)
          cand.recommendedTransport = TransportMode::WaterCrossing;
        else
          cand.recommendedTransport = TransportMode::Flight;
      } else if (std::abs(cellOpt->z - wizPos.z) >= 4) {
        cand.recommendedTransport = TransportMode::Flight;
      }
    }

    // Prioritize earlier prerequisites (higher stageDepth) & reachable targets
    int rank = dist - node.stageDepth * 15 - (cand.reachableOnFoot ? 25 : 0);
    if (node.kind == GoalNodeKind::TerrainUnlock || node.kind == GoalNodeKind::InteractSwitch)
      rank -= 20;
    if (rank < bestRank) {
      bestRank = rank;
      best = std::move(cand);
    }
  }
  return best;
}

} // namespace mnm::completion_bot
