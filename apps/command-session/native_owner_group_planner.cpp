#include "../../reconstruction/creature-ai/owner_fallback_task.hpp"
#include "../../reconstruction/creature-ai/owner_group_features.hpp"
#include "../../reconstruction/creature-ai/owner_task6_feature_inputs.hpp"
#include "../../reconstruction/pathfinding/route_neighbors.hpp"
#include "native_owner_group_planner_internal.hpp"
#include "native_owner_planner.hpp"
#include "native_owner_sources.hpp"
#include "native_owner_task_inputs.hpp"
#include "native_regional.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace mnm::command_session {
namespace {

using namespace group_planner_detail;

void need(bool v, const char *s) {
  if (!v)
    throw std::invalid_argument(s);
}

bool line(NativeCreatureGeometry &g, model::Cell from, model::Cell to,
          reconstruction::CreatureMovementParameters shape) {
  auto h = g.movement();
  return reconstruction::test_creature_line(
      {from.x, from.y, from.z}, {to.x, to.y, to.z}, shape,
      {h.dimensions,
       [h](auto a, auto b, const auto &p, int &category, int original) {
         return reconstruction::test_movement(a, b, p, category, original, h);
       }});
}

void resetGroupProbeState(NativeOwnerGroupPlanner &g) {
  g.probe = {};
  g.from = g.to = -1;
  g.memberCursor = 0;
  g.paths.travel = g.paths.auxiliary = g.paths.danger = g.paths.risk = 0;
}

bool executeActiveGroupTask(Continuation &c, const NativeCreatureProfile &p,
                            NativeOwnerPlanner &s,
                            NativeOwnerGroupPlanner &g,
                            NativeOwnerReplanning *replanning,
                            model::OwnedCreatureCommands &commands, int tick,
                            NativeOwnerTaskVisit *visit, int &budget) {
  if (g.fallbackActive)
    return model::executeOwnerFallback();
  if (!g.active ||
      !(g.scheduler || !replanning ||
        (!replanning->previous->completed &&
         tick < replanning->previous->expires)))
    return false;

  const auto members = nativeOwnerSourceActors(s);
  if (hasActiveStrategicOrderForMembers(c, members))
    return false;
  for (auto slot : members)
    if (!c.world.creatures.at(slot).ai.active ||
        !c.world.creatures.at(slot).ai.health ||
        c.world.creatures.at(slot).ai.owner != int(s.owner))
      return false;

  std::vector<int> raw, net, threat;
  for (auto slot : members) {
    const auto &member = c.world.creatures.at(slot);
    int r = 0, n = 0;
    if (member.region >= 0) {
      const auto &region = c.native.regions.at(unsigned(member.region));
      r = model::regionDanger(member, region, c.native.regionalRiskPowers);
      n = model::regionDanger(member, region, c.native.regionalRiskPowers,
                              true);
    }
    raw.push_back(r);
    net.push_back(n);
  }
  for (const auto &e : c.execution)
    threat.push_back(e.combatValue[5]);

  const bool verify = visit && visit->verifier && bool(*visit->verifier);
  const auto before = verify
                          ? std::optional<model::OwnerGroupTask>(*g.active)
                          : std::nullopt;
  const int initialBudget = budget;
  std::vector<bool> actorRanged(c.world.creatures.size(), false);
  bool hasRanged = false;
  for (std::size_t idx = 0; idx < c.world.creatures.size(); ++idx) {
    const auto &cr = c.world.creatures[idx];
    if (cr.ai.ranged != 0 || cr.rangedDistance > 0) {
      actorRanged[idx] = true;
      if (cr.ai.ranged != 0)
        hasRanged = true;
    }
  }
  std::optional<model::AutonomousWorld> groupWorld;
  if (hasRanged) {
    groupWorld = c.world;
    for (auto &cr : groupWorld->creatures)
      cr.ai.ranged = 0;
  }
  // Exact Chaos.exe 0x004329ea -> 0x0052a3a0 (1-2KB #13 G02): commander wizard
  // critical low health & danger abort (hp <= maxHp/2 && danger / wizPower > 0.5).
  bool commanderInDistress = false;
  if (c.native.wizards) {
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor >= c.world.creatures.size())
        continue;
      const auto &wiz = c.world.creatures[ctrl.actor];
      if (wiz.ai.owner != int(s.owner))
        continue;
      if (!wiz.ai.active || !wiz.ai.health || wiz.block7c != 0u)
        break;
      if (wiz.ai.health * 2u <= wiz.ai.maximumHealth) {
        int wizDanger = 0;
        if (wiz.region >= 0 && std::size_t(wiz.region) < c.native.regions.size()) {
          wizDanger = model::regionDanger(
              wiz, c.native.regions[std::size_t(wiz.region)],
              c.native.regionalRiskPowers);
        }
        const int wizPower =
            (ctrl.actor < c.execution.size() &&
             c.execution[ctrl.actor].combatValue[2] > 0)
                ? c.execution[ctrl.actor].combatValue[2]
                : int(std::max(1u, wiz.ai.maximumHealth));
        if (wizPower > 0 && wizDanger * 2 > wizPower)
          commanderInDistress = true;
      }
      break;
    }
  }
  const auto &evalWorld = groupWorld ? *groupWorld : c.world;
  const bool hasWizards = c.native.wizards.has_value();
  // Exact Chaos.exe 0x00432c59 (G05) & 0x0040ac70 (G07): track per-member active
  // strategic task kind and movement speed for sub-task != 59 skip and group march speed.
  std::vector<unsigned> memberActiveTaskKind(c.world.creatures.size(), 0u);
  if (c.native.wizards) {
    for (const auto &ord : c.native.wizards->strategic.orders) {
      if (ord.complete || ord.kind == 0u)
        continue;
      for (unsigned mSlot : ord.members) {
        if (mSlot < memberActiveTaskKind.size())
          memberActiveTaskKind[mSlot] = ord.kind;
      }
    }
  }
  std::vector<int> actorSpeed(c.world.creatures.size(), 0);
  for (unsigned mSlot : members) {
    if (mSlot < actorSpeed.size())
      actorSpeed[mSlot] = nativeOwnerPlannerActor(c, p, mSlot).speed;
  }
  const auto out = model::executeOwnerSourceGroupTask(
      *g.active, *c.native.ownerKnowledge, tick, s.owner, members, evalWorld,
      raw, net, g.excessPercent, threat, budget, hasWizards,
      commanderInDistress, hasWizards, &actorRanged, &memberActiveTaskKind,
      &actorSpeed);
  if (verify)
    (*visit->verifier)({*before, *g.active, *c.native.ownerKnowledge,
                        c.world, members, raw, net, threat, tick, s.owner,
                        g.excessPercent, initialBudget, budget, out});

  for (unsigned i = 0; i < members.size(); ++i) {
    const auto slot = members[i];
    auto &member = c.world.creatures.at(slot);
    const auto &order = out.orders[i];
    if (member.ai.action == 8)
      continue;
    if (order.stop) {
      auto stop = member.ai.position;
      if (member.ai.motion) {
        const auto &route = c.actions.segments.at(slot);
        need(route.cursor < route.count, "group task stop endpoint");
        stop = route.route.at(route.cursor).position;
      }
      if (member.ai.behavior != 2 || !(member.destination == stop)) {
        c.execution[slot].commandMode = 0;
        commands.move(member, stop);
      }
    } else if (order.kind == model::OwnerHostileOrderKind::target) {
      commands.target(member, order.target);
    } else if (order.kind == model::OwnerHostileOrderKind::move &&
               (member.ai.behavior != 2 ||
                !(member.destination == order.position))) {
      c.execution[slot].commandMode = 0;
      commands.move(member, order.position);
    }
  }

  if (!out.continuing) {
    if (replanning && !g.scheduler)
      replanning->previous->completed = true;
    else if (!g.scheduler) {
      g.active.reset();
      s.active.reset();
      s.activeSerial = 0;
    }
  } else {
    s.active->position = g.active->groups.nodes[g.active->root].position;
    if (!replanning)
      return true;
  }
  return out.continuing;
}

