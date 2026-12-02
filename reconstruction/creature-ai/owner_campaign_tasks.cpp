#include "owner_campaign_defence.hpp"
#include "owner_campaign_numeric.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace mnm::reconstruction::combat {
namespace {
using Id = CampaignTaskId;
constexpr int minInt = std::numeric_limits<std::int32_t>::min();
constexpr int maxInt = std::numeric_limits<std::int32_t>::max();

using namespace campaign_detail;

bool enabledRoot(unsigned kind, unsigned owner, const CampaignTaskSource &source,
                 const CampaignTaskPreparationServices &services) {
  return services.weight(kind, owner) != 0 && source.brain == 0 &&
         !source.hasParent;
}

void prepareEffect(CampaignEffectTask &task, const CampaignTaskSource &source,
                   int tick, unsigned kind, const CampaignTaskPreparationServices &s) {
  auto &state = task.prepared;
  state.eligible = false;
  if (!enabledRoot(kind, task.owner, source, s) ||
      (!s.offSpecialCells(source.id) && !s.singletonWizardReady(source.id)) ||
      !s.allReady(source.id) || (kind == 9 && !s.hasWizard(source.id)))
    return;
  const auto commander = s.commander(task.owner);
  if (!commander || s.distressed(*commander))
    return;
  state.eligible = true;
  state.cursor = s.beginActors(source.id);
  state.context = s.prefixContext(source.id);
  if (kind == 13)
    state.hasWizard = s.hasWizard(source.id);
  state.fresh = true;
  state.deadline = s.deadline(tick, kind, source.id);
}

// Match the pinned CRT permutation because equal-distance cells can compete
// for the same finite planning budget. Kind 8 has at most fifteen cells.
template <class Less>
void sortCells(std::vector<Id> &ids, int first, int last, const Less &less) {
  if (last - first < 8) {
    for (; last > first; --last) {
      int maximum = first;
      for (int index = first + 1; index <= last; ++index)
        if (less(ids[maximum], ids[index]))
          maximum = index;
      std::swap(ids[maximum], ids[last]);
    }
    return;
  }
  std::swap(ids[first], ids[first + (last - first + 1) / 2]);
  int low = first, high = last + 1;
  for (;;) {
    do {
      ++low;
    } while (low <= last && !less(ids[first], ids[low]));
    do {
      --high;
    } while (high > first && !less(ids[high], ids[first]));
    if (high < low)
      break;
    std::swap(ids[low], ids[high]);
  }
  std::swap(ids[first], ids[high]);
  sortCells(ids, first, high - 1, less);
  sortCells(ids, low, last, less);
}

bool mayMove(Id actor, const CampaignTaskExecutionServices &s) {
  return wizardKind(s.actor(actor).kind) || !s.busy(actor);
}

bool hasCompetingTask(Id actor, const CampaignTaskExecutionServices &s) {
  const auto kind = s.otherTaskKind(actor);
  return kind && *kind != 59;
}

int squared(int value) {
  return signedWord(std::uint32_t(value) * std::uint32_t(value));
}

struct DistanceBand {
  int near = maxInt, far = 0, farOrdinary = 0;
  void add(int distance, bool wizard, bool include) {
    if (distance < 0)
      throw std::invalid_argument("campaign formation squared distance");
    if (!wizard && distance > farOrdinary)
      farOrdinary = distance;
    if (include) {
      near = std::min(near, distance);
      far = std::max(far, distance);
    }
  }
  int ordinaryLimit() const {
    return farOrdinary > 0 ? squared(int(std::sqrt(double(farOrdinary))) + 3) : 0;
  }
  int stopLimit(int groupSize, bool aroundCell) const {
    const int low = int(std::sqrt(double(near)));
    const int high = int(std::sqrt(double(far)));
    if (high - low > groupSize && (!aroundCell || low > 2 * std::int64_t(groupSize)))
      return squared(low + high) / 4;
    return 0;
  }
};

enum class CellOrderKind { idle, follow, stop, move };
struct CellOrder {
  CellOrderKind kind = CellOrderKind::idle;
  Id target = 0;
};

int followerWeight(Id candidate, bool secondaryRole, std::uint32_t assignedPower,
                   unsigned owner, const CampaignTaskExecutionServices &s,
                   const std::function<int(Id)> &availableRangedActions,
                   const std::function<std::optional<Id>(Id)> &relatedActor,
                   bool boostStationary) {
  const auto actor = s.actor(candidate);
  const std::uint32_t scale = std::uint32_t(actor.size) * std::uint32_t(actor.size);
  if (!scale)
    throw std::invalid_argument("campaign formation target size");
  std::uint32_t score = 1000u * (std::uint32_t(actor.power) - assignedPower) / scale;
  if (!secondaryRole && actor.secondaryRole)
    score = std::uint32_t(signedWord(score) / 2);
  if (wizardKind(actor.kind)) {
    score *= 4;
    if (!s.busy(candidate) && availableRangedActions(candidate) > 0)
      score *= 2;
  }
  const auto related = relatedActor(candidate);
  if (related && s.actor(*related).owner == owner) {
    if (wizardKind(s.actor(*related).kind))
      score *= 4;
    if (s.busy(*related) && availableRangedActions(*related) > 0)
      score *= 2;
    if (boostStationary && s.stationary(*related))
      score *= 2;
  }
  return signedWord(score);
}

bool countsForFormation(const CampaignTaskActor &actor) {
  return actor.airborneAction || !actor.ranged;
}

void stopCellMember(Id actor, const CampaignTaskExecutionServices &s) {
  const bool retreat = !s.stationary(actor) && s.retreat(actor);
  s.stop(actor, retreat);
}

void guardFormation(const CampaignGuardTask &task, Cell observation, int groupSize,
                    const CampaignTaskExecutionServices &s,
                    const CampaignGuardExecutionServices &guard) {
  auto distance = [&](Id id) {
    return s.distanceSquared(wrapped(s.actor(id).position, s.dimensions), observation);
  };
  DistanceBand spread;
  for (Id id : s.actors(task.source)) {
    const auto actor = s.actor(id);
    spread.add(distance(id), wizardKind(actor.kind), countsForFormation(actor));
  }
  const int stopLimit = spread.stopLimit(groupSize, false);
  const int wizardLimit = spread.ordinaryLimit();
  std::unordered_map<Id, std::uint32_t> assigned;
  std::unordered_map<Id, CellOrder> orders;
  for (Id id : guard.leaves(task.source)) {
    if (hasCompetingTask(id, s) || !mayMove(id, s) || s.actor(id).movementLocked)
      continue;
    const auto actor = s.actor(id);
    std::optional<Id> target;
    int best = minInt;
    for (Id candidate : guard.leaves(task.source)) {
      const int weight = followerWeight(candidate, actor.secondaryRole, assigned[candidate],
          task.owner, s, guard.availableRangedActions, guard.relatedActor, false);
      if (weight > best) {
        target = candidate;
        best = weight;
      }
    }
    if (!target)
      continue;
    const int separation = distance(id);
    if ((countsForFormation(actor) && separation < stopLimit) ||
        (wizardKind(actor.kind) && separation < wizardLimit)) {
      orders[id] = {CellOrderKind::stop};
    } else {
      assigned[*target] += std::uint32_t(actor.power);
      orders[id] = {CellOrderKind::follow, *target};
    }
  }
  for (Id id : s.actors(task.source)) {
    const auto order = orders[id];
    if (order.kind == CellOrderKind::follow)
      guard.follow(id, order.target);
    else if (order.kind == CellOrderKind::stop)
      stopCellMember(id, s);
  }
}

void guardCommander(const CampaignGuardTask &task, int groupSize,
                    const CampaignTaskExecutionServices &s,
                    const CampaignGuardExecutionServices &guard) {
  auto commanderPosition = [&] { return wrapped(s.actor(task.commander).position, s.dimensions); };
  auto distance = [&](Id id) {
    return s.distanceSquared(wrapped(s.actor(id).position, s.dimensions), commanderPosition());
  };
  DistanceBand spread;
  for (Id id : s.actors(task.source)) {
    const int separation = distance(id);
    const bool wizard = wizardKind(s.actor(id).kind);
    spread.add(separation, wizard, !wizard);
  }
  const int stopLimit = spread.stopLimit(groupSize, false);
  for (Id id : s.actors(task.source)) {
    if (hasCompetingTask(id, s) || !mayMove(id, s))
      continue;
    if (distance(id) < stopLimit) {
      stopCellMember(id, s);
      continue;
    }
    const auto queued = guard.moveOrder(id);
    if (queued && s.distanceSquared(wrapped(*queued, s.dimensions), commanderPosition()) <= 25)
      continue;
    guard.move(id, commanderPosition());
  }
}
} // namespace

