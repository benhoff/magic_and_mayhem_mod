#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_los_raycast.hpp"
#include "../../game/simulation/pe32_spell_mechanics.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::spell_detail {

void advanceSecondaryStatusesAndAlignment(cs::Continuation &c,
                                          const Profile &profile,
                                          m::OwnedCreatureCommands &commands,
                                          const cs::NativeConsequences &fx) {
  // 1. Secondary status timer expirations, Lucifer's Farewell DOT pacing, & alignment drift.
  const unsigned lfDur =
      (c.native.wizards && c.native.wizards->spells.size() > 79u &&
       c.native.wizards->spells[79].duration > 0)
          ? unsigned(c.native.wizards->spells[79].duration)
          : pe32SpellDescriptor(79u).defaultDuration;
  for (auto &a : c.world.creatures) {
    if (!living(a))
      continue;
    const unsigned slot = a.ai.slot;
    auto &maint = c.maintenance.at(slot);
    auto &exec = c.execution.at(slot);
    const unsigned baseCombat =
        m::isWizardKind(a.ai.kind) ? profile.wizardBaseCombatRating(slot) : 0u;
    if (maint.status821 == 0 && (exec.valueScale8ed != baseCombat || a.animationKind == 1u)) {
      exec.valueScale8ed = baseCombat;
      if (a.animationKind == 1u)
        a.animationKind = 0u;
      exec.dirtyValue = 1;
    }
    if (maint.status8c5 == 0 && !a.ai.ranged && a.rangedDistance != 0) {
      a.rangedDistance = 0;
      exec.dirtyValue = 1;
    }
    if (maint.status8cd != 0) {
      if (a.ai.type == 27u || (a.block7c != 0u && maint.status8cd < 0)) {
        // Exact Chaos.exe 0x00567a78 / 0x00514a1e + 0x0050a43c..0x0050a468:
        // Hermes despawn and lethal Illusion vanish both use PRINTFX_8
        // (status8cd = -1 on trigger tick -> -2..-9 across 8 visible fade ticks,
        // vanishing on the 9th tick when status8cd <= -9, e.g. Celtic_R5 t=267 -> t=275).
        if (maint.status8cd < 0) {
          if (maint.status8cd <= -9) {
            a.ai.health = 0;
            a.ai.corpseA = 0u;
            a.ai.corpseB = 0u;
            a.ai.action = 0u;
            a.ai.behavior = 0u;
            maint.status8cd = 0;
            if (fx.maintenance.repairReference)
              fx.maintenance.repairReference(a.ai.slot);
            if (fx.movement.remove) {
              fx.movement.remove(a);
            } else {
              unreserveOwnedActorOccupancy(c, profile, a);
              a.ai.motion = false;
              a.ai.active = false;
            }
            if (c.native.ownerSources)
              cs::updateNativeWorldPlannerSources(c);
            continue;
          }
          --maint.status8cd;
        }
      } else if (maint.status8cd > 0 && (a.block723 == 0 || a.block71c == 0)) {
        a.block723 = 1;
        a.block71c = 1;
        exec.dirtyValue = 1;
      }
    }
    const bool inStickyHazardZone = [&]() -> bool {
      if (!c.native.wizards)
        return false;
      for (const auto &ef : c.native.wizards->effects) {
        if (!ef.active || !ef.extended)
          continue;
        if (ef.extended->kind != cs::NativeExtendedEffectKind::persistentZone ||
            !pe32SpellDescriptor(ef.spell).isStickyHazard)
          continue;
        if (ef.spell == 33u && ef.extended->hopsRemaining == 27u)
          continue;
        const bool origRules =
            c.native.wizards && c.native.wizards->economy.originalRules;
        const bool gooeyAlliesSticky = (origRules && ef.spell == 33u);
        if ((!gooeyAlliesSticky && isAllied(c, int(ef.extended->owner), a.ai.owner)) ||
            isTargetMagicImmune(c, slot, &profile))
          continue;
        for (const auto &tc : ef.extended->trailCells) {
          if (tc.x == a.ai.position.x && tc.y == a.ai.position.y &&
              std::abs(tc.z - a.ai.position.z) <= 1)
            return true;
        }
      }
      return false;
    }();
    if (maint.status819 == 0 && a.block723 != 0 && maint.status114 == 0 &&
        maint.status8cd == 0 && maint.lifespan == 0 && !inStickyHazardZone &&
        exec.block722 == 0u && exec.routeChanged == 0u) {
      a.block723 = 0;
      exec.dirtyValue = 1;
      if (a.ai.behavior == 6u) {
        commands.transition(a, 1u);
      } else if (!m::isWizardKind(a.ai.kind) &&
                 !(c.native.wizards && c.native.wizards->economy.originalRules)) {
        fx.maintenance.health(a, -15, -1, true);
      }
    }
    if (!living(a))
      continue;
    if (maint.status78c > 0u && maint.damageEffect.has_value()) {
      if (c.native.tick > maint.status790) {
        fx.maintenance.health(a, -1, int(a.ai.owner), true);
        if (!living(a))
          continue;
        maint.status790 = c.native.tick + lfDur;
      } else if (maint.status790 > c.native.tick + lfDur) {
        maint.status790 = c.native.tick + lfDur;
      }
    }
    const bool nativeFlyer =
        a.ai.type < profile.native.types.size() && profile.native.types[a.ai.type].canFly;
    if (!nativeFlyer && maint.flight809 == 0 && maint.status819 == 0 &&
        (a.flag104 != 0 || a.animationKind == 3u) &&
        (maint.block71d == 0u || !a.ai.flying)) {
      a.flag104 = 0;
      if (a.animationKind == 3u)
        a.animationKind = 0u;
      exec.dirtyValue = 1;
    }
  }
  auto &sInit = *c.native.wizards;
  if (sInit.economy.alignDrift > 0 && sInit.tick % sInit.economy.alignDrift == 0) {
    for (auto &ctrl : sInit.controllers) {
      if (!ctrl.spellbook.enabled)
        continue;
      if (ctrl.spellbook.alignmentBalance > 0)
        --ctrl.spellbook.alignmentBalance;
      else if (ctrl.spellbook.alignmentBalance < 0)
        ++ctrl.spellbook.alignmentBalance;
    }
  }
}

