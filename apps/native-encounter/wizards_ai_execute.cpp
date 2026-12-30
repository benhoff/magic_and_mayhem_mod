#include "wizards_internal.hpp"
#include "pe32_dual_owner_brain.hpp"
#include "spell_catalog.hpp"
#include "strategic_ai.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_summon.hpp"
#include "../../reconstruction/creature-ai/wizard_spell_control.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_wizards.hpp"
#include <algorithm>

namespace mnm::encounter::detail {

bool WizardFrame::execute(cs::NativeWizardController &v) {
  auto &p = *v.active;
  // Exact Chaos.exe Kind-59 Mana Reserve Execute (0x0044a3d0: mov al, 1; ret 0xc):
  // hold Brain 1 idle until v.active->expires (40 ticks) without casting or moving.
  if (p.spell == 0u)
    return true;
  auto &wizard = c.world.creatures.at(v.actor);
  auto restoreQueuedWizardOrder = [&]() {
    if (v.actor >= c.execution.size())
      return;
    auto &exec = c.execution[v.actor];
    // Only manually pop & dispatch if our [standLeg, resume] pair has not
    // already been advanced by advanceOrders() on stand arrival.
    if (exec.orders.size() != 2u || exec.queuedFlag != 0u ||
        exec.orders.front().kind != 2u ||
        !(exec.orders.front().destination == p.stand))
      return;
    const auto saved = exec.orders.back();
    exec.orders.clear();
    exec.orderCursor.reset();
    exec.queuedCount = 0u;
    exec.queuedFlag = 0u;
    if (saved.kind == 2u && !(wizard.ai.position == saved.destination)) {
      commands.move(wizard, saved.destination);
    } else if (saved.kind == 3u && saved.target >= 0 &&
               unsigned(saved.target) < c.world.creatures.size() &&
               living(c.world.creatures[unsigned(saved.target)])) {
      commands.target(wizard, saved.target);
    }
  };

  // Exact PE32 brain1 move-to-stand execution (0x0042ed60 -> moveToStand -> atStand -> cast -> restoreOrder):
  // - Summon spells (1..23, owner_campaign_summon.cpp) and direct-target WizardTargetTask
  //   heals/buffs (41 Cure, 42 Blood Lust, 74 Iron Skin, 78 Scythian Bow, 79 Sacrifice,
  //   82 Haste, 83 Excalibur, 84 Ornithopter, 85 Invisibility — owner_campaign_wizard.cpp /
  //   owner_campaign_enchant.cpp) do NOT require standing still (action != 2) when the target
  //   is already in range; only bolts/spheres/ground-aim spells enforce action != 2 at stand.
  const bool directTargetBuffSpell =
      p.spell == 41u || p.spell == 42u || p.spell == 74u || p.spell == 78u ||
      p.spell == 79u || p.spell == 82u || p.spell == 83u || p.spell == 84u ||
      p.spell == 85u;
  const bool inRangeDirectBuff =
      directTargetBuffSpell && p.target < c.world.creatures.size() &&
      living(c.world.creatures[p.target]) &&
      (p.target == v.actor || inRange(v.actor, p.spell, p.target));
  // Exact Chaos.exe owner_campaign_bombardment.cpp (0x00457e60 / 0x00456900):
  // Meteor Shower (34) and Storm Lightning (88) cast directly in-place without
  // stand-walk or action != 2 gating (even while the wizard is walking).
  const bool bombardmentSpell = (p.spell == 34u || p.spell == 88u);
  if (!s.spellMeta.empty() && !p.issued && !cs::isSummonSpell(p.spell) &&
      !inRangeDirectBuff && !bombardmentSpell) {
    const bool isGround = cs::spellTargetsGround(p.spell);
    const bool actorTargeted = !isGround && p.target < c.world.creatures.size();
    if (actorTargeted && !living(c.world.creatures[p.target])) {
      restoreQueuedWizardOrder();
      return false;
    }
    if (!(wizard.ai.position == p.stand)) {
      // If the wizard drifted 1 tile (e.g., during autonomy beh=11 or post-cast
      // defensive movement) for an in-place cast that is STILL in range & clear
      // shot from its current tile, cast from here instead of walking backward.
      const m::Cell aimCell =
          (actorTargeted && p.target < c.world.creatures.size())
              ? c.world.creatures[p.target].ai.position
              : p.aim;
      const unsigned rng = unsigned(std::max(1, s.spells.at(p.spell).range));
      const unsigned curDist = unsigned(
          m::creatureDistance(wizard.ai.position, aimCell, c.world.dimensions));
      const bool needsLos =
          (p.spell == 71u || p.spell == 73u || p.spell == 89u) && actorTargeted;
      const bool hasQueuedStandMove =
          v.actor < c.execution.size() &&
          c.execution[v.actor].orders.size() == 2u &&
          c.execution[v.actor].queuedFlag == 0u &&
          c.execution[v.actor].orders.front().destination == p.stand;
      if (!hasQueuedStandMove &&
          !(s.economy.originalRules && wizard.ai.action == 2u) &&
          !(wizard.ai.behavior == 2u && wizard.destination == p.stand) &&
          curDist <= rng * 2u && (!needsLos || clearShot(v.actor, p.target))) {
        p.stand = wizard.ai.position;
      }
    }
    if (!(wizard.ai.position == p.stand)) {
      if (actorTargeted && p.target != v.actor) {
        const unsigned rng = unsigned(std::max(1, s.spells.at(p.spell).range));
        const unsigned standDist = unsigned(m::creatureDistance(
            p.stand, c.world.creatures[p.target].ai.position,
            c.world.dimensions));
        if (standDist > rng * 2u) {
          restoreQueuedWizardOrder();
          return false;
        }
      }
      const bool autonomousRetreat =
          wizard.ai.behavior == 11u && wizard.substate == 2u;
      if (wizard.ai.behavior != 1u && wizard.ai.behavior != 2u &&
          !autonomousRetreat) {
        restoreQueuedWizardOrder();
        return false;
      }
      if (!wizard.ai.motion &&
          !(wizard.ai.behavior == 2u && wizard.destination == p.stand)) {
        commands.move(wizard, p.stand);
      }
      return true;
    }
    if (wizard.ai.action == 2u &&
        (s.economy.originalRules ||
         (wizard.ai.behavior == 2u && wizard.destination == p.stand)))
      return true;
    if ((p.spell == 71u || p.spell == 73u || p.spell == 89u) &&
        actorTargeted && !clearShot(v.actor, p.target)) {
      restoreQueuedWizardOrder();
      return false;
    }
  }
  if (!s.economy.originalRules && !s.spellMeta.empty() && !p.issued &&
      (cs::isSummonSpell(p.spell) || wizard.ai.position == p.stand) &&
      wizard.ai.behavior == 2u && !(wizard.destination == p.stand) &&
      wait(v.actor, p.spell, 1) == 0) {
    // Cancel leftover retreat/evasion walk so the wizard finishes its current
    // micro-step and casts instead of fleeing until the spell task expires
    // (only needed outside originalRules where a.ai.motion blocks prepare()).
    commands.clear(wizard);
    commands.reset(wizard);
  }

  m::WizardTargetTaskServices lower;
  lower.wait = [&](unsigned a, unsigned spell, unsigned count) {
    return wait(a, spell, count);
  };
  lower.useMana = [&](unsigned a) { useMana(a); };
  lower.prepare = [&](unsigned a, unsigned spell, unsigned target) {
    return prepare(a, spell, target);
  };
  lower.cast = [&](unsigned a, unsigned spell, unsigned target) {
    castSpell(a, spell, target, c.world.creatures.at(target).ai.position);
  };
  lower.blocked = [](unsigned) { return false; };
  bool continuing = true;
  if (p.spell == 41 || p.spell == 42) {
    m::WizardTargetTask task{p.spell, v.actor, p.target, p.issued};
    continuing = m::executeWizardTargetTask(
        task, c.world, s.admission.resource, costs, lower);
    const bool justIssued = !p.issued && task.issued;
    p.issued = task.issued;
    if (!s.spellMeta.empty() && justIssued)
      restoreQueuedWizardOrder();
  } else if (p.spell == 73) {
    m::WizardProjectileTask task{
        {73, v.actor, p.target, p.issued}, p.stand, {0, 0, p.stand}};
    continuing = m::executeWizardProjectileTask(
        task, c.world, s.admission.resource, costs, lower,
        [&](unsigned actor, const auto &after) {
          auto &a = c.world.creatures.at(actor);
          if (after.command == 2 && !(a.ai.position == after.destination) &&
              !a.ai.motion)
            commands.move(a, after.destination);
        });
    const bool justIssued = !p.issued && task.cast.issued;
    p.issued = task.cast.issued;
    if (!s.spellMeta.empty() && (justIssued || !continuing))
      restoreQueuedWizardOrder();
  } else if (s.mixed && cs::isSummonSpell(p.spell) && p.spell != 22u && !p.issued) {
    m::CampaignSummonTask task;
    task.caster = v.actor;
    task.winner = m::CampaignSummonChoice{p.spell, p.summonWait};
    m::CampaignSummonExecutionState execution;
    m::CampaignSummonExecutionServices summonServices;
    summonServices.actor = [&](unsigned slot) {
      const auto &a = c.world.creatures.at(slot);
      m::CampaignSummonActor row;
      row.position = a.ai.position;
      row.finePosition = a.finePosition;
      row.manaFixed = s.admission.resource.at(slot);
      // This encounter's summon provider places the creature near its caster.
      row.castAtCaster = true;
      return row;
    };
    summonServices.wait = [&](unsigned a, unsigned spell, unsigned count) {
      const int ready = wait(a, spell, count);
      return ready ? ready : prepare(a, spell, a);
    };
    summonServices.cost = [&](unsigned spell) { return costs.at(spell); };
    summonServices.useManaItem = [&](unsigned a) { useMana(a); };
    summonServices.submit = [&](const m::CampaignSummonCast &cast) {
      const auto &casterRef = c.world.creatures[v.actor];
      const bool selfAimPlan = (p.aim == p.stand);
      const m::Cell summonDest =
          (!s.spellMeta.empty() && !selfAimPlan)
              ? p.aim
              : casterRef.ai.position;
      // Exact Chaos.exe 0x00442764..0x00442e65 (TaskKind15::ExecuteSummon):
      // self-centered AI summon passes caster.finePosition (x*32, y*32, fineZ)
      // to CastSpell, not tile center (x*32+16, y*32+16, z*16+8) — which avoids
      // collapsing dx==dy==0 into the vertical floor-voxel check on partial-height tiles.
      const std::optional<m::Cell> fineAim =
          (summonDest == casterRef.ai.position)
              ? std::optional<m::Cell>(casterRef.finePosition)
              : std::nullopt;
      castSpell(cast.caster, cast.spell, v.actor, summonDest, fineAim);
    };
    continuing = m::executeCampaignSummonTask(task, execution, int(s.tick),
                                              summonServices);
    p.issued = task.issued;
    if (!s.spellMeta.empty() && p.issued && s.tick > p.started && p.expires > p.started) {
      const unsigned plannedLife = p.expires - p.started;
      p.expires = std::max(p.expires, s.tick + plannedLife);
    }
    if (c.native.ownerSources && !s.spellMeta.empty() && p.issued)
      cs::updateNativeWorldPlannerSources(c);
  } else if (!p.issued) {
    const unsigned ready = unsigned(wait(v.actor, p.spell, 1));
    if (ready == 0) {
      if (s.admission.resource.at(v.actor) < costs.at(p.spell) * 256u)
        useMana(v.actor);
      const bool isGround = cs::spellTargetsGround(p.spell);
      const unsigned prepTarget =
          (cs::isSummonSpell(p.spell) || isGround) ? v.actor : p.target;
      if (prepare(v.actor, p.spell, prepTarget) == 0) {
        const m::Cell aim =
            (!isGround && !cs::isSummonSpell(p.spell) &&
             p.target < c.world.creatures.size())
                ? c.world.creatures.at(p.target).ai.position
                : p.aim;
        castSpell(v.actor, p.spell, p.target, aim);
        if (!v.pendingCast)
          restoreQueuedWizardOrder();
        if (c.native.ownerSources && !s.spellMeta.empty())
          cs::updateNativeWorldPlannerSources(c);
        p.issued = true;
        // If caster animation/prepare delayed execution past p.started, preserve
        // the full post-cast PE32 task lifetime so consecutive casts stay paced.
        if (!s.spellMeta.empty() && s.tick > p.started && p.expires > p.started) {
          const unsigned plannedLife = p.expires - p.started;
          p.expires = std::max(p.expires, s.tick + plannedLife);
        }
        // Exact Chaos.exe brain1 spell task execution (owner_campaign_wizard.cpp,
        // owner_campaign_summon.cpp, owner_campaign_teleport.cpp, etc.):
        // execute returns true after issuing so the spell task holds until its
        // PE32 expires tick, preventing multi-spell-per-second mana dumps.
        continuing = !s.spellMeta.empty();
      }
    }
  } else if (!s.spellMeta.empty() && p.issued) {
    // Exact Kind-54 Group Haste multi-target queue (owner_campaign_group_haste.cpp:122-144):
    // after the 10-tick inter-cast cooldown, continue casting Haste (82) on the next
    // moving unhurried owned ally in range within the same task lifetime.
    if (p.spell == 82u && s.tick >= p.started + 11u &&
        wait(v.actor, 82u, 1) == 0 && !v.pendingCast) {
      const unsigned hRng = unsigned(std::max(1, s.spells.at(82u).range));
      for (unsigned oid = 0; oid < c.world.creatures.size(); ++oid) {
        if (oid == p.target)
          continue;
        const auto &other = c.world.creatures[oid];
        const bool otherMoving =
            (other.ai.behavior == 2u || other.ai.behavior == 11u ||
             other.ai.behavior == 13u) &&
            !(other.destination == other.ai.position);
        if (!living(other) || other.ai.owner != wizard.ai.owner ||
            !otherMoving || other.block7c)
          continue;
        if (oid >= c.maintenance.size() || c.maintenance[oid].status778 != 0u)
          continue;
        bool alreadyPending = false;
        for (const auto &ef : s.effects) {
          if (ef.active && ef.spell == 82u && ef.extended &&
              ef.extended->target == oid) {
            alreadyPending = true;
            break;
          }
        }
        if (alreadyPending)
          continue;
        if (unsigned(m::creatureDistance(wizard.ai.position, other.ai.position,
                                         c.world.dimensions)) > hRng * 2u)
          continue;
        if (s.admission.resource.at(v.actor) < costs.at(82u) * 256u)
          useMana(v.actor);
        if (prepare(v.actor, 82u, oid) == 0) {
          castSpell(v.actor, 82u, oid, other.ai.position);
          p.target = oid;
          p.aim = other.ai.position;
          p.started = s.tick;
          if (c.native.ownerSources)
            cs::updateNativeWorldPlannerSources(c);
        }
        break;
      }
    }
    // Hold issued brain1 task until v.active->expires is retired by cleanupMixedWizards().
    return true;
  }
  const bool holdIssuedFullSpell = !s.spellMeta.empty() && p.issued;
  return continuing && (holdIssuedFullSpell || (!cs::isSummonSpell(p.spell) || !p.issued)) &&
         (holdIssuedFullSpell || (!(!s.spellMeta.empty()) || !p.issued));
}

void WizardFrame::retire(cs::NativeWizardController &v) {
  if (!s.spellMeta.empty() && v.active && !v.pendingCast &&
      v.actor < c.world.creatures.size() && living(c.world.creatures[v.actor]) &&
      v.actor < c.execution.size()) {
    auto &wizard = c.world.creatures[v.actor];
    auto &exec = c.execution[v.actor];
    const bool hasUnpoppedPair =
        exec.orders.size() == 2u && exec.queuedFlag == 0u &&
        exec.orders.front().kind == 2u &&
        exec.orders.front().destination == v.active->stand;
    const bool hasPausedResume =
        wizard.ai.behavior == 1u && exec.orders.size() == 1u &&
        exec.queuedFlag == 0u;
    if (hasUnpoppedPair || hasPausedResume) {
      const auto saved = exec.orders.back();
      exec.orders.clear();
      exec.orderCursor.reset();
      exec.queuedCount = 0u;
      exec.queuedFlag = 0u;
      if (saved.kind == 2u && !(wizard.ai.position == saved.destination)) {
        commands.move(wizard, saved.destination);
      } else if (saved.kind == 3u && saved.target >= 0 &&
                 unsigned(saved.target) < c.world.creatures.size() &&
                 living(c.world.creatures[unsigned(saved.target)])) {
        commands.target(wizard, saved.target);
      }
    }
  }
  v.active.reset();
  v.executionComplete = false;
  increment(s.retirements);
}

void WizardFrame::clearSelection(cs::NativeWizardController &v) {
  v.best.reset();
  v.candidate.reset();
  v.selection = {};
  v.cursor = 0;
}

void WizardFrame::maintainWizardStrategicDefense(cs::NativeWizardController &v) {
  if (!s.strategic.enabled || v.actor >= c.world.creatures.size())
    return;
  const auto &w = c.world.creatures[v.actor];
  if (!living(w) || w.ai.owner < 0 || w.ai.owner >= 8 ||
      c.world.human.at(unsigned(w.ai.owner)) ||
      c.environment.ownerController.at(unsigned(w.ai.owner)) < 0) {
    cancelWizardStrategicDefense(c, v.actor);
    return;
  }

  bool walkingToSpellStand =
      v.active && !v.active->issued && !(w.ai.position == v.active->stand);

  // 1. Emergency Kind 13 AoE hazard override: if the wizard is standing inside
  //    a hostile AoE hazard and not mid-windup, abort any unissued walk-to-stand
  //    spell so the wizard escapes immediately instead of walking through fire.
  if (!v.pendingCast && wizardNeedsEmergencyHazardEscape(c, v.actor)) {
    if (const auto emerg =
            evaluateBestWizardStrategicDefense(c, profile, v.actor);
        emerg && emerg->emergency) {
      if (walkingToSpellStand) {
        if (v.actor < c.execution.size()) {
          auto &exec = c.execution[v.actor];
          if (exec.orders.size() == 2u && exec.queuedFlag == 0u &&
              exec.orders.front().kind == 2u &&
              exec.orders.front().destination == v.active->stand) {
            exec.orders.clear();
            exec.orderCursor.reset();
            exec.queuedCount = 0u;
          }
        }
        v.active.reset();
        v.executionComplete = false;
        increment(s.retirements);
        walkingToSpellStand = false;
      }
      (void)installWizardStrategicDefense(c, profile, commands, v.actor, *emerg);
    }
  }

  // 2. Maintain and execute any active wizard defensive/evasion order, pausing
  //    movement while casting windup, walking to a higher-priority brain1 stand,
  //    or stopping to execute an affordable unissued in-place spell.
  const bool hasReadyUnissuedSpell =
      v.active && !v.active->issued &&
      v.active->spell < s.admission.spells.size() &&
      v.actor < s.admission.resource.size() &&
      s.admission.resource[v.actor] >=
          s.admission.spells[v.active->spell].cost * 256u;
  const bool pauseMovementForCast =
      v.pendingCast.has_value() || walkingToSpellStand || hasReadyUnissuedSpell;
  cleanupAndExecuteWizardStrategicDefense(c, profile, commands, v.actor,
                                          pauseMovementForCast);

  // 3. When the wizard is not about to run unified select() on this tick (e.g.,
  //    during a post-cast pacing hold v.active->issued, a 40-tick Brain 1
  //    ManaReserve hold, or before v.nextThink), keep running Brain 0 strategic
  //    movement/defense independently of Brain 1 (Chaos.exe 0x0051ed96 Brain 0
  //    vs 0x0051edc2 Brain 1).
  if (!pauseMovementForCast && (v.active.has_value() || s.tick < v.nextThink)) {
    const unsigned cadence = std::max(
        1u, unsigned(profile.aiDecisionProfile.effectiveCadenceTicks(4u)));
    const bool pe32Brain0Wizard =
        s.economy.originalRules && c.native.ownerSources &&
        c.native.ownerSources->expandedPool;
    const bool isManaReserveHold =
        v.active && v.active->spell == 0u && v.active->issued;
    if (s.tick % cadence == (1u % cadence)) {
      bool allowPassive = false;
      if (pe32Brain0Wizard && isManaReserveHold && s.tick > 2u) {
        bool hasOwnedSquad = false;
        for (const auto &other : c.world.creatures) {
          if (other.ai.slot != v.actor && living(other) &&
              other.ai.owner == w.ai.owner && !m::isWizardKind(other.ai.kind)) {
            hasOwnedSquad = true;
            break;
          }
        }
        bool manaStarved = false;
        if (v.actor < s.admission.resource.size()) {
          const unsigned res = s.admission.resource.at(v.actor);
          if (res == 0u) {
            manaStarved = true;
          } else if (v.spellbook.enabled) {
            unsigned minCostFp8 = UINT32_MAX;
            for (unsigned sp = 0u;
                 sp < v.spellbook.innateSpells.size() &&
                 sp < s.admission.spells.size();
                 ++sp) {
              if (!v.spellbook.innateSpells[sp])
                continue;
              const unsigned cost = s.admission.spells[sp].cost;
              if (cost > 0u)
                minCostFp8 = std::min(minCostFp8, cost * 256u);
            }
            if (minCostFp8 != UINT32_MAX && res < minCostFp8)
              manaStarved = true;
          }
        }
        allowPassive = !hasOwnedSquad || manaStarved;
      }
      if (const auto def = evaluateBestWizardStrategicDefense(
              c, profile, v.actor, allowPassive,
              pe32Brain0Wizard && isManaReserveHold)) {
        (void)installWizardStrategicDefense(c, profile, commands, v.actor, *def);
      }
    } else if (pe32Brain0Wizard && isManaReserveHold && s.tick > 1u) {
      // Exact Chaos.exe Brain 0 (0x0042888a): during Brain 1's 40-tick
      // ManaReserve hold, Brain 0 still sweeps idle wizard sources every tick
      // (TaskKind 0 fallback ConsiderCandidate draw on shared 0x006a29d8) while
      // heavier multi-tick regional probes complete on the 4-tick cadence above.
      (void)m::nextRandom(c.native.ownerSources->storage.sources.random);
    }
  }
}

void WizardFrame::tickWizardScriptedActions(cs::NativeWizardController &v) {
  // Exact Chaos.exe 0x00592e42..0x00592e60 (1-2KB #07 G07): advance valid
  // .wzd ACTION_01..10 scripted wizard action countdowns for living AI wizards.
  if (v.actor >= profile.wizardScriptedActions.size() ||
      v.actor >= c.world.creatures.size())
    return;
  const auto &actions = profile.wizardScriptedActions[v.actor];
  if (actions.empty())
    return;
  auto &wiz = c.world.creatures[v.actor];
  if (!living(wiz) || wiz.ai.owner < 0 || wiz.ai.owner >= 8 ||
      c.world.human.at(unsigned(wiz.ai.owner)))
    return;
  const auto dims = c.world.dimensions;
  for (const auto &act : actions) {
    if (!act.valid || act.slot < 1u || act.slot > v.scriptedActionTimers.size())
      continue;
    auto &rt = v.scriptedActionTimers[act.slot - 1u];
    if (!rt.valid || rt.completed || rt.remainingActions == 0)
      continue;
    if (act.dependency >= 1 && act.dependency <= int(v.scriptedActionTimers.size())) {
      if (!v.scriptedActionTimers[unsigned(act.dependency - 1)].completed)
        continue;
    }
    if (act.beginTime > 0 && int(s.tick) < act.beginTime * 17)
      continue;
    if (act.endTime > 0 && int(s.tick) > act.endTime * 17) {
      rt.completed = true;
      continue;
    }
    if (act.health > 0 && int(wiz.ai.health) > act.health)
      continue;
    if (act.mana > 0 && v.actor < s.admission.resource.size() &&
        int(s.admission.resource[v.actor] >> 8) < act.mana)
      continue;
    if (rt.countdownTicks > 0) {
      --rt.countdownTicks;
      continue;
    }
    bool executed = false;
    if (act.spellType > 0 && act.spellType < 104 && !v.pendingCast &&
        (!s.economy.originalRules || wiz.ai.action != 14u)) {
      const unsigned spell = unsigned(act.spellType);
      m::Cell aimCell = wiz.ai.position;
      if (act.xTargetPosition != 0 || act.yTargetPosition != 0) {
        aimCell = {std::clamp(act.xTargetPosition, 0, std::max(0, dims.x - 1)),
                   std::clamp(act.yTargetPosition, 0, std::max(0, dims.y - 1)),
                   std::clamp(act.zTargetPosition, 0, std::max(0, dims.z - 1))};
      }
      unsigned targetSlot = v.actor;
      if (act.spellTargetId >= 0 &&
          unsigned(act.spellTargetId) < c.world.creatures.size() &&
          living(c.world.creatures[unsigned(act.spellTargetId)])) {
        targetSlot = unsigned(act.spellTargetId);
        if (act.xTargetPosition == 0 && act.yTargetPosition == 0)
          aimCell = c.world.creatures[targetSlot].ai.position;
      }
      const unsigned castsBefore = s.casts;
      castSpellImmediate(v.actor, spell, targetSlot, aimCell);
      if (s.casts > castsBefore) {
        executed = true;
      }
    } else if (act.xPosition != 0 || act.yPosition != 0) {
      const m::Cell dest{std::clamp(act.xPosition, 0, std::max(0, dims.x - 1)),
                         std::clamp(act.yPosition, 0, std::max(0, dims.y - 1)),
                         std::clamp(act.zPosition, 0, std::max(0, dims.z - 1))};
      if (!(wiz.ai.position == dest))
        commands.move(wiz, dest);
      executed = true;
    }
    if (executed) {
      rt.countdownTicks = std::max(1, act.waitingTimeTicks);
      if (rt.remainingActions > 0) {
        --rt.remainingActions;
        if (rt.remainingActions == 0)
          rt.completed = true;
      }
      break;
    }
  }
}

void WizardFrame::cleanupMixedWizards() {
  for (auto &v : s.controllers) {
    const bool alive = living(c.world.creatures.at(v.actor));
    if (!alive)
      clearSelection(v);
    if (alive)
      tickWizardScriptedActions(v);
    if (!v.active) {
      maintainWizardStrategicDefense(v);
      continue;
    }
    m::OwnerPreviousTask task;
    task.started = int(v.active->started);
    task.expires = int(v.active->expires);
    task.value = v.active->score;
    if (!alive || m::retireOwnerTask(task, v.executionComplete, int(s.tick), {})) {
      const bool finished = v.executionComplete;
      retire(v);
      if (finished)
        v.nextThink = s.tick + aiThinkDelay(c.world.creatures.at(v.actor).ai.owner);
    }
    maintainWizardStrategicDefense(v);
  }
}

void WizardFrame::planMixedWizard(unsigned actor, int &budget) {
  auto &v = controller(actor);
  const auto &a = c.world.creatures.at(actor);
  if (!v.active && s.tick >= v.nextThink && living(a) &&
      !c.world.human.at(unsigned(a.ai.owner)))
    select(v, budget);
}

std::vector<unsigned> WizardFrame::mixedWizardTasks() const {
  std::vector<unsigned> tasks;
  for (const auto &v : s.controllers)
    if (v.active)
      tasks.push_back(v.active->serial);
  return tasks;
}

void WizardFrame::executeMixedWizard(unsigned serial, int &budget) {
  for (auto &v : s.controllers)
    if (v.active && v.active->serial == serial && !v.executionComplete &&
        s.tick < v.active->expires && living(c.world.creatures.at(v.actor))) {
      --budget;
      v.executionComplete = !execute(v);
      return;
    }
}

void WizardFrame::runMixed() {
  brain1UnitsLeft = 7;
  Pe32DualOwnerBrain *activeBrain =
      c.native.dualOwnerBrainRuntime
          ? static_cast<Pe32DualOwnerBrain *>(c.native.dualOwnerBrainRuntime.get())
          : profile.pe32DualOwnerBrain.get();
  if (activeBrain) {
    Pe32DualBrainCastCallbacks cb;
    cb.wait = [&](unsigned actor, unsigned spell, unsigned count) {
      return wait(actor, spell, count);
    };
    cb.prepare = [&](unsigned actor, unsigned spell, unsigned target) {
      return prepare(actor, spell, target);
    };
    cb.useMana = [&](unsigned actor) { useMana(actor); };
    cb.clearShot = [&](unsigned source, unsigned target) {
      return clearShot(source, target);
    };
    cb.spellCost = [&](unsigned spell) {
      return spell < costs.size() ? costs[spell] : 0u;
    };
    cb.castSpell = [&](unsigned caster, unsigned spell, unsigned target,
                       m::Cell aim, std::optional<m::Cell> fineAim) {
      castSpell(caster, spell, target, aim, fineAim);
    };
    cb.fundCast = [&](unsigned caster, std::uint32_t fixedPointMana) {
      if (caster < s.admission.resource.size()) {
        const unsigned whole = fixedPointMana >> 8u;
        for (auto &ctrl : s.controllers) {
          if (ctrl.actor == caster && ctrl.maximumMana < whole) {
            ctrl.maximumMana = whole;
            break;
          }
        }
        if (s.admission.resource[caster] < fixedPointMana)
          s.admission.resource[caster] = fixedPointMana;
      }
    };
    activeBrain->step(c, profile, commands, fx, &cb);
    return;
  }
  if (c.native.ownerSources) {
    cs::NativeWizardSourceServices wizard{
        [&] { cleanupMixedWizards(); },
        [&](unsigned actor, int &budget) { planMixedWizard(actor, budget); },
        [&] { return mixedWizardTasks(); },
        [&](unsigned serial, int &budget) { executeMixedWizard(serial, budget); },
        std::nullopt};
    if (s.strategic.enabled)
      wizard.strategic =
          buildNativeStrategicSourceServices(c, profile, commands, fx);
    cs::updateNativeOwnerBrain(c, profile.native, commands, fx.verifyOwnerTask, &wizard);
    return;
  }
  auto &planner = *c.native.ownerPlanner;
  auto &mixed = *s.mixed;
  auto *summons = c.native.mixedSummonSources
                      ? &*c.native.mixedSummonSources
                      : nullptr;
  auto ordinary = [&](unsigned source) -> cs::NativeOwnerPlanner * {
    if (source == planner.actor)
      return &planner;
    if (summons)
      for (auto &summon : *summons)
        if (summon.actor == source)
          return &summon;
    return nullptr;
  };
  auto visit = [&](cs::NativeOwnerTaskVisit request) {
    cs::updateNativeOwnerGroupPlanner(c, profile.native, commands, nullptr,
                                      !request.plan, &request);
    return request.continuing;
  };
  m::OwnerSourceStorage roots;
  roots.pendingRoots = std::move(mixed.pendingRoots);
  m::OwnerBrainDriverServices lower;
  lower.cleanup = [&] {
    cs::NativeOwnerTaskVisit cleanup;
    cleanup.cleanup = true;
    visit(cleanup);
    if (summons) {
      const auto retired = std::remove_if(summons->begin(), summons->end(), [&](auto &summon) {
        if (!living(c.world.creatures.at(summon.actor)) &&
            !c.native.worldSummonGenerations) {
          auto &pending = roots.pendingRoots;
          pending.erase(std::remove(pending.begin(), pending.end(), summon.actor),
                        pending.end());
          return true;
        }
        cleanup.summon = &summon;
        visit(cleanup);
        return false;
      });
      summons->erase(retired, summons->end());
    }
    cleanupMixedWizards();
  };
  lower.snapshot = [](bool) {}; // Evaluators own their saved sweep inputs.
  lower.sources = [&] {
    std::vector<unsigned> sources;
    if (summons)
      for (auto v = summons->rbegin(); v != summons->rend(); ++v)
        if (const auto &a = c.world.creatures.at(v->actor);
            living(a) && a.ai.owner >= 0 && a.ai.owner < 8 &&
            c.environment.ownerController.at(unsigned(a.ai.owner)) >= 0)
          sources.push_back(v->actor);
    for (auto v = s.controllers.rbegin(); v != s.controllers.rend(); ++v)
      if (const auto &a = c.world.creatures.at(v->actor);
          living(a) && !c.world.human.at(unsigned(a.ai.owner)))
        sources.push_back(v->actor);
    if (living(c.world.creatures.at(planner.actor)))
      sources.push_back(planner.actor);
    return sources;
  };
  lower.hasTask = [&](unsigned source) {
    const auto *p = ordinary(source);
    return p ? p->activeSerial != 0 : controller(source).active.has_value();
  };
  lower.plan = [&](unsigned source, bool, int &budget) {
    if (auto *p = ordinary(source)) {
      cs::NativeOwnerTaskVisit request;
      request.plan = true;
      request.budget = &budget;
      request.summon = p == &planner ? nullptr : p;
      visit(request);
    } else
      planMixedWizard(source, budget);
  };
  lower.tasks = [&] {
    auto tasks = mixedWizardTasks();
    if (planner.activeSerial)
      tasks.push_back(planner.activeSerial);
    if (summons)
      for (const auto &summon : *summons)
        if (summon.activeSerial && living(c.world.creatures.at(summon.actor)))
          tasks.push_back(summon.activeSerial);
    std::sort(tasks.begin(), tasks.end());
    return tasks;
  };
  lower.execute = [&](unsigned serial, int &budget) {
    auto *p = serial == planner.activeSerial ? &planner : nullptr;
    if (!p && summons)
      for (auto &summon : *summons)
        if (serial == summon.activeSerial) {
          p = &summon;
          break;
        }
    if (p) {
      auto &group = *p->grouped;
      if (!group.scheduler->executionComplete &&
          int(s.tick) < group.replanning->previous->expires) {
        cs::NativeOwnerTaskVisit request;
        request.execute = true;
        request.budget = &budget;
        request.verifier = &fx.verifyOwnerTask;
        request.summon = p == &planner ? nullptr : p;
        group.scheduler->executionComplete = !visit(request);
      }
      return;
    }
    executeMixedWizard(serial, budget);
  };
  // The native encounter supplies its former per-source planning allocations
  // to one count-mode driver. Wizard execution visits cost one host unit.
  const int total = 4 + 2 * int(s.planningAllocation * s.controllers.size());
  m::advanceOwnerBrainDriver(mixed.driver, roots, total, lower);
  mixed.pendingRoots = std::move(roots.pendingRoots);
}

} // namespace mnm::encounter::detail