void prepareCampaignCellTask(CampaignCellTask &task, const CampaignTaskSource &source,
                             int tick, const CampaignTaskPreparationServices &s,
                             const CampaignCellPreparationServices &cell) {
  auto &state = task.prepared;
  state.eligible = false;
  if (!enabledRoot(8, task.owner, source, s) || !s.allAssigned(source.id) ||
      !s.allReady(source.id))
    return;
  const auto commander = s.commander(task.owner);
  state.hasWizard = s.hasWizard(source.id);
  if (!commander || (state.hasWizard && s.distressed(*commander)))
    return;
  state.eligible = true;
  const Cell center = cell.sourceCenter(source.id);
  const unsigned count = cell.cellCount();
  if (count > 15)
    throw std::invalid_argument("campaign cell task capacity");
  std::vector<int> distances;
  distances.reserve(count);
  task.cellOrder.resize(count);
  for (Id id = 0; id < count; ++id) {
    task.cellOrder[id] = id;
    distances.push_back(cell.distanceSquared(cell.cellPosition(id), center));
  }
  sortCells(task.cellOrder, 0, int(count) - 1, [&](Id a, Id b) {
    return distances[a] < distances[b];
  });
  task.cellIndex = -1;
  task.observations = cell.observations(task.owner, tick, true);
  state.context = cell.newContext();
  state.fresh = true;
  state.deadline = s.deadline(tick, 8, source.id);
}

