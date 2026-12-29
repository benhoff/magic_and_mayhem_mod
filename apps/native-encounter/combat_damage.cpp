#include "combat_internal.hpp"
#include "../../game/simulation/pe32_sound_tables.hpp"
#include "spell_catalog.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_task_inputs.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_route.hpp"
#include "../../reconstruction/combat/autonomy_tables.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include <algorithm>
#include <cstring>

namespace mnm::encounter::combat_detail {

m::State Combat::healthState(const m::AutonomousCreature &a) {
  m::State s;
  unsigned at = 8 + a.ai.slot * healthWords * 4;
  auto word = [&] {
    auto n = get(c.backend, at);
    at += 4;
    return n;
  };
  s.health = word();
  s.bar = word();
  s.dirty = word();
  s.cooldown = word();
  s.target = word();
  s.gate9c = word();
  s.expiry = word();
  s.timer = word();
  s.cacheA = word();
  s.cacheB = word();
  s.marker = word();
  s.flag104 = word();
  s.rank = word();
  for (auto &v : s.incoming)
    v = word();
  for (auto &v : s.ages)
    v = word();
  for (auto &v : s.credit)
    v = word();
  const auto &e = c.execution.at(a.ai.slot);
  const auto &m = c.maintenance.at(a.ai.slot);
  s.health = a.ai.health;
  s.dirty = e.dirtyValue;
  s.marker = a.ai.marker;
  s.ages = m.visibilityAge;
  s.gate9c = e.absorptionTimer;
  s.cooldown = m.timer660;
  s.target = unsigned(a.ai.target);
  s.expiry = m.status778;
  s.timer = m.status780;
  s.cacheA = m.animation889;
  s.cacheB = m.animation8bd;
  s.flag104 = a.flag104;
  s.rank = e.bonusMode124;
  return s;
}

void Combat::store(m::AutonomousCreature &a, const m::State &s) {
  unsigned at = 8 + a.ai.slot * healthWords * 4;
  auto word = [&](unsigned n) {
    put(c.backend, at, n);
    at += 4;
  };
  for (auto n :
       {s.health, s.bar, s.dirty, s.cooldown, s.target, s.gate9c, s.expiry,
        s.timer, s.cacheA, s.cacheB, s.marker, s.flag104, s.rank})
    word(n);
  for (auto n : s.incoming)
    word(n);
  for (auto n : s.ages)
    word(n);
  for (auto n : s.credit)
    word(n);
  auto &e = c.execution.at(a.ai.slot);
  auto &m = c.maintenance.at(a.ai.slot);
  a.ai.health = s.health;
  a.ai.target = int(s.target);
  m.timer660 = s.cooldown;
  m.status778 = s.expiry;
  m.status780 = s.timer;
  m.animation889 = s.cacheA;
  m.animation8bd = s.cacheB;
  a.flag104 = s.flag104;
  e.bonusMode124 = s.rank;
  e.absorptionTimer = s.gate9c;
  e.dirtyValue = s.dirty;
  a.ai.marker = s.marker;
  m.visibilityAge = s.ages;
}

void Combat::remove(m::AutonomousCreature &a) {
  const bool wasKing =
      a.ai.active && isCombatCreature(a.ai.type) &&
      ((a.ai.slot < c.execution.size() && c.execution[a.ai.slot].bonusMode124 == 2u) ||
       (!p->strictPe32KingDeathSuccession && a.ai.health > 0u &&
        a.ai.slot < c.generations.size() &&
        pe32CreatureRank(c, *p, {a.ai.slot, c.generations[a.ai.slot]}) == 2u));
  unreserveOwnedActorOccupancy(c, *p, a);
  // Exact 0x0051f70f..0x0051f773: disengage target if melee/interact engaged (+0x664).
  if (a.ai.engaged && (a.ai.action == 10u || a.ai.action == 20u)) {
    const int targetSlot = a.ai.action == 10u ? a.ai.target : a.alternateTarget;
    a.ai.engaged = 0u;
    if (targetSlot >= 0 && unsigned(targetSlot) < c.world.creatures.size()) {
      auto &tgt = c.world.creatures[unsigned(targetSlot)];
      if (tgt.ai.incoming)
        --tgt.ai.incoming;
    }
  }
  a.ai.active = false;
  a.ai.motion = false;
  if (a.ai.slot < c.execution.size())
    c.execution[a.ai.slot].bonusMode124 = 0u;
  if (wasKing)
    (void)promoteNextKingForSpecies(c, *p, a.ai.type, a.ai.slot);
  if (a.ai.slot < c.maintenance.size()) {
    auto &mt = c.maintenance[a.ai.slot];
    if (mt.statusEffect == 50u)
      mt.statusEffect.reset();
    // Exact Chaos.exe 0x0051f865..0x0051f89d: purge active SPELL_50 Lure effects
    // targeting this creature via Effect::Destroy (0x4943f0, no mana refund).
    if (c.native.wizards) {
      for (auto &ef : c.native.wizards->effects) {
        if (ef.active && ef.spell == 50u && ef.extended &&
            ef.extended->target == a.ai.slot) {
          ef.active = false;
          ef.extended.reset();
        }
      }
    }
    // Exact 0x0051f7d6..0x0051f7e7 (Levitate drop) & 0x0051f904..0x0051f956
    // (Broomstick/Ornithopter mount teardown).
    if (mt.status819 > 0u) {
      mt.status819 = 0u;
      a.ai.flying = 0u;
      a.flag104 = 0u;
    }
    if (a.animationKind == 2u || a.animationKind == 3u || mt.flight809 > 0u ||
        mt.flight110 > 0u || mt.flightEffect.has_value()) {
      if (mt.flightEffect.has_value()) {
        releaseEffectToken(*mt.flightEffect);
        mt.flightEffect.reset();
      }
      mt.flight110 = 0u;
      mt.flight809 = 0u;
      if (a.animationKind == 2u || a.animationKind == 3u)
        a.animationKind = 0u;
      clearActiveTargetedSpellEffects(c, a.ai.slot, 78u);
      clearActiveTargetedSpellEffects(c, a.ai.slot, 84u);
      a.ai.flying = 0u;
      a.flag104 = 0u;
    }
  }
  if (c.native.wizards) {
    c.native.wizards->subvertedOwners.erase(a.ai.slot);
    c.native.wizards->activeArtifacts.erase(a.ai.slot);
  }
  if (aux)
    aux->subvertedOwnerBySlot.erase(a.ai.slot);
  restoreGlassesSightIfNeeded(a.ai.slot);
  // Native fixed-pool lifetime policy retains the identity and dead
  // descriptor. Repair peer target references using exact Chaos.exe 0x0051f8a0
  // rules (clears target=-1 while preserving mid-cast actions 8/9).
  repairPeers(a.ai.slot);

  // Exact Chaos.exe 0x00506d30 G05 (0x00506e57) & G08 (0x00507022):
  // Non-illusion wizard teardown snapshots local-player inventory, tears down
  // owned totems/surviving minions if removed directly (e.g. banish/explode),
  // and recursively releases all active same-species wizard illusions.
  if (m::isWizardKind(a.ai.kind) && a.block7c == 0u) {
    if (a.ai.owner == c.world.localOwner && aux) {
      std::lock_guard<std::mutex> lock(auxRegistryMutex());
      aux->lastPlayerWizardInventory.assign(a.inventory.begin(),
                                            a.inventory.end());
    }
    const unsigned wizardSpecies = a.ai.type;
    const int deadWizardOwner = a.ai.owner;
    if (deadWizardOwner >= 0 && deadWizardOwner < 8) {
      if (c.environment.ownerController[unsigned(deadWizardOwner)] == int(a.ai.slot))
        c.environment.ownerController[unsigned(deadWizardOwner)] = -1;
      // Exact Chaos.exe 0x00465490 -> 0x004667c0 (Owner::SetWizard(-1)):
      // when the local human wizard dies in campaign, g_localOwner (0x00644520)
      // becomes -1 so orphaned surviving minions run StrategicCreatureWork (0x0052a98e).
      if (c.native.wizards && c.native.wizards->economy.originalRules &&
          c.native.wizards->quickBattleRuntimes.empty() &&
          deadWizardOwner == c.environment.localOwner &&
          c.world.human[unsigned(deadWizardOwner)]) {
        c.environment.localOwner = -1;
      }
    }
    if (c.native.wizards && c.native.wizards->economy.originalRules) {
      if (deadWizardOwner >= 0)
        (void)teardownOwnerTotemEffects(c, *p, unsigned(deadWizardOwner));
      if (!c.native.wizards->quickBattleRuntimes.empty()) {
        for (auto &other : c.world.creatures) {
          if (other.ai.slot != a.ai.slot && other.ai.active && other.ai.health &&
              other.ai.owner == deadWizardOwner && !m::isWizardKind(other.ai.kind)) {
            health(other, m::Entry::signedHealth, -100000, -1, -1, false);
          }
        }
      }
    }
    // G08 (0x00507022): recursively release every other active illusion creature
    // sharing the released non-illusion wizard's species (e.g. Spell 86 wizard illusions).
    // Guard on block7c != 0u so real rival wizards that also use species 0 in native
    // encounters are never released.
    for (auto &other : c.world.creatures) {
      if (other.ai.slot != a.ai.slot && other.ai.active &&
          other.block7c != 0u && other.ai.type == wizardSpecies) {
        other.ai.health = 0u;
        remove(other);
      }
    }
  }
}

int Combat::effectiveAttackerOwner(const m::AutonomousCreature &atk) const {
  if (atk.block784 != 0u) {
    if (c.native.wizards) {
      const auto it = c.native.wizards->subvertedOwners.find(atk.ai.slot);
      if (it != c.native.wizards->subvertedOwners.end() && it->second >= 0)
        return it->second;
      if (c.native.wizards->economy.originalRules)
        return 0; // Exact Chaos.exe 0x00514198: +0x788 defaults to 0 when only +0x784 is latched.
    }
    if (aux) {
      const auto it = aux->subvertedOwnerBySlot.find(atk.ai.slot);
      if (it != aux->subvertedOwnerBySlot.end() && it->second >= 0)
        return it->second;
    }
  }
  return atk.ai.owner;
}

unsigned Combat::actorIntelligence(const m::AutonomousCreature &a) const {
  if (m::isWizardKind(a.ai.kind) && c.native.wizards) {
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor == a.ai.slot)
        return ctrl.spellbook.intelligence;
    }
  }
  // Exact Chaos.exe Creature+0x88 (0x0050c354 / 0x00514f6d / 0x0051506d):
  // rank-promoted creatures (LORD +50%, KING +100%) read their live promoted
  // intelligence field rather than the unscaled base species intelligence.
  if (a.intelligence > 0)
    return unsigned(a.intelligence);
  if (const auto spIt = p->dynamicSpecies.find(a.ai.type);
      spIt != p->dynamicSpecies.end())
    return spIt->second.intelligence;
  return 50u;
}