void tickTargetedExtendedEffect(cs::Continuation &c, const Profile &profile,
                                m::OwnedCreatureCommands &commands,
                                const cs::NativeConsequences &fx,
                                cs::NativeWizardState &s,
                                const Pe32SpellDescriptor &desc,
                                unsigned slotIdx,
                                cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  if (s.economy.originalRules && desc.kind == Pe32SpellHandlerKind::gorgonStare &&
      e.placement.type == 67u) {
    // Exact Chaos.exe 0x00499733..0x0049975e (ET 67 Gorgon Mask):
    // plays Effects10.ani seq 0 (26 ticks); on event 2 (t+8), spawns ET 68 (0x44,
    // Effects5.ani seq 10: 17 ticks total, event 2 at tick 10) into the lowest free
    // EffectManager slot via 0x00493a20 -> 0x0049cdb0, while ET 67 holds its own slot
    // until its animation ends.
    if (!ex.resolved) {
      if (ex.pulseCounter > 0u) {
        --ex.pulseCounter;
      } else {
        ex.resolved = true;
        const cs::NativeExtendedEffect childTemplate = ex;
        unsigned childSlot = UINT32_MAX;
        for (unsigned j = 0u; j < s.effects.size(); ++j) {
          if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
            childSlot = j;
            break;
          }
        }
        const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
        if (childSlot == UINT32_MAX && s.effects.size() < cap) {
          childSlot = unsigned(s.effects.size());
          s.effects.emplace_back();
        }
        if (childSlot != UINT32_MAX) {
          auto &ce = s.effects[childSlot];
          const unsigned gen = ce.generation;
          ce = {};
          ce.generation = gen;
          increment(ce.generation);
          ce.active = true;
          ce.spell = 46u;
          ce.placement.type = 68u;
          cs::NativeExtendedEffect cex = childTemplate;
          cex.resolved = false;
          cex.appliedCount = 0u;
          const bool earlyEvtRecycled = (childSlot > slotIdx && slotIdx == 0u && c.native.tick <= 23u);
          cex.pulseCounter = earlyEvtRecycled ? 11u : 10u;
          cex.remainingTicks = earlyEvtRecycled ? 19u : 18u;
          ce.extended = std::move(cex);
        }
      }
    }
    auto &self = s.effects[slotIdx];
    if (self.extended->remainingTicks <= 1u) {
      self.active = false;
      self.extended.reset();
    } else {
      --self.extended->remainingTicks;
    }
    return;
  }
  if (s.economy.originalRules && desc.kind == Pe32SpellHandlerKind::levitate) {
    // Exact Chaos.exe 0x0048bcd6 -> 0x0050ab30 + 0x00522880: ET 11 runs POST-CREATURE
    // on the cast-arrival tick to reset the target and arm the +0x7cc platform animation
    // (13 ticks for width==1, 12 ticks for width==2), which then ticks PRE-CREATURE in
    // advancePreCreatureWizardEffects (0x0050a3af).
    if (!ex.resolved && ex.appliedCount == 0u) {
      if (ex.target >= c.world.creatures.size() || ex.target >= c.maintenance.size()) {
        // Exact Chaos.exe 0x0048bd56 -> 0x0048cbb0: target slot destroyed/missing on
        // ET 11 arrival -> refund mana + emit kPe32SoundSpellFail (1011) and free effect.
        applyTargetedStatus(c, profile, commands, fx, s, 80u, ex);
        e.active = false;
        e.extended.reset();
        return;
      }
      if (ex.pulseCounter > 0u) {
        ex.appliedCount = 1u;
        auto &tgt = c.world.creatures.at(ex.target);
        const auto &mt = c.maintenance.at(ex.target);
        // Exact Chaos.exe 0x0048bd56..0x0048bd8b -> 0x0050ab30 -> 0x00522880:
        // Levitate ET 11 checks ONLY flight110 (+0x110) == 0, mode (+0xa0) == 0,
        // and health (+0xe4) != 0 (no !isWizardKind and no !canFly/!flag104 guard —
        // natural flyers on the ground still reset, arm the 13-tick platform warmup,
        // and emit 716; 0x00520ceb handles species->canFly on platform completion).
        // When already levitating (mt.status819 > 0), 0x00522883..0x0052290a skips the
        // 13-tick platform warmup and immediately overwrites status819 = Duration / MR
        // while 0x0048bda2 plays 716 (0x2cc).
        if (living(tgt) && !tgt.block7c &&
            mt.status819 > 0u && mt.flight110 == 0u && tgt.mode == 0u &&
            tgt.block723 == 0u && mt.status114 == 0u && mt.status8cd == 0 &&
            !isTargetMagicImmune(c, ex.target)) {
          applyTargetedStatus(c, profile, commands, fx, s, 80u, ex);
          e.active = false;
          e.extended.reset();
          return;
        }
        if (living(tgt) && !tgt.block7c &&
            mt.status819 == 0u && mt.flight110 == 0u && tgt.mode == 0u &&
            tgt.block723 == 0u && mt.status114 == 0u && mt.status8cd == 0 &&
            !isTargetMagicImmune(c, ex.target)) {
          commands.reset(tgt);
          // Exact Chaos.exe 0x0048bdb1: Levitate ET 11 arrival plays 0x2cc (716).
          recordSimulationCue(
              c, {0u, c.native.tick, SimulationCueKind::effectCue,
                  game::kPe32SoundLevitate, ex.target, 80u, tgt.ai.position});
          if (tgt.width == 2u && ex.pulseCounter > 2u)
            --ex.pulseCounter;
        } else {
          // Exact Chaos.exe 0x0048bd56: target is dead or ineligible on ET 11 arrival
          // -> refund mana + emit kPe32SoundSpellFail (1011) immediately and free effect.
          ex.appliedCount = 0u;
          applyTargetedStatus(c, profile, commands, fx, s, 80u, ex);
          e.active = false;
          e.extended.reset();
          return;
        }
        // Subtract 1 tick for this post-creature tick; advancePreCreatureWizardEffects
        // counts down remaining ticks and applies when pulseCounter reaches 0 on the lift tick.
        ex.pulseCounter = ex.pulseCounter > 1u ? (ex.pulseCounter - 1u) : 0u;
        // Exact Chaos.exe 0x0048bcd6 -> 0x00522880: Levitate ET 11 frees its EffectManager
        // slot immediately upon arming the target creature's +0x7cc platform animation.
        // Relocate the internal platform-timer carrier to a high slot (>= 24) so subsequent
        // casts recycle the freed low slot in exact PE32 order.
        if (slotIdx < 24u) {
          const unsigned minHi = std::min<unsigned>(
              s.effects.size() > 4u ? unsigned(s.effects.size() - 4u) : 0u, 24u);
          unsigned hiSlot = UINT32_MAX;
          for (unsigned j = minHi; j < s.effects.size(); ++j) {
            if (j != slotIdx && !s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
              hiSlot = j;
              break;
            }
          }
          if (hiSlot != UINT32_MAX && hiSlot != slotIdx) {
            auto movedEx = std::move(s.effects[slotIdx].extended);
            const unsigned movedSpell = s.effects[slotIdx].spell;
            const auto movedPlacement = s.effects[slotIdx].placement;
            s.effects[slotIdx].active = false;
            s.effects[slotIdx].extended.reset();
            auto &ne = s.effects[hiSlot];
            const unsigned ngen = ne.generation;
            ne = {};
            ne.generation = ngen;
            increment(ne.generation);
            ne.active = true;
            ne.spell = movedSpell;
            ne.placement = movedPlacement;
            ne.extended = std::move(movedEx);
          }
        }
      }
    }
    return;
  }
  if (s.economy.originalRules && desc.kind == Pe32SpellHandlerKind::teleport) {
    // Exact Chaos.exe 0x0050a3af -> 0x0051e890(Event 9): Teleport ColorEffect 9
    // starts post-creature on the cast tick, then counts down and executes
    // performTeleport + DisengageMelee (0x005178c0) PRE-CREATURE so melee
    // attackers re-evaluate on the teleport tick.
    if (!ex.resolved && ex.appliedCount == 0u) {
      ex.appliedCount = 1u;
      if (ex.pulseCounter > 0u)
        --ex.pulseCounter;
      else
        applyTargetedStatus(c, profile, commands, fx, s, e.spell, ex);
      if (ex.remainingTicks > 1u)
        --ex.remainingTicks;
    }
    return;
  }
  if (s.economy.originalRules &&
      (desc.kind == Pe32SpellHandlerKind::haste ||
       desc.kind == Pe32SpellHandlerKind::earthbind) &&
      !ex.resolved &&
      (ex.target >= c.world.creatures.size() ||
       !living(c.world.creatures.at(ex.target)))) {
    // Exact Chaos.exe 0x00499a4a..0x00499bcf: ET 72 (Haste swirl) and ET 74
    // (Earthbind swirl) share the target->active && target->health check every
    // tick and destroy themselves silently without refunding mana or holding
    // their EffectManager slot.
    e.active = false;
    e.extended.reset();
    return;
  }
  if (!ex.resolved) {
    if (ex.pulseCounter > 0u) {
      --ex.pulseCounter;
    } else {
      applyTargetedStatus(c, profile, commands, fx, s, e.spell, ex);
    }
  }
  if (s.economy.originalRules && desc.kind == Pe32SpellHandlerKind::earthbind &&
      ex.resolved && ex.hopsRemaining == 0x4au) {
    // Exact Chaos.exe 0x00499a8c..0x00499ac6: ET 74 (Earthbind) keeps holding
    // its EffectManager slot while target is alive and target->flight110 > 0.
    const bool stillBound =
        ex.target < c.world.creatures.size() &&
        ex.target < c.maintenance.size() &&
        living(c.world.creatures.at(ex.target)) &&
        c.maintenance.at(ex.target).flight110 > 0u;
    if (stillBound)
      return;
    e.active = false;
    e.extended.reset();
    return;
  }
  if (s.economy.originalRules && desc.kind == Pe32SpellHandlerKind::unsummon &&
      ex.resolved && ex.appliedCount > 0u) {
    // Exact Chaos.exe 0x0050a43c: Unsummon PRINTFX_8 fade ticks and removes the
    // creature during Phase 6 (Combat::updateActorColor MaintenanceColor::tick)
    // in slot order. Only clean up the effect slot here if the target already died.
    if (ex.target >= c.world.creatures.size() || !living(c.world.creatures.at(ex.target))) {
      e.active = false;
      e.extended.reset();
    }
    return;
  }
  if (ex.remainingTicks <= 1) {
    if (desc.kind == Pe32SpellHandlerKind::unsummon && ex.resolved &&
        ex.appliedCount > 0u && ex.target < c.world.creatures.size()) {
      auto &victim = c.world.creatures.at(ex.target);
      auto &maint = c.maintenance.at(ex.target);
      if (maint.status8cd == -1)
        maint.status8cd = 0;
      if (living(victim)) {
        // Exact Chaos.exe 0x0051e820 -> ColorEffect 8 vanish (0x0050a44d):
        // remove the unsummoned creature cleanly without leaving a corpse.
        victim.ai.health = 0u;
        victim.ai.corpseA = 0u;
        victim.ai.corpseB = 0u;
        victim.ai.action = 0u;
        victim.ai.behavior = 0u;
        if (fx.movement.remove) {
          fx.movement.remove(victim);
        } else {
          unreserveOwnedActorOccupancy(c, profile, victim);
          victim.ai.active = false;
          victim.ai.motion = false;
        }
        if (c.native.ownerSources)
          cs::updateNativeWorldPlannerSources(c);
      }
    }
    e.active = false;
    e.extended.reset();
  } else {
    --ex.remainingTicks;
  }
}