void prepareCampaignItemTask(CampaignEffectTask &task, const CampaignTaskSource &source,
                             int tick, const CampaignTaskPreparationServices &services) {
  prepareEffect(task, source, tick, 9, services);
}

void prepareCampaignEffectTask(CampaignEffectTask &task, const CampaignTaskSource &source,
                               int tick, const CampaignTaskPreparationServices &services) {
  prepareEffect(task, source, tick, 13, services);
}

void saveCampaignCellWinner(CampaignCellTask &task) {
  task.winner = task.candidate;
}

void saveCampaignItemWinner(CampaignEffectTask &task) {
  task.winner = task.candidate;
}

void saveCampaignEffectWinner(CampaignEffectTask &task) {
  saveCampaignItemWinner(task);
}

namespace {
template <class Task>
int installLifetime(unsigned kind, Task &task,
                    const CampaignFeatureRegistration &registerFeatures) {
  task.featureRegistration = registerFeatures(kind, task.winner.features);
  return task.winner.duration;
}
} // namespace

int installCampaignCellLifetime(CampaignCellTask &task, const CampaignFeatureRegistration &registration) {
  return installLifetime(8, task, registration);
}

int installCampaignItemLifetime(CampaignEffectTask &task, const CampaignFeatureRegistration &registration) {
  return installLifetime(9, task, registration);
}

