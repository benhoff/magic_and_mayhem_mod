#include "native_owner_sources_internal.hpp"
#include "native_owner_retreat.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace mnm::command_session {
namespace {

void need(bool b, const char *why) {
  if (!b)
    throw std::invalid_argument(why);
}

void refreshMixedSourceStorage(Continuation &c) {
  using namespace owner_sources_detail;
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
        // Exact Chaos.exe 0x0041a1d4 & 0x0041d2fb: skip regional danger & deduction
        // updates for human-controlled armies (Army+0x04 != 0).
        c.native.regionalDanger->inputs.enabled.at(unsigned(owner)) =
            (wizSlot >= 0) && c.world.ownerEligible.at(unsigned(owner)) &&
            !c.world.human.at(unsigned(owner));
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
      // Exact Chaos.exe 0x004165de / 0x005690bb: flag704 is only gated inside
      // Brain::RegisterCreature (at spawn/load), never on already-registered
      // leaves whose flag704 was set post-spawn by EVT Guard=True.
      const bool keepLeaf =
          mixedOwnerBrainAdmitted(c, s, actorSlot, /*ignoreFlag704=*/true);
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
    // Exact Chaos.exe 0x004166c8..0x00416703 (Brain::RegisterCreature) +
    // 0x005064c5/0x005064f2: when an owner with a living wizard registers a
    // live creature after tick 0 and has < 20 active roots, Brain 0 draws a
    // coin-flip from 0x006a29d8 (odd -> attach to nearest existing Brain 0
    // root; even -> standalone root); non-illusion wizards also register into
    // Brain 1 (drawing a second 0x004166ec word).
    if (s.actorAttachOnAdmit.size() < c.world.creatures.size())
      s.actorAttachOnAdmit.resize(c.world.creatures.size(), 0u);
    s.actorAttachOnAdmit[slot] = 0u;
    const std::uint32_t curGen = c.generations[slot] ? c.generations[slot] : 1u;
    const bool alreadySeenLiving =
        slot < s.actorSeenAliveGen.size() &&
        s.actorSeenAliveGen[slot] == curGen;
    if (s.expandedPool && c.native.wizards &&
        c.native.wizards->economy.originalRules && c.native.tick > 0u &&
        savedController >= 0 && !alreadySeenLiving) {
      unsigned ownedRoots = 0u;
      for (unsigned id : storage.manager.nodes) {
        if (sources.graph.at(id).parent)
          continue;
        auto members = model::ownerSourceMembers(sources.graph, id, 3);
        if (!members.empty() &&
            c.world.creatures.at(members.front()).ai.owner == a.ai.owner) {
          ++ownedRoots;
        }
      }
      if (ownedRoots < 20u) {
        const std::uint32_t draw = model::nextRandom(sources.random) & 0x7fffffffu;
        if ((draw & 1u) != 0u)
          s.actorAttachOnAdmit[slot] = 1u;
        if (isWizardControllerActor(c, slot) && !a.block7c)
          (void)model::nextRandom(sources.random);
      } else {
        s.actorAttachOnAdmit[slot] = 1u;
      }
    }
    controller = -1;
    sources.actorFlag8e5.at(slot) = 1u;
    model::updateCreatureSourceController(
        slot, c.world, sources, storage.manager, {},
        {[](unsigned) { return true; }, [](unsigned) {}});
    controller = savedController;
    sources.actorFlag8e5.at(slot) = savedFlag8e5;
    const auto leaf = sources.roots[slot][0];
    need(leaf.has_value(), "mixed World source registration refused");
    sources.graph[*leaf].activity =
        (isWizardControllerActor(c, slot) && c.world.human.at(unsigned(a.ai.owner)))
            ? 0
            : 3;
  }
  synchronizeOwnerSources(c);
  if (s.actorSeenAliveGen.size() < c.world.creatures.size())
    s.actorSeenAliveGen.resize(c.world.creatures.size(), 0u);
  for (const auto &a : c.world.creatures) {
    const auto slot = a.ai.slot;
    s.actorSeenAliveGen[slot] =
        living(a.ai) ? (c.generations[slot] ? c.generations[slot] : 1u) : 0u;
  }
  if (s.search)
    s.search->scratch.random = sources.random;
}

} // namespace

namespace owner_sources_detail {

void retireOwnerSourceTask(NativeOwnerSources &s, unsigned task,
                           bool discardQueued,
                           const NativeStrategicSourceServices *strategic) {
  auto &row = s.planners.at(task);
  if (row.planner) {
    auto &p = *row.planner;
    if (p.activeSerial && strategic && strategic->retireTask)
      strategic->retireTask(p.activeSerial);
    if (s.driver && p.activeSerial)
      ++s.retirements;
    if (discardQueued && p.activeSerial) {
      auto &queue = s.driver->execution;
      queue.erase(std::remove(queue.begin(), queue.end(), p.activeSerial),
                  queue.end());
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
      std::any_of(c.native.wizards->controllers.begin(),
                  c.native.wizards->controllers.end(),
                  [&](const auto &v) { return v.actor == *actor; }))
    return actor;
  return {};
}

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
bool mixedOwnerBrainAdmitted(const Continuation &c, const NativeOwnerSources &s,
                             unsigned slot, bool ignoreFlag704) {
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
  if ((!ignoreFlag704 && a.flag704) || a.type == 22u)
    return false;
  const int wizSlot = livingWizardSlotForOwner(c, a.owner);
  const bool hasEvtCmd =
      slot < s.storage.sources.actorFlag8e5.size() &&
      s.storage.sources.actorFlag8e5[slot] != 0u;
  return wizSlot >= 0 || hasEvtCmd;
}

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

void synchronizeOwnerSources(Continuation &c) {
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
      retireOwnerSourceTask(s, i, c.native.wizards.has_value(), strategic);
      if (storage.sources.information[row.source].recipient)
        model::unbindOwnerSourceTask(storage, i);
      row.planner.reset();
    }
  }
  if (s.search) {
    const auto &v = *s.search;
    const auto current =
        model::ownerSourceMembers(storage.sources.graph, v.source, 3);
    auto sameOwner = [&](const std::vector<unsigned> &members,
                         unsigned expectedOwner) {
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
  synchronizeOwnerSources(c);
  if (s.search)
    s.search->scratch.random = storage.sources.random;
}

} // namespace owner_sources_detail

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
  for (unsigned slot = 0;
       slot < c.world.creatures.size() && members.size() < 3; ++slot)
    if (generations[slot] && livingMember(slot))
      members.push_back(slot);
  return members;
}

