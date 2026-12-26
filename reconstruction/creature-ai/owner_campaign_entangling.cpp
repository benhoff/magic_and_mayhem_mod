#include "owner_campaign_entangling.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using Phase = CampaignEntanglingPhase;
using FeatureSource = CampaignWizardFeatureSource;

bool isBlob(CampaignEntanglingSpell spell) {
  return spell == CampaignEntanglingSpell::gooeyBlob;
}

void resetSearch(CampaignEntanglingEvaluator &task) {
  task.grant = 100;
  task.resetSearch = true;
}

int distanceSquared(Cell a, Cell b, Extent dimensions) {
  const auto dx = std::uint32_t(wrapped_difference(a.x, b.x, dimensions.x)) * 32u;
  const auto dy = std::uint32_t(wrapped_difference(a.y, b.y, dimensions.y)) * 32u;
  const auto dz = (std::uint32_t(a.z) - std::uint32_t(b.z)) * 16u;
  return int((dx * dx + dy * dy + dz * dz) >> 10);
}

std::optional<CampaignTaskId> nearestActor(CampaignTaskId group, Cell from,
                                          const CampaignEntanglingCandidateServices &s) {
  std::optional<CampaignTaskId> best;
  int distance = std::numeric_limits<int>::max();
  auto cursor = s.begin(group);
  while (const auto id = s.nextActor(group, cursor)) {
    const auto current = distanceSquared(from, wrapped(s.actor(*id).position, s.dimensions), s.dimensions);
    if (current < distance) {
      distance = current;
      best = id;
    }
  }
  return best;
}

bool groupExcluded(CampaignTaskId group, const CampaignEntanglingCandidateServices &s) {
  auto cursor = s.begin(group);
  bool excluded = false;
  while (const auto id = s.nextActor(group, cursor)) {
    if (!excluded)
      excluded = s.blobExcluded(*id);
  }
  return excluded;
}

std::vector<Cell> approach(CampaignEntanglingEvaluator &task, Cell from, CampaignWizardBudget &budget,
                           const CampaignEntanglingCandidateServices &s) {
  int units = task.grant < s.remaining(budget) ? task.grant : budget.count;
  budget.count = signedWord(std::uint32_t(budget.count) - std::uint32_t(units));
  task.grant = signedWord(std::uint32_t(task.grant) - std::uint32_t(units));
  const auto start = s.nodeAt(s.actor(task.nearest).position);
  const auto end = s.nodeAt(from);
  const auto goal = s.cellAt(end);
  const MapDimensions dimensions{s.dimensions.x, s.dimensions.y, s.dimensions.z};
  const auto heuristic = [&](NodeId node) {
    const auto cell = s.cellAt(node);
    return route_heuristic({cell.x,cell.y,cell.z}, {goal.x,goal.y,goal.z}, dimensions);
  };
  auto &route = task.route;
  if (task.resetSearch) {
    task.resetSearch = false;
    route.open.clear();
    route.records.clear();
    route.initialized = false;
    route.open.emplace(0, start);
    route.records[start].priority = 0;
    route.best_node = start;
    route.best_heuristic = heuristic(start);
  }
  bool budgetExit = false;
  std::int32_t endPriority = route.open.empty()
      ? std::numeric_limits<std::int32_t>::max()
      : route.records[end].priority;
  while (!route.open.empty()) {
    const auto [priority, node] = route.open.top();
    if (priority >= endPriority)
      break;
    if (units <= 0) {
      budgetExit = true;
      break;
    }
    const MovementPayload priorMovement = route.records[node].movement;
    const auto neighbors = s.expand(task.nearest, node, priorMovement);
    --units;
    // The expansion that uses the last unit leaves its queue entry pending.
    if (units <= 0) {
      budgetExit = true;
      break;
    }
    route.open.pop();
    const auto currentHeuristic = heuristic(node);
    for (const auto &neighbor : neighbors) {
      const auto h = heuristic(neighbor.node);
      const auto cost = signedWord(std::uint32_t(neighbor.edge_cost) - std::uint32_t(currentHeuristic) +
                                   std::uint32_t(h) + std::uint32_t(priority));
      auto &record = route.records[neighbor.node];
      if (cost < record.priority) {
        record = {cost, node, neighbor.movement};
        if (neighbor.node == end)
          endPriority = cost;
        route.open.emplace(cost, neighbor.node);
        if (h < route.best_heuristic) {
          route.best_node = neighbor.node;
          route.best_heuristic = h;
        }
      }
    }
  }
  if (!budgetExit)
    task.resetSearch = true;
  budget.count = signedWord(std::uint32_t(budget.count) + std::uint32_t(units));
  task.grant = signedWord(std::uint32_t(task.grant) + std::uint32_t(units));
  std::vector<Cell> path;
  for (auto node = route.best_node;; node = route.records.at(node).predecessor) {
    path.push_back(s.cellAt(node));
    if (node == start)
      return path;
    if (path.size() >= route.records.size())
      throw std::logic_error("campaign entangling approach predecessor chain");
  }
}

