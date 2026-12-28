#include "owner_campaign_kind11.hpp"
#include "owner_campaign_numeric.hpp"
#include "../pathfinding/route_neighbors.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;

constexpr double probeScale = 0x1.99999ap-3;

void debit(int &input, int amount) {
  input = signedWord(std::uint32_t(input) - std::uint32_t(amount));
}

Cell sightTop(Cell cell, int height) {
  cell.z = signedWord(std::uint32_t(cell.z) + std::uint32_t(height) - 1u);
  return cell;
}

bool chooseRegion(CampaignKind11Task &task, RandomState &random, const CampaignKind11CandidateServices &s) {
  const auto count = s.regionCount();
  if (count == 0)
    return false;
  const auto id = CampaignTaskId((nextRandom(random) & 0x7fffffffu) % count);
  const auto point = wrapped(s.regionPosition(int(id)), s.common.dimensions);
  auto aim = point;
  if (std::uint32_t(aim.z) + 1u < std::uint32_t(s.common.dimensions.z))
    ++aim.z;
  const auto actors = s.common.actorPool();
  for (auto actor : actors) {
    const auto entry = s.common.actor(actor);
    if (entry.owner == task.owner) {
      const auto sight = s.sight(actor);
      const auto from = sightTop(wrapped(entry.position, s.common.dimensions), sight.lineHeight);
      if (!s.visible(from, aim, sight.lineWidth * 32u))
        return false;
    }
  }
  for (auto actor : actors) {
    if (s.common.actor(actor).owner != task.owner)
      continue;
    const auto claim = s.common.claim(actor);
    if (claim && claim->kind == task.kind && claim->target == id)
      return false;
  }
  task.region = int(id);
  task.candidate.cell = id;
  task.candidate.position = point;
  task.candidate.risk = task.travel = task.danger = task.destinationRisk = 0;
  task.influence = 0;
  task.members = s.common.members(task.source);
  task.member = 0;
  task.resetRoute = true;
  task.grant = 20;
  return true;
}

void inspectRoute(CampaignKind11Task &task, CampaignTaskId actor, int start, int &units,
                  const CampaignKind11CandidateServices &s) {
  auto &route = task.route;
  const auto goal = NodeId(task.region);
  const auto destination = s.regionPosition(task.region);
  const auto heuristic = [&](NodeId id) {
    return regionHeuristic(s.regionPosition(int(id)), destination, s.common.dimensions);
  };
  if (!task.resetRoute &&
      (route.records.count(NodeId(start)) == 0u ||
       route.records.at(NodeId(start)).priority != 0)) {
    task.resetRoute = true;
  }
  if (task.resetRoute) {
    task.resetRoute = false;
    route.open.clear();
    route.records.clear();
    route.initialized = false;
    route.records[NodeId(start)].priority = 0;
    route.open.emplace(0, NodeId(start));
    route.best_node = NodeId(start);
    route.best_heuristic = heuristic(route.best_node);
  }
  std::int32_t goalPriority = route.open.empty()
      ? std::numeric_limits<std::int32_t>::max()
      : route.records[goal].priority;
  while (!route.open.empty()) {
    const auto [priority, region] = route.open.top();
    if (priority >= goalPriority || units <= 0)
      break;
    const MovementPayload priorMovement = route.records[region].movement;
    const auto edges = s.expand(actor, int(region), priorMovement);
    if (--units <= 0)
      return;
    route.open.pop();
    const auto prior = heuristic(region);
    for (const auto &edge : edges) {
      const auto h = heuristic(edge.node);
      const auto cost = signedWord(std::uint32_t(priority) + std::uint32_t(edge.edge_cost) +
                                   std::uint32_t(h) - std::uint32_t(prior));
      auto &record = route.records[edge.node];
      if (cost >= record.priority)
        continue;
      record = {cost, region, edge.movement};
      if (edge.node == goal)
        goalPriority = cost;
      route.open.emplace(cost, edge.node);
      if (h < route.best_heuristic) {
        route.best_node = edge.node;
        route.best_heuristic = h;
      }
    }
  }
  task.resetRoute = true;
}

void accumulateRoute(CampaignKind11Task &task, CampaignTaskId id, int start, const CampaignKind11CandidateServices &s) {
  const auto &route = task.route;
  const auto &world = s.common;
  const auto movement = neighbor_movement(route.records.at(NodeId(task.region)).movement);
  if (!task.prepared.hasWizard)
    task.influence += world.influence(id, task.region);
  task.travel = std::max(task.travel, world.travel(id, movement.accumulated_cost));
  task.danger = signedWord(std::uint32_t(task.danger) + std::uint32_t(movement.unknown_18));
  task.destinationRisk = signedWord(std::uint32_t(task.destinationRisk) + std::uint32_t(world.risk(id, task.region)));
  std::vector<int> earlier;
  for (auto node = NodeId(task.region); node != NodeId(start);) {
    const auto next = route.records.at(node).predecessor;
    if (next == node || route.records.count(next) == 0u)
      break;
    node = next;
    earlier.push_back(int(node));
    if (earlier.size() >= route.records.size())
      throw std::logic_error("campaign kind 11 predecessor chain");
  }
  for (auto i = earlier.rbegin(); i != earlier.rend(); ++i) {
    if (world.risk(id, *i) >= task.candidate.risk)
      task.candidate.risk = world.risk(id, *i);
  }
}