void Combat::repairPeers(unsigned removed) {
  m::ExecutionServices services;
  services.action = [this](auto &a, unsigned kind) {
    commands->action(a, kind);
  };
  services.behavior = [this](auto &a, unsigned kind) {
    commands->bindOriginal(a, kind);
    commands->dispatch(a);
  };
  services.releaseEffect = [this](unsigned token) {
    releaseEffectToken(token);
  };
  services.peerEngagement = [](auto &a, unsigned) {
    if (a.ai.incoming)
      --a.ai.incoming;
  };
  for (auto &peer : c.world.creatures) {
    if (peer.ai.active && peer.ai.slot != removed) {
      const unsigned peerSlot = peer.ai.slot;
      if (peer.ai.action == 8u && peer.ai.target == int(removed) &&
          removed < c.world.creatures.size()) {
        // Exact Chaos.exe 0x0057ba2c..0x0057ba4f: when a ranged attacker's target
        // dies/vanishes before projectile release (health == 0), CastSpell aims at
        // the target's tile center (x*32+16, y*32+16, z*16+8) rather than fine+aimZ.
        const auto &rem = c.world.creatures[removed];
        c.execution.at(peerSlot).castAim = {
            rem.ai.position.x * 32 + 16,
            rem.ai.position.y * 32 + 16,
            rem.ai.position.z * 16 + 8};
      }
      services.restoreColor = [this, peerSlot](unsigned key) {
        updateActorColor(peerSlot, m::MaintenanceColor::clear, key);
      };
      m::repairCreatureReference(peer, c.execution.at(peerSlot), c.world,
                                 int(removed), services);
    }
  }
}

m::StunState Combat::controlState(const m::AutonomousCreature &a) {
  m::StunState s;
  const auto &e = c.execution.at(a.ai.slot);
  s.type = a.ai.type;
  s.health = a.ai.health;
  s.mode = a.mode;
  s.behavior = a.ai.behavior;
  s.pending = a.ai.pending;
  s.action = a.ai.action;
  s.engaged = a.ai.engaged;
  // Exact Chaos.exe 0x0050d1c5..0x0050d228: action 20 engages alternateTarget (+0x6a8).
  const int engagedSlot = (a.ai.action == 20u) ? a.alternateTarget : a.ai.target;
  s.incoming = (engagedSlot >= 0 && unsigned(engagedSlot) < c.world.creatures.size())
                   ? c.world.creatures.at(unsigned(engagedSlot)).ai.incoming
                   : 0;
  s.marker = a.ai.marker;
  s.readiness = a.ai.readiness;
  s.animationDirty = 0;
  s.animationKind = a.animationKind;
  s.configFlag = a.configFlags;
  s.form = a.form;
  s.flight = a.ai.flying;
  s.savedHeight =
      a.ai.slot < c.movement.size() ? c.movement[a.ai.slot].landingKind : 0u;
  s.blockDE3 = a.blockDE3;
  s.block962 = e.block962;
  s.block963 = e.block963;
  s.block71c = a.block71c;
  s.block723 = a.block723;
  s.timer = int(e.absorptionTimer);
  s.target = a.ai.target;
  s.position = a.ai.position;
  s.attachment = e.routeEffect.has_value();
  s.queueEffects = std::any_of(
      e.orders.begin(), e.orders.end(),
      [](const auto &o) { return o.kind == 2u && o.effect.has_value(); });
  s.surface = false;
  return s;
}

void Combat::applyControl(m::AutonomousCreature &a, const m::StunResult &r) {
  const auto &s = r.state;
  auto &e = c.execution.at(a.ai.slot);
  const int engagedSlot = (a.ai.action == 20u) ? a.alternateTarget : a.ai.target;
  if (a.ai.engaged && engagedSlot >= 0 &&
      unsigned(engagedSlot) < c.world.creatures.size()) {
    c.world.creatures.at(unsigned(engagedSlot)).ai.incoming = s.incoming;
  }
  a.ai.engaged = s.engaged;
  a.ai.pending = s.pending;
  a.ai.marker = s.marker;
  a.ai.readiness = s.readiness;
  a.mode = s.mode;
  a.form = s.form;
  if (a.ai.slot < c.movement.size())
    c.movement[a.ai.slot].landingKind = s.savedHeight;
  e.absorptionTimer = unsigned(s.timer);
  a.blockDE3 = s.blockDE3;
  e.block962 = s.block962;
  e.block963 = s.block963;
  for (auto event : r.events) {
    if (event.kind == m::ControlEffect::behavior) {
      commands->transition(a, unsigned(event.argument));
    } else if (event.kind == m::ControlEffect::reset) {
      commands->reset(a);
    } else if (event.kind == m::ControlEffect::releaseAttachment) {
      // Exact Chaos.exe 0x0050d288..0x0050d295: release move-marker VFX (+0x6e8).
      if (e.routeEffect.has_value()) {
        releaseEffectToken(*e.routeEffect);
        e.routeEffect.reset();
      }
    } else if (event.kind == m::ControlEffect::releaseQueue) {
      // Exact Chaos.exe 0x0050d295..0x0050d2d6: release queued kind-2 order marker effects (+0x8f9).
      for (auto &ord : e.orders) {
        if (ord.kind == 2u && ord.effect.has_value()) {
          releaseEffectToken(*ord.effect);
          ord.effect.reset();
        }
      }
    } else {
      throw std::invalid_argument(
          "unsupported ordinary encounter control consequence");
    }
  }
}

bool Combat::knockback(m::AutonomousCreature &a,
               const m::AutonomousCreature &source) {
  m::KnockbackInput input;
  input.actor = controlState(a);
  input.motion = a.ai.motion;
  input.facing = c.actions.motion.at(a.ai.slot).direction;
  input.response = unsigned(m::relativeDirection(
      source.ai.position, a.ai.position, input.facing, c.world.dimensions));
  input.dimensions = c.world.dimensions;
  std::copy_n(m::originalRouteOffsets.begin(), 8, input.offsets.begin());
  cs::NativeCreatureGeometry g(c, p->native);
  auto r = m::admitKnockback(
      input, m::nextRandom(c.native.random),
      [&](auto q) {
        // Exact Chaos.exe 0x00521396 -> 0x00514360 (Creature::AcceptMove):
        // validates step/cliff legality (0x004f3990) and diagonal corner occupancy.
        unsigned cat = 0u;
        return g.move(a, a.ai.position, q, cat);
      },
      [&](auto q) {
        return cs::immediateNativeRoute(c,p->native,a,q,a.routeMode);
      });
  return r.admitted;
}

m::Inputs Combat::buildHealthInputs(const m::AutonomousCreature &a, int source,
                                    bool notify,
                                    unsigned &savedStatus78c) const {
  m::Inputs input;
  input.baseMaximum =
      (p->scenario == 10 || isSpeciesSkirmish(p->bytes) || isRealmMapSkirmish(p->bytes))
          ? a.ai.maximumHealth
          : p->maximum;
  input.slot = a.ai.slot;
  input.owner = unsigned(a.ai.owner);
  input.selectedOwner = 0;
  input.attributionOwner = source;
  input.notify = notify;
  input.visibleMask = 0;
  for (unsigned i = 0; i < 8; ++i)
    if (a.ai.visible[i])
      input.visibleMask |= 1u << i;
  input.contributions = true;
  input.contributionIds = {0xffffffffu, 0xffffffffu};
  input.creditAvailable = {false, false};
  input.status = 0;
  // Exact Chaos.exe 0x00514884: Creature::ApplyDamage checks +0x8c5 (Amulet of
  // Protection damage immunity, handled in resolveEffectiveDamageAmount), NOT
  // +0x7c (isIllusion / block7c). Illusions take normal defended damage and
  // only fade out on lethal damage (0x00514a0f).
  input.blocked = 0u;
  savedStatus78c =
      (a.ai.slot < c.maintenance.size()) ? c.maintenance[a.ai.slot].status78c : 0u;
  const bool armedLucifer =
      savedStatus78c > 0u && a.ai.slot < c.maintenance.size() &&
      c.maintenance[a.ai.slot].damageEffect.has_value() &&
      c.native.wizards.has_value();
  input.lucifersFarewell = armedLucifer;
  input.airborneStationary = (a.ai.flying != 0u && !a.ai.motion);
  input.popFlag = (a.ai.gateFC != 0u);
  input.speciesKind = a.ai.type;
  if (c.native.wizards && a.ai.slot < c.native.wizards->admission.resource.size())
    input.manaFp8 = c.native.wizards->admission.resource[a.ai.slot];
  return input;
}