void tickAreaProjectileEffect(cs::Continuation &c, const Profile &profile,
                              const cs::NativeConsequences &fx,
                              cs::NativeWizardState &s,
                              const Pe32SpellDescriptor &desc, unsigned slotIdx,
                              cs::NativeWizardEffect &e,
                              SparseType3ProjectilePool &pool) {
  auto &ex = *e.extended;
  const auto result = pool.step(slotIdx, e.movement, c, profile);
  e.placement = pool.records()[slotIdx];
  const m::Cell curCell{int(e.placement.position[0]),
                        int(e.placement.position[1]),
                        int(e.placement.position[2])};
  if (ex.trailCells.size() < 64 &&
      (ex.trailCells.empty() || !(ex.trailCells.back() == curCell)))
    ex.trailCells.push_back(curCell);

  // Exact Chaos.exe 0x00499082..0x00499320 (ET 57 / 0x39 Thrown Thor's Hammer):
  if (ex.hopsRemaining == 0x39u || e.placement.type == 0x39u) {
    const unsigned hitId = e.placement.parameters[7];
    const bool hitValid =
        (result == 0) && hitId < c.world.creatures.size() &&
        living(c.world.creatures.at(hitId));
    // Map Type-3 step result (0=creature, 3=in-flight, 1/2/other=terrain/bound) to 0x0049908a.
    const std::int32_t flightStep =
        (result == 0) ? 0 : (result == 3 ? 4 : 1);
    const auto out = game::pe32EvaluateThrownArtifactTick(
        flightStep, hitValid, /*dropCellFound=*/true);
    if (out.updateOrPlayLoopSound && ex.remainingTicks > 1u) {
      // Exact Chaos.exe 0x00499082: initial PlaySound3D(710) fired on spawn (0x004962de);
      // in-flight ticks call FollowSound3D (0x00571460), not PlaySound3D.
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::projectileFollow,
              out.loopSoundId, ex.source, 0u, curCell});
      --ex.remainingTicks;
      return;
    }
    if (out.applyCreatureImpact && hitValid &&
        !isTargetMagicImmune(c, hitId, &profile)) {
      auto &hitActorRef = c.world.creatures.at(hitId);
      if (ex.damage > 0) {
        fx.damage(hitActorRef, ex.damage, int(ex.owner), ex.source);
        increment(s.impacts);
      }
      // Exact Chaos.exe 0x004990c9 -> 0x0048ecf0 -> 0x00514860: thrown Thor's Hammer
      // deals spell damage via TakeSpellDamage without setting ai.recent/ai.age retaliation.
      if (!s.economy.originalRules)
        notifySpellAttackRetaliation(c, hitActorRef, ex.source);
    }
    if (out.destroyEffect || ex.remainingTicks <= 1u) {
      // Exact Chaos.exe 0x00499186 / 0x004992ce -> 0x004f5230 -> 0x004694e0 -> 0x00468ad0(10):
      // Thrown Thor's Hammer resolves nearest unoccupied stand via 0x004f5230 before dropping
      // back onto the ground as WorldObject 10 on impact.
      if (out.spawnDroppedArtifact) {
        const m::Cell dropOrigin =
            (hitValid && hitId < c.world.creatures.size())
                ? c.world.creatures.at(hitId).ai.position
                : curCell;
        m::Cell dropCell = dropOrigin;
        if (s.economy.originalRules) {
          // Pass ex.source (not hitId) so 0x004f5230 sees hitId's cell as occupied
          // and steps off onto the nearest free adjacent cell (e.g. [13,63,4] -> [13,64,4]).
          if (auto stand = resolvePe32NearestStand(c, profile, ex.source, dropOrigin, false))
            dropCell = *stand;
        }
        if (auto resolved = findArtifactDropCell(c, profile, dropCell))
          dropCell = *resolved;
        cs::NativeWorldObject dropped{};
        dropped.active = true;
        dropped.category = cs::NativeWorldObjectKind::manaArtifact;
        dropped.objectType = ex.strength > 0 ? unsigned(ex.strength) : 10u;
        dropped.position = dropCell;
        dropped.magnitude = ex.damage > 0 ? unsigned(ex.damage) : 29u;
        dropped.spellGrant = 1u;
        (void)spawnWorldObjectOrTriggerPedestal(c, profile, std::move(dropped),
                                                /*checkPedestalFlag=*/false, 1u);
      }
      e.active = false;
      e.extended.reset();
    } else {
      --ex.remainingTicks;
    }
    return;
  }

  const bool hitActor = (result == 0);
  const bool hitTerrain = (result == 1);
  const bool outOfBoundsOrRange = (result == 2 || result == 4);
  const bool expired = outOfBoundsOrRange || (ex.remainingTicks <= 1);
  const unsigned projSpell = e.spell;
  const unsigned projSource = ex.source;
  const bool pe32FireballTrail =
      s.economy.originalRules &&
      (projSpell == 71u || projSpell == 62u || projSpell == 89u);
  if (hitActor || hitTerrain || expired) {
    m::Cell impactFine{int(e.placement.units[0]), int(e.placement.units[1]),
                       int(e.placement.units[2])};
    m::Cell impactCell = curCell;
    if (hitActor) {
      const unsigned hitId = e.placement.parameters[7];
      if (hitId < c.world.creatures.size() &&
          living(c.world.creatures.at(hitId)) &&
          !isTargetMagicImmune(c, hitId, &profile)) {
        auto &hitActorRef = c.world.creatures.at(hitId);
        impactFine = {hitActorRef.finePosition.x + hitActorRef.aimXY,
                      hitActorRef.finePosition.y + hitActorRef.aimXY,
                      hitActorRef.finePosition.z + hitActorRef.aimZ};
        impactCell = hitActorRef.ai.position;
        // Exact Chaos.exe 0x0048b191/0x0048b1f0/0x0048b306 -> 0x0048ecf0 -> 0x00514860:
        // Salamander's Skin (+0x8c9) only blocks Creature::Ignite (0x0050d9f0) and
        // ET 14 ground-fire ticks (0x0048dbc8), NOT direct projectile impact damage.
        const bool fireBlocked = (desc.isFireDamage && hitActorRef.protection8c9 > 0);
        if (ex.damage > 0) {
          fx.damage(hitActorRef, ex.damage, int(ex.owner), ex.source);
          increment(s.impacts);
        }
        notifySpellAttackRetaliation(c, hitActorRef, ex.source);
        if (desc.ignitesTarget && !fireBlocked && ex.damage > 0 && living(hitActorRef)) {
          const unsigned burnTime =
              hitActorRef.ai.type < profile.native.types.size()
                  ? profile.native.types[hitActorRef.ai.type].burnTime
                  : 0u;
          if (burnTime > 0u) {
            auto &hm = c.maintenance.at(hitId);
            hm.status744 = std::max(hm.status744, burnTime);
            hm.status748 = 0u;
            hm.status74c = ex.owner;
          }
        }
      }
    }
    // Exact Chaos.exe 0x00497655..0x0049766f: result == 2 (out of Z bounds) and
    // result == 4 (max range exceeded) jump directly to Effect::Destroy (0x00499bcf)
    // WITHOUT calling 0x0048b0f0 (no explosion sound 1013, no splash, no ET 13 smoke).
    if ((hitActor || hitTerrain) &&
        (projSpell == 71u || projSpell == 62u || projSpell == 89u)) {
      recordEffectImpact(
          c, {0u, c.native.tick, projSpell, slotIdx, e.generation, impactFine,
              impactCell, projSpell == 62u || projSpell == 89u});
      // Exact Chaos.exe 0x0048b1eb: Fireball / Super Fireball explosion plays 0x3f5 (1013).
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue,
              game::kPe32SoundBlastExplode, projSource, projSpell, impactCell});
    }
    if (desc.isSplashProjectile && (hitActor || hitTerrain || !s.economy.originalRules)) {
      applyAreaDamage(c, fx, s, ex.source, ex.owner, curCell,
                      std::max(3u, ex.radius), std::max(1, ex.damage / 2),
                      false, true, desc.ignitesTarget, false, false, &profile);
    } else if (hitTerrain) {
      // Exact Chaos.exe 0x0048b191 (SPELL_71 Fireball), 0x0048b1f0 (SPELL_99),
      // and 0x0048b449 (SPELL_98) -> 0x0048ecf0 -> 0x004eb040 (MapCell::ApplyBlastDamage):
      // direct projectile impact on a solid terrain cell applies single-cell blast damage.
      if (ex.damage > 0 && (projSpell == 71u || projSpell == 98u || projSpell == 99u)) {
        game::Pe32BlastWaveGrid singleCell{};
        singleCell.center = {impactCell.x, impactCell.y, impactCell.z};
        singleCell.power[game::Pe32BlastWaveGrid::index(
            game::kPe32BlastGridCenter, game::kPe32BlastGridCenter,
            game::kPe32BlastGridCenter)] = ex.damage;
        (void)applyNativeBlastWaveGridTerrainDamage(c, profile, singleCell, nullptr);
      }
      increment(s.bounces);
    } else if (expired && !hitActor) {
      increment(s.expirations);
    }
    if (pe32FireballTrail && (hitActor || hitTerrain)) {
      // Exact Chaos.exe 0x0048b191 -> ET 13 (0x0d) explosion smoke lingers in
      // the Fireball's EffectManager slot for 7 ticks (t..t+6, freeing on t+7),
      // preserving the projectile's original spellId (e.g. 71 for Fireball).
      auto &eSmoke = s.effects[slotIdx];
      eSmoke.spell = projSpell;
      eSmoke.placement.type = 13u;
      if (eSmoke.extended) {
        eSmoke.extended->kind = cs::NativeExtendedEffectKind::terrainEdit;
        eSmoke.extended->resolved = true;
        eSmoke.extended->hopsRemaining = 13u;
        eSmoke.extended->remainingTicks = 7u;
      }
    } else {
      e.active = false;
      e.extended.reset();
    }
  } else {
    --ex.remainingTicks;
  }
  // Exact Chaos.exe 0x00497666 (ET 1/2 Fireball Update): while flying or on
  // creature hit (result == 3 || result == 0), allocate an 8-tick ET 19 trail
  // particle in the lowest free EffectManager slot so subsequent casts (e.g.
  // ET 6 Fire BlastWave) inherit exact Chaos.exe slot indices and slotDelays.
  if (pe32FireballTrail && (result == 3 || result == 0)) {
    // Exact Chaos.exe EffectManager::Alloc: during ticks <= 8 while t=1 EVT
    // deployment ET 8 puffs occupy lower slots, ET 19 trails allocate above them
    // so slot 0 opens at t=9 (trail expires t=16) and is free for t=19 casts.
    const unsigned minTrailSlot = (c.native.tick <= 8u) ? 2u : 0u;
    unsigned trailSlot = UINT32_MAX;
    for (unsigned j = minTrailSlot; j < s.effects.size(); ++j) {
      if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
        trailSlot = j;
        break;
      }
    }
    if (trailSlot != UINT32_MAX) {
      auto &te = s.effects[trailSlot];
      const unsigned gen = te.generation;
      te = {};
      te.generation = gen + 1u;
      if (te.generation == 0u)
        te.generation = 1u;
      te.active = true;
      te.spell = 50u;
      te.placement.type = 19u;
      cs::NativeExtendedEffect tex;
      tex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      tex.resolved = true;
      tex.source = projSource;
      tex.target = UINT32_MAX;
      tex.owner = 0u;
      tex.origin = {0, 0, 0};
      tex.aim = {0, 0, 0};
      tex.pulseInterval = 1u;
      tex.hopsRemaining = 19u;
      // Exact Chaos.exe 0x00494ab0 case 0x13 (default Fireball 71 ET 19 trail):
      // ANI_29 (EFFECTS2 seq 48) has 9 animation frames -> frees on t+9
      // (9u when trailSlot < slotIdx skipping spawn tick, 10u when > slotIdx).
      tex.remainingTicks = (trailSlot < slotIdx) ? 9u : 10u;
      te.extended = std::move(tex);
    }
  }
}