void prepareHostileGroupEvaluator(Continuation &c, NativeOwnerPlanner &s,
                                  NativeOwnerGroupPlanner &g,
                                  NativeCreatureGeometry &geometry,
                                  NativeOwnerReplanning *replanning,
                                  NativeOwnerProposalEvaluation *proposal,
                                  int tick) {
  s.hostileEmitted = false;
  s.candidateReady = false;
  s.candidate = {};
  s.features.clear();
  g.groups = {};
  g.observations = c.native.ownerKnowledge->records[s.owner];
  g.cursor = 0;
  resetGroupProbeState(g);
  g.candidate.reset();

  if (replanning) {
    replanning->prepared = true;
    const bool hostileBlocked =
        (proposal && proposal->strategic &&
         proposal->strategic->blocksHostileKind6)
            ? proposal->strategic->blocksHostileKind6(
                  s.owner, nativeOwnerSourceActors(s))
            : hasActiveStrategicOrderForMembers(c, nativeOwnerSourceActors(s));
    replanning->eligible =
        model::admitOwnerTask6(replanning->admission) && !hostileBlocked;
    if (!replanning->eligible)
      return;
  }

  model::OwnerMemoryGroupServices lower;
  lower.skipUnmergeablePairs = true;
  const reconstruction::CreatureMovementParameters shape{4, 1, 1, 3, 0, 0, 0};
  lower.regional = [&](int a, int b, int &middle) {
    return model::regionalDangerCenter(c.native.regions, a, b, shape,
                                       c.world.dimensions, middle);
  };
  lower.line = [&](auto a, auto b) { return line(geometry, a, b, shape); };
  model::buildOwnerMemoryGroups(g.groups, *c.native.ownerKnowledge, s.owner,
                                tick, true, c.world.dimensions,
                                c.world.relation, lower);
  // 40eff0 kind6 deadline. World/cache epoch production remains a native
  // policy even with the recovered ordinary count-mode caller enabled.
  const int duration = 20 + 2 * int(nativeOwnerSourceActors(s).size());
  need(tick <= std::numeric_limits<int>::max() - duration,
       "group planner deadline overflow");
  if (!replanning)
    (void)model::nextRandom(s.random);
  g.deadline = tick + duration;
}