std::optional<int> Combat::resolveEffectiveDamageAmount(
    const m::AutonomousCreature &a, m::Entry entry, int amount, int source,
    int sourceSlot, bool rankAlreadyApplied) {
  int effectiveAmount = amount;
  const bool isDamage = (entry == m::Entry::defendedDamage && amount > 0) ||
                        (entry == m::Entry::signedHealth && amount < 0);
  if (!isDamage)
    return effectiveAmount;

  if (!rankAlreadyApplied && sourceSlot >= 0 &&
      unsigned(sourceSlot) < c.world.creatures.size() &&
      c.native.wizards && c.native.wizards->economy.originalRules &&
      c.backend.size() > xpOffset(c, 0)) {
    const auto &srcActor = c.world.creatures[unsigned(sourceSlot)];
    if (isCombatCreature(srcActor.ai.type)) {
      const game::Handle srcHandle{srcActor.ai.slot, c.generations.at(srcActor.ai.slot)};
      unsigned rank =
          (p->strictPe32KingDeathSuccession && unsigned(sourceSlot) < c.execution.size())
              ? c.execution[unsigned(sourceSlot)].bonusMode124
              : std::max(pe32CreatureRank(c, *p, srcHandle),
                         unsigned(sourceSlot) < c.execution.size()
                             ? std::min(c.execution[unsigned(sourceSlot)].bonusMode124, 2u)
                             : 0u);
      if (rank == 0u &&
          (srcActor.ai.type >= p->pe32SpeciesRankThresholds.size() ||
           p->pe32SpeciesRankThresholds[srcActor.ai.type].lordXp == 0)) {
        if (const auto vet = veterancy(c, srcHandle))
          rank = std::min(vet->rank, 2u);
      }
      if (rank > 0u) {
        const int mag = std::abs(effectiveAmount);
        const int boosted = game::pe32ApplyCreatureRankBooster(
            mag, std::min(rank, 2u), p->pe32ManaSystemRules);
        effectiveAmount = effectiveAmount < 0 ? -boosted : boosted;
      }
    }
  }
  if (isEnemyOwner(source) &&
      !(c.native.wizards && c.native.wizards->economy.originalRules) &&
      p->difficulty != game::CampaignDifficulty::apprentice) {
    const int dmgPct = game::difficultyModifiers(p->difficulty).enemyDamagePct;
    if (dmgPct != 100) {
      const int mag = std::abs(effectiveAmount);
      const int scaled = std::max(1, game::scaleByPercent(mag, dmgPct));
      effectiveAmount = effectiveAmount < 0 ? -scaled : scaled;
    }
  }

  const bool applyDefendedMitigation =
      entry == m::Entry::defendedDamage ||
      !(c.native.wizards && c.native.wizards->economy.originalRules);
  if (applyDefendedMitigation) {
    // Exact Chaos.exe 0x00514870..0x0051487e: Creature::ApplyDamage rejects
    // damage when top PrintFx is PRINTFX_8 (status8cd < 0, e.g. Unsummon / Illusion vanish).
    if (c.native.wizards && c.native.wizards->economy.originalRules &&
        a.ai.slot < c.maintenance.size() &&
        c.maintenance[a.ai.slot].status8cd < 0) {
      return std::nullopt;
    }
    const auto defMods = unitArtifactMods(a.ai.slot);
    // Chaos.exe 0x00514884: Amulet of Protection (+0x8c5) grants 100% damage invulnerability.
    if (defMods.damageImmune)
      return std::nullopt;
    // Iron Skin (spell 74, mitigation90 > 0) reduces incoming combat/spell damage
    // by SpellStrength% (default 66% from spells.cfg) when Stage S6 metadata is loaded.
    const bool ironSkinActive =
        c.execution.at(a.ai.slot).mitigation90 > 0 &&
        c.native.wizards && !c.native.wizards->spellMeta.empty();
    const bool defenderGiant =
        defMods.incomingDamageDivisor >= 4 ||
        (a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].status81d > 0u);
    if (ironSkinActive || defenderGiant) {
      const int mag = std::abs(effectiveAmount);
      if (c.native.wizards && c.native.wizards->economy.originalRules) {
        // Exact 0x00514892..0x005148de ApplyDamage order: Iron Skin then Gauntlet (/4).
        const int pct = ironSkinActive
                            ? std::clamp(c.native.wizards->spellMeta[74].strength, 0, 100)
                            : 0;
        const auto mitigated =
            game::pe32ApplyDamageMitigation(mag, ironSkinActive, pct,
                                            defenderGiant,
                                            /*invulnerable=*/false);
        if (mitigated.finalDamage <= 0)
          return std::nullopt;
        effectiveAmount =
            effectiveAmount < 0 ? -mitigated.finalDamage : mitigated.finalDamage;
      } else {
        int reduced = mag;
        if (ironSkinActive) {
          const int pct = std::clamp(c.native.wizards->spellMeta[74].strength, 0, 95);
          reduced = std::max(1, (reduced * (100 - pct) + 50) / 100);
        }
        if (defenderGiant)
          reduced /= 4;
        if (reduced <= 0)
          return std::nullopt;
        effectiveAmount = effectiveAmount < 0 ? -reduced : reduced;
      }
    }
  }
  return effectiveAmount;
}

void Combat::applyCreatureDeathManaEconomy(const m::AutonomousCreature &a,
                                           int source, int /*sourceSlot*/,
                                           bool /*allowSelfWithoutSlot*/) {
  // Original mana economy (Chaos.exe 0x0050796e..0x005079c8, chaos.cfg [MANA_SYSTEM]):
  // pay ManaGeneration% of summon cost on combat creature death to the KILLER's
  // living wizard (source >= 0), including self-inflicted Pestilence DOT (0x00507cd0)
  // and Disenchant/AoE Illusion vanish (0x00514a0f -> 0x0050796e), while optional
  // healthReductionPercent applies to the victim's own living wizard. Unsummon
  // (0x0048c589) vanishes without calling TakeDamage/health(), so it pays only its
  // proportional HP refund.
  if (!isCombatCreature(a.ai.type) || !c.native.wizards ||
      !c.native.wizards->economy.originalRules) {
    return;
  }
  auto &ws = *c.native.wizards;
  const unsigned cost =
      a.ai.type < ws.admission.spells.size() ? ws.admission.spells[a.ai.type].cost : 0u;
  const unsigned refundFixed = unsigned(std::max(
      0, game::pe32DeathManaRefundFp8(int(cost), p->pe32ManaSystemRules)));
  if (source >= 0 && refundFixed > 0) {
    for (const auto &ctrl : ws.controllers) {
      const auto &wiz = c.world.creatures.at(ctrl.actor);
      if (wiz.ai.active && wiz.ai.health && wiz.ai.owner == source) {
        auto &res = ws.admission.resource.at(ctrl.actor);
        const unsigned maxMana = ctrl.maximumMana * 256u;
        const unsigned added = std::min(maxMana - std::min(res, maxMana), refundFixed);
        res = std::min(maxMana, res + refundFixed);
        ws.economy.manaRefundedFixed += added;
        ++ws.economy.creatureDeathsRefunded;
        break;
      }
    }
  }
  if (ws.economy.healthReductionPercent > 0 && a.ai.maximumHealth > 0) {
    for (const auto &ctrl : ws.controllers) {
      const auto &wiz = c.world.creatures.at(ctrl.actor);
      if (wiz.ai.active && wiz.ai.health && wiz.ai.owner == a.ai.owner) {
        const int loss = int((a.ai.maximumHealth * ws.economy.healthReductionPercent) / 100u);
        if (loss > 0)
          health(c.world.creatures.at(ctrl.actor), m::Entry::signedHealth, -loss, -1, -1, false);
        break;
      }
    }
  }
}

void Combat::triggerLucifersFarewellExplosion(m::AutonomousCreature &a,
                                              unsigned luciferSrc,
                                              unsigned luciferOwner,
                                              m::Cell deathPos,
                                              unsigned savedStatus78c) {
  if (!c.native.wizards)
    return;
  const auto &ws = *c.native.wizards;
  // Exact Chaos.exe 0x00514a5a..0x00514a84:
  //   power = min(150, status78c * SPELL[79].Data1 [0x6bf268] + SPELL[79].Damage [0x6bf244])
  //   dropoff = SPELL[79].SpellStrength [0x6bf0f3] -> radius = max(2, power / dropoff)
  //   passed to Creature::ExplodeOrBanish (0x00520100, damages all living incl. allies).
  const int baseDmg =
      (ws.spellMeta.size() > 79u && ws.spellMeta[79].damage > 0)
          ? ws.spellMeta[79].damage
          : 50;
  const int scalePerCharge =
      (p->spellCfg.size() > 79u && p->spellCfg[79].loaded && p->spellCfg[79].data1 > 0)
          ? p->spellCfg[79].data1
          : 2;
  const int dropoff =
      (ws.spellMeta.size() > 79u && ws.spellMeta[79].strength > 0)
          ? ws.spellMeta[79].strength
          : 8;
  const int dmg =
      std::min<int>(150, int(savedStatus78c) * scalePerCharge + baseDmg);
  if (ws.economy.originalRules) {
    handleHellHoundDeathBlast(a, dmg, unsigned(std::max(1, dropoff)));
    return;
  }
  const unsigned rad =
      (ws.spellMeta.size() > 79u && ws.spellMeta[79].radius > 0)
          ? std::max(3u, ws.spellMeta[79].radius)
          : 3u;
  triggerSpellAreaBlast(
      c,
      [this](m::AutonomousCreature &victim, int d, int own, unsigned src) {
        health(victim, m::Entry::defendedDamage, d, own, int(src), true);
      },
      luciferSrc, luciferOwner, deathPos, rad, dmg,
      /*affectAllies=*/ws.economy.originalRules, /*affectWizards=*/true,
      /*applyBurn=*/true, p.get());
  remove(a);
}