bool effectNear(unsigned subtype, Cell aim, int squaredLimit, const CampaignEntanglingCandidateServices &s) {
  auto closest = std::numeric_limits<int>::max();
  for (const auto center : s.activeEffects(subtype))
    closest = std::min(closest, distanceSquared(aim, wrapped(center, s.dimensions), s.dimensions));
  return closest < squaredLimit;
}

bool blobSafe(const CampaignEntanglingEvaluator &task, unsigned owner, const CampaignEntanglingCandidateServices &s) {
  return s.nearbyAllies(owner, task.aim, task.radius) <= 0 &&
         !s.casterInEffect(task.scan.caster, task.aim, task.radius) &&
         !effectNear(25, task.aim, signedWord(std::uint32_t(task.radius) * std::uint32_t(task.radius)), s) &&
         !effectNear(26, task.aim, 2, s);
}

float scoreCandidate(const CampaignEntanglingEvaluator &task, const CampaignEntanglingCandidateServices &s) {
  const auto caster = task.scan.caster;
  const CampaignWizardFeatureSubject source{FeatureSource::opponentContext, s.casterContext(caster)};
  CampaignWizardScore score;
  s.features(source, {FeatureSource::opponentList, *task.group},
             {{-2,1},{-6,1},{-7,1},{60,1},{64,1},{65,1}}, score);
  s.features(source, {FeatureSource::opponentList, task.context},
             {{-2,1},{-6,1},{-7,1},{59,1},{60,1},{64,1},{65,1}}, score);
  return s.finalScore(caster, static_cast<unsigned>(task.spell), 1, score);
}

} // namespace

CampaignEntanglingEvaluator::CampaignEntanglingEvaluator(CampaignEntanglingSpell selected) : spell(selected) {
  if (!isBlob(spell) && spell != CampaignEntanglingSpell::tangleVine)
    throw std::invalid_argument("campaign entangling spell");
}

void prepareCampaignEntanglingTask(CampaignEntanglingEvaluator &task, const CampaignTaskSource &source,
                                   int tick, const CampaignEntanglingPreparationServices &s) {
  const bool blob = isBlob(task.spell);
  if (blob && s.blobScale == 0)
    throw std::invalid_argument("campaign Gooey Blob scale");
  task.radius = signedWord(blob ? s.blobExtent / s.blobScale : s.vineExtent + 1u);
  auto &scan = task.scan;
  if (!campaign_detail::prepareWizard(scan, source, static_cast<unsigned>(task.spell), s.common) ||
      (!blob && s.pressured(scan.caster)))
    return;
  const auto owner = s.common.actor(scan.caster).owner;
  scan.list = s.groups(owner, tick);
  if (!campaign_detail::beginWizardScan(scan, s.common))
    return;
  task.context = s.common.opponentContext(owner);
  task.startScan = true;
  scan.deadline = s.common.deadline(tick, blob ? 17 : 19, source.id);
}

