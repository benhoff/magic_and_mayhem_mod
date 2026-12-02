#include "owner_campaign_candidates.hpp"
#include "owner_campaign_numeric.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {
using Id = CampaignTaskId;
using namespace campaign_detail;

CampaignCandidatePath probe(CampaignCandidateProbe &state, Id actor,
                            const CampaignCandidateActor &member, int goal,
                            int cap, bool wizard, int &budget,
                            const CampaignCandidateServices &services) {
  const bool reset = !state.started;
  if (reset)
    state.remaining = cap;
  const int grant = std::min(budget, state.remaining);
  constexpr double scale = 0x1.99999ap-3; // Exact pinned binary32 0.2.
  const int expansions = truncate(grant / scale);
  auto path = services.search(actor, member.region, goal, wizard, expansions,
                              reset, state.search);
  if (path.unspent > expansions)
    throw std::invalid_argument("campaign regional search returned excess budget");
  const int refund = path.unspent > 0
      ? int(std::max(1.0, path.unspent * scale)) : path.unspent;
  budget = signedWord(std::uint32_t(budget) - std::uint32_t(grant) +
                      std::uint32_t(refund));
  state.remaining = signedWord(std::uint32_t(state.remaining) - std::uint32_t(grant) +
                               std::uint32_t(refund));
  state.started = true;
  return path;
}

int pathRisk(Id actor, const CampaignCandidatePath &path,
             int &maximumRisk, const CampaignCandidateServices &s) {
  if (path.regions.empty())
    throw std::invalid_argument("successful campaign probe has no path records");
  const int initial = s.risk(actor, path.regions.front());
  for (auto region = path.regions.rbegin(); region != path.regions.rend(); ++region) {
    // The original repeats the read when the current maximum is replaced.
    if (maximumRisk <= s.risk(actor, *region))
      maximumRisk = s.risk(actor, *region);
  }
  return initial;
}

bool claimed(Id actor, unsigned kind, Id target, const CampaignCandidateServices &s) {
  const auto task = s.claim(actor);
  return task && task->kind == kind && task->target == target;
}

bool competingEffect(unsigned kind, Id target, const CampaignEffectTask &task,
                     const CampaignCandidateServices &s) {
  for (Id actor : s.members(task.source))
    if (claimed(actor, kind, target, s))
      return false;
  for (Id actor : s.actorPool())
    if (s.actor(actor).owner == task.owner && claimed(actor, kind, target, s))
      return true;
  return false;
}

std::optional<CampaignCandidateEffect>
nearestEffect(unsigned kind, const CampaignCandidateActor &member,
              const CampaignCandidateServices &s) {
  const bool eligible = kind == 9
      ? wizardKind(member.kind)
      : (member.effectFlags & 4) ||
            ((member.effectFlags & 2) && std::uint32_t(member.health) <
                                         std::uint32_t(member.maximumHealth));
  if (!eligible || member.busy)
    return {};
  std::optional<CampaignCandidateEffect> selected;
  int best = std::numeric_limits<int>::max();
  const Cell origin = wrapped(member.position, s.dimensions);
  for (const auto &effect : s.effectPool()) {
    const bool matches = kind == 9 ? effect.kind == 19
                                   : effect.kind <= 4 || effect.kind == 6;
    if (!effect.active || !matches)
      continue;
    const int distance = s.distanceSquared(origin, wrapped(effect.position, s.dimensions));
    if (distance < best) {
      best = distance;
      selected = effect;
    }
  }
  return selected;
}

std::vector<std::int32_t> prefix(Id source, Id context, int lifetime,
                        const CampaignCandidateServices &s) {
  const auto features = s.features(source, context, lifetime, hostileTaskFeatureIds);
  return {features.begin(), features.end()};
}

void advanceEffectLeaf(CampaignEffectScan &state) {
  ++state.index;
  state.target.reset();
  state.probe = {};
  state.emitted = false;
}