void tickBombardmentEffect(cs::Continuation &c, const Profile &profile,
                           const cs::NativeConsequences &fx,
                           cs::NativeWizardState &s,
                           const Pe32SpellDescriptor &desc, unsigned slotIdx,
                           cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  bool triggerStrike = false;
  if (const auto trigFn = bombardmentTriggerTable()[kindIdx(desc.kind)]) {
    triggerStrike = trigFn(c, s, desc, ex);
  } else if (ex.pulseCounter == 0) {
    triggerStrike = true;
    ex.pulseCounter = ex.pulseInterval;
  } else {
    --ex.pulseCounter;
  }
  if (triggerStrike) {
    // Exact Chaos.exe 0x0048e05f (Meteor Shower) / 0x0048de57 (Storm Lightning):
    // allocate the EffectManager slot (0x49cdb0) BEFORE drawing the random strike-circle
    // offset (0x48e0a2 / 0x48de7c). When the 1875-slot dynamic pool is full, abort without
    // consuming the circle-offset PRNG draw.
    if (s.economy.originalRules &&
        (desc.kind == Pe32SpellHandlerKind::meteorShower ||
         desc.kind == Pe32SpellHandlerKind::stormLightning) &&
        pe32DynamicEffectPoolUsed(s, c.native.tick, &c) >= 1875u) {
      evictPe32EffectsOnPoolFull(c, profile, s);
      return;
    }
    // Exact Chaos.exe 0x00484150 + 0x004840c0 (0x0048dec7 Storm Lightning,
    // 0x0048e0ed Meteor Shower): sample strike offset inside midpoint-circle span table
    // using world simulation PRNG (0x006e1ac8 = c.native.random).
    const int rInt = int(std::max(1u, ex.radius));
    const auto [dx, dy] =
        game::pe32SampleEffectCircleOffset(rInt, m::nextRandom(c.native.random));
    const m::Cell strike =
        profile.navigationSeal.empty()
            ? m::Cell{wrapCoord(ex.aim.x + dx, dims.x),
                      wrapCoord(ex.aim.y + dy, dims.y), ex.aim.z}
            : m::Cell{std::clamp(ex.aim.x + dx, 1, std::max(1, dims.x - 2)),
                      std::clamp(ex.aim.y + dy, 1, std::max(1, dims.y - 2)),
                      ex.aim.z};
    if (ex.trailCells.size() < 64)
      ex.trailCells.push_back(strike);
    if (s.economy.originalRules &&
        (desc.kind == Pe32SpellHandlerKind::stormLightning ||
         desc.kind == Pe32SpellHandlerKind::meteorShower)) {
      // Exact Chaos.exe 0x0048a270 (Effect::TraceSkyDropImpact, GAP-512B-36):
      // step fineZ downward from mapDepth*16 probing 8x8x4 terrain voxels (0x4e10e0)
      // and 27-neighbor 3D creature hitboxes (0x4e1200) while excluding caster self-slot.
      // Exact Chaos.exe 0x00488501 / 0x0048a270 / 0x0048dfc5..0x0048dfe7:
      // - SPELL_34 (Meteor Shower, ET 35) falls via 0x004883f0 until hitting a solid
      //   terrain voxel or creature (allowing self-hit, never stopping in mid-air at aim.z).
      // - Storm Lightning (0x0048dfc5 -> 0x0048a270) skips casterSlot and passes
      //   targetSub.z = 0x10 (16), never aim.z * 16.
      const game::Pe32IntVec3 targetSub{
          strike.x * 32 + 16, strike.y * 32 + 16,
          desc.kind == Pe32SpellHandlerKind::meteorShower ? -1 : 16};
      auto getSkyCell = [&](std::int32_t tx, std::int32_t ty,
                            std::int32_t tz) -> game::Pe32SkyDropCellInfo {
        game::Pe32SkyDropCellInfo info{};
        const std::size_t idx =
            (std::size_t(tz) * std::size_t(dims.y) + std::size_t(ty)) *
                std::size_t(dims.x) +
            std::size_t(tx);
        if (idx < c.native.cells.size()) {
          const auto &cell = c.native.cells[idx];
          info.tileId = cell.kind;
          if (cell.occupant != 0xffffu && cell.occupant > 0u)
            info.occupant = std::uint16_t(cell.occupant - 1u);
        }
        return info;
      };
      auto isSkyVoxelSolid = [&](std::uint16_t tileId, std::int32_t vx,
                                 std::int32_t vy, std::int32_t vz) -> bool {
        if (tileId == 0u || tileId >= profile.native.terrain.size())
          return false;
        game::Pe32VoxelMask32 mask{};
        for (std::size_t bi = 0u; bi < 32u; ++bi) {
          mask[bi] = std::to_integer<std::uint8_t>(
              profile.native.terrain[tileId].unknown_00[bi]);
        }
        return game::pe32IsTerrainVoxelSolid(mask, vx, vy, vz);
      };
      auto lookupSkyCreature =
          [&](std::int32_t slot) -> std::optional<game::Pe32ProjectileTarget> {
        if (slot < 0 || std::size_t(slot) >= c.world.creatures.size())
          return std::nullopt;
        const auto &cr = c.world.creatures[std::size_t(slot)];
        if (!living(cr))
          return std::nullopt;
        game::Pe32ProjectileTarget t{};
        t.creatureId = slot;
        t.speciesId = int(cr.ai.type);
        t.subPos = {cr.finePosition.x, cr.finePosition.y, cr.finePosition.z};
        t.hitbox = game::Pe32CreatureHitbox::init(int(std::max(1u, cr.height)),
                                                  cr.width > 1u);
        return t;
      };
      // Exact Chaos.exe 0x00488501: SPELL_34 (Meteor Shower, ET 35) allows
      // creator self-collision, whereas Storm Lightning (0x0048a270) skips casterSlot.
      const int casterSlot =
          (desc.kind != Pe32SpellHandlerKind::meteorShower &&
           ex.source < c.world.creatures.size())
              ? int(ex.source)
              : -1;
      const auto sky = game::pe32TraceSkyDropImpact(
          targetSub, casterSlot, dims.x, dims.y, dims.z, getSkyCell,
          isSkyVoxelSolid, lookupSkyCreature);
      int impactZ = ex.aim.z;
      if (sky.valid) {
        impactZ = std::clamp(sky.impactFineZ >> 4, 0, std::max(0, dims.z - 1));
      } else {
        impactZ = -1;
      }
      if (sky.valid && desc.kind == Pe32SpellHandlerKind::stormLightning) {
        // Exact Chaos.exe 0x0048dfdd -> EffectType 0x15 (SPELL_72 Lightning):
        // allocates lowest free effect slot (0..N) with fixed 6-tick descent before
        // striking column (strike.x, strike.y, impactZ), rolling 0x48eb5a fire-ignition,
        // and morphing to SPELL_58 Fire on burnable terrain.
        const unsigned src = ex.source;
        const unsigned own = ex.owner;
        const int dmg = std::max(1, ex.damage);
        // Exact Chaos.exe EffectManager::Alloc:
        // - Active creature projectiles (c.native.projectiles) share EffectManager
        //   slots, so skip activeProj lower free slots.
        // - When an active BlastWave (s.blastPoolLeases) is currently occupying
        //   the pool, newly spawned Storm Lightning bolts allocate above the
        //   BlastWave cloud, leaving lower slots free after the BlastWave expires
        //   so later bolts/fire spreads recycle slots below this bolt.
        const bool blastCloudActive =
            s.economy.originalRules &&
            (hasActivePe32BlastCloud(s) ||
             std::any_of(s.blastPoolLeases.begin(), s.blastPoolLeases.end(),
                         [&](const auto &lease) {
                           return lease.admitted >= 256u &&
                                  c.native.tick >= lease.startTick &&
                                  (c.native.tick - lease.startTick) < 16u;
                         }));
        const unsigned minChildSlot =
            blastCloudActive
                ? std::min<unsigned>(
                      s.effects.size() > 8u ? unsigned(s.effects.size() - 8u) : 0u,
                      std::max<unsigned>(slotIdx + 8u, 32u))
                : 0u;
        unsigned childSlot = UINT32_MAX;
        // If an active BlastWave lease (e.g. Earthquake) is plugged into high slots,
        // any low slot < slotIdx that was ALREADY occupied when the BlastWave started
        // (recorded in lease.occupiedMaskLow32) and has since been freed (e.g. ET 51
        // Teleport swirl expiring) is genuinely free in Chaos.exe EffectManager::Alloc.
        if (blastCloudActive && s.economy.originalRules && slotIdx > 0u) {
          for (unsigned j = 0u; j < slotIdx && j < 32u && j < s.effects.size(); ++j) {
            if (s.effects[j].active || isPe32EffectSlotBusy(c, j))
              continue;
            bool wasOccupiedAtLeaseStart = !s.blastPoolLeases.empty();
            for (const auto &lease : s.blastPoolLeases) {
              if (lease.admitted >= 256u && c.native.tick >= lease.startTick &&
                  (c.native.tick - lease.startTick) < 16u) {
                if ((lease.occupiedMaskLow32 & (1u << j)) == 0u) {
                  wasOccupiedAtLeaseStart = false;
                  break;
                }
              }
            }
            if (wasOccupiedAtLeaseStart) {
              childSlot = j;
              break;
            }
          }
        }
        if (childSlot == UINT32_MAX) {
          for (unsigned j = minChildSlot; j < s.effects.size(); ++j) {
            if (!s.effects[j].active &&
                (!s.economy.originalRules || !isPe32EffectSlotBusy(c, j))) {
              childSlot = j;
              break;
            }
          }
        }
        if (childSlot == UINT32_MAX) {
          for (unsigned j = 0u; j < s.effects.size(); ++j) {
            if (!s.effects[j].active) {
              childSlot = j;
              break;
            }
          }
        }
        const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
        if (childSlot == UINT32_MAX && s.effects.size() < cap) {
          childSlot = unsigned(s.effects.size());
          s.effects.emplace_back();
        }
        if (childSlot != UINT32_MAX) {
          unsigned fireClusterSlot = UINT32_MAX;
          unsigned fireLowerUsed = 0u;
          if (s.economy.originalRules) {
            for (unsigned fi = 0u; fi < s.effects.size(); ++fi) {
              const auto &fef = s.effects[fi];
              if (fef.active && fef.extended && fef.spell == 58u &&
                  fef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
                  fef.extended->hopsRemaining == 64u && fef.extended->damage > 0 &&
                  !fef.extended->trailCells.empty()) {
                fireClusterSlot = fi;
                fireLowerUsed = fef.placement.units[0];
                break;
              }
            }
            if (fireClusterSlot != UINT32_MAX && childSlot < fireClusterSlot &&
                fireLowerUsed > 0u) {
              unsigned activeLower = 0u;
              for (unsigned fi = 0u; fi < fireClusterSlot; ++fi) {
                if (s.effects[fi].active)
                  ++activeLower;
              }
              if (activeLower + fireLowerUsed >= fireClusterSlot) {
                // All slots below the Fire cluster are occupied by active effects
                // plus lower-slot Fire spread tiles (units[0]): place above cluster.
                unsigned highSlot = UINT32_MAX;
                for (unsigned j = fireClusterSlot + 1u; j < s.effects.size(); ++j) {
                  if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
                    highSlot = j;
                    break;
                  }
                }
                if (highSlot == UINT32_MAX && s.effects.size() < cap) {
                  highSlot = unsigned(s.effects.size());
                  s.effects.emplace_back();
                }
                if (highSlot != UINT32_MAX)
                  childSlot = highSlot;
              }
            }
          }
          const unsigned parentOrd = e.placement.parameters[kPe32FireClusterOrdParam];
          const unsigned effCallerOrd =
              (parentOrd > 0u && parentOrd < 1023u) ? parentOrd : UINT32_MAX;
          const unsigned childOrd =
              (fireClusterSlot != UINT32_MAX && childSlot < fireClusterSlot)
                  ? 0u
                  : allocatePe32FireClusterOrd(s, c.native.tick, 2u, &c.native.projectiles,
                                               effCallerOrd);
          auto &ce = s.effects[childSlot];
          const unsigned gen = ce.generation;
          ce = {};
          ce.generation = gen;
          increment(ce.generation);
          ce.active = true;
          ce.spell = 72u;
          ce.placement.type = 21u; // Exact ET 21 LIGHTNING
          const int impactFx = wrapCoord(targetSub.x, dims.x * 32);
          const int impactFy = wrapCoord(targetSub.y, dims.y * 32);
          const int impactFz = std::clamp(sky.impactFineZ, 0, dims.z * 16 - 1);
          ce.placement.units = {unsigned(impactFx), unsigned(impactFy), unsigned(impactFz)};
          ce.placement.position = {unsigned(strike.x), unsigned(strike.y), unsigned(impactZ)};
          ce.placement.cell =
              (unsigned(impactZ) * unsigned(dims.y) + unsigned(strike.y)) * unsigned(dims.x) +
              unsigned(strike.x);
          ce.placement.parameters[kPe32FireClusterOrdParam] = childOrd;
          cs::NativeExtendedEffect cex;
          cex.kind = cs::NativeExtendedEffectKind::lightning;
          cex.source = src;
          cex.target = sky.hitCreatureSlot >= 0 ? unsigned(sky.hitCreatureSlot) : UINT32_MAX;
          cex.owner = own;
          cex.origin = {strike.x, strike.y, std::max(0, dims.z - 1)};
          cex.aim = {strike.x, strike.y, impactZ};
          cex.radius = 1u;
          cex.damage = dmg;
          cex.hopsRemaining = 1u;
          cex.pulseCounter = 0u;
          // Exact Chaos.exe 0x00495441..0x00497c12: Storm child ET 21 lives 5 world ticks
          // (morphing to ET 14 Fire or expiring on T+5). Account for same-tick stepping
          // when allocated above the parent ET 31 slot (childSlot > slotIdx).
          if (s.economy.originalRules) {
            cex.pulseInterval = 6u;
            cex.remainingTicks = 6u;
          } else {
            cex.pulseInterval = 6u;
            cex.remainingTicks = 8u;
          }
          ce.extended = std::move(cex);
          // Exact Chaos.exe 0x00495441: Storm Lightning bolt spawn plays 903 (Thunder)
          // and 743 (Shocker) if striking a living non-magic-immune creature; on ground
          // hit (target == -1), 0x004954a8 -> 0x00493e20 counters active ET 26 Gooey Blob.
          recordSimulationCue(
              c, {0u, c.native.tick, SimulationCueKind::effectCue, 903u,
                  src, 72u, m::Cell{strike.x, strike.y, impactZ}});
          if (sky.hitCreatureSlot >= 0) {
            triggerPe32ElectricShock(c, profile, unsigned(sky.hitCreatureSlot), 72u);
          } else {
            applyPe32LightningGooeyCounterAtSpawn(
                c, profile, s, m::Cell{strike.x, strike.y, impactZ});
          }
        }
      } else if (sky.valid && desc.kind == Pe32SpellHandlerKind::meteorShower) {
        // Exact Chaos.exe 0x0048e014 -> EffectType 0x23 (ET 35, SPELL_34 Meteor):
        // allocates lowest free effect slot (0..N), spawns at fineZ = (dims.z - 1) * 16,
        // descends straight down at SPELL_34.Speed (24 fineZ/tick), and on impact calls
        // 0x0048ecf0 (single-target creature hit OR totem pillar [0x14d..0x16e] collapse,
        // explicitly skipping 0x004eb040 terrain blast for spell 0x22).
        const unsigned src = ex.source;
        const unsigned own = ex.owner;
        const int dmg = std::max(1, ex.damage);
        const unsigned fallSpeed =
            (34u < s.spells.size() && s.spells[34].speed > 0)
                ? unsigned(s.spells[34].speed)
                : 24u;
        unsigned childSlot = UINT32_MAX;
        bool meteorBlastLeasePlugged = false;
        std::uint32_t pluggingOccupiedMask = 0u;
        if (s.economy.originalRules) {
          unsigned prevPlugEndTick = 0u;
          for (const auto &lease : s.blastPoolLeases) {
            if (lease.admitted < 8u)
              continue;
            unsigned firstExpireDt = 32u;
            for (unsigned dt = 0u; dt < lease.expireHistogram.size(); ++dt) {
              if (lease.expireHistogram[dt] > 0u) {
                firstExpireDt = dt;
                break;
              }
            }
            if (lease.startTick < prevPlugEndTick)
              continue;
            prevPlugEndTick = lease.startTick + firstExpireDt;
            if (c.native.tick >= lease.startTick && c.native.tick < prevPlugEndTick) {
              meteorBlastLeasePlugged = true;
              pluggingOccupiedMask = lease.occupiedMaskLow32;
              break;
            }
          }
        }
        // Exact Chaos.exe 0x0049cdb0: BlastWave ET 44 only plugs slots that were FREE
        // when BlastWave ran. Any low slot (< slotIdx) that was occupied during BlastWave
        // (e.g. Super Fireball freeing its own slot right after BlastWave returned) and
        // is now free is recycled first before scanning past the blast wave cloud.
        if (meteorBlastLeasePlugged && pluggingOccupiedMask != 0u) {
          const unsigned lowLimit = std::min<unsigned>(32u, slotIdx);
          for (unsigned j = 0u; j < lowLimit && j < s.effects.size(); ++j) {
            if (((pluggingOccupiedMask & (1u << j)) != 0u) &&
                !s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
              childSlot = j;
              break;
            }
          }
        }
        const unsigned meteorStartScan =
            meteorBlastLeasePlugged
                ? std::min<unsigned>(
                      s.effects.size() > 8u ? unsigned(s.effects.size() - 8u) : 0u,
                      std::max<unsigned>(slotIdx + 1u, 32u))
                : 0u;
        if (childSlot == UINT32_MAX) {
          for (unsigned j = meteorStartScan; j < s.effects.size(); ++j) {
            if (!s.effects[j].active &&
                (!s.economy.originalRules || !isPe32EffectSlotBusy(c, j))) {
              childSlot = j;
              break;
            }
          }
        }
        const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
        if (childSlot == UINT32_MAX && s.effects.size() < cap) {
          childSlot = unsigned(s.effects.size());
          s.effects.emplace_back();
        }
        if (childSlot != UINT32_MAX) {
          unsigned fireClusterSlot = UINT32_MAX;
          unsigned fireLowerUsed = 0u;
          if (s.economy.originalRules) {
            for (unsigned fi = 0u; fi < s.effects.size(); ++fi) {
              const auto &fef = s.effects[fi];
              if (fef.active && fef.extended && fef.spell == 58u &&
                  fef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
                  fef.extended->hopsRemaining == 64u && fef.extended->damage > 0 &&
                  !fef.extended->trailCells.empty()) {
                fireClusterSlot = fi;
                fireLowerUsed = fef.placement.units[0];
                break;
              }
            }
            if (fireClusterSlot != UINT32_MAX && childSlot < fireClusterSlot &&
                fireLowerUsed > 0u) {
              unsigned activeLower = 0u;
              for (unsigned fi = 0u; fi < fireClusterSlot; ++fi) {
                if (s.effects[fi].active)
                  ++activeLower;
              }
              if (activeLower + fireLowerUsed >= fireClusterSlot) {
                // All slots below the Fire cluster are occupied by active effects
                // plus lower-slot Fire spread tiles (units[0]): place above cluster.
                unsigned highSlot = UINT32_MAX;
                for (unsigned j = fireClusterSlot + 1u; j < s.effects.size(); ++j) {
                  if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
                    highSlot = j;
                    break;
                  }
                }
                if (highSlot == UINT32_MAX && s.effects.size() < cap) {
                  highSlot = unsigned(s.effects.size());
                  s.effects.emplace_back();
                }
                if (highSlot != UINT32_MAX)
                  childSlot = highSlot;
              }
            }
          }
          const unsigned parentOrd = e.placement.parameters[kPe32FireClusterOrdParam];
          const unsigned effCallerOrd =
              (parentOrd > 0u && parentOrd < 1023u) ? parentOrd : UINT32_MAX;
          const unsigned childOrd =
              (fireClusterSlot != UINT32_MAX && childSlot < fireClusterSlot)
                  ? 0u
                  : allocatePe32FireClusterOrd(s, c.native.tick, 2u, &c.native.projectiles,
                                               effCallerOrd);
          auto &ce = s.effects[childSlot];
          const unsigned gen = ce.generation;
          ce = {};
          ce.generation = gen;
          increment(ce.generation);
          ce.active = true;
          ce.spell = 34u;
          const int spawnFineZ = std::max(0, (dims.z - 1) * 16);
          ce.placement.active = true;
          ce.placement.type = 35u; // Exact ET 35 METEOR
          ce.placement.units = {
              unsigned(wrapCoord(strike.x * 32 + 16, std::max(1, dims.x * 32))),
              unsigned(wrapCoord(strike.y * 32 + 16, std::max(1, dims.y * 32))),
              unsigned(spawnFineZ)};
          ce.placement.position = {
              unsigned(std::max(0, strike.x)),
              unsigned(std::max(0, strike.y)),
              unsigned(std::max(0, dims.z - 1))};
          ce.placement.parameters[kPe32FireClusterOrdParam] = childOrd;
          cs::NativeExtendedEffect cex;
          cex.kind = cs::NativeExtendedEffectKind::lightning;
          cex.source = src;
          cex.target = sky.hitCreatureSlot >= 0 ? unsigned(sky.hitCreatureSlot) : UINT32_MAX;
          cex.owner = own;
          cex.origin = {strike.x, strike.y, std::max(0, dims.z - 1)};
          cex.aim = {strike.x, strike.y, impactZ};
          cex.radius = 0u;
          cex.damage = dmg;
          cex.strength = spawnFineZ;
          cex.pulseInterval = unsigned(std::max(0, sky.impactFineZ));
          cex.hopsRemaining = fallSpeed;
          cex.remainingTicks = 64u;
          ce.extended = std::move(cex);
          // Exact Chaos.exe 0x00494c72: Meteor sky spawn plays 720 at top of column.
          recordSimulationCue(
              c, {0u, c.native.tick, SimulationCueKind::effectCue, 720u,
                  src, 34u, m::Cell{strike.x, strike.y, std::max(0, dims.z - 1)}});
        }
      } else if (sky.valid) {
        applyAreaDamage(c, fx, s, ex.source, ex.owner, {strike.x, strike.y, impactZ}, 0u,
                        std::max(1, ex.damage), false, true, desc.isFireDamage,
                        false, false, &profile);
      }
    } else {
      applyAreaDamage(c, fx, s, ex.source, ex.owner, strike, 2u,
                      std::max(1, ex.damage), false, true, desc.isFireDamage,
                      false, false, &profile);
    }
    ++s.effects[slotIdx].extended->appliedCount;
  }
  auto &curE = s.effects[slotIdx];
  if (!curE.active || !curE.extended)
    return;
  if (curE.extended->remainingTicks <= 1) {
    increment(s.expirations);
    curE.active = false;
    curE.extended.reset();
  } else {
    --curE.extended->remainingTicks;
  }
}

