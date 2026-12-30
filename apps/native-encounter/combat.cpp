#include "combat_internal.hpp"
#include "pe32_dual_owner_brain.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_task_inputs.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../../reconstruction/combat/autonomy_tables.hpp"
#include <algorithm>
#include <stdexcept>

namespace mnm::encounter::combat_detail {

Combat::Combat(cs::Continuation &state, std::shared_ptr<const Profile> profile)
    : c(state), p(std::move(profile)), aux(getOrCreateAux(&state)) {
  checkBackend(c, isVeterancyBattle(p->bytes));
  if (aux) {
    std::lock_guard<std::mutex> lock(auxRegistryMutex());
    std::vector<ActiveArtifactPickup> persisted;
    std::uint64_t persistedNextId = 1u;
    if (loadPickupsFromBackend(c, persisted, persistedNextId)) {
      aux->activePickups = std::move(persisted);
      aux->nextPickupId = std::max(aux->nextPickupId, persistedNextId);
    } else {
      aux->activePickups.clear();
    }
  }
  need(c.world.creatures.size() == p->initial.world.creatures.size() &&
           c.world.creatures.size() <= (isRealmBattle(p->bytes) ? 125u : 16u),
       "encounter fixed actor pool");
  const bool realmBattle = isRealmBattle(p->bytes);
  const bool multiSpecies =
      isSpeciesSkirmish(p->bytes) || isRealmMapSkirmish(p->bytes) || realmBattle;
  for (const auto &a : c.world.creatures) {
    bool admitted = false;
    if (multiSpecies) {
      const auto &nt = p->native.types.at(a.ai.type);
      const bool isWizard = realmBattle && a.ai.type == 0 && a.ai.kind == 0;
      const bool isCreature = isSupportedSpecies(a.ai.type) && a.ai.kind == 1;
      const bool isHermes = realmBattle && a.ai.type == 27u && a.ai.kind == 1;
      admitted = (isWizard || isCreature || isHermes) &&
                 int(a.width) == nt.width && int(a.height) == nt.height &&
                 int(a.movementKind) == nt.movementKind;
    } else {
      admitted = (a.ai.type == 17 && a.ai.kind == 1 && a.width == 2 && a.height == 2) ||
                 (isRosterBattle(p->bytes) && a.ai.type == 19 && a.ai.kind == 1 && a.width == 1 && a.height == 4) ||
                 (p->scenario == 10 && a.ai.type == 0 && a.ai.kind == 0 && a.width == 1 && a.height == 4);
    }
    need(admitted && !a.form &&
             (multiSpecies ? c.execution.at(a.ai.slot).bonusMode124 <= 2u
                           : (!a.mode && !a.ai.flying &&
                              !c.execution.at(a.ai.slot).bonusMode124)),
         "encounter ordinary actor domain");
  }
}

void Combat::bindActionCallbacks(const std::shared_ptr<Combat> &self,
                                 cs::NativeConsequences &f) {
  auto noop = [](auto &) {};
  // [IMPL] 0x00516fd0 (Creature::HasAdjacentHostileForRenewal): orderMove (0x0050fc2e) &
  // orderTarget (0x0050aea6) check visible adjacent hostiles within 0x0050bd60 reach to set
  // routeRenewal + 10-tick disengage turn cooldown.
  f.execution.movementRenewal = [self](auto &a) {
    return self->hasAdjacentHostileForRenewal(a);
  };
  // [IMPL] 0x00514630 (Creature::AdjustDuplicateFlightAltitude): vertical layer probe on duplicate flying waypoints.
  f.execution.adjustDuplicate = [self](m::Cell &cell) {
    return self->adjustDuplicateFlightAltitude(cell);
  };
  // [IMPL] 0x00517e80 (Creature::ResolveSpiralDuplicateCell) + 0x00517db0 (line reachability):
  // scatters duplicate flying waypoints over the 16-entry 0x005e5408/0x005e53cc spiral table.
  f.execution.duplicateMove = [self](auto &a, auto q) {
    return self->resolveSpiralDuplicateCell(a, q);
  };
  f.callbacks.hit = [self](auto &a) { self->hit(a); };
  // Exact Chaos.exe 0x0050e855 / 0x005171b0: Excalibur (animationKind == 1) melee overlay
  // event 2 deals bonus SPELL[83].Damage via Creature::ApplyDamage (0x00514860).
  f.callbacks.defendedDamage = [self](auto &target, unsigned amount, int owner,
                                      const std::array<int, 2> &) {
    if (amount > 0u)
      self->health(target, m::Entry::defendedDamage, int(amount), owner, -1, true);
  };
  f.damage = [self](auto &a, int amount, int owner, unsigned source) {
    self->health(a, m::Entry::defendedDamage, amount, owner, int(source));
  };
  f.callbacks.stun = [self](auto &a, unsigned d, unsigned mode) {
    self->stun(a, d, mode, false);
  };
  // Exact Chaos.exe 0x0050d060 (512B-1K #99 G3): forward forced flag from special
  // flight actions (e.g. 0x00521dd0 landing stun) so forced stuns bypass behavior 15/16.
  f.flight.stun = [self](auto &a, unsigned d, unsigned mode, unsigned forced) {
    self->stun(a, d, mode, forced != 0u);
  };
  f.callbacks.rangedOpponent = [self](auto &a) {
    return self->findRangedOpponent(a);
  };
  f.callbacks.cue = [self](auto &a, auto cueKind, unsigned) {
    self->recordActionCue(a, cueKind);
  };
  f.callbacks.effect = [self](auto &a, unsigned soundId, auto pos) {
    self->count(5);
    // Exact Chaos.exe 0x0050e7a0 / 0x005170e0 event-4 melee SFX (419, 279, 1, 125, 252, 198)
    // and 0x0050f090 event-3/6 SFX (54 Redcap cap-dip, 192 Troll eat, 515 Griffin wings).
    if (soundId > 0u) {
      recordSimulationCue(
          self->c, {0u, self->c.native.tick, SimulationCueKind::actionAudio,
                    soundId, a.ai.slot, 0u, pos});
    }
  };
  // [OMITTED] 0x0049d310 (EffectManager::SpawnMeleeOverlayHitVfx): spawns pure visual EffectType 0x28 (spell 0x35)
  // at target fine center on melee overlay event 2 (0x0050e860); zero simulation state change.
  f.callbacks.notifyHit = noop;
  // [OMITTED] 0x005120c0 (Creature::RefreshMoveMarkerVfx): local-player destination beacon VFX (+0x6e8).
  // The encounter owns logical orders without command marker effects.
  f.callbacks.updateOrders = noop;
  // [OMITTED] 0x00512220 (Creature::RefreshQueuedOrderMarkersVfx): local-player queued kind-2 waypoint VFX.
  f.execution.deliverQueue = f.callbacks.updateOrders;
  f.callbacks.releaseEngagement = [](auto &a) {
    if (a.ai.incoming)
      --a.ai.incoming;
  };
  f.callbacks.drainForm = [self](auto &a, unsigned mode) {
    self->restoreCreatureForm(a, mode);
  };
  f.callbacks.clearColor = [self](auto &a, unsigned key) {
    self->updateActorColor(a.ai.slot, m::MaintenanceColor::clear, key);
  };
  f.callbacks.pollColor = [self](auto &a, unsigned key) {
    self->updateActorColor(a.ai.slot, m::MaintenanceColor::add, key);
  };
  f.callbacks.releaseEffect = [self](unsigned token) {
    self->releaseEffectToken(token);
  };
  f.callbacks.interactionHit = [self](auto &a) { self->handleInteractionHit(a); };
}

void Combat::bindRangedAndFlightServices(const std::shared_ptr<Combat> &self,
                                         cs::NativeConsequences &f) {
  // Exact Chaos.exe 0x00517750 (Creature::HasValidCachedAttacker): checks +0x6a4
  // (targetMovingAttacker), NOT +0x664 (ai.incoming). Clears +0x6a4/+0x6a8 when stale.
  auto cachedAttackerBlocked = [self](m::AutonomousCreature &a) -> bool {
    if (a.targetMovingAttacker == 0u)
      return false;
    const unsigned idx = a.targetMovingAttacker - 1u;
    if (idx < self->c.world.creatures.size()) {
      const auto &b = self->c.world.creatures[idx];
      if (b.ai.active && b.ai.health && b.ai.slot != a.ai.slot &&
          a.ai.owner >= 0 && a.ai.owner < 8 && b.ai.owner >= 0 && b.ai.owner < 8 &&
          !self->c.world.relation[unsigned(a.ai.owner)][unsigned(b.ai.owner)] &&
          b.ai.action != 14u && !b.ai.motion) {
        cs::NativeCreatureGeometry g(self->c, self->p->native);
        if (g.reach(a, b, a.ai.position))
          return true;
      }
    }
    a.targetMovingAttacker = 0u;
    a.alternateTarget = -1;
    return false;
  };
  f.behavior.blocked = cachedAttackerBlocked;
  f.behavior.rangedOpponent = [self](auto &a) {
    return self->findRangedOpponent(a);
  };
  f.behavior.restoreForm = [self](auto &a, unsigned mode) {
    if (self->c.native.wizards && self->c.native.wizards->economy.originalRules &&
        a.ai.slot < self->c.maintenance.size() &&
        self->c.maintenance[a.ai.slot].status819 > 0u) {
      self->applyLevitateWindDrift(a, mode);
      return;
    }
    self->restoreCreatureForm(a, mode);
  };
  f.ranged.blocked = cachedAttackerBlocked;
  f.ranged.inRange = [self](auto &a, const auto &target, unsigned range) {
    return self->rangedInRange(a, target, range);
  };
  // [IMPL] 0x0050efc0 -> 0x004f61f0 (3D Bresenham path check) guarding 0x0050b650 (ranged kite step).
  f.ranged.closeResponse = [self](auto &a, auto from, auto to) {
    cs::NativeCreatureGeometry g(self->c, self->p->native);
    if (!g.bresenhamPath(a, from, to))
      return false;
    return self->tryRangedKiteStep(a);
  };
  f.ranged.prepareResponse = [self](auto &a) {
    return self->prepareRangedKiteResponse(a);
  };
  // Leave f.flight.fallDamage unset so NativeContext::computeFallDamage
  // (exact Chaos.exe 0x00513c20..0x00513cbc) is used uniformly across flight,
  // segment completion, and movement landings.
  f.flight.defended = [self](auto &a, unsigned damage, int owner, bool notify) {
    if (damage)
      self->typedDamage(a, int(damage), DamageKind::fall, owner, -1, notify);
  };
}

void Combat::bindMovementAndSegmentServices(const std::shared_ptr<Combat> &self,
                                            cs::NativeConsequences &f) {
  auto noop = [](auto &) {};
  auto no = [](auto &) { return false; };
  // [IMPL] 0x00517580 (Creature::CheckMotionOpponentResponse): unconditionally overridden by
  // NativeContext::bodyProviders (apps/command-session/native_providers.cpp) with model::motionOpponentResponse.
  f.motion.response = no;
  // [OMITTED] 0x005109b0..0x00510a48 (0x00464ca0/0x00464cb0/0x00494a50/0x00464e20): pure secondary sprite/bow/aux
  // ANI facing sync on behavior-14 reverse flip; logical direction & animationFacing are already updated.
  f.motion.visualFacing = noop;
  f.motion.footstep = [self](auto &) { self->count(5); };
  // [IMPL] 0x00516ee0 (Creature::HasCachedMotionOpponent): unconditionally overridden in native_providers.cpp.
  f.segment.precheck = no;
  // [IMPL] 0x00516d60 (Creature::AttackCachedOpponent): unconditionally overridden in native_providers.cpp.
  f.segment.immediate = no;
  // [IMPL] 0x00514360 (Creature::CheckDisplacementWait): unconditionally overridden in native_providers.cpp.
  f.segment.fallback = no;
  // [OMITTED] 0x00510f70..0x00510fea (0x00464ca0/0x00464cb0/0x00494a50/0x00464e20): pure visual attachment
  // ANI facing sync on segment setup; logical direction & animationFacing are already updated.
  f.segment.visualFacing = noop;
  f.segment.hazard = [self](const auto &a, auto q) {
    return self->isCellHazardous(a, q);
  };
  // [IMPL] 0x0051a8f0 -> 0x00468470 (Creature::TriggerTileWorldObject): latch tile-entry
  // pickup trigger for advanceWorldObjects() on segment completion (0x005125d1).
  f.completion.environment = [self](auto &a) {
    if (self->aux) {
      std::lock_guard<std::mutex> lock(auxRegistryMutex());
      if (a.ai.slot >= self->aux->tilePickupAnchors.size())
        self->aux->tilePickupAnchors.resize(a.ai.slot + 1u);
      self->aux->tilePickupAnchors[a.ai.slot].pendingTrigger = true;
    }
  };
  // [ALT-PHASE] 0x0050f850 -> 0x004f35d0 (Creature::CheckAdjacentDoorsAndKeys): adjacent door/gate auto-open
  // and Door Key (51) / Hand of Glory (16) unlock runs in CampaignMissionSession::step() -> DoorGateSystem.
  f.completion.animation = noop;
  auto rearmPoPOnTileEntry = [self](auto &a) {
    // Exact Chaos.exe 0x0051a8f0 -> 0x004684cb -> 0x0051e7d0 (SetOnPoP(1)):
    // whenever a creature completes a tile step onto a cell overlapping a Place
    // of Power (including a 2x2 creature moving between tiles of the same PoP),
    // SetOnPoP(1) re-allocates ET 17 glow and resets powerDeadline (+0x100) to
    // g_gameTick + ManaRecoveryDelay.
    if (self->c.native.wizards && self->c.native.wizards->economy.originalRules &&
        !a.block7c && a.ai.type != 27u && self->p) {
      auto &ws = *self->c.native.wizards;
      const auto sites = mnm::encounter::realmPowerSites(self->c, *self->p);
      if (ws.popEffectAllocTick.size() < sites.size())
        ws.popEffectAllocTick.resize(sites.size(), 0u);
      const int span = std::max(1, int(a.width));
      for (std::size_t si = 0u; si < sites.size(); ++si) {
        const auto &pt = sites[si].position;
        if (pt.x >= a.ai.position.x && pt.x < a.ai.position.x + span &&
            pt.y >= a.ai.position.y && pt.y < a.ai.position.y + span &&
            pt.z == a.ai.position.z && a.finePosition.z >= pt.z * 16) {
          a.ai.gateFC = 1u;
          ws.popEffectAllocTick[si] = std::max(1u, self->c.native.tick);
          if (a.ai.slot < self->c.maintenance.size()) {
            self->c.maintenance[a.ai.slot].upkeepDeadline =
                self->c.native.tick + self->p->native.maintenance.upkeepInterval;
          }
          break;
        }
      }
    }
  };
  // [IMPL] 0x0051aa30 (Creature::CheckStepTileFireAndCrush) + 0x004eb820 (TerrainCell::MorphKind):
  // stepping onto active SPELL_58 fire tile ignites creature (+0x744/+0x748/+0x74c), and
  // stepping onto a crushable terrain tile (+0xc8 != -1) morphs cell.kind + flags in-place.
  f.completion.terrain = [self, rearmPoPOnTileEntry](auto &a) {
    self->checkStepTileFireAndCrush(a);
    rearmPoPOnTileEntry(a);
  };
  if (self->c.native.ownerPlanner && self->c.native.ownerPlanner->grouped &&
      self->c.native.ownerPlanner->grouped->replanning &&
      self->c.native.ownerPlanner->grouped->replanning->eventInputs) {
    f.completion.score = [self](unsigned type, float ratio) {
      return m::contributionAccount(self->p->taskCredit, type, 0, 0, 0, 0, ratio);
    };
  }
  // [IMPL] 0x0050ed80 (Creature::TryAdjacentHazardOrObstacleInteract) + 0x0050ef94 species table:
  // checks adjacent flag-0x20 obstacle / destructible / Gooey Blob (EffectType 0x1a) to pause 10 or strike (action 18).
  f.movement.fallback = [self](auto &a) {
    return self->tryAdjacentObstacleFallback(a);
  };
  f.movement.renew = [self](auto &a, const std::array<unsigned, 8> &order) {
    self->renewMovementOrder(a, order);
  };
  // [IMPL] 0x00464c80 (AniController::Reset on +0x7d5 overlay): unconditionally bound by NativeContext::body
  // (apps/command-session/native_providers.cpp) to clear channel(actor, true).
  f.movement.clearOverlay = noop;
  // [IMPL] Dual VA in movementBehavior (0x00510010):
  //   - type == 27 finish (0x0051042d -> 0x0051f5e0): clear auxiliary anim flags (animation889/animation8bd).
  //   - post-landing (0x005103df -> 0x0051aa30 + 0x004eb820): fire ignition + terrain crush morph.
  f.movement.invalidate = [self](auto &a) {
    if (a.ai.type == 27u) {
      auto &mt = self->c.maintenance.at(a.ai.slot);
      mt.animation889 = 0u;
      mt.animation8bd = 0u;
      return;
    }
    self->checkStepTileFireAndCrush(a);
  };
  // [IMPL] 0x0051a8f0 (0x005103d1 -> 0x00468470): latch post-landing tile-entry pickup trigger
  // and re-arm Place-of-Power deadline/glow (0x004684cb -> 0x0051e7d0 SetOnPoP(1)).
  f.movement.settle = [self, rearmPoPOnTileEntry](auto &a) {
    if (self->aux) {
      std::lock_guard<std::mutex> lock(auxRegistryMutex());
      if (a.ai.slot >= self->aux->tilePickupAnchors.size())
        self->aux->tilePickupAnchors.resize(a.ai.slot + 1u);
      self->aux->tilePickupAnchors[a.ai.slot].pendingTrigger = true;
    }
    rearmPoPOnTileEntry(a);
  };
  // [ALT-PHASE] 0x0050f850 (0x005103d8 -> 0x004f35d0): post-landing adjacent door/key unlock handled by DoorGateSystem.
  f.movement.refresh = noop;
  f.movement.remove = [self](auto &a) { self->remove(a); };
}

void Combat::bindMaintenanceServices(const std::shared_ptr<Combat> &self,
                                     cs::NativeConsequences &f) {
  auto noop = [](auto &) {};
  // [OMITTED] 0x00509e59..0x00509eb3 (0x00464b30/0x00464c10/0x00464d70): raw ANI frame-pointer bounds guard;
  // NoCdAnimationController in native_providers.cpp maintains valid bounds on every tick.
  f.maintenance.repairAnimation = noop;
  // [OMITTED] 0x00508040 (Creature::UpdateAiPerceivedWizardMana): updates Chaos.exe legacy AI perceived enemy mana
  // array (+0xe2b); native strategic AI reads economy state directly (see wizards.cpp).
  f.maintenance.refresh = noop;
  f.maintenance.expireStatus = [self](auto &a) { self->expireCreatureStatus(a); };
  // [IMPL] 0x00514c60 (Creature::ScanOwnerConversion):
  // Lord-rank (bonusMode124 == 2) same-species hostile ownership-conversion aura
  // scanning 10 slots per tick via reconstruction::combat::scanOwnerConversion.
  f.maintenance.bonusWork = [self](auto &a) {
    self->runOwnerConversionAura(a);
  };
  f.maintenance.expireForm = [self](auto &a) {
    self->restoreCreatureForm(a, 0u);
  };
  f.maintenance.expireLevitate = [self](auto &a) {
    self->endLevitate(a);
  };
  // [IMPL] 0x00514040 (Creature::PulseLureAura) + 0x00515270 (sight/LOS):
  // pulses SPELL_50.SpellStrength (8) vs target intelligence every tick while Lure
  // (status780 > 0 with statusEffect == 50) is active to attract nearby non-wizard creatures.
  f.maintenance.repairStatus = [self](auto &a) { self->pulseLureAura(a); };
  // [IMPL] 0x0051ef60 (Creature::ForceOrnithopterLanding): forces landing when Ornithopter flight809 expires airborne.
  f.maintenance.repairFlight = [self](auto &a) { self->forceOrnithopterLanding(a); };
  // [IMPL] 0x0049d070 (EffectManager::SpawnLifespanExpireVfx): when lifespan <= 30
  // and marker750 == 0, spawns EffectType 0x2f (47, spell 0x26 = 38 Bury sink) and
  // plays PlaySound3D(0x2db = 731) via 0x0049504c.
  f.maintenance.activate = [self](auto &a) {
    if (!self->c.native.wizards || !self->c.native.wizards->economy.originalRules)
      return;
    recordSimulationCue(
        self->c, {0u, self->c.native.tick, SimulationCueKind::effectCue,
                  731u, a.ai.slot, 38u, a.ai.position});
    auto &ws = *self->c.native.wizards;
    for (auto &ef : ws.effects) {
      if (ef.active)
        continue;
      const unsigned prevGen = ef.generation;
      ef = {};
      ef.generation = prevGen + 1u;
      if (ef.generation == 0u)
        ef.generation = 1u;
      ef.active = true;
      ef.spell = 38u;
      ef.placement.active = true;
      ef.placement.initialized = true;
      ef.placement.type = 47u; // Exact ET 0x2f BURY
      // Exact Chaos.exe 0x00495061 -> 0x004898a0: ET 47 (0x2f Bury) snaps to target's
      // raw finePosition (x, y, z) without half-tile +16 XY offsets, and derives cell
      // coordinates (x>>5, y>>5, z>>4) from finePosition.
      ef.placement.units = {unsigned(a.finePosition.x),
                            unsigned(a.finePosition.y),
                            unsigned(a.finePosition.z)};
      ef.placement.position = {unsigned(a.finePosition.x >> 5),
                               unsigned(a.finePosition.y >> 5),
                               unsigned(a.finePosition.z >> 4)};
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      ex.owner = unsigned(std::max(0, a.ai.owner));
      ex.source = a.ai.slot;
      ex.origin = a.ai.position;
      ex.aim = a.ai.position;
      ex.resolved = true;
      ex.remainingTicks = 19u; // Exact 18 active ticks of ET 0x2f Bury sink animation
      ef.extended = std::move(ex);
      break;
    }
  };
  // [OMITTED] 0x00485b10 (DebugLog::WriteRandomSeedTrace): developer debug trace guarded by 0x6e1f30.
  f.maintenance.diagnostic = noop;
  f.maintenance.color = [self](auto &a, auto op, unsigned key) {
    self->updateActorColor(a.ai.slot, op, key);
  };
  f.maintenance.upkeep = [self](auto &a) {
    // Exact Chaos.exe Creature::Update PoP mana pulse (0x00509fa4..0x0050a0da):
    // every living non-illusion, non-Hermes creature with +0xfc (gateFC) != 0 and
    // g_gameTick > +0x100 (upkeepDeadline) awards ManaRecovery << 8 fp8 to its
    // owner wizard and advances +0x100 = g_gameTick + ManaRecoveryDelay.
    if (!a.ai.active || a.ai.health == 0u || a.block7c != 0u || a.ai.type == 27u)
      return;
    if (a.ai.owner < 0)
      return;
    if (self->c.native.wizards && self->c.native.wizards->economy.originalRules) {
      auto &ws = *self->c.native.wizards;
      const unsigned pulseFp8 =
          game::pe32PowerPointPulseFp8(self->p->pe32ManaSystemRules);
      if (pulseFp8 == 0u)
        return;
      for (auto &ctrl : ws.controllers) {
        if (ctrl.actor >= self->c.world.creatures.size())
          continue;
        const auto &wiz = self->c.world.creatures[ctrl.actor];
        if (wiz.ai.active && wiz.ai.health > 0u && wiz.ai.owner == a.ai.owner) {
          auto &res = ws.admission.resource.at(ctrl.actor);
          const unsigned cap = ctrl.maximumMana * 256u;
          res = std::min(cap, res + pulseFp8);
          ++ws.regeneration;
          ++ws.economy.powerPointTicks;
          return;
        }
      }
      return;
    }
    self->grantOwnerMana(
        a.ai.owner,
        unsigned(std::max<std::int32_t>(0, self->p->pe32StatusTick.manaPerPulse)), 0u);
  };
  f.maintenance.health = [self](auto &a, int n, int owner, bool notify) {
    self->health(a, m::Entry::signedHealth, n, owner, -1, notify);
  };
  f.maintenance.drain = [self](auto &a, unsigned quantity) {
    self->drainActorMana(a, quantity);
  };
  f.maintenance.restoreMode = [self](auto &a, unsigned mode) {
    if (self->c.native.wizards && self->c.native.wizards->economy.originalRules &&
        a.ai.slot < self->c.maintenance.size() &&
        self->c.maintenance[a.ai.slot].status819 > 0u) {
      if (mode == UINT32_MAX)
        self->reactivateLevitate(a);
      else
        self->applyLevitateWindDrift(a, mode);
      return;
    }
    a.mode = mode;
    self->c.execution.at(a.ai.slot).dirtyValue = 1u;
  };
  f.maintenance.ownerEvent = [self](auto &a, unsigned owner) {
    self->handleMaintenanceOwnerEvent(a, owner);
  };
  f.maintenance.effect = [self](auto &a, std::optional<unsigned> &token, unsigned soundId) {
    if (!token.has_value() && soundId > 0u) {
      // Exact Chaos.exe 0x0050a146 (0x2c9 = 713 Pestilence DirectSound loop-retry
      // when [esi+0x120] == 0 due to voice-steal/cure/death), 0x0050a5c4 (0x2ee = 750
      // Ornithopter takeoff loop), and 0x0050a750 (0x2f1 = 753 fuel-out).
      // Always populate token ([esi+0x120]) so subsequent Pestilence re-infection
      // checks (0x00516104..0x00516112) match retail handle state, while skipping
      // the DirectSound voice-pool-dependent 0x0050a146 retry cue.
      token = soundId;
      if (soundId != 0x2c9u) {
        recordSimulationCue(
            self->c, {0u, self->c.native.tick, SimulationCueKind::effectCue,
                      soundId, a.ai.slot, 0u, a.ai.position});
      }
    }
    self->count(5);
  };
  f.maintenance.releaseEffect = [self](unsigned token) {
    self->releaseEffectToken(token);
  };
  f.maintenance.repairReference = [self](unsigned slot) {
    for (auto &mt : self->c.maintenance) {
      if (mt.status780 == 0u && mt.statusEffect == 50u)
        mt.statusEffect.reset();
    }
    self->repairPeers(slot);
  };
  f.maintenance.remove = [self](auto &a) { self->remove(a); };
  // [OMITTED] Dual VA in maintainCreature (0x00509e50):
  //   - lifespan == 0 (0x0050a20b -> 0x0051f5e0): clears animation889/8bd + Win32 wizard-defeat HUD/VFX (0x4da720/0x49d640).
  //   - Ornithopter expire (0x0050a631 -> 0x0049d400): pure smoke/poof VFX at creature fine center.
  f.maintenance.removeFromWorld = [self](auto &a) {
    auto &mt = self->c.maintenance.at(a.ai.slot);
    mt.animation889 = 0u;
    mt.animation8bd = 0u;
  };
}

void Combat::bindDeathServices(const std::shared_ptr<Combat> &self,
                               cs::NativeConsequences &f) {
  f.death.remove = [self](auto &a) { self->remove(a); };
  f.death.explode = [self](auto &a, int power, unsigned dropoff) {
    self->handleHellHoundDeathBlast(a, power, dropoff);
  };
  f.death.specialRemoval = [self](auto &a) {
    self->handlePhoenixDeathFireWave(a);
  };
  f.death.registerCorpse = [self](auto &a) { self->recordCorpse(a); };
  // [IMPL] 0x0052af60 (CreatureManager::UnregisterCorpseListAndFlag): remove decayed corpse (corpseB == 4).
  f.death.releaseReference = [self](auto &a) { self->unregisterCorpse(a); };
  // [IMPL] 0x0050d695..0x0050d6f8 (deathBehavior gateFC upkeep contribution accounting via 0x00416d80).
  f.death.releaseUpkeep = [self](auto &a) { self->releaseUpkeepContribution(a); };
  f.death.releaseOccupancy = [self](auto &a, auto q) {
    const auto d = self->c.world.dimensions;
    if (d.x <= 0 || d.y <= 0 || d.z <= 0 || q.z < 0 || q.z >= d.z)
      return;
    auto normCell = [&](m::Cell p) -> m::Cell {
      return {((p.x % d.x) + d.x) % d.x, ((p.y % d.y) + d.y) % d.y, p.z};
    };
    auto ownsCell = [&](m::Cell p) -> bool {
      if (p.z < 0 || p.z >= d.z)
        return false;
      const auto n = normCell(p);
      const std::size_t idx =
          (std::size_t(n.z) * std::size_t(d.y) + std::size_t(n.y)) * std::size_t(d.x) +
          std::size_t(n.x);
      return idx < self->c.native.cells.size() &&
             self->c.native.cells[idx].occupant == std::uint16_t(a.ai.slot + 1u);
    };
    const auto nq = normCell(q);
    if (a.ai.motion && a.ai.slot < self->c.actions.segments.size()) {
      const auto &seg = self->c.actions.segments[a.ai.slot];
      if (seg.cursor < seg.count && seg.cursor < seg.route.size()) {
        const auto nSeg = normCell(seg.route[seg.cursor].position);
        const auto nPos = normCell(a.ai.position);
        if (nq == nPos && !(nSeg == nPos) && ownsCell(nSeg))
          return;
      }
    }
    if (!ownsCell(nq))
      return;
    cs::NativeCreatureGeometry g(self->c, self->p->native);
    g.reserve(a, nq, false);
  };
}

void Combat::bindAutonomyServices(const std::shared_ptr<Combat> &self,
                                  cs::NativeConsequences &f) {
  f.autonomy.geometry.hazardOffsets = m::originalHazardOffsets;
  f.autonomy.geometry.escapeOffsets = m::originalEscapeOffsets;
  f.autonomy.geometry.retreatOffsets = m::originalRetreatOffsets;
  f.autonomy.geometry.routeOffsets = m::originalRouteOffsets;
  f.autonomy.geometry.hazardous = [self](const auto &a, auto q) {
    return self->isCellHazardous(a, q);
  };
  f.autonomy.geometry.objectReachable = [self](const auto &a, auto from, auto to) {
    if (m::creatureDistance(from, to, self->c.world.dimensions) > 24)
      return false;
    cs::NativeCreatureGeometry g(self->c, self->p->native);
    // Exact Chaos.exe 0x0051d7b0 -> 0x00517db0 -> 0x004f4ba0 straight-line reachability check.
    return g.legal(a, to) && g.line(a, from, to);
  };
  f.autonomy.geometry.lineOfSight = [self](const auto &a, auto target) {
    if (!self->c.native.ownerVisibility)
      return true;
    return cs::nativePointSight(self->c, self->p->native, a.ai.slot, target);
  };
  f.autonomy.geometry.threatReaches = [self](const auto &a, const auto &threat) {
    return self->threatReachesActor(a, threat);
  };
  f.autonomy.prepareInteraction = [self](auto &a) {
    self->prepareAutonomyInteraction(a);
  };
  f.autonomy.useInventory = [self](auto &a, auto &entry) {
    self->useAutonomyInventoryItem(a, entry);
  };
  f.autonomy.refreshInventory = [self](unsigned slot) {
    self->refreshAutonomyInventory(slot);
  };
  f.autonomy.orient = [self](m::Cell target) {
    if (!self->c.world.creatures.empty()) {
      auto &w0 = self->c.world.creatures.front();
      if (w0.ai.active)
        self->orientActorToward(w0, target);
    }
  };
  f.autonomy.changeHealth = [self](auto &a, int n) {
    self->health(a, m::Entry::signedHealth, n);
  };
  f.autonomy.formActive = [self](const auto &a) {
    return a.ai.slot < self->c.maintenance.size() &&
           self->c.maintenance[a.ai.slot].status819 > 0u;
  };
}

cs::NativeConsequences Combat::services(const std::shared_ptr<Combat> &self) {
  // Top-down Chaos.exe VA provider matrix (see research/runtime/native-encounter-provider-spell-matrix.md):
  // Every callback below is mapped to its exact Chaos.exe VA and classified as:
  //   [IMPL]        implemented directly here or unconditionally bound in apps/command-session/native_providers.cpp
  //   [ALT-PHASE]   implemented in an explicit encounter/campaign phase (advanceWorldObjects / DoorGateSystem)
  //   [OMITTED]     intentionally omitted with static PE32 proof (pure VFX / UI marker / debug log / legacy AI cache)
  //   (0 remaining gameplay gaps in Combat::services().)
  cs::NativeConsequences f;
  f.bindCommands = [self](auto &context) { self->commands = &context; };
  bindActionCallbacks(self, f);
  bindRangedAndFlightServices(self, f);
  if (c.native.wizards) {
    f.worldWork = [self](auto &) { self->advancePreCreatureSystems(); };
    f.postCreatureWorldWork = [self](auto &) { self->advancePostCreatureSystems(); };
    f.tickPendingTeleport = [self](auto &a) {
      if (!self->c.native.wizards || !self->commands || !self->p ||
          !self->c.native.wizards->economy.originalRules)
        return;
      auto &pts = self->c.native.wizards->pendingTeleports;
      if (pts.empty())
        return;
      for (std::size_t i = 0u; i < pts.size(); ++i) {
        if (pts[i].actor != a.ai.slot)
          continue;
        if (pts[i].remainingTicks > 1u) {
          --pts[i].remainingTicks;
        } else {
          const auto pt = pts[i];
          pts.erase(pts.begin() + std::ptrdiff_t(i));
          (void)performTeleport(self->c, *self->p, *self->commands,
                                pt.actor, pt.destination, pt.airborneDrop);
        }
        return;
      }
    };
  } else {
    f.worldWork = [self](auto &) { self->advanceWorldSystems(); };
  }
  bindMovementAndSegmentServices(self, f);
  bindMaintenanceServices(self, f);
  bindDeathServices(self, f);
  bindAutonomyServices(self, f);
  f.region = [self](const auto &a) { return self->resolveActorRegion(a); };
  f.preDecision = [self](auto &a) {
    // Keep a.ai.gateFC (+0xfc onPoP, Chaos.exe 0x004684cb / 0x00512570) synced
    // before autonomousDecision runs on phase20 (including tick 1 spawn or same-tick moves).
    bool hasActivePoP = false;
    bool onPoP = false;
    const int span = std::max(1, int(a.width));
    for (const auto &obj : self->c.native.worldObjects) {
      if (!obj.active || obj.owner == 2 || obj.objectType != 61u)
        continue;
      hasActivePoP = true;
      if (obj.position.z == a.ai.position.z &&
          obj.position.x >= a.ai.position.x &&
          obj.position.x < a.ai.position.x + span &&
          obj.position.y >= a.ai.position.y &&
          obj.position.y < a.ai.position.y + span) {
        onPoP = true;
        break;
      }
    }
    if (hasActivePoP) {
      const bool origRules =
          self->c.native.wizards && self->c.native.wizards->economy.originalRules;
      if (!a.block7c && onPoP) {
        if (a.ai.gateFC == 0u) {
          a.ai.gateFC = 1u;
          if (a.ai.slot < self->c.maintenance.size())
            self->c.maintenance[a.ai.slot].upkeepDeadline =
                self->c.native.tick + self->p->native.maintenance.upkeepInterval;
        } else if (a.ai.gateFC == 2u) {
          a.ai.gateFC = 1u;
        }
      } else if (!onPoP) {
        // Exact Chaos.exe 0x00512570: Teleport does not clear +0xfc (onPoP), so a
        // saved/teleported sticky gateFC==2u persists until the creature next moves.
        if (!origRules || a.ai.gateFC != 2u || a.ai.motion || a.ai.action == 2u ||
            a.ai.behavior == 5u || a.ai.health == 0u) {
          a.ai.gateFC = 0u;
        }
      }
    }
  };
  f.ownerWork = [self](auto &a) { self->runStrategicCreatureWork(a); };
  return f;
}

} // namespace mnm::encounter::combat_detail