void Combat::handleLethalCreatureCleanup(m::AutonomousCreature &a, int source,
                                         int sourceSlot,
                                         unsigned savedStatus78c,
                                         bool wasKingBeforeDeath) {
  // Exact Chaos.exe 0x0051f865..0x0051f89d (Creature::Die): purge active
  // SPELL_50 Lure effects targeting the dying creature via 0x4943f0 (no mana refund).
  if (c.native.wizards) {
    for (auto &ef : c.native.wizards->effects) {
      if (ef.active && ef.spell == 50u && ef.extended &&
          ef.extended->target == a.ai.slot) {
        ef.active = false;
        ef.extended.reset();
      }
    }
  }
  if (a.ai.slot < aux->actorArtifacts.size())
    aux->actorArtifacts[a.ai.slot].clear();
  restoreGlassesSightIfNeeded(a.ai.slot);
  // Exact Chaos.exe 0x0051f616 -> 0x005137d0 -> 0x00469000:
  // on non-quiet, non-illusion death, drop carried inventory items (campaign
  // relics/ingredients > 96 first, then remaining items) via FindDropCell.
  if (a.block7c == 0u && !(source == a.ai.owner && sourceSlot < 0))
    (void)dropActorInventoryOnDeath(c, *p, a, /*skipManaSpriteInMp=*/p->multiplayer);
  bool triggerLucifer = false;
  unsigned luciferSrc = a.ai.slot;
  unsigned luciferOwner = unsigned(std::max(0, a.ai.owner));
  const m::Cell deathPos = a.ai.position;
  if (a.ai.slot < c.maintenance.size()) {
    auto &mt = c.maintenance[a.ai.slot];
    // Exact Chaos.exe 0x0051f7c0..0x0051f7e7 -> 0x00520e70 (Creature::DeactivateLevitate):
    // immediately clear Levitate (+0x798), block723/block722, and non-flyer flag104 (+0x104)
    // on lethal damage while preserving +0x108 (a.ai.flying) for airborne falling death.
    if (mt.status819 > 0u) {
      mt.status819 = 0u;
      a.block723 = 0u;
      if (a.ai.slot < c.execution.size())
        c.execution[a.ai.slot].block722 = 0u;
      const bool nativeFlyer =
          a.movementKind == 3u || a.animationKind == 3u ||
          (a.ai.type < p->native.types.size() && p->native.types[a.ai.type].canFly != 0u);
      if (!nativeFlyer)
        a.flag104 = 0u;
    }
    if (mt.status78c > 0u && mt.damageEffect.has_value() && c.native.wizards) {
      triggerLucifer = true;
      luciferSrc = *mt.damageEffect < c.world.creatures.size()
                       ? *mt.damageEffect
                       : a.ai.slot;
      luciferOwner =
          unsigned(std::max(0, c.world.creatures.at(luciferSrc).ai.owner));
      mt.status78c = 0u;
      mt.status790 = 0u;
      mt.damageEffect.reset();
    }
  }
  if (!triggerLucifer && p->native.corpseLifetime == 0u)
    recordCorpse(a);
  repairPeers(a.ai.slot);
  // Exact Chaos.exe 0x0051f775 -> 0x0052ae60: clear dying creature's rank (+0x124)
  // and if a King died, promote the highest-XP living survivor of the same species.
  if (a.ai.slot < c.execution.size())
    c.execution[a.ai.slot].bonusMode124 = 0u;
  if (wasKingBeforeDeath)
    (void)promoteNextKingForSpecies(c, *p, a.ai.type, a.ai.slot);
  // Exact Chaos.exe 0x0050774f..0x00507964 & 0x0051f7ee -> 0x0049e170 -> 0x00490260:
  // when a non-illusion wizard dies in Quick Battle / Multiplayer (0x00689920 == 1 || 2),
  // immediately kill all remaining living creatures belonging to that army (-100000 HP,
  // killer = -1). In Campaign mode (0x00689920 == 0, empty quickBattleRuntimes), 0x00507786
  // skips the army sweep while still spawning ET 22 WIZARD_DIE and tearing down totems.
  if (m::isWizardKind(a.ai.kind) && a.block7c == 0u && c.native.wizards &&
      c.native.wizards->economy.originalRules) {
    const int deadWizardOwner = a.ai.owner;
    if (deadWizardOwner >= 0 && deadWizardOwner < 8) {
      if (c.environment.ownerController[unsigned(deadWizardOwner)] == int(a.ai.slot))
        c.environment.ownerController[unsigned(deadWizardOwner)] = -1;
      if (c.native.wizards->quickBattleRuntimes.empty() &&
          deadWizardOwner == c.environment.localOwner &&
          c.world.human[unsigned(deadWizardOwner)]) {
        c.environment.localOwner = -1;
      }
    }
    if (!c.native.wizards->quickBattleRuntimes.empty()) {
      for (auto &other : c.world.creatures) {
        if (other.ai.slot != a.ai.slot && other.ai.active && other.ai.health &&
            other.ai.owner == deadWizardOwner) {
          health(other, m::Entry::signedHealth, -100000, -1, -1, false);
        }
      }
    }
    // Exact Chaos.exe 0x0051f5e0 -> 0x0049d640 (ET 22 WIZARD_DIE) BEFORE 0x0049e170
    // totem teardown so WIZARD_DIE takes the lowest free non-busy EffectManager slot
    // (never reusing a freed totem slot on the same tick). Spawns up to 5 ET 71
    // firework bursts at t+6, t+11, t+16, t+22, t+28, each drawing 2 main PRNG words
    // (0x00493cd7, 0x00493d1d) and a 3rd (0x004969f3) only when 0x004e1db0 succeeds.
    {
      auto &ws = *c.native.wizards;
      unsigned wdieSlot = UINT32_MAX;
      for (unsigned j = 0u; j < ws.effects.size(); ++j) {
        if (!ws.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
          wdieSlot = j;
          break;
        }
      }
      const std::size_t cap = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
      if (wdieSlot == UINT32_MAX && ws.effects.size() < cap) {
        wdieSlot = unsigned(ws.effects.size());
        ws.effects.emplace_back();
      }
      if (wdieSlot != UINT32_MAX) {
        // Exact Chaos.exe 0x0049d684..0x0049d6fa -> 0x00496a88 -> 0x004896b0(slot, 0):
        // ET 22 WIZARD_DIE attaches to the top of the dead wizard at
        // (finePos.x + aimXY, finePos.y + aimXY, min(finePos.z + height*16, (dims.z-1)*16)),
        // whose tile cell ([esi+0x8/+0xc/+0x10]) is (fine >> 5, fine >> 5, fine >> 4).
        const auto wrapFine = [](int v, int span) -> int {
          if (span <= 0)
            return 0;
          int r = v % span;
          return r < 0 ? r + span : r;
        };
        const int maxFineZ = std::max(0, c.world.dimensions.z - 1) * 16;
        const int wdieFineZ = std::min(a.finePosition.z + int(a.height) * 16, maxFineZ);
        const m::Cell wdieCell{
            wrapFine(a.finePosition.x + int(a.aimXY), c.world.dimensions.x * 32) >> 5,
            wrapFine(a.finePosition.y + int(a.aimXY), c.world.dimensions.y * 32) >> 5,
            std::clamp(wdieFineZ >> 4, 0, std::max(0, c.world.dimensions.z - 1))};
        auto &ef = ws.effects[wdieSlot];
        const unsigned prevGen = ef.generation;
        ef = {};
        ef.generation = prevGen + 1u;
        if (ef.generation == 0u)
          ef.generation = 1u;
        ef.active = true;
        ef.spell = 99u;
        ef.placement.active = true;
        ef.placement.initialized = true;
        ef.placement.type = 22u; // Exact ET 22 WIZARD_DIE
        ef.placement.position = {unsigned(wdieCell.x), unsigned(wdieCell.y),
                                 unsigned(wdieCell.z)};
        cs::NativeExtendedEffect wdie;
        wdie.kind = cs::NativeExtendedEffectKind::terrainEdit;
        wdie.owner = unsigned(std::max(0, deadWizardOwner));
        wdie.source = a.ai.slot;
        wdie.origin = wdieCell;
        wdie.aim = wdieCell;
        wdie.resolved = true;
        wdie.hopsRemaining = 22u;
        wdie.appliedCount = c.native.tick;
        wdie.remainingTicks = 29u;
        ef.extended = std::move(wdie);
      }
    }
    if (deadWizardOwner >= 0)
      (void)teardownOwnerTotemEffects(c, *p, unsigned(deadWizardOwner));
    // Exact Chaos.exe 0x0050778c..0x005078dd (Quick Battle / MP Lives + Scoring):
    // Track wizard deaths, killer kills, +/- victimMaxHealth kill bonus (on top of
    // per-hit damage score at 0x00507a60), grant catch-up Mana Sprites on respawn
    // (0x0050785f..0x005078d9 + 0x004f3930), decrement remainingLives, and schedule
    // 50-tick (0x32) respawn when lives remain.
    auto &qb = c.native.wizards->quickBattleRuntimes;
    if (deadWizardOwner >= 0 && unsigned(deadWizardOwner) < qb.size()) {
      auto &victimRt = qb[unsigned(deadWizardOwner)];
      ++victimRt.deaths;
      victimRt.score -= static_cast<std::int32_t>(a.ai.maximumHealth);
      if (source >= 0 && unsigned(source) < qb.size() && source != deadWizardOwner) {
        auto &killerRt = qb[unsigned(source)];
        ++killerRt.kills;
        killerRt.score += static_cast<std::int32_t>(a.ai.maximumHealth);
      }
      if (victimRt.remainingLives > 1u) {
        // Exact 0x004f3930: count Places of Power currently held by OTHER active owners.
        unsigned otherHeldPoPs = 0u;
        const std::vector<m::Cell> *livePowerPoints = nullptr;
        if (c.native.wizards && !c.native.wizards->strategic.powerPoints.empty())
          livePowerPoints = &c.native.wizards->strategic.powerPoints;
        else if (p->mps && !p->mps->powerPoints.empty())
          livePowerPoints = &p->mps->powerPoints;
        if (livePowerPoints) {
          for (const auto &pt : *livePowerPoints) {
            bool heldByOther = false;
            for (const auto &cr : c.world.creatures) {
              if (cr.ai.active && cr.ai.health > 0u &&
                  cr.ai.owner >= 0 && cr.ai.owner != deadWizardOwner &&
                  cr.ai.position == pt) {
                heldByOther = true;
                break;
              }
            }
            if (heldByOther)
              ++otherHeldPoPs;
          }
        }
        // Exact 0x00507880..0x005078d7: clear wizard inventory (+0x53a = 0) and grant
        // (initialLives - remainingLivesBeforeDec) + otherHeldPoPs + 1 Mana Sprites (0x13).
        const unsigned initialLives = std::clamp(p->quickBattleLives, 1u, 20u);
        const unsigned priorDeaths =
            initialLives >= victimRt.remainingLives
                ? (initialLives - victimRt.remainingLives)
                : 0u;
        const unsigned catchupSprites =
            std::min<unsigned>(unsigned(a.inventory.size()), priorDeaths + otherHeldPoPs + 1u);
        a.inventory.fill({});
        const auto *spriteSpec = p->artifactCatalog.find(19u);
        const unsigned spriteMag =
            (spriteSpec && spriteSpec->manaRestore > 0)
                ? unsigned(spriteSpec->manaRestore)
                : 30u;
        for (unsigned si = 0u; si < catchupSprites; ++si) {
          auto &item = a.inventory[si];
          item.kind = 19u;
          item.magnitude = spriteMag;
          item.count = 1u;
          item.available = 1u;
        }
      }
      if (victimRt.remainingLives > 0u)
        --victimRt.remainingLives;
      // Exact Chaos.exe 0x00507a2a..0x00507a53 -> 0x0046f000..0x0046f015:
      // count Quick Battle players still holding >= 1 remaining life; when <= 1
      // remain, World::EndMultiplayerGame zeroes remainingLives for all players
      // and cancels any pending respawns.
      unsigned ownersWithLives = 0u;
      int soleSurvivingOwner = -1;
      for (std::size_t idx = 0u; idx < qb.size(); ++idx) {
        if (qb[idx].remainingLives > 0u) {
          ++ownersWithLives;
          soleSurvivingOwner = int(idx);
        }
      }
      if (ownersWithLives <= 1u) {
        bool soleSurvivorPendingRespawn = false;
        if (ownersWithLives == 1u && soleSurvivingOwner >= 0 &&
            unsigned(soleSurvivingOwner) < c.native.wizards->controllers.size()) {
          const unsigned survActor =
              c.native.wizards->controllers[unsigned(soleSurvivingOwner)].actor;
          const bool survLiving =
              survActor < c.world.creatures.size() &&
              c.world.creatures[survActor].ai.active &&
              c.world.creatures[survActor].ai.health > 0u;
          if (!survLiving && qb[unsigned(soleSurvivingOwner)].respawnTimerTicks > 0u)
            soleSurvivorPendingRespawn = true;
        }
        for (std::size_t idx = 0u; idx < qb.size(); ++idx) {
          if (soleSurvivorPendingRespawn && int(idx) == soleSurvivingOwner)
            continue;
          qb[idx].remainingLives = 0u;
          qb[idx].respawnTimerTicks = 0u;
        }
      } else {
        victimRt.respawnTimerTicks = (victimRt.remainingLives > 0u) ? 50u : 0u;
      }
      if (unsigned(deadWizardOwner) < c.native.wizards->controllers.size()) {
        auto &vCtrl = c.native.wizards->controllers[unsigned(deadWizardOwner)];
        if (vCtrl.active) {
          ++c.native.wizards->retirements;
          vCtrl.active.reset();
        }
        vCtrl.pendingCast.reset();
        vCtrl.executionComplete = false;
      }
    }
  }
  applyCreatureDeathManaEconomy(a, source, sourceSlot);
  if (triggerLucifer)
    triggerLucifersFarewellExplosion(a, luciferSrc, luciferOwner, deathPos, savedStatus78c);
}