int installCampaignEffectLifetime(CampaignEffectTask &task, const CampaignFeatureRegistration &registration) {
  return installLifetime(13, task, registration);
}

void prepareCampaignRetreatTask(CampaignRetreatTask &task, const CampaignTaskSource &source,
    int tick, const CampaignTaskPreparationServices &s, const CampaignRetreatPreparationServices &retreat) {
  auto &state = task.prepared;
  state.eligible = false;
  if (!enabledRoot(12, task.owner, source, s) || !s.allAssigned(source.id) ||
      (!s.offSpecialCells(source.id) && !s.singletonWizardReady(source.id)))
    return;

  const auto commander = s.commander(task.owner);
  state.hasWizard = s.hasWizard(source.id);
  if (!commander)
    return;
  if (state.hasWizard) {
    const double threshold = retreat.otherEligibleOwner(task.owner) ? 0.5 : 0.0;
    const auto [successes, attempts] = retreat.outcomes(*commander);
    const int total = signedWord(std::uint32_t(attempts) + 1);
    state.eligible = !(double(successes) / total <= threshold) || s.distressed(*commander);
  } else if (s.distressed(*commander)) {
    return;
  }
  if (!state.eligible) {
    int maximum = minInt;
    for (Id member : retreat.members(source.id))
      maximum = std::max(maximum, retreat.danger(member));
    state.eligible = maximum >= 1;
  }
  if (!state.eligible)
    return;
  state.cursor = s.beginActors(source.id);
  state.context = s.prefixContext(source.id);
  state.fresh = true;
  state.deadline = s.deadline(tick, 12, source.id);
}

void prepareCampaignGuardTask(CampaignGuardTask &task, const CampaignTaskSource &source,
    int tick, const CampaignTaskPreparationServices &s, const CampaignGuardPreparationServices &guard) {
  auto &state = task.prepared;
  state.eligible = false;
  const bool allowWizard = task.allowWizardGroup;
  task.allowWizardGroup = false;
  if (!enabledRoot(14, task.owner, source, s) || !s.allAssigned(source.id) ||
      !s.offSpecialCells(source.id) || guard.singletonWizard(source.id) ||
      (s.hasWizard(source.id) && !allowWizard))
    return;
  const auto commander = s.commander(task.owner);
  if (!commander || guard.region(*commander) < 0 ||
      (s.hasWizard(source.id) && s.distressed(*commander)))
    return;

  bool sourceClaimsGuard = false;
  for (Id member : guard.members(source.id))
    if (guard.activeTaskKind(member) == 14)
      sourceClaimsGuard = true;
  if (!sourceClaimsGuard)
    for (Id actor : guard.actorPool())
      if (guard.owner(actor) == task.owner && guard.activeTaskKind(actor) == 14)
        return;

  state.eligible = true;
  task.commander = *commander;
  task.observations = guard.observations(task.owner, tick, true);
  state.context = guard.newContext();
  state.fresh = true;
  state.deadline = s.deadline(tick, 14, source.id);
}

void saveCampaignRetreatWinner(CampaignRetreatTask &task) {
  task.winner = task.candidate;
}

void saveCampaignGuardWinner(CampaignGuardTask &task) {
  task.winner = task.candidate;
}

int installCampaignRetreatLifetime(CampaignRetreatTask &task, const CampaignFeatureRegistration &registration) {
  return installLifetime(12, task, registration);
}

int installCampaignGuardLifetime(CampaignGuardTask &task, const CampaignFeatureRegistration &registration) {
  return installLifetime(14, task, registration);
}