std::optional<float> scoreHostileGroupCandidate(
    Continuation &c, const NativeCreatureProfile &p,
    const NativeOwnerPlanner &primary, NativeOwnerPlanner &s,
    NativeOwnerGroupPlanner &g, NativeCreatureGeometry &geometry,
    NativeOwnerReplanning *replanning, NativeOwnerProposalEvaluation *proposal,
    unsigned root, const std::vector<unsigned> &members) {
  const auto &node = g.groups.nodes[root];
  std::vector<model::OwnerPlannerActor> enemy;
  std::vector<unsigned> enemySlots;
  for (int key : model::ownerGroupKeys(g.groups, root)) {
    const auto &rows = g.observations;
    auto r = std::find_if(rows.begin(), rows.end(),
                          [&](const auto &v) { return v.memory.key == key; });
    if (r == rows.end() || !r->planning) {
      enemy.clear();
      enemySlots.clear();
      break;
    }
    auto snapshot = *r->planning;
    if (r->memory.actor.region >= 0) {
      model::AutonomousCreature remembered;
      remembered.ai.owner = r->memory.actor.owner;
      remembered.ai.physical = snapshot.physical;
      remembered.ai.bravery = snapshot.bravery;
      remembered.flag104 = snapshot.flag104;
      snapshot.danger = model::regionDanger(
          remembered, c.native.regions.at(unsigned(r->memory.actor.region)),
          c.native.regionalRiskPowers);
    } else {
      snapshot.danger = 0;
    }
    enemy.push_back(snapshot);
    enemySlots.push_back(unsigned(r->memory.actor.slot));
  }
  if (enemy.empty()) {
    resetGroupProbeState(g);
    return {};
  }

  const auto sourceSlots = nativeOwnerSourceActors(s);
  std::vector<model::OwnerPlannerActor> source;
  source.reserve(sourceSlots.size());
  for (auto slot : sourceSlots)
    source.push_back(nativeOwnerPlannerActor(c, p, slot));
  if (replanning)
    replanning->candidateDuration =
        model::ownerTask6Duration(s.random, g.paths.travel);

  std::array<int, 67> prefix{};
  if (c.native.wizards && p.hasSpellAiWeights && source.size() <= 125u &&
      enemy.size() <= 125u) {
    const int lifetime = std::clamp(
        replanning ? replanning->candidateDuration : (200 + g.paths.travel), 0,
        std::numeric_limits<int>::max() - 1);
    const auto world = buildNativeTaskFeatureWorld(c, p, s.owner);
    std::vector<model::OwnerTask6ResourceActor> sourceRes;
    sourceRes.reserve(sourceSlots.size());
    for (auto slot : sourceSlots)
      sourceRes.push_back(buildNativeTaskResourceActor(c, slot, s.owner));
    std::vector<model::OwnerTask6FeatureActor> sourceFeat;
    sourceFeat.reserve(source.size());
    for (std::size_t i = 0; i < source.size(); ++i)
      sourceFeat.push_back({source[i], sourceRes[i]});
    std::vector<model::OwnerTask6ResourceActor> enemyRes;
    enemyRes.reserve(enemySlots.size());
    for (auto slot : enemySlots)
      enemyRes.push_back(buildNativeTaskResourceActor(c, slot, s.owner));
    std::vector<model::OwnerTask6FeatureActor> enemyFeat;
    enemyFeat.reserve(enemy.size());
    for (std::size_t i = 0; i < enemy.size(); ++i)
      enemyFeat.push_back({enemy[i], enemyRes[i]});
    prefix = model::hostileTaskGroupFeaturePrefix(
        sourceFeat, enemyFeat, c.world.dimensions, lifetime, world);
  } else {
    prefix = model::hostileTaskGroupFeatures(source, enemy, c.world.dimensions);
  }

  s.features.assign(prefix.begin(), prefix.end());
  const int destination = node.region;
  const auto &dest = c.native.regions.at(unsigned(destination));
  const bool covered =
      !dest.parameter &&
      !line(geometry,
            {dest.position.x, dest.position.y, c.world.dimensions.z - 1},
            dest.position, {1, 1, 1, 0, 0, 0, 0});
  s.features.insert(
      s.features.end(),
      {int(std::sqrt(static_cast<long double>(node.uncertaintySquared))),
       g.paths.travel, g.paths.auxiliary / int(members.size()),
       g.paths.danger / int(members.size()), int(covered)});
  const auto inference = inferCachedNativeBrainModel(
      primary.model, s.features.data(), s.features.size());
  s.candidateScore = model::ownerTaskValue(
      {{inference[0], inference[1], inference[2]}}, s.weights, s.percent);
  if (!(proposal && proposal->strategic &&
        proposal->strategic->evaluateCandidates)) {
    const float strategicFloor = competingStrategicFloor(
        c, p, s.owner, nativeOwnerSourceActors(s), node.position);
    if (strategicFloor >= s.candidateScore) {
      resetGroupProbeState(g);
      return {};
    }
  } else if (c.native.wizards && c.native.wizards->strategic.enabled &&
             !members.empty()) {
    // Do not let a distant cross-map Kind-6 target (>= 16 tiles) preempt claiming
    // an adjacent unclaimed Place of Power (<= 4 tiles) when OccupyPowerPoint > 0
    // (matches Chaos.exe B_camulos_has_sight parity after Brain 0 initial scan).
    const auto &ws = *c.native.wizards;
    const auto &lead = c.world.creatures.at(members.front());
    const unsigned dTarget = unsigned(std::max(
        std::abs(lead.ai.position.x - node.position.x),
        std::abs(lead.ai.position.y - node.position.y)));
    if (dTarget >= 16u && !ws.strategic.powerPoints.empty()) {
      bool allowOccupy = true;
      for (const auto &ctrl : ws.controllers) {
        if (ctrl.actor < c.world.creatures.size() &&
            c.world.creatures[ctrl.actor].ai.active &&
            c.world.creatures[ctrl.actor].ai.health > 0 &&
            c.world.creatures[ctrl.actor].ai.owner == int(s.owner) &&
            ctrl.spellbook.enabled) {
          allowOccupy = ctrl.spellbook.occupyPowerPoint > 0;
          break;
        }
      }
      if (allowOccupy) {
        for (unsigned pi = 0; pi < ws.strategic.powerPoints.size(); ++pi) {
          const auto &pt = ws.strategic.powerPoints[pi];
          const unsigned dPop = unsigned(std::max(
              std::abs(lead.ai.position.x - pt.x),
              std::abs(lead.ai.position.y - pt.y)));
          if (dPop > 4u)
            continue;
          bool heldOrClaimed = false;
          for (const auto &a : c.world.creatures) {
            if (!a.ai.active || !a.ai.health || a.ai.owner != int(s.owner) ||
                model::isWizardKind(a.ai.kind))
              continue;
            if (std::find(members.begin(), members.end(), a.ai.slot) != members.end())
              continue;
            if (a.ai.position.x == pt.x && a.ai.position.y == pt.y &&
                std::abs(a.ai.position.z - pt.z) <= 1) {
              heldOrClaimed = true;
              break;
            }
          }
          if (!heldOrClaimed) {
            for (const auto &ord : ws.strategic.orders) {
              if (!ord.complete && ws.tick < ord.expires &&
                  ord.owner == s.owner && ord.kind == 8u &&
                  ord.targetIndex == pi) {
                heldOrClaimed = true;
                break;
              }
            }
          }
          if (!heldOrClaimed) {
            resetGroupProbeState(g);
            return {};
          }
        }
      }
    }
  }

  g.candidate = model::OwnerGroupTask{g.groups, root, g.paths.risk};
  s.candidate = {model::ownerGroupKeys(g.groups, root).front(), node.position};
  s.candidateReady = true;
  resetGroupProbeState(g);
  return s.candidateScore;
}