std::optional<float> nextEffect(unsigned kind, CampaignEffectTask &task,
    CampaignEffectScan &state, int tick, int &budget, RandomState &random,
    const CampaignCandidateServices &s) {
  if (!task.prepared.eligible)
    return {};
  if (task.prepared.fresh) {
    state = {};
    state.leaves = s.leaves(task.source, task.prepared.cursor);
    task.prepared.fresh = false;
  }
  while (state.index < state.leaves.size() && tick <= task.prepared.deadline && budget >= 0) {
    if (state.emitted) {
      advanceEffectLeaf(state);
      continue;
    }
    const auto leaf = state.leaves[state.index];
    const auto actor = s.actor(leaf.actor);
    if (!state.probe.started) {
      state.target = nearestEffect(kind, actor, s);
      if (!state.target) {
        advanceEffectLeaf(state);
        continue;
      }
      const bool competing = competingEffect(kind, state.target->id, task, s);
      if (actor.region < 0)
        return {};
      if (state.target->region < 0 || competing) {
        advanceEffectLeaf(state);
        continue;
      }
    }
    if (actor.region < 0)
      return {};
    const int goal = state.target->region;
    const auto path = probe(state.probe, leaf.actor, actor, goal, kind == 13 ? 20 : 150,
                            wizardKind(actor.kind), budget, s);
    if (budget <= 0)
      return {};
    if (!path.reached || (kind == 13 && path.unspent <= 0)) {
      advanceEffectLeaf(state);
      continue;
    }

    CampaignEffectCandidate candidate;
    candidate.source = leaf.source;
    candidate.effect = state.target->id;
    if (kind == 13 && !task.prepared.hasWizard)
      for (Id member : s.members(task.source))
        s.influence(member, goal);
    const int travel = s.travel(leaf.actor, path.cost);
    const int initialRisk = pathRisk(leaf.actor, path, candidate.risk, s);
    candidate.duration = truncate(exponential(random, 100) + travel + 50);
    candidate.features = prefix(task.source, task.prepared.context, candidate.duration, s);
    if (kind == 13) {
      const auto health = s.actor(leaf.actor);
      candidate.features.insert(candidate.features.end(), {health.health, health.maximumHealth});
    }
    candidate.features.insert(candidate.features.end(), {
        travel, path.danger, initialRisk, s.destinationBlocked(goal)});
    const float score = s.score(kind, task.owner, candidate.features, 0);
    task.candidate = std::move(candidate);
    state.emitted = true;
    return score;
  }
  return {};
}

bool atCell(Cell position, Cell cell) {
  return position.x == cell.x && position.y == cell.y &&
         std::int64_t(position.z) == std::int64_t(cell.z) + 1;
}

bool cellAvailable(const CampaignCellTask &task, Id id, Cell cell,
                   bool &existing, const std::vector<Id> &members,
                   const CampaignCandidateServices &s) {
  for (Id member : members) {
    const auto actor = s.actor(member);
    if (actor.stationed) {
      if (!atCell(actor.position, cell))
        return false;
      existing = true;
    }
    const auto assignment = s.claim(member);
    if (assignment && assignment->kind == 8) {
      if (assignment->target != id)
        return false;
      existing = true;
    }
  }
  if (existing)
    return true;
  for (Id other : s.actorPool()) {
    const auto actor = s.actor(other);
    if (actor.owner == task.owner &&
        ((!actor.freeWizard && actor.stationed && atCell(actor.position, cell)) ||
         claimed(other, 8, id, s)))
      return false;
  }
  return true;
}

bool cellSpellAvailable(const CampaignCellTask &task, int region,
                        const CampaignCandidateServices &s, const CampaignCellCandidateServices &c) {
  constexpr std::array<unsigned, 4> spells{{34, 72, 88, 62}};
  const std::size_t first = c.restrictedSpells(region) ? 3 : 0;
  for (const auto &leaf : s.leaves(task.source, std::nullopt))
    for (std::size_t i = first; i < spells.size(); ++i) {
      const auto wait = c.spellWait(leaf.source, spells[i]);
      if (wait && *wait != std::numeric_limits<int>::max())
        return true;
    }
  return false;
}