void updateNativeWorldPlannerSources(Continuation &c) {
  using namespace owner_sources_detail;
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
    pending.erase(std::remove(pending.begin(), pending.end(), slot),
                  pending.end());
    if (mixed.driver.current == slot) {
      mixed.driver.current.reset();
      mixed.driver.phase = 0;
    }
  };
  auto forgetTask = [&](unsigned serial) {
    auto &execution = mixed.driver.execution;
    execution.erase(std::remove(execution.begin(), execution.end(), serial),
                    execution.end());
  };
  auto &primary = *c.native.ownerPlanner;
  if (c.native.mixedGroupBase) {
    auto members = nativeMixedGroupMembers(c);
    if (members != primary.members) {
      const auto leader =
          members.empty() ? c.native.mixedGroupBase->front() : members.front();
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
    const bool hasWiz =
        c.native.wizards && livingWizardSlotForOwner(c, a.owner) >= 0;
    return generations[slot] && a.active && a.health && !a.flag704 &&
           (!c.native.wizards || c.native.wizards->spellMeta.empty() || hasWiz) &&
           !c.world.human.at(unsigned(a.owner)) &&
           std::find(primary.members.begin(), primary.members.end(), slot) ==
               primary.members.end();
  };
  auto removed = [&](const NativeOwnerPlanner &source) {
    const auto slot = source.actor;
    if (eligible(slot) && generations[slot] == c.generations[slot])
      return false;
    forgetRoot(slot);
    forgetTask(source.activeSerial);
    return true;
  };
  summons.erase(std::remove_if(summons.begin(), summons.end(), removed),
                summons.end());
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
                             unsigned(c.world.creatures[slot].ai.owner), slot,
                             c.seed + slot + generations[slot] - 1));
  }
}

bool nativeWorldSummonAvailable(const Continuation &c, unsigned slot) {
  const auto &a = c.world.creatures.at(slot).ai;
  if (!isOrdinaryCombatType(a.type) || a.active || a.health)
    return false;
  if (c.native.mixedSummonSources && !c.native.mixedGroupBase &&
      c.native.ownerPlanner && slot == c.native.ownerPlanner->actor)
    return false;
  const auto &wizard = *c.native.wizards;
  if (!c.native.worldSummonGenerations)
    return !wizard.usedSummonSlots.at(slot);
  if (!c.native.worldSummonGenerations->at(slot) ||
      c.generations.at(slot) == UINT32_MAX)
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
                     : e.projectile.target == slot ||
                           e.projectile.cachedActor == slot) {
        return false;
      }
    }
  for (const auto &peer : c.execution)
    if (std::any_of(peer.orders.begin(), peer.orders.end(), [&](const auto &order) {
          return order.target == int(slot);
        }))
      return false;
  for (const auto &peer : c.world.creatures)
    if (peer.ai.active && peer.ai.behavior == 13 &&
        c.native.displacementOwners.at(peer.ai.slot) == int(slot))
      return false;
  return true;
}

void reuseNativeWorldSummon(Continuation &c, const Continuation &initial,
                            unsigned slot) {
  if (!c.native.worldSummonGenerations ||
      !c.native.wizards->usedSummonSlots.at(slot))
    return;
  need(nativeWorldSummonAvailable(c, slot),
       "native World summon slot is still referenced");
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
  c.native.actorMotionOverrides.erase(slot);
  c.native.initialization.at(slot) = {};
  if (slot != 0u)
    c.native.search.at(slot) = {};
  if (!c.native.routeMetadata.empty())
    c.native.routeMetadata.at(slot) = {};
  c.native.displacementOwners.at(slot) = 0;
  auto &visibility = *c.native.ownerVisibility;
  visibility.observers.at(slot).fill(-1);
  auto &actor = c.world.creatures.at(slot).ai;
  const unsigned actorOwner = unsigned(actor.owner);
  for (unsigned observer = 0; observer < 8; ++observer)
    actor.visible[observer] =
        (observer == actorOwner || (c.world.relation[actorOwner][observer] &&
                                    visibility.sharing[actorOwner][observer]))
            ? 30
            : 0;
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
                                  [slot](const auto &m) {
                                    return m.actor.slot == int(slot);
                                  }),
                   memories.end());
  }
}

void prepareNativeOwnerSources(Continuation &c, bool allOwners) {
  using namespace owner_sources_detail;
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
  synchronizeOwnerSources(staged);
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
  source.actorFlag8e5.assign(staged.world.creatures.size(),
                             expandedPool ? 0u : 1u);
  source.mode = 3;
  source.random = staged.native.ownerPlanner->random;
  refreshMixedSourceStorage(staged);
  validate(staged);
  c = std::move(staged);
}

} // namespace mnm::command_session