std::optional<float> advanceHostileGroupProbe(
    Continuation &c, const NativeCreatureProfile &p,
    const NativeOwnerPlanner &primary, NativeOwnerPlanner &s,
    NativeOwnerGroupPlanner &g, NativeCreatureGeometry &geometry,
    NativeOwnerReplanning *replanning, NativeOwnerProposalEvaluation *proposal,
    int tick, int &budget) {
  if (replanning && !replanning->eligible)
    return {};
  auto &roots = g.groups.nodes[0].children;
  while (g.cursor < roots.size() && tick <= g.deadline) {
    const auto root = roots[g.cursor];
    const auto &node = g.groups.nodes[root];
    const auto members = g.perMember ? nativeOwnerSourceActors(s)
                                     : std::vector<unsigned>{s.actor};
    need(g.memberCursor < members.size(), "member probe cursor");
    const auto memberSlot = members[g.memberCursor];
    const auto &member = c.world.creatures.at(memberSlot);
    if (member.region < 0 || node.region < 0) {
      ++g.cursor;
      resetGroupProbeState(g);
      continue;
    }
    // Native admission: restart a probe when its friendly origin changes.
    // The original task assumes its search inputs remain stable.
    if (g.from != member.region || g.to != node.region) {
      g.probe = {};
      g.from = member.region;
      g.to = node.region;
    }
    auto services = nativeRegionalServices(c, p, geometry, member);
    model::RegionalQuery query{reconstruction::creature_movement_parameters(
                                   geometry.actor(memberSlot)),
                               true, false, false};
    const auto result = model::advanceOwnerTaskProbe(
        g.probe, c.native.regions, g.from, g.to, query, c.world.dimensions,
        budget, services);
    if (result == model::OwnerTaskProbeResult::pending)
      return {};
    if (result == model::OwnerTaskProbeResult::failed) {
      ++g.cursor;
      resetGroupProbeState(g);
      continue;
    }
    const auto at = std::find_if(
        g.probe.search.records.begin(), g.probe.search.records.end(),
        [&](const auto &v) { return v.node == g.to; });
    need(at != g.probe.search.records.end(), "group probe result missing");
    const auto payload = reconstruction::neighbor_movement(at->movement);
    int risk = 0;
    for (auto id : g.probe.path)
      risk = std::max(risk, services.danger(id));
    model::addOwnerTaskPath(g.paths, payload.accumulated_cost,
                            nativeOwnerPlannerActor(c, p, memberSlot).speed,
                            payload.unknown_18, services.danger(g.to), risk);
    g.probe = {};
    g.from = g.to = -1;
    if (++g.memberCursor < members.size())
      continue;
    ++g.cursor;
    if (auto score = scoreHostileGroupCandidate(
            c, p, primary, s, g, geometry, replanning, proposal, root, members))
      return score;
  }
  s.hostileEmitted = true;
  return {};
}