std::optional<float> nextCampaignEntanglingCandidate(CampaignEntanglingEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignEntanglingCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const bool blob = isBlob(task.spell);
  const auto nextGroup = [&] {
    if (!blob)
      resetSearch(task);
    task.group = s.nextGroup(scan.list, scan.cursor);
    task.phase = Phase::nearestActor;
  };
  if (task.startScan) {
    task.startScan = false;
    resetSearch(task);
    nextGroup();
  }
  while (task.group) {
    if ((blob && groupExcluded(*task.group, s)) || tick > scan.deadline)
      return std::nullopt;
    const auto caster = s.actor(scan.caster);
    const auto from = wrapped(caster.position, s.dimensions);
    if (task.phase == Phase::nearestActor) {
      const auto nearest = nearestActor(*task.group, from, s);
      if (!nearest) {
        nextGroup();
        continue;
      }
      task.nearest = *nearest;
      task.phase = Phase::approach;
    }
    if (task.phase == Phase::approach) {
      const auto path = approach(task, from, budget, s);
      if (s.remaining(budget) < 1)
        return std::nullopt;
      if (blob)
        resetSearch(task);
      const auto aim = s.aimOnApproach(task.nearest, from, path, task.radius / 2);
      if (blob) {
        task.phase = aim && aim->second <= task.radius ? Phase::safety : Phase::groupCenter;
      } else {
        task.phase = Phase::done;
        if (aim) {
          resetSearch(task);
          const auto threshold = signedWord(4u * std::uint32_t(task.radius) * std::uint32_t(task.radius));
          if (aim->second > task.radius || !effectNear(56, aim->first, threshold, s))
            task.phase = Phase::stand;
        }
      }
      if (aim)
        task.aim = aim->first;
    }
    if (task.phase == Phase::safety)
      task.phase = blobSafe(task, caster.owner, s) ? Phase::stand : Phase::groupCenter;
    while (task.phase != Phase::done) {
      if (task.phase == Phase::groupCenter) {
        task.aim = s.groupCenter(*task.group);
        task.phase = Phase::centerSafety;
      }
      if (task.phase == Phase::centerSafety) {
        if (!blobSafe(task, caster.owner, s)) {
          task.phase = Phase::done;
          break;
        }
        task.phase = Phase::centerStand;
      }
      const auto target = blob ? s.blobOccupant(task.aim) : std::nullopt;
      const auto stand = target
          ? s.findActorStand(scan.caster, from, *target, budget, task.grant, task.resetSearch)
          : s.findStand(scan.caster, static_cast<unsigned>(task.spell), from, task.aim,
                        budget, task.grant, task.resetSearch);
      if (s.remaining(budget) < 1)
        return std::nullopt;
      if (blob)
        resetSearch(task);
      task.phase = blob && task.phase == Phase::stand ? Phase::groupCenter : Phase::done;
      if (stand) {
        task.candidate = CampaignAreaPlan{task.aim, stand->position, stand->travel};
        task.startScan = !blob;
        return scoreCandidate(task, s);
      }
    }
    nextGroup();
  }
  return std::nullopt;
}

void saveCampaignEntanglingWinner(CampaignEntanglingEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignEntanglingLifetime(CampaignEntanglingEvaluator &task, const CampaignSphereLifetimeServices &s) {
  const auto &winner = task.winner.value();
  const auto caster = task.scan.caster;
  task.previousOrder = s.snapshotOrder(caster);
  task.issued = false;
  s.moveToStand(caster, winner.stand);
  const auto actor = s.actor(caster);
  const auto rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const auto movement = signedWord(std::uint32_t(winner.travel) + std::uint32_t(rotation));
  return signedWord(std::uint32_t(std::max(movement, task.scan.wait)) + (isBlob(task.spell) ? 50u : 12u));
}

bool executeCampaignEntanglingTask(CampaignEntanglingEvaluator &task, const CampaignEntanglingExecutionServices &s) {
  const auto &world = s.common;
  const auto caster = task.scan.caster;
  const auto spell = static_cast<unsigned>(task.spell);
  const bool blob = isBlob(task.spell);
  if (!blob && s.pressured(caster))
    return false;
  if (task.issued)
    return true;
  const auto &winner = task.winner.value();
  auto actor = world.actor(caster);
  if (blob && (!(actor.position == winner.stand) || actor.action == 2))
    return true;
  if (world.wait(caster, spell, 1) != 0)
    return true;
  if ((world.mana(caster) >> 8) < world.manaCost) {
    world.useMana(caster);
    if (!blob)
      return true;
  }
  actor = world.actor(caster);
  if (!blob && (!(actor.position == winner.stand) || actor.action == 2))
    return true;
  const auto from = wrapped(actor.position, world.dimensions);
  const auto target = blob ? s.blobOccupant(winner.aim) : std::nullopt;
  if (target) {
    if (!s.canCastAtActor(caster, from, *target))
      return true;
    task.issued = true;
    s.castAtActor(caster, *target);
  } else {
    if (!world.canCast(caster, spell, from, winner.aim))
      return true;
    const auto fineAim = campaign_detail::fineAreaAim(winner.aim, world.terrainOffset(winner.aim));
    task.issued = blob;
    world.castAt(caster, spell, fineAim);
  }
  auto order = task.previousOrder;
  order.destination = wrapped(order.destination, world.dimensions);
  world.restoreOrder(caster, order);
  task.issued = true;
  return true;
}

} // namespace mnm::reconstruction::combat