namespace mnm::encounter {
using namespace combat_detail;

cs::NativeConsequenceFactory consequences(const Profile &p) {
  auto owned = std::make_shared<const Profile>(p);
  return [owned](auto &c) {
    auto fx = std::make_shared<Combat>(c, owned);
    return fx->services(fx);
  };
}
std::shared_ptr<const cs::Runtime> runtime(const Profile &p,cs::NativeOwnerTaskVerifier verifier, WizardVerifier wizardVerifier, bool deferOwnerVisibility) {
  const auto owned = std::make_shared<const Profile>(p);
  auto lower=consequences(*owned);
  cs::NativeConsequenceFactory checked=[verifier,owned,wizardVerifier,deferOwnerVisibility](auto &c){
    if (!deferOwnerVisibility && owned->pe32DualOwnerBrain && !c.native.dualOwnerBrainRuntime) {
      auto freshBrain = std::make_shared<Pe32DualOwnerBrain>();
      freshBrain->traceEnabled = owned->pe32DualOwnerBrain->traceEnabled;
      freshBrain->continuousSavSegment = owned->pe32DualOwnerBrain->continuousSavSegment;
      c.native.dualOwnerBrainRuntime = std::move(freshBrain);
    }
    auto combat = std::make_shared<Combat>(c, owned);
    auto fx = combat->services(combat);
    fx.verifyOwnerTask=verifier;
    auto baseWorldWork=fx.worldWork;
    auto basePostWorldWork=fx.postCreatureWorldWork;
    if(c.native.wizards){
      const auto effects=fx;
      // PE32 World::Update (0x0046afc0): wizard controllers & mana regen run before
      // creature pool/pathfinding (Phases 9..10); spells, missiles & world objects
      // run after creatures (Phases 15..19); 12-phase owner visibility runs at
      // 0x0046bb89 after Phase 24 EVT Script VM (or post-work in non-campaign battles).
      fx.worldWork=[&c,owned,effects,baseWorldWork](auto &commands){
        if(baseWorldWork)baseWorldWork(commands);
        advanceWizardPreCreature(c,*owned,commands,effects);
      };
      fx.postCreatureWorldWork=[&c,owned,combat,effects,basePostWorldWork,wizardVerifier](auto &commands){
        (void)basePostWorldWork;
        // Exact Chaos.exe EffectManager slot order: advance pre-existing EAT_FOOD (ET 38)
        // & pickup animations BEFORE short-lived spells/projectiles stepped in slot order.
        combat->advanceActivePickups();
        auto stepProjAtSlot = [combat](unsigned effSlot) {
          combat->advanceCreatureProjectilesAtEffectSlot(effSlot);
        };
        advanceWizardPostCreatureSpells(c,*owned,commands,effects,stepProjAtSlot);
        combat->advancePostCreatureSystems(/*skipActivePickups=*/true);
        advanceWizardPostCreatureSummons(c,*owned,commands,effects);
        if(wizardVerifier)wizardVerifier(c);
      };
      fx.refreshVisibilityAfterPostWork=true;
      fx.deferOwnerVisibility=deferOwnerVisibility;
    }
    return fx;
  };
  auto providers = cs::nativeProviders(p.native, std::move(checked));
  std::function<std::vector<std::uint8_t>(const cs::Continuation &)> captureDualBrain;
  std::function<void(cs::Continuation &, const std::vector<std::uint8_t> &)> restoreDualBrain;
  if (!deferOwnerVisibility && owned->pe32DualOwnerBrain) {
    auto tmpl = owned->pe32DualOwnerBrain;
    captureDualBrain = [](const cs::Continuation &c) {
      if (const auto *b =
              static_cast<const Pe32DualOwnerBrain *>(c.native.dualOwnerBrainRuntime.get())) {
        return encodePe32DualOwnerBrain(*b);
      }
      Pe32DualOwnerBrain empty;
      return encodePe32DualOwnerBrain(empty);
    };
    restoreDualBrain = [tmpl](cs::Continuation &c, const std::vector<std::uint8_t> &bytes) {
      auto fresh = std::make_shared<Pe32DualOwnerBrain>();
      fresh->traceEnabled = tmpl->traceEnabled;
      fresh->continuousSavSegment = tmpl->continuousSavSegment;
      if (!bytes.empty())
        decodePe32DualOwnerBrain(bytes, *fresh);
      c.native.dualOwnerBrainRuntime = std::move(fresh);
    };
  }
  return std::make_shared<const cs::Runtime>(
      p.initial, p.bytes, [providers, owned, lower](cs::Continuation &c) {
        auto hooks = providers(c);
        const bool anyHuman =
            std::any_of(c.world.human.begin(), c.world.human.end(), [](bool h) { return h; });
        if (c.native.wizards && anyHuman) {
          hooks.cast = [&c, owned, lower](auto &commands, const auto &intent) {
            auto fx = lower(c);
            if (fx.bindCommands)
              fx.bindCommands(commands);
            castPlayerSpell(c, *owned, commands, fx, intent);
          };
        }
        hooks.useItem = [&c, owned](auto &commands, const auto &intent) {
          if (!activateInventoryArtifact(c, *owned, commands, intent.actor.slot, intent.spell))
            throw std::invalid_argument("Inventory artifact could not be activated");
        };
        return hooks;
      }, [enabled = isVeterancyBattle(p.bytes), owned](const auto &c) {
        checkBackend(c, enabled);
        if (!owned->dynamicSpecies.empty() && c.native.worldSummonGenerations) {
          for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
            if (!(*c.native.worldSummonGenerations)[i])
              continue;
            const auto &a = c.world.creatures[i];
            const auto it = owned->dynamicSpecies.find(a.ai.type);
            need(it != owned->dynamicSpecies.end(),
                 "dynamic summon species not in battle roster");
            const auto &sp = it->second;
            const unsigned lordMaxHp = unsigned(std::max<std::int32_t>(
                1, game::pe32ApplyCreatureRankBooster(int(sp.maximumHealth), 1u,
                                                      owned->pe32ManaSystemRules)));
            const unsigned kingMaxHp = unsigned(std::max<std::int32_t>(
                1, game::pe32ApplyCreatureRankBooster(int(sp.maximumHealth), 2u,
                                                      owned->pe32ManaSystemRules)));
            // Permit base species HP, Lord/King rank boosters, and scripted
            // InitialHealth overrides on stitched campaign missions (e.g. Medieval
            // R11/R13 heroes with 337/405 HP).
            const bool validMaxHp = a.ai.maximumHealth == sp.maximumHealth ||
                                    (enabled && (a.ai.maximumHealth == lordMaxHp ||
                                                 a.ai.maximumHealth == kingMaxHp ||
                                                 (owned->regionPlan.has_value() &&
                                                  a.ai.maximumHealth >= sp.maximumHealth &&
                                                  a.ai.maximumHealth <= 100000u)));
            need(validMaxHp &&
                     a.width == unsigned(sp.nativeType.width) &&
                     a.height == unsigned(sp.nativeType.height) &&
                     a.movementKind == unsigned(sp.nativeType.movementKind) &&
                     a.ai.hth == sp.hth,
                 "dynamic summon slot profile mismatch");
          }
        }
      }, std::move(captureDualBrain), std::move(restoreDualBrain));
}
game::CreatureRuleSession create(const Profile &p, unsigned seed,cs::NativeOwnerTaskVerifier verifier, WizardVerifier wizardVerifier) {
  return {runtime(p,std::move(verifier),std::move(wizardVerifier)), p.bytes, seed, unsigned(p.initial.world.creatures.size())};
}
cs::LiveSession createLive(const Profile &p, unsigned seed,cs::NativeOwnerTaskVerifier verifier, WizardVerifier wizardVerifier) {
  return {runtime(p,std::move(verifier),std::move(wizardVerifier)), seed};
}
bool activateInventoryArtifact(cs::Continuation &c, const Profile &p,
                               cs::model::OwnedCreatureCommands &commands,
                               unsigned actorSlot, unsigned invIndex) {
  auto owned = std::make_shared<const Profile>(p);
  Combat combat(c, std::move(owned));
  combat.setCommands(&commands);
  return combat.activateInventorySlot(actorSlot, invIndex);
}
bool activateInventoryArtifact(cs::LiveSession &session, const Profile &p,
                               unsigned actorSlot, unsigned invIndex) {
  bool activated = false;
  session.mutateWithCommands(
      [&](cs::Continuation &c, cs::model::OwnedCreatureCommands &commands) {
        activated = activateInventoryArtifact(c, p, commands, actorSlot, invIndex);
      });
  return activated;
}
bool giveInventoryItem(cs::Continuation &c, const Profile &p,
                       unsigned actorSlot, unsigned objectId, bool notifyUi) {
  if (actorSlot >= c.world.creatures.size() || !c.world.creatures[actorSlot].ai.active)
    return false;
  auto owned = std::make_shared<const Profile>(p);
  Combat combat(c, std::move(owned));
  const game::ArtifactRuleSpec *artSpec =
      objectId <= 122u ? p.artifactCatalog.find(objectId) : nullptr;
  const unsigned effCharges =
      artSpec ? std::max(1u, artSpec->initialCharges) : 1u;
  unsigned effMag = 1u;
  if (artSpec) {
    if (artSpec->dispatchKind == game::Pe32ObjectDispatchKind::food)
      effMag = artSpec->healthRestore > 0 ? unsigned(artSpec->healthRestore) : 40u;
    else if (artSpec->dispatchKind == game::Pe32ObjectDispatchKind::manaSprite)
      effMag = artSpec->manaRestore > 0 ? unsigned(artSpec->manaRestore) : 30u;
    else
      effMag = artSpec->data1 > 0 ? unsigned(artSpec->data1) : 1u;
  }
  return combat.addToInventory(c.world.creatures[actorSlot], objectId, effMag,
                               effCharges, notifyUi);
}
bool giveInventoryItem(cs::LiveSession &session, const Profile &p,
                       unsigned actorSlot, unsigned objectId, bool notifyUi) {
  bool added = false;
  session.mutateWithCommands(
      [&](cs::Continuation &c, cs::model::OwnedCreatureCommands &) {
        added = giveInventoryItem(c, p, actorSlot, objectId, notifyUi);
      });
  return added;
}
} // namespace mnm::encounter