void commitSelectedGroupTask(Continuation &c, NativeOwnerPlanner &primary,
                             NativeOwnerPlanner &s, NativeOwnerGroupPlanner &g,
                             NativeOwnerReplanning *replanning, int tick) {
  if (replanning && s.selection.reset && s.selection.selected == 0 &&
      model::replaceOwnerTask(
          s.selection.value,
          replanning->previous ? &*replanning->previous : nullptr, tick,
          replanning->policy)) {
    g.active.reset();
    s.active.reset();
    s.activeSerial = 0;
    replanning->previous.reset();
    if (g.scheduler) {
      g.scheduler->pendingExecution = 0;
      g.scheduler->executionComplete = false;
    }
  }
  if (!s.selection.reset || s.selection.selected != 1)
    return;

  auto *passiveStrat =
      findActiveStrategicOrderForMembers(c, nativeOwnerSourceActors(s));
  bool stratAdmitsReplacement = true;
  if (passiveStrat) {
    if (passiveStrat->kind == 8u || passiveStrat->kind == 12u ||
        passiveStrat->kind == 13u || passiveStrat->kind == 14u) {
      stratAdmitsReplacement = false;
    } else {
      model::OwnerPreviousTask stratPrev;
      stratPrev.started = int(passiveStrat->started);
      stratPrev.expires =
          std::max(int(passiveStrat->started) + 1, int(passiveStrat->expires));
      stratPrev.value = std::clamp(passiveStrat->score, -1.0f, 1.0f);
      stratPrev.completed = passiveStrat->complete;
      const model::OwnerReplacementPolicy pol =
          replanning ? replanning->policy : model::OwnerReplacementPolicy{};
      stratAdmitsReplacement = model::replaceOwnerTask(
          std::clamp(s.selection.value, -1.0f, 1.0f), &stratPrev,
          std::max(tick, stratPrev.started), pol);
    }
  }
  if (!stratAdmitsReplacement ||
      (replanning &&
       !model::replaceOwnerTask(
           s.selection.value,
           replanning->previous ? &*replanning->previous : nullptr, tick,
           replanning->policy)))
    return;

  need(g.best.has_value() &&
           primary.nextSerial < std::numeric_limits<unsigned>::max(),
       "group planner selected task");
  if (passiveStrat)
    passiveStrat->complete = true;
  if (replanning) {
    const auto installed = model::installOwnerTask(
        primary.nextSerial, tick, replanning->bestDuration, s.selection.value,
        s.selection.weighted, replanning->policy);
    s.activeSerial = installed.serial;
    replanning->previous = installed.task;
  } else {
    s.activeSerial = primary.nextSerial++;
  }
  g.active = g.best;
  s.active = model::OwnerHostileTask{
      model::ownerGroupKeys(g.active->groups, g.active->root).front(),
      g.active->groups.nodes[g.active->root].position};
  if (g.scheduler) {
    g.scheduler->pendingExecution = 0;
    g.scheduler->executionComplete = false;
  }
}