void Combat::processHealthEvents(m::AutonomousCreature &a, m::Entry entry,
                                 int amount, int sourceSlot, unsigned before,
                                 const std::vector<m::Event> &events) {
  for (auto event : events) {
    if (event.kind == m::Effect::feedback &&
        (isCombatCreature(a.ai.type) || m::isWizardKind(a.ai.kind)) &&
        c.native.ownerPlanner && c.native.ownerPlanner->grouped &&
        c.native.ownerPlanner->grouped->replanning &&
        c.native.ownerPlanner->grouped->replanning->eventInputs) {
      // Exact Chaos.exe 0x00514afd..0x00514b48 & 0x00514bc2..0x00514bd6:
      // pass lethal mana>>8 and PoP ratio [0x5e1908]/[0x5e1904] into 0x00416d80,
      // and double the task credit when the victim is a wizard {0, 24, 25, 26}.
      const float popRatio =
          event.c != 0u
              ? float(std::max<std::int32_t>(0, p->pe32StatusTick.manaPerPulse)) /
                    float(std::max<std::int32_t>(1, p->pe32StatusTick.manaGenDelay))
              : 0.0f;
      // Exact Chaos.exe 0x00514b2e..0x00514b56 (damage) & signedHealth heal:
      // pass the higher HP endpoint (pre-damage HP on nonlethal hits, post-heal
      // HP on heals) as `level` so `previous = level - quantity + 1` equals
      // `lowerHp + 1 >= 1`, and 0 on lethal hits (after cleanup zeroed health).
      const unsigned upperHp = std::max(before, a.ai.health);
      const int levelHp = event.a > 0u ? int(upperHp) : 0;
      const int qty = int(std::min<unsigned>(event.a, upperHp));
      unsigned credited = m::contributionAccount(
          p->taskCredit, a.ai.type, levelHp, qty, float(event.b),
          float(event.b), popRatio);
      if (m::isWizardKind(a.ai.kind) && credited <= UINT32_MAX / 2u)
        credited *= 2u;
      if (amount < 0 || entry != m::Entry::signedHealth)
        cs::creditNativeOwnerDamage(c, a.ai.slot, sourceSlot, credited);
      else
        cs::creditNativeOwnerHeal(c, a.ai.slot, credited);
    }
    if (event.kind == m::Effect::attribution && !a.block7c &&
        c.native.wizards && c.native.wizards->economy.originalRules) {
      // Exact Chaos.exe 0x00507ad4..0x00507b06 -> 0x004656c0 (Army::RecordDamage):
      // accumulate non-illusion friendly-fire damage between distinct allied armies
      // and break mutual alliance once cumulative damage reaches 100 (0x64),
      // respecting locked multiplayer/skirmish team alliances (Army+0x28).
      const unsigned victimOwner = event.b;
      const unsigned attackerOwner = event.c;
      const bool teamLocked =
          p && attackerOwner < p->wizardTeams.size() &&
          victimOwner < p->wizardTeams.size() &&
          p->wizardTeams[attackerOwner] == p->wizardTeams[victimOwner];
      if (!teamLocked && attackerOwner < 8u && victimOwner < 8u &&
          attackerOwner != victimOwner &&
          c.world.relation[attackerOwner][victimOwner] != 0) {
        auto &accum = c.native.wizards->friendlyDamage[attackerOwner][victimOwner];
        accum += event.a;
        if (accum >= 100u) {
          c.world.relation[attackerOwner][victimOwner] = 0;
          c.world.relation[victimOwner][attackerOwner] = 0;
        }
      }
    }
    if (event.kind == m::Effect::airborneFallDeath) {
      // Exact Chaos.exe 0x00514ace..0x00514adf -> 0x00521670 (Creature::BeginFalling):
      // airborne stationary death saves Z into +0xa4 (landingKind), disengages,
      // and enters falling behavior 16 (species 27 resets).
      count(4);
      if (a.ai.active) {
        if (a.ai.type == 27u) {
          commands->reset(a);
        } else {
          auto &exec = c.execution.at(a.ai.slot);
          a.ai.marker = 0u;
          if (a.ai.slot < c.movement.size())
            c.movement[a.ai.slot].landingKind = unsigned(std::max(0, a.ai.position.z));
          a.blockDE3 = 0u;
          exec.block962 = 0u;
          exec.block963 = 0u;
          a.ai.readiness = 0u;
          if (a.ai.engaged && (a.ai.action == 10u || a.ai.action == 20u)) {
            const int peerSlot = (a.ai.action == 10u) ? a.ai.target : a.alternateTarget;
            a.ai.engaged = 0u;
            if (peerSlot >= 0 && unsigned(peerSlot) < c.world.creatures.size()) {
              auto &peer = c.world.creatures[unsigned(peerSlot)];
              if (peer.ai.incoming > 0u)
                --peer.ai.incoming;
            }
          }
          commands->transition(a, 16u);
        }
      }
    } else if (event.kind == m::Effect::behavior) {
      count(4);
      a.ai.marker = 0;
      // Note: c.native.search[0] is the shared multi-tick A* route continuation buffer
      // owned by c.native.route (not per-slot). Do not zero c.native.search[a.ai.slot]
      // here, or a slot-0 behavior interrupt wipes another actor's active continuation
      // without setting c.native.route.scratchDirty ("native shared search absent").
      if (a.ai.active)
        commands->transition(a, event.a);
    } else if (event.kind == m::Effect::pain)
      count(5);
  }
}