bool selectCell(CampaignCellTask &task, CampaignCellScan &state, Id id,
                const CampaignCandidateServices &s, const CampaignCellCandidateServices &c) {
  const int region = c.cellRegion(id);
  if (region < 0)
    return false;
  const auto position = c.cellPosition(id);
  auto members = s.members(task.source);
  bool existing = false;
  if (!cellAvailable(task, id, position, existing, members, s) || c.cellLost(task.owner, id) ||
      (c.needsSpell(task.owner, region) && !cellSpellAvailable(task, region, s, c) && !existing))
    return false;
  state = {};
  state.active = true;
  state.region = region;
  state.position = c.cellPosition(id);
  state.members = std::move(members);
  return true;
}

int radius(int squared) {
  if (squared < 0)
    throw std::invalid_argument("campaign feature radius");
  return truncate(std::sqrt(double(squared)));
}

float finishCell(CampaignCellTask &task, const CampaignCellScan &state,
                 CampaignCellCandidate &candidate, RandomState &random,
                 const CampaignCandidateServices &s, const CampaignCellCandidateServices &c) {
  Id context = task.prepared.context;
  int nearest = 100;
  for (Id observation : c.observations(task.observations)) {
    const int distance = s.distanceSquared(c.observationPosition(observation), candidate.position);
    if (distance < nearest) {
      context = observation;
      nearest = distance;
    }
  }
  candidate.duration = std::max(state.travel, truncate(exponential(random, 100)) + 400);
  candidate.risk = state.maximumRisk;
  candidate.features = prefix(task.source, context, candidate.duration, s);
  const int count = int(state.members.size());
  candidate.features.insert(candidate.features.end(), {
      radius(nearest), radius(c.radiusSquared(context)), state.travel,
      state.danger / count, state.startingRisk / count, s.destinationBlocked(state.region)});
  return s.score(8, task.owner, candidate.features, state.influence);
}
} // namespace

std::optional<float> nextCampaignEffectCandidate(CampaignEffectTask &task,
    CampaignEffectScan &state, int tick, int &budget, RandomState &random,
    const CampaignCandidateServices &services) {
  return nextEffect(13, task, state, tick, budget, random, services);
}

std::optional<float> nextCampaignItemCandidate(CampaignEffectTask &task,
    CampaignEffectScan &state, int tick, int &budget, RandomState &random,
    const CampaignCandidateServices &services) {
  return nextEffect(9, task, state, tick, budget, random, services);
}

std::optional<float> nextCampaignCellCandidate(CampaignCellTask &task,
    CampaignCellScan &state, int tick, int &budget, RandomState &random,
    const CampaignCandidateServices &s, const CampaignCellCandidateServices &c) {
  if (!task.prepared.eligible)
    return {};
  if (task.prepared.fresh) {
    state = {};
    task.cellIndex = -1;
    task.prepared.fresh = false;
  }
  while (tick <= task.prepared.deadline && budget >= 0) {
    if (!state.active) {
      if (task.cellIndex >= int(task.cellOrder.size()) - 1)
        return {};
      ++task.cellIndex;
      if (!selectCell(task, state, task.cellOrder[task.cellIndex], s, c))
        continue;
    }
    if (state.members.empty()) {
      state.active = false;
      continue;
    }
    while (state.index < state.members.size()) {
      const Id member = state.members[state.index];
      const auto actor = s.actor(member);
      if (actor.region < 0)
        return {};
      const auto path = probe(state.probe, member, actor, state.region, 150,
                              task.prepared.hasWizard, budget, s);
      if (budget <= 0)
        return {};
      if (!path.reached) {
        state.active = false;
        break;
      }
      state.travel = std::max(state.travel, s.travel(member, path.cost));
      if (!task.prepared.hasWizard)
        state.influence += s.influence(member, state.region);
      const int initialRisk = pathRisk(member, path, state.maximumRisk, s);
      state.danger = signedWord(std::uint32_t(state.danger) + std::uint32_t(path.danger));
      state.startingRisk = signedWord(std::uint32_t(state.startingRisk) +
                                      std::uint32_t(initialRisk));
      ++state.index;
      state.probe = {};
    }
    if (!state.active)
      continue;
    CampaignCellCandidate candidate;
    candidate.cell = task.cellOrder[task.cellIndex];
    candidate.position = state.position;
    const float score = finishCell(task, state, candidate, random, s, c);
    task.candidate = std::move(candidate);
    state.active = false;
    return score;
  }
  return {};
}
} // namespace mnm::reconstruction::combat