void planGroupTask(Continuation &c, const NativeCreatureProfile &p,
                   NativeOwnerPlanner &primary, NativeOwnerPlanner &s,
                   NativeOwnerGroupPlanner &g, NativeCreatureGeometry &geometry,
                   NativeOwnerReplanning *replanning,
                   NativeOwnerProposalEvaluation *proposal, bool executeOnly,
                   bool originalFallback, int tick, int &budget) {
  const auto &actor = c.world.creatures.at(s.actor);
  if (!actor.ai.active || !actor.ai.health || actor.ai.owner != int(s.owner))
    return;
  if (executeOnly)
    return;
  if (s.selection.reset && !proposal) {
    s.selection.value = -2;
    s.selection.ties = 0;
    s.selection.selected = -1;
    g.best.reset();
  }

  const bool mixed = c.native.wizards && c.native.wizards->mixed;
  const bool pe32Brain0MultiTick =
      c.native.wizards && c.native.wizards->economy.originalRules &&
      c.native.ownerSources && c.native.ownerSources->expandedPool &&
      proposal && proposal->strategic &&
      proposal->strategic->evaluateCandidates;
  std::vector<NativeStrategicCandidate> strategicCands;
  bool strategicEvaluated = false;
  std::size_t strategicCursor = 0;
  std::optional<NativeStrategicCandidate> strategicLast;

  auto prepare = [&](unsigned evaluator) {
    if (evaluator == MixedCure && proposal && proposal->strategic &&
        proposal->strategic->evaluateCandidates) {
      if (c.native.ownerSources)
        c.native.ownerSources->storage.sources.random = s.random;
      strategicCands = proposal->strategic->evaluateCandidates(
          s.owner, nativeOwnerSourceActors(s), proposal->root);
      if (c.native.ownerSources)
        s.random = c.native.ownerSources->storage.sources.random;
      strategicEvaluated = true;
      strategicCursor = 0;
      strategicLast.reset();
      const bool hasEmergency = std::any_of(
          strategicCands.begin(), strategicCands.end(),
          [](const NativeStrategicCandidate &cand) { return cand.emergency; });
      const bool isDynamicActor =
          (tick >= 2 && c.native.worldSummonGenerations &&
           s.actor < c.native.worldSummonGenerations->size() &&
           (*c.native.worldSummonGenerations)[s.actor] != 0u) ||
          (c.native.wizards->summons > 0u &&
           s.actor < c.native.wizards->usedSummonSlots.size() &&
           c.native.wizards->usedSummonSlots[s.actor] != 0);
      const bool hasPreviousTask =
          (proposal && (proposal->old != nullptr || proposal->rootHasPreviousTask)) ||
          (replanning && replanning->previous.has_value());
      const bool alreadyAtSoleStrategicDest =
          strategicCands.size() == 1u &&
          strategicCands[0].destination == actor.ai.position;
      const bool isFirstBrain0RootScan =
          pe32Brain0MultiTick && proposal->root && isDynamicActor &&
          s.members.size() <= 1u && !hasPreviousTask &&
          !alreadyAtSoleStrategicDest;
      // Exact Chaos.exe Brain 0 (0x0046b5e3 -> 0x00415c40, owner_campaign_candidates.cpp):
      // after Tick-1 unlimited bootstrap (0x0046b598, 0x7fffffff), any freshly deployed
      // or freshly summoned non-wizard AI root spends its initial steady-state Brain 0
      // regional search across ~10 ticks at AI_timelimit/2 before committing non-emergency
      // orders (e.g. Celtic1 Redcap T1->T12, Skeleton T4->T15/T23).
      g.probe.remaining =
          (isFirstBrain0RootScan && !hasEmergency && !strategicCands.empty()) ? 10 : 0;
      return;
    }
    if (evaluator > MixedHostile)
      return;
    if (!evaluator) {
      s.fallbackEmitted = false;
      return;
    }
    prepareHostileGroupEvaluator(c, s, g, geometry, replanning, proposal, tick);
  };

  auto next = [&](unsigned evaluator, int &b) -> std::optional<float> {
    if (evaluator == MixedCure) {
      if (!proposal || !proposal->strategic ||
          !proposal->strategic->evaluateCandidates)
        return {};
      if (pe32Brain0MultiTick && g.probe.remaining > 0) {
        --g.probe.remaining;
        b = 0;
        return {};
      }
      if (!strategicEvaluated) {
        if (c.native.ownerSources)
          c.native.ownerSources->storage.sources.random = s.random;
        strategicCands = proposal->strategic->evaluateCandidates(
            s.owner, nativeOwnerSourceActors(s), proposal->root);
        if (c.native.ownerSources)
          s.random = c.native.ownerSources->storage.sources.random;
        strategicEvaluated = true;
        strategicCursor = 0;
        strategicLast.reset();
      }
      if (strategicCursor < strategicCands.size()) {
        strategicLast = strategicCands[strategicCursor++];
        return std::clamp(strategicLast->score, -1.0f, 1.0f);
      }
      if (!strategicCands.empty() && b > 1)
        --b;
      return {};
    }
    if (evaluator > MixedHostile)
      return {};
    if (!evaluator) {
      if (originalFallback) {
        model::OwnerFallbackCandidate candidate{true, s.fallbackEmitted};
        const auto value = model::nextOwnerFallback(candidate);
        s.fallbackEmitted = candidate.emitted;
        return value;
      }
      if (s.fallbackEmitted || b < 1)
        return {};
      s.fallbackEmitted = true;
      --b;
      return -1.f;
    }
    return advanceHostileGroupProbe(c, p, primary, s, g, geometry, replanning,
                                    proposal, tick, b);
  };

  auto accept = [&](unsigned i) {
    if (i == MixedHostile) {
      g.best = g.candidate;
      if (proposal && proposal->strategic &&
          proposal->strategic->bestCandidate)
        proposal->strategic->bestCandidate->reset();
      if (replanning)
        replanning->bestDuration = replanning->candidateDuration;
    } else if (i == MixedCure && proposal && proposal->strategic) {
      g.best.reset();
      if (proposal->strategic->bestCandidate)
        *proposal->strategic->bestCandidate = strategicLast;
      if (replanning && strategicLast)
        replanning->bestDuration = std::max(1, strategicLast->duration);
    } else {
      g.best.reset();
      if (proposal && proposal->strategic &&
          proposal->strategic->bestCandidate)
        proposal->strategic->bestCandidate->reset();
      if (originalFallback && replanning)
        replanning->bestDuration = model::ownerFallbackDuration();
    }
  };

  model::OwnerTaskSelectionServices services{
      mixed ? unsigned(MixedEvaluatorCount) : 2u,
      true,
      prepare,
      next,
      accept,
      []() {}};
  if (proposal) {
    services.root = proposal->root;
    proposal->changed = model::advanceOwnerTaskReplanning(
        s.selection, budget, s.random, services, proposal->old, tick,
        replanning->policy, proposal->bias, true, proposal->rejectOne);
    return;
  }
  model::advanceOwnerTaskSelection(s.selection, budget, s.random, services);
  commitSelectedGroupTask(c, primary, s, g, replanning, tick);
}