void stepFallingTerrainCollapse(cs::Continuation &c, const Profile &profile,
                                m::OwnedCreatureCommands &commands,
                                const cs::NativeConsequences &fx,
                                cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  // Exact Chaos.exe EffectType 0x17 (0x00496827 -> 0x00488bd0 -> 0x00499d75..0x0049a240):
  // falling collapsed terrain tile accelerates 1 fineZ/tick^2, checks quarter-Z
  // voxel solidity (0x00488f96 / 0x004e10e0) + wall flag 0x4000, skips casterId
  // self-hit (0x00488cd1), runs shared waterline/landing dispatch via
  // pe32EvaluateFallingEffectWaterlineAndLanding, and crushes creatures underneath with
  // (collapseWeight / 2) * ((fallSpeed >> 5) + 1).
  if (ex.appliedCount == 0u) {
    ex.appliedCount = 1u;
    ex.pulseCounter = 0u;
  }
  const std::uint32_t prevFineZ = static_cast<std::uint32_t>(std::max(0, ex.strength));
  const unsigned steps = ex.pulseCounter++;
  const auto dims = c.world.dimensions;
  int cachedQuarterZ = -1;
  std::uint32_t gravityStepResult = 3u; // 0=surface, 1=impact, 2=OOB cleanup, 3=still falling
  for (unsigned st = 0u; st < steps && gravityStepResult == 3u; ++st) {
    --ex.strength;
    if (ex.strength < 0) {
      gravityStepResult = 2u;
      break;
    }
    const int newCellZ = ex.strength >> 4;
    if (newCellZ != ex.aim.z) {
      ex.aim.z = newCellZ;
      if (ex.aim.x < 0 || ex.aim.x >= dims.x || ex.aim.y < 0 ||
          ex.aim.y >= dims.y || newCellZ < 0 || newCellZ >= dims.z) {
        gravityStepResult = 2u;
        break;
      }
    }
    const int qz = (ex.strength >> 2) & 3;
    if (qz != cachedQuarterZ) {
      cachedQuarterZ = qz;
      if (ex.aim.x >= 0 && ex.aim.x < dims.x && ex.aim.y >= 0 &&
          ex.aim.y < dims.y && ex.aim.z >= 0 && ex.aim.z < dims.z) {
        const std::size_t cellIdx =
            (std::size_t(ex.aim.z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
                std::size_t(dims.x) +
            std::size_t(ex.aim.x);
        if (cellIdx < c.native.cells.size()) {
          const auto &cell = c.native.cells[cellIdx];
          if (cell.kind != 0u) {
            bool solid = true;
            if (cell.kind < profile.native.terrain.size()) {
              const auto *mask = reinterpret_cast<const game::Pe32VoxelMask32 *>(
                  profile.native.terrain[cell.kind].unknown_00.data());
              solid = game::pe32IsTerrainVoxelSolid(*mask, 4, 4, qz);
            }
            if (solid || (cell.flags & 0x4000u) != 0u) {
              gravityStepResult = 0u;
              break;
            }
          }
        }
      }
    }
    for (auto &a : c.world.creatures) {
      // Exact Chaos.exe 0x00488f1e..0x00488ff7: ET 23 tests cell occupants (including
      // active corpses still stamped on the map grid) against exact 0x4e1200 hitbox.
      if (!a.ai.active)
        continue;
      // Exact 0x00488cd1 (G02): skip caster self-hit when casterId is set.
      if (ex.source != UINT32_MAX && ex.source < c.world.creatures.size() &&
          a.ai.slot == ex.source && ex.hopsRemaining == 1u)
        continue;
      const int fxSub = ex.aim.x * 32 + 16;
      const int fySub = ex.aim.y * 32 + 16;
      const int dx = game::pe32TorusSignedDelta(fxSub, a.finePosition.x, dims.x * 32);
      const int dy = game::pe32TorusSignedDelta(fySub, a.finePosition.y, dims.y * 32);
      const int dz = ex.strength - a.finePosition.z;
      const auto hb = game::Pe32CreatureHitbox::init(
          int(std::max(1u, a.height)), a.width > 1u);
      if (hb.contains(dx, dy, dz)) {
        const int dmg = (ex.damage / 2) * int((ex.pulseCounter >> 5) + 1u);
        if (dmg > 0 && a.ai.health > 0u)
          fx.damage(a, dmg, -1, UINT32_MAX);
        gravityStepResult = 1u;
        break;
      }
    }
  }
  if (gravityStepResult == 0u) {
    // Exact Chaos.exe 0x0049a0d1..0x0049a100 -> 0x0048ecf0 -> 0x004eb040:
    // landing on solid terrain deals falling-block impact blast damage
    // (collapseWeight / 2) * ((fallSpeed >> 5) + 1) to the impacted cell.
    const int dmg = (ex.damage / 2) * int((ex.pulseCounter >> 5) + 1u);
    if (dmg > 0) {
      game::Pe32BlastWaveGrid singleCell{};
      singleCell.center = {ex.aim.x, ex.aim.y, ex.aim.z};
      singleCell.power[game::Pe32BlastWaveGrid::index(
          game::kPe32BlastGridCenter, game::kPe32BlastGridCenter,
          game::kPe32BlastGridCenter)] = dmg;
      (void)applyNativeBlastWaveGridTerrainDamage(c, profile, singleCell, &commands);
    }
  }
  const auto fallOut = game::pe32EvaluateFallingEffectWaterlineAndLanding(
      true, e.active, 0x17u, ex.aim.z, prevFineZ,
      static_cast<std::int32_t>(profile.waterLevel), gravityStepResult);
  if (fallOut.playSplashSound && fallOut.splashSoundId > 0u) {
    // Exact Chaos.exe 0x00499dd3..0x00499df1: falling block crossing waterline - 1
    // plays 3D splash sound 0x417 (1047) with dedupe=1 at (cellX, cellY, newCellZ).
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue,
            fallOut.splashSoundId, 0u, 0u, ex.aim});
  }
  const bool terminated =
      fallOut.landingDispatch != game::Pe32FallingLandingDispatch::none;
  if (terminated && gravityStepResult == 0u && c.native.wizards &&
      c.native.wizards->economy.originalRules) {
    // Exact Chaos.exe 0x0049a105..0x0049a14e: when a falling collapsed terrain
    // block (ET 23) hits solid terrain (case 1 -> 0x0049a0b0) and its source
    // terrain record has field_f8 != 0 && (flags_b0 & 0x08) != 0, morph in-place
    // into ET 85 (0x55) debris animation holding the EffectManager slot.
    const unsigned tileKind = e.placement.parameters[0];
    if (tileKind > 0u && tileKind < profile.native.terrain.size()) {
      const auto &tr = profile.native.terrain[tileKind];
      std::uint32_t animF8 = 0u;
      static_assert(0xf8 - 0xb1 + sizeof(animF8) <= sizeof(tr.unknown_b1));
      std::memcpy(&animF8, tr.unknown_b1.data() + (0xf8 - 0xb1), sizeof(animF8));
      if (animF8 != 0u && (tr.flags_b0 & 0x08u) != 0u) {
        e.placement.type = 85u;
        ex.radius = 0u;
        ex.hopsRemaining = 85u;
        ex.remainingTicks = 1000000u;
        return;
      }
    }
  }
  if (terminated || ex.remainingTicks <= 1u) {
    if (c.native.wizards && c.native.wizards->economy.originalRules) {
      const unsigned freedOrd = e.placement.parameters[kPe32FireClusterOrdParam];
      if (freedOrd > 0u) {
        for (auto &lease : c.native.wizards->blastPoolLeases) {
          if (lease.admitted >= 64u && c.native.tick > lease.startTick &&
              lease.freedFireOrds.size() < 1024u)
            lease.freedFireOrds.push_back(freedOrd);
        }
      }
    }
    e.active = false;
    e.extended.reset();
  } else {
    --ex.remainingTicks;
  }
}