void prepareCampaignSummonTask(CampaignSummonTask &task, const CampaignTaskSource &source,
                               int tick, const CampaignSummonPreparationServices &s) {
  task.choices.clear();
  task.candidate.reset();
  if (source.actor && source.brain == 1 && !source.summonRestricted) {
    task.caster = source.actor;
    const auto &caster = s.caster(*source.actor);
    const auto spare = signedWord(std::uint32_t(caster.occupied) + 2);
    const auto attempts = signedWord(std::uint32_t(caster.attempts) + 1);
    if (caster.occupied < caster.capacity &&
        (spare < caster.capacity ||
         double(caster.successes) / double(attempts) >= 0.2)) {
      for (std::size_t index = 0; index < s.caster(*source.actor).spells.size(); ++index) {
        const auto spell = s.caster(*source.actor).spells.at(index);
        const auto wait = s.wait(*source.actor, spell, 1);
        if (wait == maxInt)
          continue;
        const auto &current = s.caster(*source.actor);
        if (index >= current.spells.size())
          continue;
        const auto available = current.spells[index];
        if (available != 0 && (available < 22 || available == 23))
          task.choices.push_back({available, wait});
      }
    }
  }
  if (!task.choices.empty()) {
    constexpr std::array<CampaignSummonFeature, 6> weights{
        {{4, -1}, {2, -4}, {2, -5}, {4, 59}, {2, 62}, {2, 63}}};
    task.friendly = s.friendly(s.caster(*task.caster).owner);
    task.hostile = s.hostile(s.caster(*task.caster).owner);
    task.context = s.prefixContext(s.caster(*task.caster).source);
    task.populationScore = s.populationScore(task.friendly, task.hostile, weights);
    task.deadline = s.deadline(tick, 15, source.id);
  }
  task.cursor = 0;
}

bool executeCampaignItemTask(const CampaignEffectTask &task, int &budget,
                             const CampaignTaskExecutionServices &s,
                             const std::function<CampaignTaskEffect(Id)> &effect) {
  budget = signedWord(std::uint32_t(budget) - 8);
  const auto savedActors = s.actors(task.winner.source);
  if (savedActors.empty())
    return false;
  const Id lead = savedActors.front();
  if (s.riskRejected(lead, task.winner.risk)) {
    s.stop(lead, s.retreat(lead));
    return false;
  }
  const auto commander = s.commander(task.owner);
  if (commander && s.distressed(*commander))
    return false;
  if (!effect(task.winner.effect).active) {
    s.stop(lead, s.retreat(lead));
    return false;
  }
  for (Id actor : s.actors(task.source)) {
    if (actor == lead && hasCompetingTask(actor, s))
      continue;
    if (!mayMove(actor, s))
      continue;
    const auto member = s.actor(actor);
    if (member.movementLocked)
      continue;
    if (actor != lead &&
        s.distanceSquared(wrapped(member.queued, s.dimensions),
                          wrapped(s.actor(lead).position, s.dimensions)) <= 25)
      continue;
    const bool adjustment = s.movementAdjustment(task.source);
    const Cell destination = actor == lead ? effect(task.winner.effect).position
                                          : s.actor(lead).position;
    s.move(actor, wrapped(destination, s.dimensions), adjustment);
  }
  return true;
}

bool executeCampaignEffectTask(const CampaignEffectTask &task, int &budget,
                               const CampaignTaskExecutionServices &services,
                               const std::function<CampaignTaskEffect(Id)> &effect) {
  // Kinds 9 and 13 use the same installed decisions and order parameters,
  // with distinct packed layouts projected into the same logical winner.
  return executeCampaignItemTask(task, budget, services, effect);
}