void retireGroupTaskIfExpired(NativeOwnerPlanner &s, NativeOwnerGroupPlanner &g,
                              NativeOwnerReplanning *replanning, int tick) {
  if (replanning->previous &&
      model::retireOwnerTask(*replanning->previous,
                             g.scheduler->executionComplete, tick,
                             replanning->policy)) {
    g.active.reset();
    g.fallbackActive = false;
    s.active.reset();
    s.activeSerial = 0;
    replanning->previous.reset();
    g.scheduler->pendingExecution = 0;
    g.scheduler->executionComplete = false;
  }
}

} // namespace

void validateNativeOwnerGroupPlanner(const Continuation &c,
                                     const NativeOwnerPlanner *value) {
  const auto &s = value ? *value : *c.native.ownerPlanner;
  if (!s.grouped)
    return;
  const auto &g = *s.grouped;
  need(s.selection.reset || s.selection.evaluator != 1 ||
           !g.groups.nodes.empty() ||
           (g.replanning && g.replanning->prepared && !g.replanning->eligible),
       "group planner unprepared hostile evaluator");
  if (g.replanning) {
    const auto &r = *g.replanning;
    if (r.eventInputs) {
      const auto &roots = c.actions.segments.at(s.actor).contributionRoots;
      need(!roots[0] && !roots[1],
           "event planner has duplicate contribution roots");
      const auto &in = c.native.regionalDanger->inputs;
      const int commander = in.commander.at(s.owner);
      need(commander < 0 ||
               c.world.creatures.at(unsigned(commander)).ai.owner ==
                   int(s.owner),
           "event planner commander owner differs");
      for (auto point : in.observationPoints)
        need(point.x >= 0 && point.x < c.world.dimensions.x && point.y >= 0 &&
                 point.y < c.world.dimensions.y && point.z >= 0 &&
                 point.z < c.world.dimensions.z,
             "event planner special cell domain");
    }
    model::validateOwnerReplacementPolicy(r.policy);
    need(r.admission.brain <= 1 && r.candidateDuration >= 0 &&
             r.bestDuration >= 0,
         "group planner replanning domain");
    need(!r.eligible || r.prepared, "group planner admission phase");
    need(r.previous.has_value() == (g.active.has_value() || g.fallbackActive),
         "group planner previous task identity");
    if (r.previous) {
      model::validateOwnerPreviousTask(*r.previous);
      need(unsigned(r.previous->started) <= c.native.tick,
           "group planner task from future");
    }
  }
  need(!g.fallbackActive ||
           (c.native.ownerSources && c.native.ownerSources->driver &&
            !g.active && s.activeSerial),
       "fallback task driver identity");
  if (g.scheduler) {
    need(g.replanning.has_value(), "scheduled planner requires replanning");
    model::validateOwnerTaskScheduler(*g.scheduler, s.activeSerial);
  }
  model::validateOwnerMemoryGroups(g.groups, c.world.dimensions);
  need(g.cursor <= (g.groups.nodes.empty()
                        ? 0
                        : g.groups.nodes[0].children.size()) &&
           g.excessPercent >= 0 && g.excessPercent <= 10000 &&
           g.probe.remaining >= 0 && g.probe.remaining <= 20 &&
           unsigned(g.probe.result) <=
               unsigned(model::OwnerTaskProbeResult::reached),
       "group planner continuation");
  need(g.memberCursor < nativeOwnerSourceActors(s).size() &&
           g.paths.travel >= 0 && g.paths.auxiliary >= 0 &&
           g.paths.auxiliary <= 8000000 && g.paths.danger >= 0 &&
           g.paths.danger <= 8000000 && g.paths.risk >= 0 &&
           g.paths.risk <= 1000000 &&
           (g.perMember ||
            (!g.memberCursor && !g.paths.travel && !g.paths.auxiliary &&
             !g.paths.danger && !g.paths.risk)),
       "group member path continuation");
  need(g.observations.size() <= 125, "group planner snapshot bound");
  std::array<int, 125> snapshotKeys{};
  std::size_t snapshotCount = 0;
  for (const auto &r : g.observations) {
    const auto position = r.memory.actor.position;
    need(position.x >= 0 && position.x < c.world.dimensions.x &&
             position.y >= 0 && position.y < c.world.dimensions.y &&
             position.z >= 0 && position.z < c.world.dimensions.z,
         "group planner observation position");
    need(r.memory.actor.owner >= 0 && r.memory.actor.owner < 8 &&
             r.memory.actor.slot >= 0 &&
             unsigned(r.memory.actor.slot) < c.world.creatures.size() &&
             r.memory.actor.region >= -1 &&
             (r.memory.actor.region < 0 ||
              unsigned(r.memory.actor.region) < c.native.regions.size()),
         "group planner observation reference");
    need(r.memory.key >= 0 &&
             r.planning.has_value() &&
             r.planning->position == r.memory.actor.position,
         "group planner snapshot identity");
    snapshotKeys[snapshotCount++] = r.memory.key;
    model::validateOwnerPlannerActor(*r.planning);
  }
  if (snapshotCount > 1) {
    std::sort(snapshotKeys.begin(), snapshotKeys.begin() + std::ptrdiff_t(snapshotCount));
    for (std::size_t i = 1; i < snapshotCount; ++i)
      need(snapshotKeys[i] != snapshotKeys[i - 1],
           "group planner snapshot identity");
  }
  const auto count = c.native.regions.size();
  auto region = [&](int id) { return id >= 0 && unsigned(id) < count; };
  for (const auto &n : g.groups.nodes)
    need(n.region == -1 || region(n.region), "group planner node region");
  need(g.from == -1 || region(g.from), "group planner origin");
  need(g.to == -1 || region(g.to), "group planner destination");
  const auto &p = g.probe.search;
  if (!p.initialized)
    need(p.dirty && p.records.empty() && p.open.empty() && g.probe.path.empty(),
         "group planner empty search state");
  need(p.open.size() <= 4096 && p.records.size() <= 4096 &&
           g.probe.path.size() <= 4096,
       "group planner search bounds");
  if (p.initialized)
    need(region(p.start) && region(p.destination) && region(p.best) &&
             p.start == g.from && p.destination == g.to,
         "group planner search identity");
  if (p.initialized || !p.records.empty() || !p.open.empty() || !g.probe.path.empty()) {
    std::vector<std::uint8_t> seenRecords(count, 0u);
    for (const auto &r : p.records) {
      need(region(r.node) && (r.predecessor == -1 || region(r.predecessor)) &&
               !seenRecords[unsigned(r.node)],
           "group planner search records");
      seenRecords[unsigned(r.node)] = 1u;
    }
    for (auto r : p.open)
      need(region(r.node) && seenRecords[unsigned(r.node)],
           "group planner search queue");
    if (!g.probe.path.empty()) {
      std::vector<std::uint8_t> seenPath(count, 0u);
      for (auto id : g.probe.path) {
        need(region(id) && seenRecords[unsigned(id)] && !seenPath[unsigned(id)],
             "group planner search path");
        seenPath[unsigned(id)] = 1u;
      }
    }
    if (p.initialized)
      need(seenRecords[unsigned(p.start)] && seenRecords[unsigned(p.best)],
           "group planner search roots");
  }
  for (const auto *task : {&g.candidate, &g.best, &g.active})
    if (*task) {
      model::validateOwnerMemoryGroups((*task)->groups, c.world.dimensions);
      need((*task)->root > 0 && (*task)->root < (*task)->groups.nodes.size() &&
               (*task)->groups.nodes[(*task)->root].memoryKey < 0 &&
               (*task)->risk >= 0 && (*task)->risk <= 1000000,
           "group planner task identity");
      for (const auto &n : (*task)->groups.nodes)
        need(n.region == -1 || region(n.region), "group planner task region");
    }
  need(g.active.has_value() == s.active.has_value(),
       "group planner active identity");
  need(s.candidateReady == g.candidate.has_value(),
       "group planner candidate identity");
}