void Combat::health(m::AutonomousCreature &a, m::Entry entry, int amount,
            int source, int sourceSlot, bool notify,
            bool rankAlreadyApplied) {
  need(commands != nullptr, "encounter operation context missing");
  unsigned savedStatus78c = 0u;
  const m::Inputs input = buildHealthInputs(a, source, notify, savedStatus78c);
  const bool isDamage = (entry == m::Entry::defendedDamage && amount > 0) ||
                        (entry == m::Entry::signedHealth && amount < 0);
  const auto effectiveAmount = resolveEffectiveDamageAmount(
      a, entry, amount, source, sourceSlot, rankAlreadyApplied);
  if (!effectiveAmount)
    return;

  const auto before = a.ai.health;
  const bool wasKingBeforeDeath =
      before > 0u && a.ai.active && isCombatCreature(a.ai.type) &&
      ((a.ai.slot < c.execution.size() && c.execution[a.ai.slot].bonusMode124 == 2u) ||
       (!p->strictPe32KingDeathSuccession && a.ai.slot < c.generations.size() &&
        pe32CreatureRank(c, *p, {a.ai.slot, c.generations[a.ai.slot]}) == 2u));

  // Exact Chaos.exe 0x005148de..0x0051491b -> 0x00513e40 (Creature::Shatter):
  // Petrified (mode == 1, SpellDef[46].Data1 = 30 at 0x006B9577) / Frozen-Paralysed
  // (mode == 2, SpellDef[101].Data1 = 60 at 0x006C305E) creatures shatter immediately
  // if non-wizard/non-Hermes and post-mitigation damage >= threshold. Below threshold:
  // mode == 1 takes ZERO HP damage, whereas mode == 2 takes normal defendedDamage.
  // On shatter, 0x00513e40 calls FUN_0051f5e0(0) + FUN_00506d30() (Creature::Release)
  // destroying the creature cleanly WITHOUT leaving a corpse or calling 0x005076f0
  // (so no death mana economy refund is paid).
  if (entry == m::Entry::defendedDamage &&
      c.native.wizards && c.native.wizards->economy.originalRules &&
      (a.mode == 1u || a.mode == 2u)) {
    if (m::isWizardKind(a.ai.kind) || a.ai.type == 27u) {
      if (a.mode == 1u)
        return;
    } else {
      const int mag = std::abs(*effectiveAmount);
      const int petrifyThr =
          (c.native.wizards->spellMeta.size() > 46u &&
           c.native.wizards->spellMeta[46u].data1 > 0)
              ? c.native.wizards->spellMeta[46u].data1
              : game::kPe32PetrifyShatterThreshold;
      const int freezeThr =
          (c.native.wizards->spellMeta.size() > 101u &&
           c.native.wizards->spellMeta[101u].data1 > 0)
              ? c.native.wizards->spellMeta[101u].data1
              : game::kPe32FreezeShatterThreshold;
      const int threshold = (a.mode == 2u) ? freezeThr : petrifyThr;
      if (mag < threshold) {
        if (a.mode == 1u)
          return;
      } else {
        const int preDeathTarget = a.ai.target;
        if (a.ai.engaged && (a.ai.action == 10u || a.ai.action == 20u)) {
          const int peerSlot = (a.ai.action == 10u) ? preDeathTarget : a.alternateTarget;
          a.ai.engaged = 0u;
          if (peerSlot >= 0 && unsigned(peerSlot) < c.world.creatures.size()) {
            auto &peer = c.world.creatures[unsigned(peerSlot)];
            if (peer.ai.incoming > 0u)
              --peer.ai.incoming;
          }
        }
        a.ai.health = 0u;
        a.ai.corpseA = 0u;
        a.ai.corpseB = 0u;
        a.ai.action = 0u;
        a.ai.behavior = 0u;
        a.mode = 0u;
        a.ai.target = -1;
        if (a.ai.slot < c.execution.size()) {
          auto &ex = c.execution[a.ai.slot];
          ex.actionCallback = 0u;
          ex.absorptionTimer = 0u;
          ex.bonusMode124 = 0u;
        }
        if (a.ai.slot < c.maintenance.size()) {
          auto &mt = c.maintenance[a.ai.slot];
          mt.animation889 = 0u;
          mt.animation8bd = 0u;
        }
        for (auto &ef : c.native.wizards->effects) {
          if (ef.active && ef.spell == 50u && ef.extended &&
              ef.extended->target == a.ai.slot) {
            ef.active = false;
            ef.extended.reset();
          }
        }
        if (a.ai.slot < aux->actorArtifacts.size())
          aux->actorArtifacts[a.ai.slot].clear();
        restoreGlassesSightIfNeeded(a.ai.slot);
        if (a.block7c == 0u)
          (void)dropActorInventoryOnDeath(c, *p, a, /*skipManaSpriteInMp=*/p->multiplayer);
        repairPeers(a.ai.slot);
        if (wasKingBeforeDeath)
          (void)promoteNextKingForSpecies(c, *p, a.ai.type, a.ai.slot);
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::actionAudio,
                0x400u, a.ai.slot, 0u, a.ai.position});
        remove(a);
        count(1, before);
        return;
      }
    }
  }
  // Pass rank=0 into ordinary health::apply because a.ai.maximumHealth already
  // carries any Lord/King boost and Combat::health owns exact 0x0052ae60 ranked
  // lethal cleanup (clearing +0x124 and promoting the highest-XP survivor King).
  auto st = healthState(a);
  const unsigned savedRank = st.rank;
  st.rank = 0u;
  auto r = m::apply(st, input, entry, *effectiveAmount);
  // Exact Chaos.exe 0x00514a0f..0x00514a44 -> 0x00514af1 -> 0x0050796e:
  // lethal damage to an Illusion (+0x7c != 0) triggers PRINTFX_8 (status8cd = -1,
  // 9-tick vanish fade), preserves HP until fade ends, and still credits death mana
  // economy to the killer when entering vanish (0x00514a16 +0x80 == 0).
  if (c.native.wizards && c.native.wizards->economy.originalRules &&
      before > 0u && r.state.health == 0u && a.block7c != 0u &&
      a.ai.slot < c.maintenance.size()) {
    auto &mt = c.maintenance[a.ai.slot];
    if (mt.status8cd >= 0) {
      // Exact Chaos.exe 0x00514a1e..0x00514a3e + 0x0050a43c: PRINTFX_8 fade always
      // starts at status8cd = -1 (0x00514a38) regardless of phase. During Phase 6
      // (melee/ranged disbelief before advanceSecondaryStatusesAndAlignment) same-tick
      // maintenance decrements -1 -> -2 and removes on t+8; during Phase 11 (Disenchant
      // / spell damage after maintenance) first decrement runs on t+1, removing on t+9.
      mt.status8cd = -1;
      applyCreatureDeathManaEconomy(a, source, sourceSlot, true);
    }
    return;
  }
  // Exact Chaos.exe 0x00514a8b -> 0x0056c290 (0x0056c32a scriptStatus == 4) -> 0x00514af1:
  // An actor already captured inside a Death Portal (mode == 3, behavior == 8,
  // action == 14, status8cd > 0) returns 1 from OnActorDeath before Creature::Die,
  // preserving pre-fatal HP and skipping death sound / beh=5 transition, while
  // still jumping to 0x00514af1 (granting death mana economy to the attacker).
  if (c.native.wizards && c.native.wizards->economy.originalRules &&
      before > 0u && r.state.health == 0u &&
      a.mode == 3u && a.ai.behavior == 8u && a.ai.action == 14u &&
      a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].status8cd > 0) {
    applyCreatureDeathManaEconomy(a, source, sourceSlot);
    return;
  }
  const int preDeathTarget = a.ai.target;
  r.state.rank = r.state.health > 0u ? savedRank : 0u;
  store(a, r.state);

  if (before > 0u && a.ai.health == 0u && a.ai.engaged &&
      (a.ai.action == 10u || a.ai.action == 20u)) {
    // Exact Chaos.exe 0x00514abb -> 0x0051f5e0(0) -> 0x0051f70f..0x0051f76e:
    // lethal death disengages melee peer (+0x664 -> decrement peer.incoming)
    // using the pre-death target before store(a, r.state) clears a.ai.target = -1.
    const int peerSlot = (a.ai.action == 10u) ? preDeathTarget : a.alternateTarget;
    a.ai.engaged = 0u;
    if (peerSlot >= 0 && unsigned(peerSlot) < c.world.creatures.size()) {
      auto &peer = c.world.creatures[unsigned(peerSlot)];
      if (peer.ai.incoming > 0u)
        --peer.ai.incoming;
    }
  }

  // Interrupt pending cast windup if the casting wizard takes damage, and apply
  // exact Chaos.exe 0x00507a60..0x00507ad4 Quick Battle per-hit wizard damage score.
  if (a.ai.health < before && c.native.wizards) {
    auto &ws = *c.native.wizards;
    if (m::isWizardKind(a.ai.kind) && a.block7c == 0u &&
        !ws.quickBattleRuntimes.empty() && a.ai.owner >= 0 &&
        unsigned(a.ai.owner) < ws.quickBattleRuntimes.size()) {
      const std::int32_t actualDmg = static_cast<std::int32_t>(before - a.ai.health);
      ws.quickBattleRuntimes[unsigned(a.ai.owner)].score -= actualDmg;
      if (source >= 0 && unsigned(source) < ws.quickBattleRuntimes.size() &&
          source != a.ai.owner) {
        ws.quickBattleRuntimes[unsigned(source)].score += actualDmg;
      }
    }
    for (auto &ctrl : ws.controllers) {
      if (ctrl.actor == a.ai.slot && ctrl.pendingCast) {
        ctrl.pendingCast.reset();
        ++ws.interruptions;
        break;
      }
    }
  }
  if (before && !a.ai.health) {
    // Exact Chaos.exe 0x00514ab3 / 0x0050cdee: play PlayCreatureDeathSound (0x00570bd0)
    // immediately on non-illusion, non-banish lethal damage except Skeleton (species 11),
    // which plays 371 later on action 19 event 3 (0x0050f2f7).
    const bool judgementUnsummon =
        (entry == m::Entry::signedHealth && source < 0 && sourceSlot < 0 &&
         amount == -int(before));
    if (a.block7c == 0u && a.ai.type != 11u && !judgementUnsummon && savedStatus78c == 0u) {
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::actionAudio,
              unsigned(a.ai.type), a.ai.slot, 5u, a.ai.position});
    }
    handleLethalCreatureCleanup(a, source, sourceSlot, savedStatus78c, wasKingBeforeDeath);
  }
  if (a.ai.health < before && isDamage && !reflecting && sourceSlot >= 0 &&
      unsigned(sourceSlot) < c.world.creatures.size() &&
      unsigned(sourceSlot) != a.ai.slot) {
    const auto defMods = unitArtifactMods(a.ai.slot);
    if (defMods.reflectedDamage > 0) {
      auto &attacker = c.world.creatures[unsigned(sourceSlot)];
      if (attacker.ai.active && attacker.ai.health) {
        reflecting = true;
        health(attacker, m::Entry::defendedDamage, defMods.reflectedDamage,
               a.ai.owner, int(a.ai.slot), false);
        reflecting = false;
      }
    }
  }
  count(1, before >= a.ai.health ? before - a.ai.health : 0);
  processHealthEvents(a, entry, amount, sourceSlot, before, r.events);
}