bool executeCampaignCellTask(const CampaignCellTask &task, int tick, int &budget,
                             const CampaignTaskExecutionServices &s,
                             const CampaignCellExecutionServices &cell) {
  budget = signedWord(std::uint32_t(budget) - 8);
  const bool lost = cell.cellLost(task.owner, task.winner.cell);
  bool risk = false;
  if (!lost) {
    for (Id actor : s.actors(task.source))
      if (!risk)
        risk = s.riskRejected(actor, task.winner.risk);
  }
  if (lost || risk) {
    for (Id actor : s.actors(task.source))
      stopCellMember(actor, s);
    return false;
  }
  const auto commander = s.commander(task.owner);
  if (cell.hasWizard(task.source) && commander && s.distressed(*commander))
    return false;
  if (!cell.allReady(task.source))
    return false;

  const Id root = cell.observations(task.owner, tick, false);
  const Cell saved = task.winner.position;
  std::optional<Id> observation;
  int nearest = 100;
  for (Id entry : cell.observationsInOrder(root)) {
    const int distance = s.distanceSquared(saved, cell.observationPosition(entry));
    if (distance < nearest) {
      nearest = distance;
      observation = entry;
    }
  }
  if (observation)
    cell.refreshObservation(*observation);

  auto standPosition = [&] {
    return Cell{saved.x, saved.y, signedWord(std::uint32_t(saved.z) + 1)};
  };
  auto distanceFrom = [&](Id actor, Cell position) {
    return s.distanceSquared(wrapped(s.actor(actor).position, s.dimensions), position);
  };

  Id lead = 0;
  bool selected = false, foundNearby = false;
  int bestPriority = 0, bestPower = maxInt;
  for (Id id : s.actors(task.source)) {
    if (hasCompetingTask(id, s) || !mayMove(id, s) || s.actor(id).busyWithAction)
      continue;
    const bool nearby = distanceFrom(id, standPosition()) <= 25;
    if (!nearby && foundNearby)
      continue;
    if (nearby && !foundNearby) {
      foundNearby = true;
      selected = false;
      bestPriority = 0;
      bestPower = maxInt;
    }
    const auto actor = s.actor(id);
    const bool stationed = s.stationary(id) && observation &&
                           cell.observationHasMembers(*observation);
    const int priority = stationed ? maxInt : wizardKind(actor.kind) ? 0 : actor.priority;
    const int power = stationed ? minInt : wizardKind(actor.kind) ? maxInt - 1 : actor.power;
    if (priority > bestPriority) {
      bestPriority = priority;
      lead = id;
      selected = true;
    } else if (!bestPriority && power < bestPower) {
      bestPower = power;
      lead = id;
      selected = true;
    }
  }
  if (!selected)
    return true;

  const int groupSize = signedWord(std::uint32_t(cell.leafCount(task.source)) + 1);
  std::unordered_map<Id, CellOrder> orders;
  if (observation && cell.observationHasMembers(*observation)) {
    const Cell position = cell.observationPosition(*observation);
    DistanceBand band;
    for (Id id : s.actors(task.source)) {
      const auto actor = s.actor(id);
      band.add(distanceFrom(id, position), wizardKind(actor.kind), countsForFormation(actor));
    }
    const int stopLimit = band.stopLimit(groupSize, false);
    const int wizardLimit = band.ordinaryLimit();
    std::unordered_map<Id, std::uint32_t> assigned;
    for (Id id : cell.sourceLeaves(task.source)) {
      if (hasCompetingTask(id, s) || !mayMove(id, s) || s.actor(id).movementLocked)
        continue;
      if (id == lead) {
        orders[id] = {CellOrderKind::move};
        continue;
      }
      const auto actor = s.actor(id);
      std::optional<Id> follow;
      int best = minInt;
      for (Id candidate : cell.sourceLeaves(task.source)) {
        const auto score = followerWeight(candidate, actor.secondaryRole,
            assigned[candidate], task.owner, s, cell.availableRangedActions, cell.relatedActor, true);
        if (score > best) {
          best = score;
          follow = candidate;
        }
      }
      if (!follow)
        continue;
      const int distance = distanceFrom(id, position);
      if ((countsForFormation(actor) && distance < stopLimit) ||
          (wizardKind(actor.kind) && distance < wizardLimit)) {
        orders[id] = {CellOrderKind::stop};
      } else {
        assigned[*follow] += std::uint32_t(actor.power);
        orders[id] = {CellOrderKind::follow, *follow};
      }
    }
  } else {
    DistanceBand band;
    for (Id id : s.actors(task.source))
      band.add(distanceFrom(id, saved), wizardKind(s.actor(id).kind), true);
    const int stopLimit = band.stopLimit(groupSize, true);
    const int wizardLimit = band.ordinaryLimit();
    for (Id id : s.actors(task.source)) {
      if (hasCompetingTask(id, s) || !mayMove(id, s))
        continue;
      const int distance = distanceFrom(id, saved);
      const bool stop = distance < stopLimit ||
                        (wizardKind(s.actor(id).kind) && distance < wizardLimit && distance > 25);
      orders[id] = {stop ? CellOrderKind::stop : CellOrderKind::move};
    }
  }

  auto move = [&](Id id, bool first) {
    const auto destination = cell.adjustStand(id, standPosition(), first);
    s.move(id, destination, s.movementAdjustment(task.source));
  };
  bool first = orders[lead].kind != CellOrderKind::move;
  if (!first)
    move(lead, true);
  for (Id id : s.actors(task.source)) {
    const auto order = orders[id];
    switch (order.kind) {
    case CellOrderKind::idle:
      break;
    case CellOrderKind::follow:
      cell.follow(id, order.target);
      break;
    case CellOrderKind::stop:
      stopCellMember(id, s);
      break;
    case CellOrderKind::move:
      if (id != lead && distanceFrom(id, standPosition()) > 25) {
        move(id, first);
        first = false;
      }
      break;
    }
  }
  cell.releaseObservations(root);
  return true;
}