void updateNativeOwnerGroupPlanner(Continuation &c,
                                   const NativeCreatureProfile &p,
                                   model::OwnedCreatureCommands &commands,
                                   NativeOwnerProposalEvaluation *proposal,
                                   bool executeOnly,
                                   NativeOwnerTaskVisit *visit) {
  auto &primary = *c.native.ownerPlanner;
  auto &s = visit && visit->summon ? *visit->summon : primary;
  auto &g = *s.grouped;
  auto &actor = c.world.creatures.at(s.actor);
  const int tick = int(c.native.tick);
  NativeCreatureGeometry geometry(c, p);
  auto *replanning = g.replanning ? &*g.replanning : nullptr;
  updateNativeOwnerTaskInputs(c, s);
  const bool originalFallback =
      c.native.ownerSources && c.native.ownerSources->driver.has_value();

  auto execute = [&](int &budget) {
    return executeActiveGroupTask(c, p, s, g, replanning, commands, tick, visit,
                                  budget);
  };
  auto plan = [&](int &budget) {
    planGroupTask(c, p, primary, s, g, geometry, replanning, proposal,
                  executeOnly, originalFallback, tick, budget);
  };
  auto cleanup = [&] { retireGroupTaskIfExpired(s, g, replanning, tick); };

  if (proposal) {
    need(proposal->budget, "proposal budget missing");
    plan(*proposal->budget);
    return;
  }
  if (visit) {
    if (visit->cleanup)
      cleanup();
    if (visit->plan) {
      need(visit->budget, "owner planning visit budget");
      plan(*visit->budget);
    }
    if (visit->execute) {
      need(visit->budget, "owner task visit budget");
      visit->continuing = execute(*visit->budget);
    }
    return;
  }
  if (g.scheduler) {
    // Authored native host allocation4, not a recovered World budget producer.
    // Only ordinary direct-root scheduling is admitted here. Pending queues for
    // specialized source controllers and multiple simultaneous tasks excluded.
    model::advanceOwnerTaskScheduler(
        *g.scheduler, tick, 4,
        {cleanup, plan,
         [&] {
           return model::OwnerScheduledTask{
               s.activeSerial,
               replanning->previous ? replanning->previous->expires : 0,
               actor.ai.active && actor.ai.health != 0};
         },
         execute});
  } else {
    int executionBudget = 8;
    const bool continuing = execute(executionBudget);
    if (continuing && !replanning)
      return;
    int planningBudget = 2;
    plan(planningBudget);
  }
}

} // namespace mnm::command_session