void Combat::typedDamage(m::AutonomousCreature &target, int amount, DamageKind kind,
                 int sourceOwner, int sourceSlot,
                 bool notify, bool igniteOnFire,
                 bool rankAlreadyApplied) {
  if (!target.ai.active || !target.ai.health)
    return;
  const auto &nt = p->native.types.at(target.ai.type);
  const auto defMods = unitArtifactMods(target.ai.slot);
  if (defMods.damageImmune)
    return; // Amulet of Protection (+0x8c5) blocks all damage & gaze.
  const unsigned targetBaseCombat = m::isWizardKind(target.ai.kind)
                                        ? p->wizardBaseCombatRating(target.ai.slot)
                                        : 0u;
  const bool magicImmune =
      defMods.magicImmune ||
      (target.ai.slot < c.maintenance.size() &&
       target.ai.slot < c.execution.size() &&
       c.maintenance[target.ai.slot].status821 > 0u &&
       target.animationKind != 1u &&
       c.execution[target.ai.slot].valueScale8ed == targetBaseCombat);
  if (kind == DamageKind::gaze) {
    if (nt.isUndead || magicImmune)
      return;
    const unsigned resist = std::min(90u, nt.magicResist);
    const unsigned duration = std::max(10u, (30u * (100u - resist)) / 100u);
    count(0);
    stun(target, duration, 0);
    return;
  }
  if (amount <= 0)
    return;
  if (kind == DamageKind::fire) {
    const bool origRules = c.native.wizards && c.native.wizards->economy.originalRules;
    if (nt.burnTime == 0 && nt.burnDamage == 0)
      return; // Phoenix and Wraith are fire-immune.
    if (!origRules && (defMods.fireImmune || target.protection8c9 > 0u))
      return;
    count(0);
    health(target, m::Entry::defendedDamage, amount, sourceOwner, sourceSlot,
           notify, rankAlreadyApplied);
    // Exact Chaos.exe 0x0048b1f0 + 0x0050d9f0: Salamander's Skin (+0x8c9) prevents
    // Creature::Ignite burn status without blocking direct Fire Attack impact damage.
    if (igniteOnFire && target.ai.active && target.ai.health && nt.burnTime > 0 &&
        !defMods.fireImmune && target.protection8c9 == 0u) {
      // Exact PE32 on-fire timer (+0x744/+0x748/+0x74c), which counts down to 0
      // in maintenance (never status78c, which is Lucifer's Farewell).
      auto &mt = c.maintenance.at(target.ai.slot);
      mt.status744 = std::max(mt.status744, nt.burnTime);
      mt.status748 = 0u;
      mt.status74c = unsigned(std::max(0, sourceOwner));
    }
    return;
  }
  if (kind == DamageKind::poison) {
    if (nt.isUndead)
      return; // Undead are immune to poison.
    count(0);
    health(target, m::Entry::defendedDamage, amount, sourceOwner, sourceSlot,
           notify, rankAlreadyApplied);
    return;
  }
  if (kind == DamageKind::magic) {
    if (magicImmune)
      return; // Hex Pendant (+0x821 -> IsMagicImmune 0x004937b0).
    int kept = amount;
    if (!(c.native.wizards && c.native.wizards->economy.originalRules)) {
      const unsigned resist =
          std::min(95u, nt.magicResist + unsigned(std::max(0, defMods.bonusMagicResist)));
      kept = resist ? std::max(1, (amount * int(100u - resist)) / 100) : amount;
    }
    count(0);
    health(target, m::Entry::defendedDamage, kept, sourceOwner, sourceSlot,
           notify, rankAlreadyApplied);
    return;
  }
  if (kind == DamageKind::physical) {
    const bool targetIsPhysical = nt.isPhysical;
    const bool sourceIsPhysical =
        sourceSlot >= 0 && unsigned(sourceSlot) < c.world.creatures.size() &&
        c.world.creatures[unsigned(sourceSlot)].ai.type < p->native.types.size() &&
        p->native.types[c.world.creatures[unsigned(sourceSlot)].ai.type].isPhysical;
    if (!(c.native.wizards && c.native.wizards->economy.originalRules) &&
        !targetIsPhysical && sourceIsPhysical) {
      // Non-physical targets (Skeleton, Black Dog, Eye) resist mundane physical missiles
      // in non-PE32 native rules; in Chaos.exe (0x005166e7) isPhysical only scales LRC.
      return;
    }
    count(0);
    health(target, m::Entry::defendedDamage, amount, sourceOwner, sourceSlot,
           notify, rankAlreadyApplied);
    return;
  }
  // DamageKind::fall
  health(target, m::Entry::defendedDamage, amount, sourceOwner, sourceSlot,
         notify, rankAlreadyApplied);
}

void Combat::stun(m::AutonomousCreature &a, unsigned duration, unsigned mode,
                  bool forced) {
  need(mode <= 3u, "encounter stun mode");
  auto r = m::beginStun(controlState(a), int(duration), mode, forced);
  bool admitted = std::any_of(r.events.begin(), r.events.end(), [](auto e) {
    return e.kind == m::ControlEffect::behavior && e.argument == 8;
  });
  applyControl(a, r);
  if (admitted) {
    count(2);
    if (c.native.wizards) {
      auto &ws = *c.native.wizards;
      for (auto &ctrl : ws.controllers) {
        if (ctrl.actor == a.ai.slot && ctrl.pendingCast) {
          ctrl.pendingCast.reset();
          ++ws.interruptions;
          break;
        }
      }
    }
  }
}