bool executeCampaignRetreatTask(const CampaignRetreatTask &task, int &budget,
    const CampaignTaskExecutionServices &s, const std::function<bool(Id)> &hasWizard) {
  budget = signedWord(std::uint32_t(budget) - 8);
  bool rejected = false;
  for (Id actor : s.actors(task.source))
    if (!rejected)
      rejected = s.riskRejected(actor, task.winner.risk);
  if (rejected) {
    for (Id actor : s.actors(task.source))
      stopCellMember(actor, s);
    return false;
  }
  const auto commander = s.commander(task.owner);
  if (!hasWizard(task.source) && commander && s.distressed(*commander))
    return false;
  for (Id actor : s.actors(task.source))
    if (!hasCompetingTask(actor, s) && !s.actor(actor).movementLocked)
      s.move(actor, task.winner.destination, true);
  return true;
}

bool executeCampaignGuardTask(const CampaignGuardTask &task, int tick, int &budget,
    const CampaignTaskExecutionServices &s, const CampaignGuardExecutionServices &guard) {
  budget = signedWord(std::uint32_t(budget) - 8);
  if ((guard.hasWizard(task.source) && !task.installed) || !guard.guardable(task.commander))
    return false;
  const int count = guard.count(task.source);
  if (!count)
    return true;
  const int groupSize = signedWord(std::uint32_t(count) + 1);
  const Id root = guard.observations(task.owner, tick, false);
  try {
    int nearest = 100;
    std::optional<Id> observation;
    for (Id entry : guard.observation.entries(root)) {
      const int distance = s.distanceSquared(wrapped(guard.observation.position(entry), s.dimensions),
          wrapped(s.actor(task.commander).position, s.dimensions));
      if (distance < nearest) {
        observation = entry;
        nearest = distance;
      }
    }
    if (observation)
      guard.refresh(*observation, task.owner, tick);
    if (observation && guard.hasTargets(*observation))
      guardFormation(task, wrapped(guard.observation.position(*observation), s.dimensions),
                     groupSize, s, guard);
    else
      guardCommander(task, groupSize, s, guard);
  } catch (...) {
    guard.release(root);
    throw;
  }
  guard.release(root);
  return true;
}
} // namespace mnm::reconstruction::combat
