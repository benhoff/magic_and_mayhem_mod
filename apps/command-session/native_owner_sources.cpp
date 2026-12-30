#include "native_owner_sources.hpp"
#include "native_owner_sources_internal.hpp"
#include "native_owner_retreat.hpp"
#include "../../reconstruction/creature-ai/owner_fallback_task.hpp"
#include "native_owner_task_inputs.hpp"
#include <algorithm>
#include <limits>
#include <set>
#include <stdexcept>

namespace mnm::command_session {
namespace {

using namespace owner_sources_detail;

void need(bool b, const char *why) {
  if (!b)
    throw std::invalid_argument(why);
}

NativeOwnerPlanner *findSourcePlanner(NativeOwnerSources &s, unsigned source) {
  for (auto &row : s.planners)
    if (row.planner && row.source == source)
      return &*row.planner;
  return nullptr;
}

void validateOrResetOwnerSourceSearch(const Continuation &c,
                                      NativeOwnerSources &s) {
  if (!s.search)
    return;
  auto &v = *s.search;
  auto *current = findSourcePlanner(s, v.source);
  auto *other = v.hasOther ? findSourcePlanner(s, v.other) : nullptr;
  auto sameOwner = [&](const std::vector<unsigned> &members,
                       unsigned expectedOwner) {
    return std::all_of(members.begin(), members.end(), [&](unsigned slot) {
      const auto &a = c.world.creatures.at(slot).ai;
      return a.active && a.health && a.owner == int(expectedOwner);
    });
  };
  if (!current || current->members != v.inputs.members ||
      current->owner != v.scratch.owner ||
      !sameOwner(v.inputs.members, v.scratch.owner) ||
      current->activeSerial != v.currentSerial ||
      (v.hasOther && (!other || other->members != v.inputs.otherMembers ||
                      other->owner != v.scratch.owner ||
                      !sameOwner(v.inputs.otherMembers, v.scratch.owner) ||
                      other->activeSerial != v.otherSerial))) {
    s.search.reset();
  }
}

bool initializeOwnerSourceSearch(
    const Continuation &c, const NativeCreatureProfile &profile,
    NativeOwnerSources &s, unsigned root,
    const NativeStrategicSourceServices *strategic) {
  auto *current = findSourcePlanner(s, root);
  if (!current)
    return false;
  NativeOwnerSourceSearch v;
  v.source = root;
  v.currentSerial = current->activeSerial;
  v.inputs.members = current->members;
  for (auto actor : current->members)
    v.inputs.speeds.push_back(nativeOwnerPlannerActor(c, profile, actor).speed);
  if (!s.driver) {
    for (auto &row : s.planners)
      if (row.planner && row.source != root) {
        need(!v.hasOther, "automatic search supports two friendly members");
        v.hasOther = true;
        v.other = row.source;
        v.otherSerial = row.planner->activeSerial;
        v.inputs.otherMembers = row.planner->members;
        v.inputs.otherTask = row.planner->grouped->replanning->previous;
      }
  }
  // Pinned ordinary reset admission: largest available two-member root,
  // no healthy task, no net regional danger, owner roots<20 and both
  // specialized pending queues below3. The bounded domain has no competing
  // larger same-owner root or parent task.
  const auto &previous = current->grouped->replanning->previous;
  long long netDanger = 0;
  bool assigned = true;
  for (auto actor : current->members) {
    const auto &a = c.world.creatures.at(actor);
    assigned &= a.region >= 0;
    if (a.region >= 0)
      netDanger +=
          model::regionDanger(a, c.native.regions.at(unsigned(a.region)),
                              c.native.regionalRiskPowers, true);
  }
  const bool baseSplitEligible =
      s.splitReplanRoot != root &&
      (!c.native.wizards || c.native.mixedSourceSplits) &&
      current->members.size() >= 2 && assigned &&
      std::count_if(s.planners.begin(), s.planners.end(),
                    [&](const auto &row) {
                      return row.planner &&
                             row.planner->owner == current->owner;
                    }) < 20 &&
      s.storage.pending.wizard.size() < 3 &&
      s.storage.pending.other.size() < 3;
  const bool strategicSplit =
      strategic && strategic->prefersSplit &&
      strategic->prefersSplit(root, current->owner, current->members);
  v.inputs.splitFirst =
      baseSplitEligible &&
      (((!previous || previous->completed) && netDanger <= 0) ||
       strategicSplit);
  if (s.driver)
    for (const auto &row : s.planners)
      if (row.planner && row.planner->owner == current->owner &&
          row.planner->members.size() > current->members.size())
        v.inputs.splitFirst = false;
  if (s.expandedPool && strategic && strategic->rollWeighted) {
    v.inputs.weighted =
        strategic->rollWeighted(current->owner, s.storage.sources.random);
  } else {
    v.inputs.weighted = current->selection.weighted;
  }
  v.scratch = *c.native.ownerPlanner;
  v.scratch.owner = current->owner;
  v.scratch.members = v.inputs.members;
  v.scratch.actor = v.inputs.members.front();
  v.scratch.random = s.storage.sources.random;
  v.scratch.selection.weighted = v.inputs.weighted;
  v.scratch.grouped->perMember = true;
  s.search = std::move(v);
  return true;
}

void chooseOwnerMergePartner(const Continuation &c, NativeOwnerSources &s,
                             NativeOwnerSourceSearch &v,
                             const NativeStrategicSourceServices *strategic,
                             model::RandomState &random) {
  std::vector<model::OwnerMergeCandidate> choices;
  auto points = [&](const NativeOwnerPlanner &p) {
    std::vector<model::Cell> out;
    for (auto actor : p.members)
      out.push_back(c.world.creatures.at(actor).ai.position);
    return out;
  };
  const auto *current = findSourcePlanner(s, v.source);
  const auto from = points(*current);
  const unsigned maxMembers = s.expandedPool ? 125u : 3u;
  const unsigned mergeCap = s.expandedPool ? 6u : 3u;
  for (auto id : s.storage.manager.nodes) {
    const auto *p = findSourcePlanner(s, id);
    if (p && id != v.source && p->owner == current->owner &&
        !p->members.empty() &&
        (!c.native.wizards ||
         p->members.size() + current->members.size() <= mergeCap) &&
        !(strategic && strategic->blocksMergePartner &&
          strategic->blocksMergePartner(id, p->owner, p->members))) {
      const int distSq = model::ownerSourceDistance(
          from, points(*p), c.world.dimensions, maxMembers);
      if (s.expandedPool && strategic && distSq > 24 * 24)
        continue;
      choices.push_back({id, distSq});
    }
  }
  auto selected = model::chooseOwnerMergeCandidate(std::move(choices), random);
  v.hasOther = selected.has_value();
  v.inputs.otherMembers.clear();
  v.inputs.otherTask.reset();
  if (selected) {
    v.other = *selected;
    const auto *p = findSourcePlanner(s, v.other);
    v.otherSerial = p->activeSerial;
    v.inputs.otherMembers = p->members;
    v.inputs.otherTask = p->grouped->replanning->previous;
  }
}

bool evaluateOwnerSourceProposal(
    Continuation &c, const NativeCreatureProfile &profile,
    model::OwnedCreatureCommands &commands, NativeOwnerSources &s,
    NativeOwnerSourceSearch &v, const NativeStrategicSourceServices *strategic,
    const std::vector<unsigned> &members, bool rootSource, float bias,
    const model::OwnerPreviousTask *old, bool rejectOne, int &budget) {
  auto base = std::move(*c.native.ownerPlanner);
  v.scratch.members = members;
  v.scratch.actor = members.front();
  v.scratch.random = s.storage.sources.random;
  *c.native.ownerPlanner = std::move(v.scratch);
  NativeStrategicEvaluatorServices stratEval;
  if (strategic) {
    stratEval.evaluateCandidates = strategic->evaluateCandidates;
    stratEval.blocksHostileKind6 = strategic->blocksHostileKind6;
    stratEval.bestCandidate = &v.bestStrategic;
  }
  const auto *current = findSourcePlanner(s, v.source);
  const bool rootHasPreviousTask =
      v.currentSerial != 0u ||
      (current && current->grouped && current->grouped->replanning &&
       current->grouped->replanning->previous.has_value());
  NativeOwnerProposalEvaluation request{
      &budget, bias, old, rootSource, rejectOne, false,
      strategic ? &stratEval : nullptr, rootHasPreviousTask};
  updateNativeOwnerGroupPlanner(c, profile, commands, &request);
  v.scratch = std::move(*c.native.ownerPlanner);
  *c.native.ownerPlanner = std::move(base);
  s.storage.sources.random = v.scratch.random;
  return request.changed;
}

unsigned applyOwnerSourceTopologyChange(
    Continuation &c, NativeOwnerSources &s, int winner, unsigned destination,
    unsigned other, const model::OwnerSourceDecisionInputs &input, bool mixed,
    const NativeStrategicSourceServices *strategic) {
  auto &storage = s.storage;
  if (winner == 2) {
    const auto change = model::mergeOwnerSources(storage, destination, other);
    if (mixed) {
      auto discard = [&](auto &queue) {
        for (auto leaf : {destination, other})
          if (leaf != change.root)
            queue.erase(std::remove(queue.begin(), queue.end(), leaf),
                        queue.end());
      };
      discard(storage.pending.general);
      discard(storage.pending.wizard);
      discard(storage.pending.other);
      discard(storage.pendingRoots);
    }
    destination = change.root;
    for (auto task : change.retiredTasks)
      retireOwnerSourceTask(s, task, mixed, strategic);
    ++s.merges;
  } else if (winner == 4) {
    const unsigned maxMembers = s.expandedPool ? 125u : 3u;
    const auto retained = model::ownerSourceSplitMembers(input, maxMembers);
    std::vector<unsigned> moved;
    for (auto id : storage.manager.nodes) {
      const auto actor = storage.sources.graph[id].actor;
      if (actor &&
          std::find(input.members.begin(), input.members.end(), *actor) !=
              input.members.end() &&
          std::find(retained.begin(), retained.end(), *actor) == retained.end())
        moved.push_back(id);
    }
    const auto change =
        model::splitOwnerSource(storage, c.world, destination, moved);
    for (auto task : change.retiredTasks)
      retireOwnerSourceTask(s, task, mixed, strategic);
    if (mixed) {
      s.splitReplanRoot = change.root;
      storage.pendingRoots.push_back(change.root);
    }
    ++s.splits;
  } else if (auto task = storage.sources.information[destination].recipient) {
    retireOwnerSourceTask(s, *task, mixed, strategic);
    model::unbindOwnerSourceTask(storage, *task);
  }
  return destination;
}

void commitAutomaticSourceDecision(
    Continuation &c, NativeOwnerSources &s, NativeOwnerSourceSearch &v,
    bool replanDetachedSource, const NativeStrategicSourceServices *strategic) {
  need(s.decisions < std::numeric_limits<unsigned>::max(),
       "source decision overflow");
  ++s.decisions;
  if (s.driver) {
    s.lastDecisions.push_back(v.source);
    s.lastDecisions.push_back(unsigned(v.decision.winner + 1));
  }
  const auto winner = v.decision.winner;
  auto *current = findSourcePlanner(s, v.source);
  const auto value = v.scratch.selection.value - v.decision.winningBias;
  const auto policy = v.scratch.grouped->replanning->policy;
  const auto &previous = current->grouped->replanning->previous;
  // Selection carries biased scores; original commit compares the unbiased
  // winner against the task currently on this source.
  std::optional<model::OwnerPreviousTask> injectedPrev;
  if (!previous && strategic && strategic->injectedOrderTask)
    injectedPrev = strategic->injectedOrderTask(v.source);
  const model::OwnerPreviousTask *effectivePrev =
      previous ? &*previous : (injectedPrev ? &*injectedPrev : nullptr);
  const auto selected = v.scratch.grouped->best;
  std::optional<NativeStrategicCandidate> winningStrategic = v.bestStrategic;
  // Deterministic recovery if a CMD1 snapshot restored mid-search after Evaluator 2
  // won without persisting the transient NativeStrategicCandidate payload.
  // Run BEFORE emergencyOverride so cold-resumed mid-search commits match live RAM.
  if (winner >= 0 && !selected && !winningStrategic && strategic &&
      strategic->evaluateCandidates &&
      v.scratch.selection.selected == int(MixedCure)) {
    auto members = v.inputs.members;
    if (winner == 2)
      members.insert(members.end(), v.inputs.otherMembers.begin(),
                     v.inputs.otherMembers.end());
    else if (winner == 4)
      members = model::ownerSourceSplitMembers(
          v.inputs, s.expandedPool ? 125u : 3u);
    const auto savedRandom = s.storage.sources.random;
    const auto cands =
        strategic->evaluateCandidates(v.scratch.owner, members, true);
    s.storage.sources.random = savedRandom;
    for (const auto &cand : cands) {
      if (!winningStrategic ||
          (cand.emergency && !winningStrategic->emergency) ||
          (cand.emergency == winningStrategic->emergency &&
           cand.score > winningStrategic->score)) {
        winningStrategic = cand;
      }
    }
  }
  const bool emergencyOverride =
      winningStrategic && winningStrategic->emergency;
  const bool strategicSplitCommit =
      winner == 4 && strategic && strategic->prefersSplit && value > -1.0f &&
      strategic->prefersSplit(v.source, current->owner, current->members);
  if (winner < 0 ||
      (!emergencyOverride && !strategicSplitCommit &&
       !model::replaceOwnerSourceTask(value, effectivePrev, int(c.native.tick),
                                      policy))) {
    s.search.reset();
    return;
  }
  const int duration =
      selected ? v.scratch.grouped->replanning->bestDuration
               : (winningStrategic ? std::max(1, winningStrategic->duration)
                                   : model::ownerFallbackDuration());
  const auto decision = v.decision;
  const auto input = v.inputs;
  unsigned destination = v.source;
  const auto other = v.other;
  s.search.reset();
  if (replanDetachedSource)
    s.splitReplanRoot.reset();
  const bool mixed = c.native.wizards.has_value();
  destination = applyOwnerSourceTopologyChange(
      c, s, winner, destination, other, input, mixed, strategic);
  synchronizeOwnerSources(c);
  auto *target = findSourcePlanner(s, destination);
  need(target, "automatic source destination missing");
  if (!selected && !winningStrategic && !s.driver)
    return; // Legacy taskless fallback policy.
  auto &g = *target->grouped;
  g.fallbackActive = !selected;
  if (!selected && !winningStrategic)
    ++s.fallbacks;
  g.perMember = true;
  g.active = selected;
  if (selected)
    target->active = model::OwnerHostileTask{
        model::ownerGroupKeys(selected->groups, selected->root).front(),
        selected->groups.nodes[selected->root].position};
  else
    target->active.reset();
  need(s.nextSerial < std::numeric_limits<unsigned>::max() && duration >= 0 &&
           unsigned(duration) <=
               unsigned(std::numeric_limits<int>::max()) - c.native.tick,
       "automatic task lifetime/serial overflow");
  target->activeSerial = s.nextSerial++;
  target->nextSerial = s.nextSerial;
  model::OwnerPreviousTask task;
  task.started = int(c.native.tick);
  task.expires = task.started + duration;
  task.value = std::clamp(value, -1.0f, 1.0f);
  task.weighted = decision.winner >= 0 && input.weighted;
  task.baseline = policy.ownerAvailable
                      ? float(static_cast<long double>(policy.ownerNumerator) /
                              (policy.ownerDenominator + 1))
                      : 0;
  g.replanning->previous = task;
  *g.scheduler = {};
  const unsigned handle =
      unsigned(std::find_if(s.planners.begin(), s.planners.end(),
                            [&](const auto &row) {
                              return row.planner && row.source == destination;
                            }) -
               s.planners.begin());
  model::bindOwnerSourceTask(s.storage, destination, handle);
  if (winningStrategic && strategic && strategic->installTask) {
    strategic->installTask(destination, target->owner, target->members,
                           target->activeSerial, *winningStrategic);
  }
}

void automatic(Continuation &c, const NativeCreatureProfile &profile,
               model::OwnedCreatureCommands &commands, unsigned root,
               int *externalBudget = nullptr,
               const NativeStrategicSourceServices *strategic = nullptr) {
  auto &s = *c.native.ownerSources;
  validateOrResetOwnerSourceSearch(c, s);
  if (!s.search && !initializeOwnerSourceSearch(c, profile, s, root, strategic))
    return;

  auto &v = *s.search;
  if (v.hasOther)
    v.inputs.otherTask =
        findSourcePlanner(s, v.other)->grouped->replanning->previous;
  // Explicit native planning allocation, independent of execution.
  int localBudget = int(s.planningAllocation);
  int &budget = externalBudget ? *externalBudget : localBudget;
  model::OwnerSourceDecisionServices lower;
  const bool replanDetachedSource = s.splitReplanRoot == v.source;
  if (s.driver && !replanDetachedSource)
    lower.chooseOther = [&](model::RandomState &random) {
      chooseOwnerMergePartner(c, s, v, strategic, random);
    };
  lower.select = [&](const auto &members, bool rootSource, float bias,
                     const auto *old, bool rejectOne, int &b) {
    return evaluateOwnerSourceProposal(c, profile, commands, s, v, strategic,
                                       members, rootSource, bias, old,
                                       rejectOne, b);
  };
  const unsigned maxMembers = s.expandedPool ? 125u : 3u;
  const bool continueToSplitAfterMerge =
      s.expandedPool && !replanDetachedSource && !v.inputs.splitFirst &&
      v.inputs.members.size() >= 2u && s.splitReplanRoot != v.source &&
      (!c.native.wizards || c.native.mixedSourceSplits) &&
      s.storage.pending.wizard.size() < 3 && s.storage.pending.other.size() < 3;
  const bool done = model::advanceOwnerSourceDecision(
      v.decision, v.scratch.selection, v.inputs, budget,
      s.storage.sources.random, lower, maxMembers, continueToSplitAfterMerge);
  if (!done) {
    v.scratch.random = s.storage.sources.random;
    return;
  }
  commitAutomaticSourceDecision(c, s, v, replanDetachedSource, strategic);
}

} // namespace

void validateNativeOwnerSources(const Continuation &c, bool advancing) {
  if (!c.native.ownerSources)
    return;
  const auto &s = *c.native.ownerSources;
  need(c.native.ownerPlanner && c.native.ownerPlanner->grouped &&
           !c.native.ownerPlanner->active &&
           c.native.ownerPlanner->members.empty() &&
           c.native.ownerPlanner->selection.reset && s.nextSerial &&
           s.planners.size() <= 4096 && s.storage.sources.graph.size() <= 4096 &&
           s.storage.sources.recipientRoot.size() <= 4096,
       "native source planner template");
  model::validateOwnerSourceStorage(s.storage, c.world.creatures.size());
  need(!s.storage.manager.kind && s.storage.sources.mode == 3,
       "native ordinary source family");
  const auto &random = s.storage.sources.random;
  need(random.left < 250 && random.right < 250 &&
           (random.right + 250 - random.left) % 250 == 103,
       "native source shared random state");
  for (auto id : s.storage.manager.nodes) {
    if (auto actor = s.storage.sources.graph[id].actor)
      need(s.driver || c.world.creatures.at(*actor).ai.owner ==
                           int(c.native.ownerPlanner->owner),
           "native source foreign actor");
    if (auto task = s.storage.sources.information[id].recipient)
      need(*task < s.planners.size() && s.planners[*task].source == id &&
               (s.planners[*task].planner ||
                (s.defence && s.defence->root == id &&
                 s.defence->recipient == *task)),
           "native source orphan task binding");
  }
  need(s.planningAllocation >= 1 && s.planningAllocation <= 64,
       "native source planning allocation");
  need(s.automatic || s.planningAllocation == 4, "inactive source allocation");
  need(s.splits <= s.decisions && s.merges <= s.decisions - s.splits,
       "automatic source decision counters");
  need(s.automatic || (!s.search && !s.decisions && !s.splits && !s.merges),
       "inactive automatic source continuation");
  if (const auto root = s.splitReplanRoot) {
    const auto &storage = s.storage;
    need(c.native.mixedSourceSplits && s.driver && s.splits &&
             std::find(storage.pendingRoots.begin(), storage.pendingRoots.end(),
                       *root) != storage.pendingRoots.end() &&
             !storage.sources.graph.at(*root).parent &&
             !storage.sources.graph.at(*root).actor &&
             !model::ownerSourceMembers(storage.sources.graph, *root, 3)
                  .empty() &&
             !storage.sources.information.at(*root).recipient,
         "detached source replan identity");
    if (s.search && s.search->source == *root)
      need(s.search->decision.stage == 0 && !s.search->hasOther &&
               !s.search->inputs.splitFirst,
           "detached source must first plan independently");
  }
  if (s.automatic) {
    unsigned count = 0;
    for (const auto &row : s.planners)
      if (row.planner)
        count += row.planner->members.size();
    const unsigned maxAutomatic = s.expandedPool ? 125u : (s.driver ? 8u : 2u);
    need(count <= maxAutomatic, "automatic source member bound");
  }
  if (s.search) {
    const auto &v = *s.search;
    const unsigned maxMerged = s.expandedPool ? 125u : (s.driver ? 8u : 2u);
    const unsigned decisionCap = s.expandedPool ? 125u : 3u;
    model::validateOwnerSourceDecision(v.decision);
    model::validateOwnerSourceDecisionInputs(v.inputs, decisionCap);
    auto expected = v.inputs.members;
    if (v.decision.stage == 2)
      expected.insert(expected.end(), v.inputs.otherMembers.begin(),
                      v.inputs.otherMembers.end());
    else if (v.decision.stage == 4)
      expected = model::ownerSourceSplitMembers(v.inputs, decisionCap);
    need((v.decision.stage == 0 || v.decision.stage == 2 ||
          v.decision.stage == 4) &&
             v.scratch.members == expected &&
             (s.expandedPool || v.scratch.random == random) &&
             v.scratch.selection.weighted == v.inputs.weighted,
         "automatic source proposal continuation");
    need(!v.decision.reset && v.decision.stage < 5 &&
             !v.inputs.members.empty() &&
             v.inputs.members.size() + v.inputs.otherMembers.size() <=
                 maxMerged &&
             v.inputs.speeds.size() == v.inputs.members.size() &&
             v.inputs.members == model::ownerSourceMembers(
                                     s.storage.sources.graph, v.source, 3) &&
             v.hasOther == !v.inputs.otherMembers.empty() &&
             (!v.hasOther || (v.other != v.source &&
                              v.inputs.otherMembers ==
                                  model::ownerSourceMembers(
                                      s.storage.sources.graph, v.other, 3))) &&
             v.scratch.grouped && v.scratch.grouped->perMember &&
             !v.scratch.active && !v.scratch.grouped->active &&
             !v.scratch.grouped->replanning->previous &&
             v.scratch.owner ==
                 unsigned(
                     c.world.creatures.at(v.inputs.members.front()).ai.owner),
         "automatic source search identity");
    if (c.native.wizards) {
      const unsigned maxMixed = s.expandedPool ? maxMerged : 3u;
      // In expandedPool with mixedSourceSplits enabled, continueToSplitAfterMerge
      // legally transitions a !splitFirst search from merge (stage 1/2) into split
      // (stage 3 -> 4), which may yield across a tick boundary mid-stage-4.
      const bool phaseValid =
          s.expandedPool ? (!v.inputs.splitFirst || v.decision.stage == 4)
                         : (v.inputs.splitFirst == (v.decision.stage == 4));
      need(c.native.mixedSourceSplits ||
               (!v.inputs.splitFirst && v.decision.stage != 4),
           "mixed source continuation has no split decisions");
      need(phaseValid && expected.size() <= maxMixed,
           "mixed source search phase or member count");
    }
    model::validateOwnerTaskSelection(
        v.scratch.selection,
        c.native.wizards ? unsigned(MixedEvaluatorCount) : 2u);
    validateNativeOwnerGroupPlanner(c, &v.scratch);
  }
  if (s.driver) {
    model::validateOwnerBrainDriver(*s.driver);
    need(s.automatic &&
             unsigned(s.driver->clock) + (advancing ? 1u : 0u) ==
                 c.native.tick &&
             s.worldAllocation <= 4096,
         "native brain driver identity/allocation");
    std::array<unsigned, 8> population{};
    for (const auto &row : s.planners)
      if (row.planner) {
        const auto &p = *row.planner;
        population.at(p.owner) += p.members.size();
        need(s.expandedPool || !p.selection.weighted,
             "ordinary native driver uses maximum selection");
      }
    const unsigned maxFaction = s.expandedPool ? 125u : 3u;
    for (auto count : population)
      need(count <= maxFaction, "ordinary native faction member bound");
    need(s.expandedPool || !s.search || !s.search->inputs.weighted,
         "ordinary native pending weighted decision");
    need(s.retirements < s.nextSerial && s.fallbacks < s.nextSerial,
         "ordinary native task counters");
    if (s.driver->current)
      need(std::find(s.storage.manager.nodes.begin(),
                     s.storage.manager.nodes.end(),
                     *s.driver->current) != s.storage.manager.nodes.end(),
           "native brain current source");
    if (c.native.wizards)
      for (auto serial : s.driver->execution)
        need(serial && serial < s.nextSerial, "mixed source execution serial");
    need(s.lastDecisions.size() <= 256 && s.lastDecisions.size() % 2 == 0 &&
             s.lastExecutions.size() <= 128,
         "native brain trace bound");
  } else
    need(s.worldAllocation == 64 && !s.retirements && !s.executions &&
             !s.fallbacks && s.lastDecisions.empty() &&
             s.lastExecutions.empty(),
         "inactive brain driver state");
  std::set<unsigned> roots, serials;
  for (unsigned i = 0; i < s.planners.size(); ++i) {
    const auto &row = s.planners[i];
    if (!row.planner)
      continue;
    need(std::find(s.storage.manager.nodes.begin(),
                   s.storage.manager.nodes.end(),
                   row.source) != s.storage.manager.nodes.end() &&
             !s.storage.sources.graph.at(row.source).parent &&
             roots.insert(row.source).second,
         "native source planner root");
    const auto &p = *row.planner;
    need(!p.members.empty() && p.actor == p.members.front() &&
             (s.driver || p.owner == c.native.ownerPlanner->owner) &&
             p.activeSerial < s.nextSerial && p.grouped &&
             p.grouped->scheduler && p.grouped->replanning &&
             p.grouped->replanning->eventInputs,
         "native source planner identity");
    need(p.members ==
             model::ownerSourceMembers(s.storage.sources.graph, row.source, 3),
         "native source member traversal differs");
    if (p.activeSerial)
      need(serials.insert(p.activeSerial).second,
           "duplicate native source task serial");
    for (auto actor : p.members) {
      need(!c.native.wizards ||
               (isOrdinaryCombatType(c.world.creatures.at(actor).ai.type) &&
                c.world.creatures.at(actor).ai.owner == int(p.owner)),
           "mixed ordinary task membership");
      const auto &roots = c.actions.segments.at(actor).contributionRoots;
      need(!roots[0] && !roots[1],
           "native source member has duplicate contribution roots");
    }
    const auto recipient = s.storage.sources.information[row.source].recipient;
    need((bool(p.active) || p.grouped->fallbackActive) ==
                 recipient.has_value() &&
             (!recipient || *recipient == i),
         "native source task ownership");
  }
  if (c.native.wizards) {
    for (const auto &actor : c.world.creatures) {
      const auto &a = actor.ai;
      const bool wizard = isWizardControllerActor(c, a.slot);
      const auto leaf = s.storage.sources.roots.at(a.slot)[0];
      const bool admitted =
          mixedOwnerBrainAdmitted(c, s, a.slot, /*ignoreFlag704=*/leaf.has_value());
      need(leaf.has_value() == admitted, "mixed World source roster");
      if (wizard && leaf) {
        const auto parent = s.storage.sources.graph.at(*leaf).parent;
        need((!parent || (s.defence && s.defence->root == *parent &&
                          s.defence->wizard == a.slot)) &&
                 !s.storage.sources.information.at(*leaf).recipient,
             "wizard source belongs to the wizard task bank");
      }
    }
    need(c.native.mixedSourceSplits || !s.splits,
         "mixed source continuation has no split history");
  }
  validateNativeOwnerDefence(c);
  if (s.defence && s.defence->active)
    need(serials.insert(s.defence->active->serial).second,
         "duplicate defence task serial");
  const auto wizardInstalls =
      c.native.wizards ? c.native.wizards->nextSerial - 1 : 0;
  if (s.driver)
    need(std::uint64_t(s.retirements) + serials.size() + wizardInstalls ==
             std::uint64_t(s.nextSerial) - 1,
         "native task lifecycle conservation");
}

void updateNativeOwnerSources(Continuation &c,
                              const NativeCreatureProfile &profile,
                              model::OwnedCreatureCommands &commands,
                              const NativeOwnerTaskVerifier &verifier) {
  auto &s = *c.native.ownerSources;
  auto &storage = s.storage;
  for (auto id : storage.manager.nodes)
    if (auto actor = storage.sources.graph[id].actor) {
      const auto &a = c.world.creatures.at(*actor).ai;
      storage.sources.graph[id].activity = a.active && a.health ? 3 : 0;
    }
  synchronizeOwnerSources(c);
  if (s.driver) {
    updateNativeOwnerBrain(c, profile, commands, verifier);
    return;
  }
  // Preserve pending source classifications in checkpoints. The native host
  // folds ordinary queue notifications into root work, then visits one root
  // per frame. Original specialized421f70 and World allocation are separate.
  auto enqueue = [&](unsigned source) {
    auto root = std::optional<unsigned>(source);
    while (root && storage.sources.graph[*root].parent)
      root = storage.sources.graph[*root].parent;
    if (root &&
        std::find(storage.pendingRoots.begin(), storage.pendingRoots.end(),
                  *root) == storage.pendingRoots.end())
      storage.pendingRoots.push_back(*root);
  };
  for (auto *q : {&storage.pending.general, &storage.pending.other})
    while (!q->empty()) {
      enqueue(q->back());
      q->pop_back();
    }
  if (storage.pendingRoots.empty())
    for (const auto &row : s.planners)
      if (row.planner)
        enqueue(row.source);
  // Active tasks on empty sources retain their original expiry/progress state;
  // they are retired by the host when no member can execute or plan.
  for (unsigned i = 0; i < s.planners.size(); ++i) {
    auto &row = s.planners[i];
    if (row.planner &&
        model::ownerSourceMembers(storage.sources.graph, row.source, 3)
            .empty()) {
      if (storage.sources.information[row.source].recipient)
        model::unbindOwnerSourceTask(storage, i);
      row.planner.reset();
    }
  }
  const auto removed = model::pruneOwnerSources(storage, c.world);
  (void)removed;
  compactOwnerSourceStorage(c);
  while (!storage.pendingRoots.empty()) {
    const unsigned root = storage.pendingRoots.front();
    storage.pendingRoots.erase(storage.pendingRoots.begin());
    auto at = std::find_if(
        s.planners.begin(), s.planners.end(),
        [&](const auto &row) { return row.planner && row.source == root; });
    if (at == s.planners.end())
      continue;
    const unsigned task = unsigned(at - s.planners.begin());
    auto base = std::move(*c.native.ownerPlanner);
    *c.native.ownerPlanner = std::move(*at->planner);
    auto &p = *c.native.ownerPlanner;
    p.random = storage.sources.random;
    p.nextSerial = s.nextSerial;
    updateNativeOwnerGroupPlanner(c, profile, commands, nullptr, s.automatic);
    storage.sources.random = p.random;
    s.nextSerial = p.nextSerial;
    *at->planner = std::move(p);
    *c.native.ownerPlanner = std::move(base);
    const auto old = storage.sources.information[root].recipient;
    if (at->planner->active && !old)
      model::bindOwnerSourceTask(storage, root, task);
    else if (!at->planner->active && old)
      model::unbindOwnerSourceTask(storage, task);
    if (s.automatic)
      automatic(c, profile, commands, root);
    break;
  }
}

namespace {

std::uint32_t wizardPhaseSlotFor(const Continuation &c, unsigned actor) {
  if (actor < c.native.pe32PhaseSlots.size() &&
      c.native.pe32PhaseSlots[actor] != UINT32_MAX) {
    return c.native.pe32PhaseSlots[actor];
  }
  return actor;
}

void enqueueLateDeployedWizardRoots(Continuation &c, bool pe32RoundRobinWizards) {
  auto &s = *c.native.ownerSources;
  auto &storage = s.storage;
  // Exact Chaos.exe Brain 1 (WizardSpellBrain) readiness: when EVT deploys a
  // rival AI wizard on tick 1 after pendingRoots was already seeded with
  // wandering/ordinary roots, enqueue the new wizard root at pendingRoots.back()
  // in ascending pe32PhaseSlot order (lowest slot at .back() = popped first).
  if (!pe32RoundRobinWizards || storage.pendingRoots.empty())
    return;
  bool addedWizardRoot = false;
  for (const auto &ctrl : c.native.wizards->controllers) {
    if (ctrl.actor >= c.world.creatures.size())
      continue;
    const auto &a = c.world.creatures[ctrl.actor];
    if (!a.ai.active || a.ai.health == 0 || a.ai.owner < 0 || a.ai.owner >= 8 ||
        c.world.human.at(unsigned(a.ai.owner)))
      continue;
    if (const auto node = storage.sources.roots.at(ctrl.actor)[0];
        node && !storage.sources.graph[*node].parent) {
      if (s.driver->current && *s.driver->current == *node)
        continue;
      auto &pr = storage.pendingRoots;
      if (std::find(pr.begin(), pr.end(), *node) == pr.end()) {
        pr.push_back(*node);
        addedWizardRoot = true;
      }
    }
  }
  if (!addedWizardRoot)
    return;
  if (s.driver->phase && s.driver->current &&
      !wizardSourceActor(c, *s.driver->current).has_value()) {
    const unsigned prevCur = *s.driver->current;
    auto &pr = storage.pendingRoots;
    if (std::find(pr.begin(), pr.end(), prevCur) == pr.end())
      pr.insert(pr.begin(), prevCur);
    s.driver->phase = 0;
    s.driver->current.reset();
  }
  auto &pr = storage.pendingRoots;
  auto split = pr.end();
  while (split != pr.begin() && wizardSourceActor(c, *(split - 1)).has_value())
    --split;
  std::sort(split, pr.end(), [&](unsigned lhs, unsigned rhs) {
    const unsigned la = wizardSourceActor(c, lhs).value_or(UINT32_MAX);
    const unsigned ra = wizardSourceActor(c, rhs).value_or(UINT32_MAX);
    const std::uint32_t lp = wizardPhaseSlotFor(c, la);
    const std::uint32_t rp = wizardPhaseSlotFor(c, ra);
    return (lp != rp) ? (lp > rp) : (la > ra);
  });
}

void visitOwnerGroupPlanner(Continuation &c, const NativeCreatureProfile &profile,
                            model::OwnedCreatureCommands &commands, unsigned plannerIdx,
                            NativeOwnerTaskVisit &request) {
  auto &s = *c.native.ownerSources;
  auto &storage = s.storage;
  auto &row = s.planners.at(plannerIdx);
  auto base = std::move(*c.native.ownerPlanner);
  *c.native.ownerPlanner = std::move(*row.planner);
  auto &p = *c.native.ownerPlanner;
  p.random = storage.sources.random;
  p.nextSerial = s.nextSerial;
  updateNativeOwnerGroupPlanner(c, profile, commands, nullptr, true, &request);
  storage.sources.random = p.random;
  s.nextSerial = p.nextSerial;
  *row.planner = std::move(p);
  *c.native.ownerPlanner = std::move(base);
}

std::vector<unsigned> collectOwnerBrainRoots(const Continuation &c,
                                             const NativeWizardSourceServices *wizard,
                                             bool pe32RoundRobinWizards) {
  const auto &storage = c.native.ownerSources->storage;
  if (!wizard)
    return storage.manager.nodes;
  std::vector<unsigned> roots;
  for (auto node : storage.manager.nodes)
    if (!storage.sources.graph[node].parent && !wizardSourceActor(c, node))
      roots.push_back(node);
  const auto &controllers = c.native.wizards->controllers;
  if (pe32RoundRobinWizards) {
    struct WizRoot {
      std::uint32_t phase;
      unsigned actor;
      unsigned node;
    };
    std::vector<WizRoot> wizRoots;
    wizRoots.reserve(controllers.size());
    for (const auto &ctrl : controllers) {
      if (const auto node = storage.sources.roots.at(ctrl.actor)[0];
          node && !storage.sources.graph[*node].parent) {
        wizRoots.push_back({wizardPhaseSlotFor(c, ctrl.actor), ctrl.actor, *node});
      }
    }
    // Sort descending so lowest pe32PhaseSlot (sp 24) sits at .back() and pops first.
    std::sort(wizRoots.begin(), wizRoots.end(),
              [](const WizRoot &a, const WizRoot &b) {
                return (a.phase != b.phase) ? (a.phase > b.phase)
                                            : (a.actor > b.actor);
              });
    for (const auto &wr : wizRoots)
      roots.push_back(wr.node);
  } else {
    for (auto at = controllers.rbegin(); at != controllers.rend(); ++at)
      if (const auto node = storage.sources.roots.at(at->actor)[0];
          node && !storage.sources.graph[*node].parent)
        roots.push_back(*node);
  }
  return roots;
}

void runOwnerBrainCleanup(Continuation &c, const NativeCreatureProfile &profile,
                          model::OwnedCreatureCommands &commands,
                          const NativeWizardSourceServices *wizard,
                          const NativeStrategicSourceServices *strategic,
                          bool pe32RoundRobinWizards) {
  auto &s = *c.native.ownerSources;
  auto &storage = s.storage;
  if (wizard)
    wizard->cleanup();
  if (strategic && strategic->cleanup) {
    std::vector<unsigned> completedSerials;
    std::vector<unsigned> urgentRoots;
    strategic->cleanup(completedSerials, urgentRoots);
    for (unsigned serial : completedSerials) {
      for (auto &row : s.planners) {
        if (row.planner && row.planner->activeSerial == serial &&
            row.planner->grouped && row.planner->grouped->scheduler) {
          row.planner->grouped->scheduler->executionComplete = true;
          break;
        }
      }
    }
    // If pendingRoots is empty at cleanup time, seed the full root sweep BEFORE
    // hoisting urgent ordinary roots; otherwise inserting an urgent root into an
    // empty queue prevents advanceOwnerBrainDriver from calling lower.sources(),
    // permanently starving all wizard brain1 roots and non-urgent squads!
    if (!urgentRoots.empty() && storage.pendingRoots.empty())
      storage.pendingRoots = collectOwnerBrainRoots(c, wizard, pe32RoundRobinWizards);
    for (unsigned root : urgentRoots) {
      if (std::find(storage.manager.nodes.begin(), storage.manager.nodes.end(),
                    root) != storage.manager.nodes.end() &&
          !storage.sources.graph.at(root).parent) {
        auto &pr = storage.pendingRoots;
        pr.erase(std::remove(pr.begin(), pr.end(), root), pr.end());
        // Keep wizard roots at the back (highest pop priority) so urgent
        // ordinary squads never starve wizard brain1 spell planning.
        auto insertPos = pr.end();
        while (insertPos != pr.begin() &&
               wizardSourceActor(c, *(insertPos - 1)).has_value())
          --insertPos;
        pr.insert(insertPos, root);
      }
    }
  }
  for (unsigned i = 0; i < s.planners.size(); ++i)
    if (s.planners[i].planner) {
      const auto serial = s.planners[i].planner->activeSerial;
      NativeOwnerTaskVisit request;
      request.cleanup = true;
      visitOwnerGroupPlanner(c, profile, commands, i, request);
      if (serial && !s.planners[i].planner->activeSerial) {
        if (strategic && strategic->retireTask)
          strategic->retireTask(serial);
        ++s.retirements;
        model::unbindOwnerSourceTask(storage, i);
        auto &q = s.driver->execution;
        q.erase(std::remove(q.begin(), q.end(), serial), q.end());
        model::registerSourceRoot(c.world, storage.sources, storage.pending,
                                  s.planners[i].source);
      }
    }
}

void planOwnerBrainRoot(Continuation &c, const NativeCreatureProfile &profile,
                        model::OwnedCreatureCommands &commands,
                        const NativeWizardSourceServices *wizard,
                        const NativeStrategicSourceServices *strategic,
                        bool pe32RoundRobinWizards, bool &aiWizardPlannedThisTick,
                        unsigned root, bool specialized, int &budget) {
  auto &s = *c.native.ownerSources;
  auto &storage = s.storage;
  if (s.defence && root == s.defence->root) {
    if (specialized)
      planNativeOwnerDefence(c, profile, commands, budget);
    return;
  }
  if (wizard) {
    if (const auto actor = wizardSourceActor(c, root)) {
      if (pe32RoundRobinWizards) {
        const auto &a = c.world.creatures.at(*actor);
        const auto it = std::find_if(
            c.native.wizards->controllers.begin(),
            c.native.wizards->controllers.end(),
            [&](const auto &ctrl) { return ctrl.actor == *actor; });
        const bool readyAiWizard =
            it != c.native.wizards->controllers.end() &&
            !it->active && c.native.wizards->tick >= it->nextThink &&
            a.ai.active && a.ai.health > 0 &&
            a.ai.owner >= 0 && a.ai.owner < 8 &&
            !c.world.human.at(unsigned(a.ai.owner));
        const int beforeBudget = budget;
        wizard->plan(*actor, budget);
        if (readyAiWizard && budget < beforeBudget)
          aiWizardPlannedThisTick = true;
        return;
      }
      wizard->plan(*actor, budget);
      return;
    }
  }
  auto row =
      std::find_if(s.planners.begin(), s.planners.end(), [&](const auto &r) {
        return r.planner && r.source == root;
      });
  if (row == s.planners.end())
    return; // empty/nested ordinary projections
  if (specialized) {
    // Whole421f70 ordinary nonwizard no-candidate branch: kind5 requires
    // a direct unparented leaf with absent controller or flag704. Neither
    // condition is present in non-expandedPool ordinary skirmishes.
    if (!s.expandedPool) {
      if (auto actor = storage.sources.graph.at(root).actor) {
        const auto &a = c.world.creatures.at(*actor);
        need(!model::creatureControllerAbsent(a.ai.owner,
                                              storage.sources.controllers) &&
                 !a.ai.flag704,
             "ordinary registration requires unsupported kind5 candidate");
      }
    }
    return;
  }
  automatic(c, profile, commands, root, &budget, strategic);
}

std::vector<unsigned> collectOwnerBrainTasks(const Continuation &c,
                                             const NativeWizardSourceServices *wizard) {
  const auto &s = *c.native.ownerSources;
  auto out = wizard ? wizard->tasks() : std::vector<unsigned>{};
  if (s.defence && s.defence->active)
    out.push_back(s.defence->active->serial);
  for (const auto &row : s.planners)
    if (row.planner && row.planner->activeSerial)
      out.push_back(row.planner->activeSerial);
  std::sort(out.begin(), out.end());
  return out;
}

void executeOwnerBrainSerial(Continuation &c, const NativeCreatureProfile &profile,
                             model::OwnedCreatureCommands &commands,
                             const NativeOwnerTaskVerifier &verifier,
                             const NativeWizardSourceServices *wizard,
                             const NativeStrategicSourceServices *strategic,
                             unsigned serial, int &budget) {
  auto &s = *c.native.ownerSources;
  if (s.defence && s.defence->active && s.defence->active->serial == serial) {
    if (executeNativeOwnerDefence(c, commands, budget)) {
      need(s.executions < std::numeric_limits<unsigned>::max(),
           "native execution counter overflow");
      ++s.executions;
      s.lastExecutions.push_back(serial);
    }
    return;
  }
  auto row =
      std::find_if(s.planners.begin(), s.planners.end(), [&](const auto &r) {
        return r.planner && r.planner->activeSerial == serial;
      });
  if (row == s.planners.end()) {
    if (wizard)
      wizard->execute(serial, budget);
    return;
  }
  auto &p = *row->planner;
  auto &g = *p.grouped;
  if (g.scheduler->executionComplete ||
      int(c.native.tick) >= g.replanning->previous->expires)
    return;
  if (g.fallbackActive && strategic && strategic->hasTask &&
      strategic->hasTask(serial)) {
    const bool continuing = strategic->executeTask
                                ? strategic->executeTask(serial, budget)
                                : false;
    g.scheduler->executionComplete = !continuing;
    need(s.executions < std::numeric_limits<unsigned>::max(),
         "native execution counter overflow");
    ++s.executions;
    s.lastExecutions.push_back(serial);
    return;
  }
  NativeOwnerTaskVisit request;
  request.execute = true;
  request.budget = &budget;
  request.verifier = &verifier;
  visitOwnerGroupPlanner(c, profile, commands, unsigned(row - s.planners.begin()), request);
  row->planner->grouped->scheduler->executionComplete = !request.continuing;
  need(s.executions < std::numeric_limits<unsigned>::max(),
       "native execution counter overflow");
  ++s.executions;
  s.lastExecutions.push_back(serial);
}

int computeOwnerBrainAllocation(const Continuation &c,
                                const NativeWizardSourceServices *wizard,
                                const NativeStrategicSourceServices *strategic) {
  const auto &s = *c.native.ownerSources;
  int allocation =
      wizard && !(s.defence && (s.defence->guarding() || s.defence->interaction))
          ? 4 + 2 * int(c.native.wizards->planningAllocation *
                        c.native.wizards->controllers.size())
          : model::ownerWorldBrainAllocation(int(s.worldAllocation));
  if (strategic && s.expandedPool) {
    int activeRoots = 0;
    for (const auto &row : s.planners)
      if (row.planner && !row.planner->members.empty())
        ++activeRoots;
    allocation = std::min(64, std::max(allocation, 16 + 4 * activeRoots));
  }
  return allocation;
}

} // namespace

void updateNativeOwnerBrain(Continuation &c,
                            const NativeCreatureProfile &profile,
                            model::OwnedCreatureCommands &commands,
                            const NativeOwnerTaskVerifier &verifier,
                            const NativeWizardSourceServices *wizard) {
  auto &s = *c.native.ownerSources;
  auto &storage = s.storage;
  const NativeStrategicSourceServices *strategic =
      (wizard && wizard->strategic) ? &*wizard->strategic : nullptr;
  s.lastDecisions.clear();
  s.lastExecutions.clear();
  maintainOwnerBrainSources(c, strategic);
  const bool pe32RoundRobinWizards =
      wizard && c.native.wizards && c.native.wizards->economy.originalRules &&
      c.native.wizards->controllers.size() > 1u;
  enqueueLateDeployedWizardRoots(c, pe32RoundRobinWizards);

  bool aiWizardPlannedThisTick = false;
  model::OwnerBrainDriverServices lower;
  lower.sources = [&] {
    return collectOwnerBrainRoots(c, wizard, pe32RoundRobinWizards);
  };
  lower.cleanup = [&] {
    runOwnerBrainCleanup(c, profile, commands, wizard, strategic, pe32RoundRobinWizards);
  };
  // Owned snapshots are retained inside each evaluator. This service has no
  // pointer-backed world to swap; mutable-world cache epochs remain explicit.
  lower.snapshot = [](bool) {};
  lower.hasTask = [&](unsigned root) {
    return storage.sources.information.at(root).recipient.has_value();
  };
  lower.plan = [&](unsigned root, bool specialized, int &budget) {
    planOwnerBrainRoot(c, profile, commands, wizard, strategic, pe32RoundRobinWizards,
                       aiWizardPlannedThisTick, root, specialized, budget);
  };
  lower.tasks = [&] { return collectOwnerBrainTasks(c, wizard); };
  lower.execute = [&](unsigned serial, int &budget) {
    executeOwnerBrainSerial(c, profile, commands, verifier, wizard, strategic, serial, budget);
  };
  const int allocation = computeOwnerBrainAllocation(c, wizard, strategic);
  (void)model::advanceOwnerBrainDriver(*s.driver, storage, allocation, lower);
  if (pe32RoundRobinWizards && !aiWizardPlannedThisTick && wizard) {
    // Exact Chaos.exe 0x0046b5e3: Brain 1 (AI wizards) has its own independent
    // AI_timelimit/2 budget (0x644550), separate from Brain 0 (0x690600), so
    // Brain 0 working through ordinary creature roots in pendingRoots (whether
    // retaining s.driver->current or popping one creature root per tick) must
    // never starve ready AI wizards.
    std::vector<unsigned> readyWizards;
    for (const auto &ctrl : c.native.wizards->controllers) {
      const auto &a = c.world.creatures.at(ctrl.actor);
      if (!ctrl.active && c.native.wizards->tick >= ctrl.nextThink &&
          a.ai.active && a.ai.health > 0 && a.ai.owner >= 0 &&
          a.ai.owner < 8 && !c.world.human.at(unsigned(a.ai.owner))) {
        readyWizards.push_back(ctrl.actor);
      }
    }
    auto wizardCursor = [&](unsigned actor) -> unsigned {
      for (const auto &ctrl : c.native.wizards->controllers)
        if (ctrl.actor == actor)
          return ctrl.cursor;
      return 0u;
    };
    std::sort(readyWizards.begin(), readyWizards.end(),
              [&](unsigned lhs, unsigned rhs) {
                const bool lr = wizardCursor(lhs) > 0u;
                const bool rr = wizardCursor(rhs) > 0u;
                if (lr != rr)
                  return lr;
                const std::uint32_t lp = wizardPhaseSlotFor(c, lhs);
                const std::uint32_t rp = wizardPhaseSlotFor(c, rhs);
                return (lp != rp) ? (lp < rp) : (lhs < rhs);
              });
    int wizBudget = std::max(4, allocation);
    for (unsigned actor : readyWizards) {
      if (wizBudget <= 0)
        break;
      wizard->plan(actor, wizBudget);
    }
  }
  if (s.search)
    s.search->scratch.random = s.storage.sources.random;
}

void enableAutomaticOwnerSources(Continuation &c) {
  validate(c);
  need(c.native.ownerSources && !c.native.ownerSources->automatic,
       "automatic source activation requires existing sources");
  auto staged = c;
  auto &s = *staged.native.ownerSources;
  unsigned members = 0;
  for (auto &row : s.planners)
    if (row.planner) {
      members += row.planner->members.size();
      row.planner->grouped->perMember = true;
    }
  need(members == 2, "automatic source scope requires two friendlies");
  s.automatic = true;
  validate(staged);
  c = std::move(staged);
}

void splitNativeOwnerSource(Continuation &c, unsigned root,
                            const std::vector<unsigned> &leaves) {
  need(c.native.ownerSources.has_value(),
       "native source split without sources");
  validate(c);
  auto staged = c;
  auto &s = *staged.native.ownerSources;
  s.search.reset();
  const auto change =
      model::splitOwnerSource(s.storage, staged.world, root, leaves);
  for (auto task : change.retiredTasks)
    retireOwnerSourceTask(s, task);
  synchronizeOwnerSources(staged);
  validate(staged);
  c = std::move(staged);
}

void mergeNativeOwnerSources(Continuation &c, unsigned left, unsigned right) {
  need(c.native.ownerSources.has_value(),
       "native source merge without sources");
  validate(c);
  auto staged = c;
  auto &s = *staged.native.ownerSources;
  s.search.reset();
  const auto change = model::mergeOwnerSources(s.storage, left, right);
  for (auto task : change.retiredTasks)
    retireOwnerSourceTask(s, task);
  synchronizeOwnerSources(staged);
  validate(staged);
  c = std::move(staged);
}

} // namespace mnm::command_session