float scoreRegion(CampaignKind11Task &task, RandomState &random, const CampaignKind11CandidateServices &s) {
  auto &candidate = task.candidate;
  candidate.duration = campaign_detail::truncate(campaign_detail::exponential(random, 100) + task.travel + 50);
  const auto &world = s.common;
  const auto prefix = world.features(task.source, task.prepared.context, candidate.duration, hostileTaskFeatureIds);
  const int count = s.memberCount(task.source);
  if (count <= 0)
    throw std::invalid_argument("campaign kind 11 requires source members for scoring");
  candidate.features.assign(prefix.begin(), prefix.end());
  candidate.features.insert(candidate.features.end(),
      {task.travel, task.danger / count, task.destinationRisk / count, world.destinationBlocked(task.region)});
  return world.score(task.kind, task.owner, candidate.features, 0);
}

bool memberAdmitted(CampaignTaskId id, const CampaignKind11ExecutionServices &s) {
  const auto task = s.currentTask(id, 1);
  return (!task || s.kindOfTask(*task) == 59) &&
      (campaign_detail::wizardKind(s.common.actor(id).kind) || !s.common.movementAdjustment(id));
}

} // namespace

void prepareCampaignKind11Task(CampaignKind11Task &task, const CampaignTaskSource &source, int tick,
                                const CampaignKind11PreparationServices &s) {
  auto &prepared = task.prepared;
  const auto &world = s.common;
  prepared.eligible = false;
  if (world.weight(task.kind, task.owner) == 0 || source.brain != 0 || source.hasParent || !world.allAssigned(source.id) ||
      (!world.offSpecialCells(source.id) && !world.singletonWizardReady(source.id)) || world.hasWizard(source.id))
    return;
  const auto commander = world.commander(task.owner);
  if (!commander || world.distressed(*commander))
    return;
  task.source = source.id;
  prepared.eligible = true;
  task.attempts = 5;
  prepared.context = world.prefixContext(source.id);
  prepared.hasWizard = world.hasWizard(source.id);
  prepared.fresh = true;
  prepared.deadline = world.deadline(tick, task.kind, source.id);
}

std::optional<float> nextCampaignKind11Candidate(CampaignKind11Task &task, int tick, CampaignWizardBudget &budget,
    RandomState &random, const CampaignKind11CandidateServices &s) {
  if (!task.prepared.eligible)
    return std::nullopt;
  if (task.prepared.fresh) {
    task.prepared.fresh = false;
    task.member = 0;
    task.region = -1;
    task.suspended = false;
  }
  while (task.attempts > 0 && tick <= task.prepared.deadline) {
    if (task.region < 0 && !chooseRegion(task, random, s)) {
      --task.attempts;
      continue;
    }
    bool reached = true;
    while (task.member < task.members.size()) {
      const auto id = task.members[task.member];
      const auto start = s.common.actor(id).region;
      if (start < 0) {
        if (!task.suspended)
          task.region = -1;
        return std::nullopt;
      }
      const auto allowance = task.grant < s.remaining(budget) ? task.grant : budget.count;
      debit(budget.count, allowance);
      debit(task.grant, allowance);
      auto expansions = campaign_detail::truncate(allowance / probeScale);
      inspectRoute(task, id, start, expansions, s);
      reached = task.route.best_node == NodeId(task.region) && expansions > 0;
      const auto refund = expansions > 0 ? int(std::max(1.0, expansions * probeScale)) : expansions;
      debit(budget.count, -refund);
      debit(task.grant, -refund);
      if (s.remaining(budget) < 1) {
        task.suspended = true;
        return std::nullopt;
      }
      if (!reached)
        break;
      accumulateRoute(task, id, start, s);
      ++task.member;
      task.grant = 20;
      task.resetRoute = true;
    }
    --task.attempts;
    task.suspended = false;
    if (reached) {
      const auto result = scoreRegion(task, random, s);
      task.prepared.fresh = true;
      return result;
    }
    task.region = -1;
  }
  return std::nullopt;
}

void saveCampaignKind11Winner(CampaignKind11Task &task) { task.winner = task.candidate; }

int installCampaignKind11Lifetime(CampaignKind11Task &task, const CampaignFeatureRegistration &registration) {
  task.featureRegistration = registration(task.kind, task.winner.features);
  return task.winner.duration;
}

bool executeCampaignKind11Task(const CampaignKind11Task &task, int &budget,
                                const CampaignKind11ExecutionServices &s) {
  const auto &world = s.common;
  const auto &winner = task.winner;
  debit(budget, 8);
  const auto actors = world.actors(task.source);
  bool danger = false;
  for (const auto id : actors) {
    if (!danger)
      danger = world.riskRejected(id, winner.risk);
  }
  if (danger) {
    for (const auto id : world.actors(task.source))
      s.stop(id, s.motionParameter(id));
    return false;
  }
  const auto commander = world.commander(task.owner);
  if (commander && world.distressed(*commander))
    return false;
  bool ready = false;
  for (const auto id : world.actors(task.source)) {
    if (!memberAdmitted(id, s) || ready)
      continue;
    const auto order = s.order(id);
    if (order.command != 2) {
      ready = true;
      continue;
    }
    const auto sight = s.sight(id);
    auto from = sightTop(order.destination, sight.lineHeight);
    from.z = signedWord(std::min(std::uint32_t(from.z), std::uint32_t(world.dimensions.z) - 1u));
    auto to = winner.position;
    to.z = signedWord(std::uint32_t(to.z) + 1u);
    ready = s.visible(from, to, sight.lineWidth * 32u);
  }
  if (ready) {
    for (const auto id : world.actors(task.source)) {
      if (memberAdmitted(id, s) && !s.movementSuppressed(id)) {
        const auto group = s.groupMovementParameter(task.source);
        const auto mode = s.motionParameter(id);
        s.move(id, winner.position, mode, group, true);
      }
    }
  }
  return true;
}

} // namespace mnm::reconstruction::combat
