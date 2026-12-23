#include "native_owner_sources.hpp"
#include "native_owner_retreat.hpp"
#include "../../reconstruction/creature-ai/owner_fallback_task.hpp"
#include "native_owner_task_inputs.hpp"
#include <algorithm>
#include <limits>
#include <set>
#include <stdexcept>
namespace mnm::command_session {
namespace {
void need(bool b, const char *why) {
  if (!b)
    throw std::invalid_argument(why);
}
void retire(NativeOwnerSources &s, unsigned task, bool discardQueued = false,
            const NativeStrategicSourceServices *strategic = nullptr) {
  auto &row = s.planners.at(task);
  if (row.planner) {
    auto &p = *row.planner;
    if (p.activeSerial && strategic && strategic->retireTask)
      strategic->retireTask(p.activeSerial);
    if (s.driver && p.activeSerial)
      ++s.retirements;
    if (discardQueued && p.activeSerial) {
      auto &queue = s.driver->execution;
      queue.erase(std::remove(queue.begin(), queue.end(), p.activeSerial), queue.end());
    }
    p.active.reset();
    p.activeSerial = 0;
    auto &g = *p.grouped;
    g.active.reset();
    g.fallbackActive = false;
    g.replanning->previous.reset();
    *g.scheduler = {};
  }
}
std::optional<unsigned> wizardSourceActor(const Continuation &c, unsigned root) {
  if (!c.native.wizards)
    return {};
  const auto actor = c.native.ownerSources->storage.sources.graph.at(root).actor;
  if (actor &&
      std::any_of(c.native.wizards->controllers.begin(), c.native.wizards->controllers.end(),
                  [&](const auto &v) { return v.actor == *actor; }))
    return actor;
  return {};
}
void maintainOwnerBrainSources(
    Continuation &,
    const NativeStrategicSourceServices *strategic = nullptr);
void restartGroupPlanning(NativeOwnerPlanner &p) {
  auto &group = *p.grouped;
  p.selection = {};
  p.candidate = {};
  p.candidateReady = false;
  p.features.clear();
  group.candidate.reset();
  group.best.reset();
  group.groups = {};
  group.observations.clear();
  group.cursor = 0;
  group.probe = {};
  group.from = group.to = -1;
  group.replanning->prepared = false;
  group.replanning->eligible = false;
  group.scheduler->planningPending = false;
}
void synchronize(Continuation &c) {
  auto &s = *c.native.ownerSources;
  auto &storage = s.storage;
  const auto &base = *c.native.ownerPlanner;
  for (auto &row : s.planners)
    if (row.planner &&
        (std::find(storage.manager.nodes.begin(), storage.manager.nodes.end(),
                   row.source) == storage.manager.nodes.end() ||
         storage.sources.graph.at(row.source).parent)) {
      const unsigned id = unsigned(&row - s.planners.data());
      if (storage.sources.information[row.source].recipient == id)
        model::unbindOwnerSourceTask(storage, id);
      row.planner.reset();
    }
  for (auto root : storage.manager.nodes) {
    if (storage.sources.graph[root].parent || wizardSourceActor(c, root) ||
        (s.defence && s.defence->root == root))
      continue;
    auto members = model::ownerSourceMembers(storage.sources.graph, root, 3);
    if (members.empty())
      continue;
    auto at = std::find_if(
        s.planners.begin(), s.planners.end(),
        [&](const auto &row) { return row.planner && row.source == root; });
    if (at == s.planners.end()) {
      need(s.planners.size() < 4096, "native source planner capacity");
      s.planners.push_back({root, base});
      at = s.planners.end() - 1;
      at->planner->members = members;
      at->planner->actor = members.front();
      at->planner->owner =
          unsigned(c.world.creatures.at(members.front()).ai.owner);
      if (s.driver)
        at->planner->grouped->perMember = true;
    } else if (at->planner->members != members ||
               at->planner->owner !=
                   unsigned(c.world.creatures.at(members.front()).ai.owner)) {
      // Native origin/member-epoch restart. Keep installed task accounting;
      // discard only an incomplete candidate made from a different source.
      auto &p = *at->planner;
      p.members = members;
      p.actor = members.front();
      p.owner = unsigned(c.world.creatures.at(members.front()).ai.owner);
      restartGroupPlanning(p);
      if (c.native.wizards) {
        p.grouped->memberCursor = 0;
        p.grouped->paths = {};
      }
    }
  }
}
void automatic(Continuation &c, const NativeCreatureProfile &profile,
               model::OwnedCreatureCommands &commands, unsigned root,
               int *externalBudget = nullptr,
               const NativeStrategicSourceServices *strategic = nullptr) {
  auto &s = *c.native.ownerSources;
  auto &storage = s.storage;
  auto context = [&](unsigned source) -> NativeOwnerPlanner * {
    for (auto &row : s.planners)
      if (row.planner && row.source == source)
        return &*row.planner;
    return nullptr;
  };
  if (s.search) {
    auto &v = *s.search;
    auto *current = context(v.source);
    auto *other = v.hasOther ? context(v.other) : nullptr;
    auto sameOwner = [&](const std::vector<unsigned> &members, unsigned expectedOwner) {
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
                        other->activeSerial != v.otherSerial)))
      s.search.reset();
  }
  if (!s.search) {
    auto *current = context(root);
    if (!current)
      return;
    NativeOwnerSourceSearch v;
    v.source = root;
    v.currentSerial = current->activeSerial;
    v.inputs.members = current->members;
    for (auto actor : current->members)
      v.inputs.speeds.push_back(
          nativeOwnerPlannerActor(c, profile, actor).speed);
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
    v.inputs.weighted = current->selection.weighted;
    v.scratch = *c.native.ownerPlanner;
    v.scratch.owner = current->owner;
    v.scratch.members = v.inputs.members;
    v.scratch.actor = v.inputs.members.front();
    v.scratch.grouped->perMember = true;
    s.search = std::move(v);
  }
  auto &v = *s.search;
  if (v.hasOther)
    v.inputs.otherTask = context(v.other)->grouped->replanning->previous;
  // Explicit native planning allocation, independent of execution.
  int localBudget = int(s.planningAllocation);
  int &budget = externalBudget ? *externalBudget : localBudget;
  model::OwnerSourceDecisionServices lower;
  const bool replanDetachedSource = s.splitReplanRoot == v.source;
  if (s.driver && !replanDetachedSource)
    lower.chooseOther = [&](model::RandomState &random) {
      std::vector<model::OwnerMergeCandidate> choices;
      auto points = [&](const NativeOwnerPlanner &p) {
        std::vector<model::Cell> out;
        for (auto actor : p.members)
          out.push_back(c.world.creatures.at(actor).ai.position);
        return out;
      };
      const auto *current = context(v.source);
      const auto from = points(*current);
      for (auto id : storage.manager.nodes) {
        const auto *p = context(id);
        if (p && id != v.source && p->owner == current->owner &&
            !p->members.empty() &&
            (!c.native.wizards || p->members.size() + current->members.size() <= 3) &&
            !(strategic && strategic->blocksMergePartner &&
              strategic->blocksMergePartner(id, p->owner, p->members)))
          choices.push_back({id, model::ownerSourceDistance(
                                     from, points(*p), c.world.dimensions)});
      }
      auto selected =
          model::chooseOwnerMergeCandidate(std::move(choices), random);
      v.hasOther = selected.has_value();
      v.inputs.otherMembers.clear();
      v.inputs.otherTask.reset();
      if (selected) {
        v.other = *selected;
        const auto *p = context(v.other);
        v.otherSerial = p->activeSerial;
        v.inputs.otherMembers = p->members;
        v.inputs.otherTask = p->grouped->replanning->previous;
      }
    };
  lower.select = [&](const auto &members, bool rootSource, float bias,
                     const auto *old, bool rejectOne, int &b) {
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
    NativeOwnerProposalEvaluation request{
        &b, bias, old, rootSource, rejectOne, false,
        strategic ? &stratEval : nullptr};
    updateNativeOwnerGroupPlanner(c, profile, commands, &request);
    v.scratch = std::move(*c.native.ownerPlanner);
    *c.native.ownerPlanner = std::move(base);
    s.storage.sources.random = v.scratch.random;
    return request.changed;
  };
  const bool done = model::advanceOwnerSourceDecision(
      v.decision, v.scratch.selection, v.inputs, budget,
      s.storage.sources.random, lower);
  if (!done)
    return;
  need(s.decisions < std::numeric_limits<unsigned>::max(),
       "source decision overflow");
  ++s.decisions;
  if (s.driver) {
    s.lastDecisions.push_back(v.source);
    s.lastDecisions.push_back(unsigned(v.decision.winner + 1));
  }
  const auto winner = v.decision.winner;
  auto *current = context(v.source);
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
      members = model::ownerSourceSplitMembers(v.inputs);
    const auto cands = strategic->evaluateCandidates(
        v.scratch.owner, members, true);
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
      winner == 4 && strategic && strategic->prefersSplit &&
      value > -1.0f &&
      strategic->prefersSplit(v.source, current->owner, current->members);
  if (winner < 0 ||
      (!emergencyOverride && !strategicSplitCommit &&
       !model::replaceOwnerSourceTask(value, effectivePrev,
                                      int(c.native.tick), policy))) {
    s.search.reset();
    return;
  }
  const int duration = selected
                           ? v.scratch.grouped->replanning->bestDuration
                           : (winningStrategic
                                  ? std::max(1, winningStrategic->duration)
                                  : model::ownerFallbackDuration());
  const auto decision = v.decision;
  const auto input = v.inputs;
  unsigned destination = v.source;
  const auto other = v.other;
  s.search.reset();
  if (replanDetachedSource)
    s.splitReplanRoot.reset();
  const bool mixed = c.native.wizards.has_value();
  if (winner == 2) {
    const auto change = model::mergeOwnerSources(s.storage, destination, other);
    if (mixed) {
      auto discard = [&](auto &queue) {
        for (auto leaf : {destination, other})
          if (leaf != change.root)
            queue.erase(std::remove(queue.begin(), queue.end(), leaf), queue.end());
      };
      discard(storage.pending.general);
      discard(storage.pending.wizard);
      discard(storage.pending.other);
      discard(storage.pendingRoots);
    }
    destination = change.root;
    for (auto task : change.retiredTasks)
      retire(s, task, mixed, strategic);
    ++s.merges;
  } else if (winner == 4) {
    const auto retained = model::ownerSourceSplitMembers(input);
    std::vector<unsigned> moved;
    for (auto id : s.storage.manager.nodes) {
      const auto actor = s.storage.sources.graph[id].actor;
      if (actor &&
          std::find(input.members.begin(), input.members.end(), *actor) !=
              input.members.end() &&
          std::find(retained.begin(), retained.end(), *actor) == retained.end())
        moved.push_back(id);
    }
    const auto change =
        model::splitOwnerSource(s.storage, c.world, destination, moved);
    for (auto task : change.retiredTasks)
      retire(s, task, mixed, strategic);
    if (mixed) {
      s.splitReplanRoot = change.root;
      storage.pendingRoots.push_back(change.root);
    }
    ++s.splits;
  } else if (auto task = s.storage.sources.information[destination].recipient) {
    retire(s, *task, mixed, strategic);
    model::unbindOwnerSourceTask(s.storage, *task);
  }
  synchronize(c);
  auto *target = context(destination);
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
} // namespace
std::vector<unsigned> nativeOwnerSourceActors(const NativeOwnerPlanner &s) {
  return s.members.empty() ? std::vector<unsigned>{s.actor} : s.members;
}
std::vector<unsigned> nativeMixedGroupMembers(const Continuation &c) {
  const auto &base = *c.native.mixedGroupBase;
  const auto &generations = *c.native.worldSummonGenerations;
  const auto owner = int(c.native.ownerPlanner->owner);
  auto livingMember = [&](unsigned slot) {
    const auto &a = c.world.creatures.at(slot).ai;
    return a.active && a.health && a.owner == owner;
  };
  std::vector<unsigned> members;
  for (auto slot : base)
    if (livingMember(slot))
      members.push_back(slot);
  for (unsigned slot = 0; slot < c.world.creatures.size() && members.size() < 3; ++slot)
    if (generations[slot] && livingMember(slot))
      members.push_back(slot);
  return members;
}
namespace {
bool isWizardControllerActor(const Continuation &c, unsigned slot) {
  if (!c.native.wizards)
    return false;
  return std::any_of(c.native.wizards->controllers.begin(),
                     c.native.wizards->controllers.end(),
                     [&](const auto &v) { return v.actor == slot; });
}
int livingWizardSlotForOwner(const Continuation &c, int owner) {
  if (!c.native.wizards || owner < 0 || owner >= 8)
    return -1;
  for (const auto &v : c.native.wizards->controllers) {
    if (v.actor >= c.world.creatures.size())
      continue;
    const auto &w = c.world.creatures[v.actor].ai;
    if (w.active && w.health && w.owner == owner)
      return int(v.actor);
  }
  return -1;
}
// Exact Chaos.exe Brain::RegisterCreature (0x416590) admission gates for
// expanded-pool campaign/realm battles:
//  - Reject human armies (+0x4 != 0)
//  - Reject Guard = True (+0x704 != 0) and Spying Eye (species 22)
//  - Reject wizardless armies (ArmyTable[owner]+0xc == -1) unless +0x8e5 != 0
// Non-expandedPool lab scenarios keep legacy full-roster admission.
bool mixedOwnerBrainAdmitted(const Continuation &c,
                             const NativeOwnerSources &s, unsigned slot) {
  const auto &a = c.world.creatures.at(slot).ai;
  if (!a.active || !a.health)
    return false;
  if (a.owner < 0 || a.owner >= 8 || c.world.human.at(unsigned(a.owner)))
    return false;
  if (isWizardControllerActor(c, slot))
    return true;
  if (!isOrdinaryCombatType(a.type))
    return false;
  if (!s.expandedPool)
    return true;
  if (a.flag704 || a.type == 22u)
    return false;
  const int wizSlot = livingWizardSlotForOwner(c, a.owner);
  const bool hasEvtCmd =
      slot < s.storage.sources.actorFlag8e5.size() &&
      s.storage.sources.actorFlag8e5[slot] != 0u;
  return wizSlot >= 0 || hasEvtCmd;
}
void refreshMixedSourceStorage(Continuation &c) {
  auto &s = *c.native.ownerSources;
  auto &storage = s.storage;
  auto &sources = storage.sources;
  auto living = [](const auto &a) { return a.active && a.health; };
  if (s.expandedPool) {
    for (int owner = 0; owner < 8; ++owner) {
      const int wizSlot = livingWizardSlotForOwner(c, owner);
      sources.controllers.at(unsigned(owner)) = wizSlot;
      if (c.native.regionalDanger) {
        c.native.regionalDanger->inputs.commander.at(unsigned(owner)) = wizSlot;
        c.native.regionalDanger->inputs.enabled.at(unsigned(owner)) =
            (wizSlot >= 0) && c.world.ownerEligible.at(unsigned(owner));
      }
    }
  }
  for (auto node : storage.manager.nodes) {
    auto &leaf = sources.graph[node];
    if (!leaf.actor)
      continue;
    const unsigned actorSlot = *leaf.actor;
    const auto &a = c.world.creatures.at(actorSlot).ai;
    if (isWizardControllerActor(c, actorSlot)) {
      leaf.activity = (living(a) && !c.world.human.at(unsigned(a.owner))) ? 3 : 0;
    } else {
      const bool keepLeaf = mixedOwnerBrainAdmitted(c, s, actorSlot);
      leaf.activity = keepLeaf ? 3 : 0;
    }
    if (leaf.parent) {
      // Detach dead leaves, human-captured leaves, guard/wizardless leaves, or
      // subverted leaves whose owner no longer matches their sibling members.
      bool ownerMismatch = false;
      if (leaf.activity) {
        for (auto sib : model::ownerSourceMembers(sources.graph, *leaf.parent, 3))
          if (sib != actorSlot &&
              c.world.creatures.at(sib).ai.owner != a.owner) {
            ownerMismatch = true;
            break;
          }
      }
      if (!leaf.activity || ownerMismatch)
        model::detachSourceChild(sources.graph, *leaf.parent, node);
    }
  }
  maintainOwnerBrainSources(c);
  auto &generations = *c.native.worldSummonGenerations;
  for (const auto &a : c.world.creatures) {
    const auto slot = a.ai.slot;
    if (generations[slot])
      generations[slot] = c.generations[slot];
    if (sources.roots[slot][0] || !mixedOwnerBrainAdmitted(c, s, slot))
      continue;
    // The World admits births as independent roots. The budgeted evaluator
    // decides topology after admission.
    auto &controller = sources.controllers.at(unsigned(a.ai.owner));
    const int savedController = controller;
    const unsigned savedFlag8e5 = sources.actorFlag8e5.at(slot);
    controller = -1;
    sources.actorFlag8e5.at(slot) = 1u;
    model::updateCreatureSourceController(slot, c.world, sources, storage.manager, {},
                                          {[](unsigned) { return true; }, [](unsigned) {}});
    controller = savedController;
    sources.actorFlag8e5.at(slot) = savedFlag8e5;
    const auto leaf = sources.roots[slot][0];
    need(leaf.has_value(), "mixed World source registration refused");
    sources.graph[*leaf].activity =
        (isWizardControllerActor(c, slot) && c.world.human.at(unsigned(a.ai.owner))) ? 0 : 3;
  }
  synchronize(c);
}
} // namespace
void updateNativeWorldPlannerSources(Continuation &c) {
  if (!c.native.worldSummonGenerations)
    return;
  if (c.native.ownerSources) {
    refreshMixedSourceStorage(c);
    return;
  }
  auto &generations = *c.native.worldSummonGenerations;
  auto &summons = *c.native.mixedSummonSources;
  auto &mixed = *c.native.wizards->mixed;
  auto forgetRoot = [&](unsigned slot) {
    auto &pending = mixed.pendingRoots;
    pending.erase(std::remove(pending.begin(), pending.end(), slot), pending.end());
    if (mixed.driver.current == slot) {
      mixed.driver.current.reset();
      mixed.driver.phase = 0;
    }
  };
  auto forgetTask = [&](unsigned serial) {
    auto &execution = mixed.driver.execution;
    execution.erase(std::remove(execution.begin(), execution.end(), serial), execution.end());
  };
  auto &primary = *c.native.ownerPlanner;
  if (c.native.mixedGroupBase) {
    auto members = nativeMixedGroupMembers(c);
    if (members != primary.members) {
      const auto leader = members.empty() ? c.native.mixedGroupBase->front() : members.front();
      if (leader != primary.actor || members.empty())
        forgetRoot(primary.actor);
      primary.actor = leader;
      primary.members = std::move(members);
      restartGroupPlanning(primary);
      auto &group = *primary.grouped;
      group.memberCursor = 0;
      group.paths = {};
      if (primary.members.empty()) {
        forgetTask(primary.activeSerial);
        primary.activeSerial = 0;
        primary.active.reset();
        group.active.reset();
        group.replanning->previous.reset();
        *group.scheduler = {};
      }
    }
  }
  auto eligible = [&](unsigned slot) {
    const auto &a = c.world.creatures.at(slot).ai;
    const bool hasWiz = c.native.wizards && livingWizardSlotForOwner(c, a.owner) >= 0;
    return generations[slot] && a.active && a.health && !a.flag704 &&
           (!c.native.wizards || c.native.wizards->spellMeta.empty() || hasWiz) &&
           !c.world.human.at(unsigned(a.owner)) &&
           std::find(primary.members.begin(), primary.members.end(), slot) == primary.members.end();
  };
  auto removed = [&](const NativeOwnerPlanner &source) {
    const auto slot = source.actor;
    if (eligible(slot) && generations[slot] == c.generations[slot])
      return false;
    forgetRoot(slot);
    forgetTask(source.activeSerial);
    return true;
  };
  summons.erase(std::remove_if(summons.begin(), summons.end(), removed), summons.end());
  for (unsigned slot = 0; slot < c.world.creatures.size(); ++slot) {
    if (!generations[slot])
      continue;
    generations[slot] = c.generations[slot];
    if (!eligible(slot))
      continue;
    const auto at = std::lower_bound(
        summons.begin(), summons.end(), slot,
        [](const auto &source, unsigned id) { return source.actor < id; });
    if (at == summons.end() || at->actor != slot)
      summons.insert(at, makeNativeOwnerSingleton(
                            unsigned(c.world.creatures[slot].ai.owner),
                            slot, c.seed + slot + generations[slot] - 1));
  }
}
bool nativeWorldSummonAvailable(const Continuation &c, unsigned slot) {
  const auto &a = c.world.creatures.at(slot).ai;
  if (!isOrdinaryCombatType(a.type) || a.active || a.health)
    return false;
  const auto &wizard = *c.native.wizards;
  if (!c.native.worldSummonGenerations)
    return !wizard.usedSummonSlots.at(slot);
  if (!c.native.worldSummonGenerations->at(slot) || c.generations.at(slot) == UINT32_MAX)
    return false;
  // Finish deliveries and queued references before making an old index live again.
  for (const auto &v : wizard.controllers) {
    for (const auto *p : {&v.candidate, &v.best, &v.active})
      if (*p && (*p)->target == slot)
        return false;
    if (v.pendingCast && v.pendingCast->target == slot)
      return false;
  }
  for (const auto &e : wizard.effects)
    if (e.active) {
      if (e.extended) {
        const auto &ex = *e.extended;
        if (ex.target == slot || ex.source == slot)
          return false;
      } else if ((e.spell == 41 || e.spell == 42)
                     ? e.cure.target == slot || e.cure.cachedActor == slot
                     : e.projectile.target == slot || e.projectile.cachedActor == slot) {
        return false;
      }
    }
  for (const auto &peer : c.execution)
    if (std::any_of(peer.orders.begin(), peer.orders.end(),
                    [&](const auto &order) { return order.target == int(slot); }))
      return false;
  for (const auto &peer : c.world.creatures)
    if (peer.ai.active && peer.ai.behavior == 13 &&
        c.native.displacementOwners.at(peer.ai.slot) == int(slot))
      return false;
  return true;
}
void reuseNativeWorldSummon(Continuation &c, const Continuation &initial,
                           unsigned slot) {
  if (!c.native.worldSummonGenerations || !c.native.wizards->usedSummonSlots.at(slot))
    return;
  need(nativeWorldSummonAvailable(c, slot), "native World summon slot is still referenced");
  ++c.generations.at(slot);
  // Reset the incarnation from the immutable profile before placing the birth.
  c.world.creatures.at(slot) = initial.world.creatures.at(slot);
  c.execution.at(slot) = initial.execution.at(slot);
  c.bindings.at(slot) = initial.bindings.at(slot);
  c.maintenance.at(slot) = initial.maintenance.at(slot);
  c.movement.at(slot) = initial.movement.at(slot);
  c.actions.callbacks.at(slot) = initial.actions.callbacks.at(slot);
  c.actions.motion.at(slot) = initial.actions.motion.at(slot);
  c.actions.segments.at(slot) = initial.actions.segments.at(slot);
  c.native.animation.at(slot) = {};
  c.native.initialization.at(slot) = {};
  c.native.search.at(slot) = {};
  if (!c.native.routeMetadata.empty())
    c.native.routeMetadata.at(slot) = {};
  c.native.displacementOwners.at(slot) = 0;
  auto &visibility = *c.native.ownerVisibility;
  visibility.observers.at(slot).fill(-1);
  auto &actor = c.world.creatures.at(slot).ai;
  const unsigned actorOwner = unsigned(actor.owner);
  for (unsigned observer = 0; observer < 8; ++observer)
    actor.visible[observer] = (observer == actorOwner ||
        (c.world.relation[actorOwner][observer] && visibility.sharing[actorOwner][observer])) ? 30 : 0;
  auto forget = [slot](int &reference) {
    if (reference == int(slot))
      reference = -1;
  };
  for (auto &peer : c.world.creatures) {
    forget(peer.ai.target);
    forget(peer.alternateTarget);
    forget(peer.castSource);
    forget(peer.castTarget);
    forget(c.execution.at(peer.ai.slot).follow);
    if (peer.ai.recent == slot + 1)
      peer.ai.recent = 0;
  }
  auto &knowledge = *c.native.ownerKnowledge;
  knowledge.matched.at(slot) = false;
  for (unsigned owner = 0; owner < knowledge.records.size(); ++owner) {
    auto &records = knowledge.records[owner];
    for (auto at = records.begin(); at != records.end();) {
      if (at->memory.actor.slot != int(slot)) {
        ++at;
        continue;
      }
      if (knowledge.owner == int(owner) && knowledge.cursor == at->memory.key) {
        const auto next = at + 1;
        knowledge.cursor = next == records.end() ? -1 : next->memory.key;
      }
      at = records.erase(at);
    }
    auto &memories = c.native.regionalDanger->inputs.memories[owner];
    memories.erase(std::remove_if(memories.begin(), memories.end(),
                                 [slot](const auto &m) { return m.actor.slot == int(slot); }),
                   memories.end());
  }
}
void prepareNativeOwnerSources(Continuation &c, bool allOwners) {
  need(c.native.ownerPlanner && !c.native.ownerSources && !c.native.tick,
       "native source setup requires fresh planner");
  auto staged = c;
  auto &s = staged.native.ownerSources.emplace();
  if (allOwners) {
    s.driver.emplace();
    s.automatic = true;
  }
  auto &v = s.storage.sources;
  v.roots.resize(c.world.creatures.size());
  v.actorFlag8e5.assign(c.world.creatures.size(), 1);
  v.controllers.fill(0);
  v.mode = 3;
  v.random = c.native.ownerPlanner->random;
  model::SourceControllerConfiguration cfg;
  for (unsigned i = 0; i < c.world.creatures.size(); ++i)
    if (allOwners ||
        c.world.creatures[i].ai.owner == int(c.native.ownerPlanner->owner)) {
      model::updateCreatureSourceOwned(i, staged.world, v, s.storage.manager,
                                       s.storage.pending, cfg,
                                       [](unsigned) { return true; });
      const auto leaf = v.roots[i][0];
      need(leaf.has_value(), "native ordinary source creation refused");
      // Source availability producer is an explicit native host policy.
      v.graph[*leaf].activity = 3;
    }
  synchronize(staged);
  if (allOwners)
    for (auto &row : s.planners)
      if (row.planner)
        row.planner->grouped->perMember = true;
  validate(staged);
  c = std::move(staged);
}
void prepareNativeMixedAutomaticSources(Continuation &c, bool allowSplits,
                                        bool expandedPool) {
  need(c.native.ownerPlanner && c.native.wizards && c.native.wizards->mixed &&
           c.native.worldSummonGenerations && !c.native.mixedGroupBase &&
           !c.native.ownerSources && !c.native.tick,
       "automatic mixed sources require a fresh combined encounter");
  auto staged = c;
  staged.native.mixedSourceSplits = allowSplits;
  auto &s = staged.native.ownerSources.emplace();
  s.driver.emplace();
  s.automatic = true;
  s.expandedPool = expandedPool;
  auto &source = s.storage.sources;
  source.roots.resize(staged.world.creatures.size());
  source.actorFlag8e5.assign(staged.world.creatures.size(), expandedPool ? 0u : 1u);
  source.mode = 3;
  source.random = staged.native.ownerPlanner->random;
  refreshMixedSourceStorage(staged);
  validate(staged);
  c = std::move(staged);
}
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
                (s.defence && s.defence->root == id && s.defence->recipient == *task)),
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
             !model::ownerSourceMembers(storage.sources.graph, *root, 3).empty() &&
             !storage.sources.information.at(*root).recipient,
         "detached source replan identity");
    if (s.search && s.search->source == *root)
      need(s.search->decision.stage == 0 && !s.search->hasOther && !s.search->inputs.splitFirst,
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
    model::validateOwnerSourceDecision(v.decision);
    model::validateOwnerSourceDecisionInputs(v.inputs);
    auto expected = v.inputs.members;
    if (v.decision.stage == 2)
      expected.insert(expected.end(), v.inputs.otherMembers.begin(),
                      v.inputs.otherMembers.end());
    if (v.decision.stage == 4)
      expected = model::ownerSourceSplitMembers(v.inputs);
    need((v.decision.stage == 0 || v.decision.stage == 2 ||
          v.decision.stage == 4) &&
             v.scratch.members == expected && v.scratch.random == random &&
             v.scratch.selection.weighted == v.inputs.weighted,
         "automatic source proposal continuation");
    const unsigned maxMerged = s.expandedPool ? 125u : (s.driver ? 8u : 2u);
    need(!v.decision.reset && v.decision.stage < 5 &&
             !v.inputs.members.empty() &&
             v.inputs.members.size() + v.inputs.otherMembers.size() <= maxMerged &&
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
      need(c.native.mixedSourceSplits || (!v.inputs.splitFirst && v.decision.stage != 4),
           "mixed source continuation has no split decisions");
      need(v.inputs.splitFirst == (v.decision.stage == 4) && expected.size() <= 3,
           "mixed source search phase or member count");
    }
    model::validateOwnerTaskSelection(v.scratch.selection,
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
        need(!p.selection.weighted,
             "ordinary native driver uses maximum selection");
      }
    const unsigned maxFaction = s.expandedPool ? 125u : 3u;
    for (auto count : population)
      need(count <= maxFaction, "ordinary native faction member bound");
    need(!s.search || !s.search->inputs.weighted,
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
      need(!c.native.wizards || (isOrdinaryCombatType(c.world.creatures.at(actor).ai.type) &&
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
      const bool admitted = mixedOwnerBrainAdmitted(c, s, a.slot);
      const auto leaf = s.storage.sources.roots.at(a.slot)[0];
      need(leaf.has_value() == admitted, "mixed World source roster");
      if (wizard && leaf) {
        const auto parent = s.storage.sources.graph.at(*leaf).parent;
        need((!parent || (s.defence && s.defence->root == *parent && s.defence->wizard == a.slot)) &&
                 !s.storage.sources.information.at(*leaf).recipient,
             "wizard source belongs to the wizard task bank");
      }
    }
    need(c.native.mixedSourceSplits || !s.splits,
         "mixed source continuation has no split history");
  }
  validateNativeOwnerDefence(c);
  if (s.defence && s.defence->active)
    need(serials.insert(s.defence->active->serial).second, "duplicate defence task serial");
  const auto wizardInstalls = c.native.wizards ? c.native.wizards->nextSerial - 1 : 0;
  if (s.driver)
    need(std::uint64_t(s.retirements) + serials.size() + wizardInstalls ==
             std::uint64_t(s.nextSerial) - 1,
         "native task lifecycle conservation");
}
namespace {
void compactOwnerSourceStorage(Continuation &c);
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
  synchronize(c);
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
void compactOwnerSourceStorage(Continuation &c) {
  constexpr std::size_t kCompactThreshold = 2048u;
  constexpr unsigned kRetired = UINT32_MAX;
  auto &s = *c.native.ownerSources;
  auto &storage = s.storage;
  auto &v = storage.sources;

  if (v.graph.size() >= kCompactThreshold &&
      storage.manager.nodes.size() < v.graph.size()) {
    std::vector<unsigned> live = storage.manager.nodes;
    std::sort(live.begin(), live.end());
    std::vector<unsigned> remap(v.graph.size(), kRetired);
    for (unsigned newId = 0; newId < live.size(); ++newId)
      remap[live[newId]] = newId;

    auto remapLive = [&](unsigned oldId) -> unsigned {
      need(oldId < remap.size() && remap[oldId] != kRetired,
           "source storage compaction live node");
      return remap[oldId];
    };

    model::SourceGraph newGraph;
    std::vector<model::SourceNodeInformation> newInfo;
    newGraph.reserve(live.size());
    newInfo.reserve(live.size());
    for (unsigned oldId : live) {
      auto node = std::move(v.graph[oldId]);
      if (node.parent)
        node.parent = remapLive(*node.parent);
      for (auto &child : node.children)
        child = remapLive(child);
      newGraph.push_back(std::move(node));
      newInfo.push_back(v.information[oldId]);
    }
    v.graph = std::move(newGraph);
    v.information = std::move(newInfo);

    for (auto &id : storage.manager.nodes)
      id = remapLive(id);
    for (auto &ex : storage.manager.excluded)
      if (ex) {
        if (*ex < remap.size() && remap[*ex] != kRetired)
          *ex = remap[*ex];
        else
          ex.reset();
      }
    for (auto &rootArr : v.roots)
      if (auto &root = rootArr[storage.manager.kind])
        root = remapLive(*root);
    for (auto &recRoot : v.recipientRoot)
      if (recRoot != kRetired)
        recRoot = remapLive(recRoot);
    for (auto *q : {&storage.pending.general, &storage.pending.wizard,
                    &storage.pending.other})
      for (auto &id : *q)
        id = remapLive(id);
    for (auto &id : storage.pendingRoots)
      id = remapLive(id);
    for (unsigned i = 0; i < s.planners.size(); ++i) {
      const bool liveRow = s.planners[i].planner.has_value() ||
                           (s.defence && s.defence->recipient == i);
      if (liveRow)
        s.planners[i].source = remapLive(s.planners[i].source);
      else
        s.planners[i].source = 0u;
    }
    if (s.search) {
      s.search->source = remapLive(s.search->source);
      if (s.search->hasOther)
        s.search->other = remapLive(s.search->other);
    }
    if (s.driver && s.driver->current)
      s.driver->current = remapLive(*s.driver->current);
    if (s.splitReplanRoot)
      s.splitReplanRoot = remapLive(*s.splitReplanRoot);
    if (s.defence)
      s.defence->root = remapLive(s.defence->root);
    for (std::size_t i = 0; i + 1 < s.lastDecisions.size(); i += 2) {
      if (s.lastDecisions[i] < remap.size() &&
          remap[s.lastDecisions[i]] != kRetired)
        s.lastDecisions[i] = remap[s.lastDecisions[i]];
    }
  }

  if (s.planners.size() >= kCompactThreshold ||
      v.recipientRoot.size() >= kCompactThreshold) {
    std::vector<NativeSourcePlanner> newPlanners;
    std::vector<unsigned> taskRemap(s.planners.size(), kRetired);
    for (unsigned i = 0; i < s.planners.size(); ++i) {
      const bool liveRow = s.planners[i].planner.has_value() ||
                           (s.defence && s.defence->recipient == i);
      if (!liveRow)
        continue;
      taskRemap[i] = unsigned(newPlanners.size());
      newPlanners.push_back(std::move(s.planners[i]));
    }
    if (newPlanners.size() < s.planners.size() ||
        v.recipientRoot.size() > newPlanners.size()) {
      s.planners = std::move(newPlanners);
      v.recipientRoot.assign(s.planners.size(), kRetired);
      for (unsigned id : storage.manager.nodes) {
        if (auto &rec = v.information[id].recipient) {
          need(*rec < taskRemap.size() && taskRemap[*rec] != kRetired,
               "source planner compaction task linkage");
          *rec = taskRemap[*rec];
          v.recipientRoot[*rec] = id;
        }
      }
      if (s.defence) {
        need(s.defence->recipient < taskRemap.size() &&
                 taskRemap[s.defence->recipient] != kRetired,
             "source planner compaction defence linkage");
        s.defence->recipient = taskRemap[s.defence->recipient];
      }
    }
  }
}
void maintainOwnerBrainSources(
    Continuation &c, const NativeStrategicSourceServices *strategic) {
  auto &s = *c.native.ownerSources;
  auto &storage = s.storage;
  maintainNativeOwnerDefence(c);
  // Actor activity is a native producer. Original source traversal consumes
  // activity words; it does not itself inspect health.
  for (unsigned i = 0; i < s.planners.size(); ++i) {
    auto &row = s.planners[i];
    if (row.planner &&
        model::ownerSourceMembers(storage.sources.graph, row.source, 3)
            .empty()) {
      retire(s, i, c.native.wizards.has_value(), strategic);
      if (storage.sources.information[row.source].recipient)
        model::unbindOwnerSourceTask(storage, i);
      row.planner.reset();
    }
  }
  if (s.search) {
    const auto &v = *s.search;
    const auto current =
        model::ownerSourceMembers(storage.sources.graph, v.source, 3);
    auto sameOwner = [&](const std::vector<unsigned> &members, unsigned expectedOwner) {
      return std::all_of(members.begin(), members.end(), [&](unsigned slot) {
        const auto &a = c.world.creatures.at(slot).ai;
        return a.active && a.health && a.owner == int(expectedOwner);
      });
    };
    if (current != v.inputs.members ||
        !sameOwner(v.inputs.members, v.scratch.owner) ||
        (v.hasOther &&
         (model::ownerSourceMembers(storage.sources.graph, v.other, 3) !=
              v.inputs.otherMembers ||
          !sameOwner(v.inputs.otherMembers, v.scratch.owner))))
      s.search.reset();
  }
  if (s.driver->current &&
      model::ownerSourceMembers(storage.sources.graph, *s.driver->current, 3)
          .empty()) {
    s.driver->phase = 0;
    s.driver->current.reset();
    s.search.reset();
  }
  model::pruneOwnerSources(storage, c.world, s.driver->current,
                           s.search && s.search->hasOther
                               ? std::optional<unsigned>(s.search->other)
                               : std::nullopt);
  if (s.splitReplanRoot &&
      (std::find(storage.pendingRoots.begin(), storage.pendingRoots.end(),
                 *s.splitReplanRoot) == storage.pendingRoots.end() ||
       *s.splitReplanRoot >= storage.sources.graph.size() ||
       storage.sources.graph.at(*s.splitReplanRoot).parent ||
       storage.sources.graph.at(*s.splitReplanRoot).actor ||
       model::ownerSourceMembers(storage.sources.graph, *s.splitReplanRoot, 3)
           .empty() ||
       storage.sources.information.at(*s.splitReplanRoot).recipient))
    s.splitReplanRoot.reset();
  compactOwnerSourceStorage(c);
  synchronize(c);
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
  auto visit = [&](unsigned i, NativeOwnerTaskVisit &request) {
    auto &row = s.planners.at(i);
    auto base = std::move(*c.native.ownerPlanner);
    *c.native.ownerPlanner = std::move(*row.planner);
    auto &p = *c.native.ownerPlanner;
    p.random = storage.sources.random;
    p.nextSerial = s.nextSerial;
    updateNativeOwnerGroupPlanner(c, profile, commands, nullptr, true,
                                  &request);
    storage.sources.random = p.random;
    s.nextSerial = p.nextSerial;
    *row.planner = std::move(p);
    *c.native.ownerPlanner = std::move(base);
  };
  model::OwnerBrainDriverServices lower;
  lower.cleanup = [&] {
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
        visit(i, request);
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
  };
  // Owned snapshots are retained inside each evaluator. This service has no
  // pointer-backed world to swap; mutable-world cache epochs remain explicit.
  lower.snapshot = [](bool) {};
  lower.sources = [&] {
    if (!wizard)
      return storage.manager.nodes;
    std::vector<unsigned> roots;
    for (auto node : storage.manager.nodes)
      if (!storage.sources.graph[node].parent && !wizardSourceActor(c, node))
        roots.push_back(node);
    const auto &controllers = c.native.wizards->controllers;
    for (auto at = controllers.rbegin(); at != controllers.rend(); ++at)
      if (const auto node = storage.sources.roots.at(at->actor)[0];
          node && !storage.sources.graph[*node].parent)
        roots.push_back(*node);
    return roots;
  };
  lower.hasTask = [&](unsigned root) {
    return storage.sources.information.at(root).recipient.has_value();
  };
  lower.plan = [&](unsigned root, bool specialized, int &budget) {
    if (s.defence && root == s.defence->root) {
      if (specialized)
        planNativeOwnerDefence(c, profile, commands, budget);
      return;
    }
    if (wizard)
      if (const auto actor = wizardSourceActor(c, root)) {
        wizard->plan(*actor, budget);
        return;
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
  };
  lower.tasks = [&] {
    auto out = wizard ? wizard->tasks() : std::vector<unsigned>{};
    if (s.defence && s.defence->active)
      out.push_back(s.defence->active->serial);
    for (const auto &row : s.planners)
      if (row.planner && row.planner->activeSerial)
        out.push_back(row.planner->activeSerial);
    std::sort(out.begin(), out.end());
    return out;
  };
  lower.execute = [&](unsigned serial, int &budget) {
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
    visit(unsigned(row - s.planners.begin()), request);
    row->planner->grouped->scheduler->executionComplete = !request.continuing;
    need(s.executions < std::numeric_limits<unsigned>::max(),
         "native execution counter overflow");
    ++s.executions;
    s.lastExecutions.push_back(serial);
  };
  int allocation = wizard && !(s.defence && (s.defence->guarding() || s.defence->interaction))
      ? 4 + 2 * int(c.native.wizards->planningAllocation * c.native.wizards->controllers.size())
      : model::ownerWorldBrainAllocation(int(s.worldAllocation));
  if (strategic && s.expandedPool) {
    int activeRoots = 0;
    for (const auto &row : s.planners)
      if (row.planner && !row.planner->members.empty())
        ++activeRoots;
    allocation = std::min(64, std::max(allocation, 16 + 4 * activeRoots));
  }
  (void)model::advanceOwnerBrainDriver(*s.driver, storage, allocation, lower);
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
    retire(s, task);
  synchronize(staged);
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
    retire(s, task);
  synchronize(staged);
  validate(staged);
  c = std::move(staged);
}
} // namespace mnm::command_session