void Combat::hit(m::AutonomousCreature &a) {
  need(a.ai.target >= 0, "encounter hit target");
  auto &b = c.world.creatures.at(unsigned(a.ai.target));
  auto parameters = p->melee;
  if (p->scenario == 10 || isSpeciesSkirmish(p->bytes) || isRealmMapSkirmish(p->bytes)) {
    parameters.base = a.ai.hth.at(b.ai.type);
    parameters.stunThreshold = p->stun.at(a.ai.type).at(b.ai.type);
  }
  auto &e = c.execution.at(a.ai.slot);
  const bool usePe32Rules = c.native.wizards && c.native.wizards->economy.originalRules;
  // Chaos.exe 0x0050c000..0x0050c700 never clears +0x8c (invisibility) on melee hit;
  // preserve that exact behavior under PE32 rules while keeping non-PE32 fallback.
  if (!usePe32Rules && a.specialVision > 0 && a.ai.type != 13)
    a.specialVision = 0;
  const auto &targetNt = p->native.types.at(b.ai.type);
  const int effectiveOwner = effectiveAttackerOwner(a);
  parameters.charge = e.previousMove != 0;
  parameters.chargeScalar = int(e.previousMoveVariant);
  e.previousMove = 0;
  parameters.power = int(e.valueScale8ed);
  // Exact Chaos.exe 0x0050c47d..0x0050c4ab: only Creature+0x8ed (valueScale8ed)
  // feeds the percentage melee power modifier; Champion of Law's anti-Undead
  // damage is already authored directly in creature.cfg HTH[20][undead].
  if (!usePe32Rules && a.ai.type == 20 && targetNt.isUndead)
    parameters.power += 50; // Non-PE32 fallback holy smite bonus vs Undead.
  parameters.height = a.ai.position.z - b.ai.position.z;
  const unsigned relDir = unsigned(m::relativeDirection(
      a.ai.position, b.ai.position, c.actions.motion.at(b.ai.slot).direction,
      c.world.dimensions)) & 7u;
  if (usePe32Rules) {
    // Exact [COMBAT_MODIFIERS] fixed-point 1/256th values from Chaos.exe (0x004e576e..0x0050c5f0).
    parameters.heightBonus = p->pe32CombatModifiers.relativeHeightFp;
    parameters.chargeBonus = p->pe32CombatModifiers.impetusFp;
    parameters.responseModifier = p->pe32CombatModifiers.relativeFacingFp[relDir];
    // Exact 0x0050c439..0x0050c470: Creature+0xf8 (ai.physical) stores IsUndead.
    parameters.attackerPhysical = a.ai.physical != 0;
    parameters.targetPhysical = b.ai.physical != 0;
    parameters.attackerSpecies = a.ai.type;
    parameters.subverted = a.block784 != 0u;
    parameters.attackerOwner = a.ai.owner;
    parameters.subvertedOwner = effectiveOwner;
    parameters.attackerIllusion = a.block7c != 0u;
    parameters.targetIllusion = b.block7c != 0u;
    parameters.attackerIntelligence = int(actorIntelligence(a));
    parameters.targetIntelligence = int(actorIntelligence(b));
    parameters.illusionSpellStrength =
        (c.native.wizards && c.native.wizards->spellMeta.size() > 86u &&
         c.native.wizards->spellMeta[86u].strength > 0)
            ? c.native.wizards->spellMeta[86u].strength
            : 25;
    parameters.distance =
        m::creatureDistance(a.ai.position, b.ai.position, c.world.dimensions);
  } else {
    parameters.heightBonus = 25;
    parameters.chargeBonus = 62;
    constexpr int response[8] = {0, 0, 25, 50, 75, 50, 25, 0};
    parameters.responseModifier = response[relDir];
    parameters.attackerPhysical = a.ai.physical != 0;
    parameters.targetPhysical = b.ai.physical != 0;
    parameters.attackerIllusion = a.block7c != 0u;
    parameters.targetIllusion = b.block7c != 0u;
    parameters.attackerIntelligence = int(actorIntelligence(a));
    parameters.targetIntelligence = int(actorIntelligence(b));
    parameters.illusionSpellStrength =
        (c.native.wizards && c.native.wizards->spellMeta.size() > 86u &&
         c.native.wizards->spellMeta[86u].strength > 0)
            ? c.native.wizards->spellMeta[86u].strength
            : 25;
  }
  parameters.targetRecoil = (b.ai.behavior == 14u);
  parameters.targetResponse = c.execution.at(b.ai.slot).routeRenewal != 0 ||
                              c.maintenance.at(b.ai.slot).recent6b0 != 0;
  parameters.bloodLust = a.ai.bloodLust;
  m::MeleeDispatch dispatch;
  auto emitPe32MeleeImpactAudio = [&]() {
    // Exact Chaos.exe 0x0050c0d0 -> 0x00570510 (table 0x005ed9d4):
    // emit 0..3 layered 3D melee impact sounds at the defender's cell on hit.
    const std::uint8_t atkVoice = game::pe32DefaultWizardVoiceStage(
        a.ai.type, a.ai.owner, c.world.localOwner);
    const std::uint8_t defVoice = game::pe32DefaultWizardVoiceStage(
        b.ai.type, b.ai.owner, c.world.localOwner);
    const auto impacts = game::pe32MeleeImpactSoundIds(
        a.ai.type, atkVoice, b.ai.type, defVoice);
    for (std::uint8_t k = 0u; k < impacts.count; ++k) {
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::actionAudio,
              unsigned(impacts.ids[k]), b.ai.slot, 0u, b.ai.position});
    }
  };
  dispatch.event = [&](const auto &event) {
    if (event.kind == m::MeleeEffect::dispelAttackerIllusion) {
      if (a.ai.active && a.ai.health)
        health(a, m::Entry::signedHealth, -int(a.ai.health), b.ai.owner, int(b.ai.slot), true);
      if (c.native.wizards)
        ++c.native.wizards->dispels;
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::actionAudio,
              0x2ddu, a.ai.slot, 0u, a.ai.position});
      count(5);
    } else if (event.kind == m::MeleeEffect::dispelTargetIllusion) {
      if (b.ai.active && b.ai.health)
        health(b, m::Entry::signedHealth, -int(b.ai.health), a.ai.owner, int(a.ai.slot), true);
      if (c.native.wizards)
        ++c.native.wizards->dispels;
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::actionAudio,
              0x2ddu, a.ai.slot, 0u, a.ai.position});
      count(5);
    } else if (event.kind == m::MeleeEffect::poisonDamage) {
      // Exact Chaos.exe 0x0050c6d5..0x0050c6fa: species 16 (Basilisk) accumulates
      // rolled damage into target->+0x8d5 and records effectiveOwner at +0x8dd,
      // bypassing 0x514860 (TakeDamage).
      count(0);
      int poisonDmg = event.value;
      if (poisonDmg > 0) {
        const auto atkMods = unitArtifactMods(a.ai.slot);
        if (atkMods.meleeDamagePct != 100)
          poisonDmg = std::max(1, game::scaleByPercent(poisonDmg, atkMods.meleeDamagePct));
        else if (a.ai.slot < c.maintenance.size() &&
                 c.maintenance[a.ai.slot].status81d > 0u)
          poisonDmg = game::pe32ApplyArtifactOutgoingMelee(poisonDmg, true);
      }
      if (b.ai.active && b.ai.health) {
        auto &bm = c.maintenance.at(b.ai.slot);
        // Exact Chaos.exe 0x0050c6e7..0x0050c6fa: accumulate +0x8d5 and set owner +0x8dd
        // WITHOUT overwriting +0x8d9 (next poison tick deadline), so a newly poisoned
        // creature takes its first -1 HP tick on the very next frame (0x0050a780).
        bm.status8d5 += unsigned(std::max(1, poisonDmg));
        bm.status8dd = unsigned(std::max(0, effectiveOwner));
        emitPe32MeleeImpactAudio();
      }
    } else if (event.kind == m::MeleeEffect::attackerHeal) {
      // Exact Chaos.exe 0x0050c75c..0x0050c77e: Vampire (12) heals +2 HP against
      // living (target->+0xf8 == 0) targets via 0x5076f0(2, -1, 0, 1).
      if (a.ai.active && a.ai.health && event.value > 0)
        health(a, m::Entry::signedHealth, event.value, -1, -1, true);
    } else if (event.kind == m::MeleeEffect::damage) {
      count(0);
      int meleeDmg = event.value;
      if (meleeDmg > 0) {
        const auto atkMods = unitArtifactMods(a.ai.slot);
        if (atkMods.meleeDamagePct != 100) {
          meleeDmg = std::max(1, game::scaleByPercent(meleeDmg, atkMods.meleeDamagePct));
        } else if (a.ai.slot < c.maintenance.size() &&
                   c.maintenance[a.ai.slot].status81d > 0u) {
          meleeDmg = game::pe32ApplyArtifactOutgoingMelee(meleeDmg, true);
        }
      }
      health(b, m::Entry::defendedDamage, meleeDmg, effectiveOwner, int(a.ai.slot));
      emitPe32MeleeImpactAudio();
      if (!usePe32Rules) {
        // Legacy non-PE32 skirmish rules for Vampire life drain & Basilisk venom.
        if (a.ai.type == 12 && event.value > 0 && a.ai.active && a.ai.health &&
            a.ai.health < a.ai.maximumHealth && !targetNt.isUndead) {
          health(a, m::Entry::signedHealth, std::max(1, event.value / 2),
                 a.ai.owner, int(a.ai.slot), false);
        }
        if (a.ai.type == 16 && !targetNt.isUndead && b.ai.active && b.ai.health) {
          auto &bm = c.maintenance.at(b.ai.slot);
          bm.status8d5 += 6u;
          bm.status8d9 =
              c.native.tick + unsigned(std::max<std::int32_t>(1, p->pe32StatusTick.poisonDelay));
          bm.status8dd = unsigned(a.ai.owner);
        }
      }
    } else if (event.kind == m::MeleeEffect::hostileCredit &&
               isVeterancyBattle(p->bytes) && isCombatCreature(a.ai.type) &&
               a.ai.health && a.ai.owner != b.ai.owner && event.value > 0) {
      // 515ef6 passes the requested amount, even on overkill. Spell damage
      // and AI task valuation never enter this melee callback.
      const game::Handle atkHandle{a.ai.slot, c.generations.at(a.ai.slot)};
      const unsigned oldRank =
          (p->strictPe32KingDeathSuccession && a.ai.slot < c.execution.size())
              ? c.execution[a.ai.slot].bonusMode124
              : pe32CreatureRank(c, *p, atkHandle);
      const auto at = xpOffset(c, a.ai.slot) + 4;
      const auto xp = get(c.backend, at);
      need(unsigned(event.value) <= UINT32_MAX - xp, "encounter experience overflow");
      put(c.backend, at, xp + unsigned(event.value));
      const unsigned newRank = pe32CreatureRank(c, *p, atkHandle);
      if (newRank > oldRank)
        applyPe32CreatureRankPromotion(c, *p, a.ai.slot, oldRank, newRank);
    } else if (event.kind == m::MeleeEffect::stunHandled) {
      applyControl(b, m::knockbackResponse(controlState(b)));
      count(3);
    } else if (event.kind == m::MeleeEffect::stunFallback)
      stun(b, unsigned(event.value), 0);
    else if (event.kind == m::MeleeEffect::attackSound)
      count(5);
    else if (event.kind == m::MeleeEffect::effectAdmission) {
      // Exact Chaos.exe 0x0050c840..0x0050c91f: melee special-hit (charge>200,
      // bloodLust, quarterFlag, or targetResponse) spawns EffectType 0x3b
      // (ET 59 blood/impact spark, seq 12, 8 ticks) in the lowest free EffectManager slot.
      if (c.native.wizards && c.native.wizards->economy.originalRules) {
        auto &ws = *c.native.wizards;
        unsigned efSlot = UINT32_MAX;
        for (unsigned j = 0u; j < ws.effects.size(); ++j) {
          if (!ws.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
            efSlot = j;
            break;
          }
        }
        const std::size_t cap = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
        if (efSlot == UINT32_MAX && ws.effects.size() < cap) {
          efSlot = unsigned(ws.effects.size());
          ws.effects.emplace_back();
        }
        if (efSlot != UINT32_MAX) {
          auto &ef = ws.effects[efSlot];
          const unsigned gen = ef.generation;
          ef = {};
          ef.generation = gen ? gen + 1u : 1u;
          ef.active = true;
          ef.spell = 38u;
          ef.placement.type = 0x3bu;
          ef.movement.candidate = reconstruction::NoCreature;
          cs::NativeExtendedEffect ex;
          ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
          ex.resolved = true;
          ex.source = a.ai.slot;
          ex.target = UINT32_MAX;
          ex.owner = unsigned(std::max(0, a.ai.owner));
          ex.origin = b.ai.position;
          ex.aim = b.ai.position;
          ex.pulseInterval = 1u;
          ex.hopsRemaining = 0x3bu; // ET 59 melee impact spark sentinel
          // Exact Chaos.exe 0x004962eb -> [ANI_67] (EFFECTS1.ani seq 12: 6 frames + stop):
          // spawned pre-effect-sweep on tick t, ticks t..t+5, frees slot on t+5.
          ex.remainingTicks = 6u;
          ef.extended = std::move(ex);
        }
      }
    }
  };
  dispatch.tryStun = [&](int) { return knockback(b, a); };
  m::resolveMelee(
      parameters, [&] { return m::nextRandom(c.native.random); }, dispatch);
}

} // namespace mnm::encounter::combat_detail