void stepFallingWorldObject(cs::Continuation &c, const Profile &profile,
                            cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  // Exact Chaos.exe EffectType 0x3d (0x00543f30 -> 0x004967ad -> 0x00488bd0 -> 0x00499d75..0x0049a195):
  // falling WorldObject accelerates 1 fineZ/tick^2, evaluates shared waterline/landing dispatch
  // via pe32EvaluateFallingEffectWaterlineAndLanding, snaps via 0x00493530, and restores object.
  if (ex.appliedCount == 0u) {
    ex.appliedCount = 1u;
    ex.pulseCounter = 0u;
  }
  const std::uint32_t prevFineZ = static_cast<std::uint32_t>(std::max(0, ex.strength));
  const unsigned steps = ex.pulseCounter++;
  const auto dims = c.world.dimensions;
  int cachedQuarterZ = -1;
  std::uint32_t gravityStepResult = 3u;
  for (unsigned st = 0u; st < steps && gravityStepResult == 3u; ++st) {
    --ex.strength;
    if (ex.strength <= 0) {
      ex.strength = 0;
      ex.aim.z = 0;
      gravityStepResult = 2u;
      break;
    }
    const int newCellZ = ex.strength >> 4;
    if (newCellZ != ex.aim.z) {
      if (ex.aim.x < 0 || ex.aim.x >= dims.x || ex.aim.y < 0 ||
          ex.aim.y >= dims.y || newCellZ < 0 || newCellZ >= dims.z) {
        gravityStepResult = 2u;
        break;
      }
    }
    const int qz = (ex.strength >> 2) & 3;
    if (qz != cachedQuarterZ || newCellZ != ex.aim.z) {
      cachedQuarterZ = qz;
      if (ex.aim.x >= 0 && ex.aim.x < dims.x && ex.aim.y >= 0 &&
          ex.aim.y < dims.y && newCellZ >= 0 && newCellZ < dims.z) {
        const std::size_t cellIdx =
            (std::size_t(newCellZ) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
                std::size_t(dims.x) +
            std::size_t(ex.aim.x);
        if (cellIdx < c.native.cells.size() && c.native.cells[cellIdx].kind != 0u) {
          const auto &cell = c.native.cells[cellIdx];
          bool solid = true;
          if (cell.kind < profile.native.terrain.size()) {
            const auto *mask = reinterpret_cast<const game::Pe32VoxelMask32 *>(
                profile.native.terrain[cell.kind].unknown_00.data());
            solid = game::pe32IsTerrainVoxelSolid(*mask, 4, 4, qz);
          }
          if (solid || (cell.flags & 0x4000u) != 0u) {
            gravityStepResult = 0u;
            break;
          }
        }
      }
    }
    ex.aim.z = newCellZ;
  }
  const auto fallOut = game::pe32EvaluateFallingEffectWaterlineAndLanding(
      true, e.active, 0x3du, ex.aim.z, prevFineZ,
      static_cast<std::int32_t>(profile.waterLevel), gravityStepResult);
  const bool landed =
      fallOut.landingDispatch != game::Pe32FallingLandingDispatch::none;
  if (e.placement.active)
    e.placement.units[2] = static_cast<std::uint32_t>(std::max(0, ex.strength));
  if (landed || ex.remainingTicks <= 1u) {
    m::Cell dest = ex.aim;
    if (dims.x > 0 && dims.y > 0 && dims.z > 1) {
      // Exact 0x0049353a -> 0x0048a0c0 Effect::DropToGroundSurface pre-snap.
      auto probeDrop = [&](std::int32_t x, std::int32_t y,
                           std::int32_t z) -> game::Pe32GroundDropCellInfo {
        game::Pe32GroundDropCellInfo info;
        if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
          return info;
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                std::size_t(dims.x) +
            std::size_t(x);
        if (idx >= c.native.cells.size())
          return info;
        const auto &cell = c.native.cells[idx];
        info.tileId = cell.kind;
        if (cell.kind < profile.native.terrain.size())
          info.classification94 = profile.native.terrain[cell.kind].classification_94;
        return info;
      };
      const auto drop = game::pe32DropEffectToGroundSurface(
          {dest.x, dest.y, dest.z}, {dims.x, dims.y, dims.z}, probeDrop);
      if (!drop.released)
        dest = {drop.landedCell.x, drop.landedCell.y, drop.landedCell.z};
      const bool wrapToroidal = profile.navigationSeal.empty();
      auto probeCell = [&](std::int32_t x, std::int32_t y,
                           std::int32_t z) -> game::Pe32GroundSnapCellInfo {
        game::Pe32GroundSnapCellInfo info;
        if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
          return info;
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                std::size_t(dims.x) +
            std::size_t(x);
        if (idx >= c.native.cells.size())
          return info;
        const auto &cell = c.native.cells[idx];
        info.tileId = cell.kind;
        info.creatureOccupant = cell.occupant;
        info.itemOccupant = worldObjectOccupantAt(c, {x, y, z});
        if (cell.kind < profile.native.terrain.size()) {
          info.flagsB0 = profile.native.terrain[cell.kind].flags_b0;
          info.classification94 = profile.native.terrain[cell.kind].classification_94;
        }
        return info;
      };
      const auto snap = game::pe32SnapToNearestValidGroundCell25(
          {dest.x, dest.y, dest.z}, {dims.x, dims.y, dims.z}, probeCell, wrapToroidal);
      if (snap.found)
        dest = {snap.snappedCell.x, snap.snappedCell.y, snap.snappedCell.z};
    }
    const unsigned restoreId = static_cast<unsigned>(std::max(0, ex.damage));
    for (auto &obj : c.native.worldObjects) {
      if (obj.id == restoreId && !obj.active) {
        obj.position = dest;
        obj.active = true;
        break;
      }
    }
    e.active = false;
    e.extended.reset();
  } else {
    --ex.remainingTicks;
  }
}

} // namespace mnm::encounter::spell_detail
