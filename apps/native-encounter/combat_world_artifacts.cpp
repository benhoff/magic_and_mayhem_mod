#include "combat_internal.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_route.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include <algorithm>

namespace mnm::encounter::combat_detail {

void Combat::grantOwnerMana(int owner, unsigned manaAmount, unsigned spellGrant) {
  if (!c.native.wizards)
    return;
  auto &ws = *c.native.wizards;
  for (auto &ctrl : ws.controllers) {
    const auto &wiz = c.world.creatures.at(ctrl.actor);
    if (wiz.ai.active && wiz.ai.health && wiz.ai.owner == owner) {
      if (manaAmount > 0) {
        auto &res = ws.admission.resource.at(ctrl.actor);
        const unsigned cap = ctrl.maximumMana * 256u;
        res = std::min(cap, res + manaAmount * 256u);
      }
      if (spellGrant > 0 && spellGrant < 104)
        ctrl.learned[spellGrant] = true;
      return;
    }
  }
}

bool Combat::addToInventory(m::AutonomousCreature &a, unsigned kind,
                    unsigned magnitude, unsigned charges) {
  if (charges == 0u)
    return true;
  for (auto &slot : a.inventory) {
    if (slot.available && slot.kind == kind && slot.magnitude == magnitude) {
      slot.count += charges;
      return true;
    }
  }
  if (a.inventoryCount >= a.inventory.size())
    return false;
  for (auto &slot : a.inventory) {
    if (!slot.available) {
      slot.kind = kind;
      slot.magnitude = magnitude;
      slot.count = charges;
      slot.available = 1;
      ++a.inventoryCount;
      return true;
    }
  }
  return false;
}

bool Combat::consumeLockedChestKey(m::AutonomousCreature &a) {
  for (auto &slot : a.inventory) {
    if (slot.available && slot.count > 0u &&
        game::pe32UnlocksLockedChest(slot.kind)) {
      --slot.count;
      if (slot.count == 0u) {
        slot.available = 0u;
        slot.kind = 0u;
        slot.magnitude = 0u;
        if (a.inventoryCount > 0u)
          --a.inventoryCount;
      }
      return true;
    }
  }
  return false;
}

void Combat::grantWeightedChestLoot(m::AutonomousCreature &a) {
  unsigned totalWeight = 0u;
  std::vector<const game::ArtifactRuleSpec *> pool;
  for (const auto &spec : p->artifactCatalog.artifacts) {
    if (spec.weighting <= 0)
      continue;
    if (spec.dispatchKind == game::Pe32ObjectDispatchKind::noOp ||
        spec.dispatchKind == game::Pe32ObjectDispatchKind::errorBuzzer ||
        spec.dispatchKind == game::Pe32ObjectDispatchKind::chest)
      continue;
    totalWeight += unsigned(spec.weighting);
    pool.push_back(&spec);
  }
  if (totalWeight == 0u || pool.empty()) {
    grantOwnerMana(a.ai.owner, 25u, 0u);
    return;
  }
  const unsigned rngWord =
      c.native.wizards ? m::nextRandom(c.native.wizards->random)
                       : m::nextRandom(c.native.random);
  unsigned pick = rngWord % totalWeight;
  const game::ArtifactRuleSpec *chosen = pool.front();
  for (const auto *spec : pool) {
    const unsigned w = unsigned(spec->weighting);
    if (pick < w) {
      chosen = spec;
      break;
    }
    pick -= w;
  }
  if (chosen->dispatchKind == game::Pe32ObjectDispatchKind::food) {
    const unsigned healAmt =
        chosen->healthRestore > 0 ? unsigned(chosen->healthRestore) : 40u;
    if (a.ai.health < a.ai.maximumHealth)
      health(a, m::Entry::signedHealth, int(healAmt), a.ai.owner,
             int(a.ai.slot), false);
    else
      addToInventory(a, chosen->objectId, healAmt, 1u);
    grantOwnerMana(a.ai.owner, 15u, 0u);
  } else if (chosen->dispatchKind == game::Pe32ObjectDispatchKind::manaSprite) {
    grantOwnerMana(a.ai.owner,
                   chosen->manaRestore > 0 ? unsigned(chosen->manaRestore) : 30u,
                   0u);
  } else {
    addToInventory(a, chosen->objectId, 1u, std::max(1u, chosen->initialCharges));
    grantOwnerMana(a.ai.owner, 15u, 0u);
  }
}

void Combat::spawnTalismanFireballVisual(const m::AutonomousCreature &caster,
                                 const m::AutonomousCreature &target) {
  if (!c.native.wizards || caster.ai.position == target.ai.position)
    return;
  const auto dims = c.world.dimensions;
  auto clampFine = [](int v, int limit) -> unsigned {
    return unsigned(std::clamp(v, 0, std::max(0, limit - 1)));
  };
  const unsigned sx = clampFine(caster.finePosition.x + caster.aimXY, dims.x * 32);
  const unsigned sy = clampFine(caster.finePosition.y + caster.aimXY, dims.y * 32);
  const unsigned sz = clampFine(caster.finePosition.z + caster.aimZ, dims.z * 16);
  const unsigned tx = clampFine(target.finePosition.x + target.aimXY, dims.x * 32);
  const unsigned ty = clampFine(target.finePosition.y + target.aimXY, dims.y * 32);
  const unsigned tz = clampFine(target.finePosition.z + target.aimZ, dims.z * 16);
  if (sx == tx && sy == ty && sz == tz)
    return;
  const std::size_t startIdx =
      (std::size_t(sz >> 4) * std::size_t(dims.y) + std::size_t(sy >> 5)) *
          std::size_t(dims.x) +
      std::size_t(sx >> 5);
  if (startIdx >= c.native.cells.size() || (c.native.cells[startIdx].flags & 0x4000u))
    return;
  auto &ws = *c.native.wizards;
  for (auto &e : ws.effects) {
    if (e.active)
      continue;
    const unsigned prevGen = e.generation;
    e = {};
    e.generation = prevGen + 1u;
    if (e.generation == 0u)
      e.generation = 1u;
    e.active = true;
    e.spell = 71u; // SPELL_71 Fireball
    e.movement.candidate = reconstruction::NoCreature;
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
    ex.source = caster.ai.slot;
    ex.target = target.ai.slot;
    ex.owner = unsigned(std::max(0, caster.ai.owner));
    ex.origin = caster.ai.position;
    ex.aim = target.ai.position;
    ex.radius = 2u;
    ex.damage = 0; // Hit damage already resolved cleanly; visual Fireball projectile flight
    ex.strength = 20;
    ex.remainingTicks = 8u;
    ex.pulseInterval = 1u;
    std::array<std::uint32_t, 63> input{};
    input[0] = sx;
    input[1] = sy;
    input[2] = sz;
    input[3] = tx;
    input[4] = ty;
    input[5] = tz;
    input[6] = caster.ai.slot;
    input[7] = target.ai.slot;
    input[8] = 73u;
    input[9] = 28u;
    initializeType3Projectile(c, input, e.placement, e.movement.movement);
    e.extended = std::move(ex);
    break;
  }
}

Combat::ArtifactUseOutcome Combat::executeArtifactEffect(m::AutonomousCreature &a,
                                         const game::ArtifactRuleSpec &artSpec,
                                         unsigned objMagnitude,
                                         unsigned objSpellGrant,
                                         bool fromInventory) {
  ensureArtifactSlots();
  const auto act = game::activateArtifact(
      artSpec, a.ai.type == 0, aux->actorArtifacts[a.ai.slot]);
  if (act.playedErrorBuzzer) {
    count(5);
    return ArtifactUseOutcome::errorBuzzer;
  }
  if (!act.applied)
    return ArtifactUseOutcome::notTriggered;
  switch (artSpec.dispatchKind) {
  case game::Pe32ObjectDispatchKind::food: {
    const unsigned healAmt =
        objMagnitude > 0u
            ? objMagnitude
            : (artSpec.healthRestore > 0 ? unsigned(artSpec.healthRestore) : 40u);
    health(a, m::Entry::signedHealth, int(healAmt), a.ai.owner,
           int(a.ai.slot), false);
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::manaSprite: {
    const unsigned manaAmt =
        objMagnitude > 0u
            ? objMagnitude
            : (artSpec.manaRestore > 0 ? unsigned(artSpec.manaRestore) : 30u);
    grantOwnerMana(a.ai.owner, manaAmt, objSpellGrant);
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::gauntletOfMight:
  case game::Pe32ObjectDispatchKind::cloakOfInvisibility:
  case game::Pe32ObjectDispatchKind::glassesOfVision:
  case game::Pe32ObjectDispatchKind::hexPendant:
  case game::Pe32ObjectDispatchKind::amuletOfProtection:
  case game::Pe32ObjectDispatchKind::salamanderSkin:
  case game::Pe32ObjectDispatchKind::sevenLeagueBoots:
    if (artSpec.durationTicks > 0u) {
      auto &mt = c.maintenance.at(a.ai.slot);
      if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::gauntletOfMight) {
        // Exact PE32 +0x81d (do NOT overwrite +0x821 Hex Pendant!).
        mt.status81d = std::max(mt.status81d, artSpec.durationTicks);
      } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::cloakOfInvisibility) {
        a.specialVision = std::max(a.specialVision, artSpec.durationTicks);
      } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::hexPendant) {
        // Exact PE32 +0x821 magic immunity.
        mt.status821 = std::max(mt.status821, artSpec.durationTicks);
      } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::amuletOfProtection) {
        // Exact PE32 +0x8c5 damage invulnerability (does not set rangedDistance).
        mt.status8c5 = std::max(mt.status8c5, artSpec.durationTicks);
      } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::salamanderSkin) {
        // Exact PE32 +0x8c9 fire immunity (read by spell_catalog.cpp + typedDamage).
        a.protection8c9 = std::max(a.protection8c9, artSpec.durationTicks);
      } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::sevenLeagueBoots) {
        mt.status77c = std::max(mt.status77c, artSpec.durationTicks);
      } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::glassesOfVision) {
        // Do NOT touch mt.status819 (used for Levitate); expand live sight radius cleanly.
        if (c.native.ownerVisibility &&
            a.ai.slot < c.native.ownerVisibility->definitions.size() &&
            artSpec.viewRangeBonus > 0) {
          auto &def = c.native.ownerVisibility->definitions[a.ai.slot];
          if (aux->glassesSavedSightRange.find(a.ai.slot) ==
              aux->glassesSavedSightRange.end()) {
            aux->glassesSavedSightRange[a.ai.slot] = def.range;
          }
          def.range = std::min(128, aux->glassesSavedSightRange[a.ai.slot] +
                                        artSpec.viewRangeBonus);
        }
      }
      c.execution.at(a.ai.slot).dirtyValue = 1;
    }
    return ArtifactUseOutcome::triggered;
  case game::Pe32ObjectDispatchKind::thorsHammer: {
    // Chaos.exe 0x00466f40: strike nearest living hostile within Data2 (20) tiles.
    m::AutonomousCreature *nearest = nullptr;
    int bestDist = act.areaRadius + 1;
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (c.world.relation.at(unsigned(a.ai.owner))
              .at(unsigned(other.ai.owner)) != 0)
        continue;
      const int dist = m::creatureDistance(
          a.ai.position, other.ai.position, c.world.dimensions);
      if (dist <= act.areaRadius && dist < bestDist) {
        bestDist = dist;
        nearest = &other;
      }
    }
    if (nearest) {
      typedDamage(*nearest, act.areaDamage > 0 ? act.areaDamage : 29,
                  DamageKind::magic, a.ai.owner, int(a.ai.slot), true);
      return ArtifactUseOutcome::triggered;
    }
    if (fromInventory)
      count(5);
    return ArtifactUseOutcome::notTriggered;
  }
  case game::Pe32ObjectDispatchKind::campaniformBell: {
    // Chaos.exe 0x004671c0: stun living creatures within Data1 (20) tiles for Data2 (200) ticks.
    const unsigned stunTicks =
        act.stunDurationTicks > 0u ? act.stunDurationTicks : 200u;
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (m::isWizardKind(other.ai.kind))
        continue;
      if (m::creatureDistance(a.ai.position, other.ai.position,
                              c.world.dimensions) <= act.areaRadius) {
        stun(other, stunTicks, 0);
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::holyWater: {
    // Chaos.exe 0x00468e48: damage nearby living undead hostiles.
    const int radius = act.areaRadius > 0 ? act.areaRadius : 6;
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (c.world.relation.at(unsigned(a.ai.owner))
              .at(unsigned(other.ai.owner)) != 0)
        continue;
      if (!p->native.types.at(other.ai.type).isUndead)
        continue;
      if (m::creatureDistance(a.ai.position, other.ai.position,
                              c.world.dimensions) <= radius) {
        typedDamage(other, act.areaDamage > 0 ? act.areaDamage : 100,
                    DamageKind::magic, a.ai.owner, int(a.ai.slot), true);
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::talismanOfSpite: {
    // Chaos.exe 0x00467610: cast SPELL_71 Fireball at up to 8 hostiles within Data1 (8) tiles.
    const unsigned maxTargets =
        act.maxProjectileTargets > 0u ? act.maxProjectileTargets : 8u;
    const int fbDmg = (c.native.wizards &&
                       c.native.wizards->spellMeta.size() > 71u &&
                       c.native.wizards->spellMeta[71].damage > 0)
                          ? c.native.wizards->spellMeta[71].damage
                          : 20;
    unsigned hits = 0;
    for (auto &other : c.world.creatures) {
      if (hits >= maxTargets)
        break;
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (c.world.relation.at(unsigned(a.ai.owner))
              .at(unsigned(other.ai.owner)) != 0)
        continue;
      if (m::creatureDistance(a.ai.position, other.ai.position,
                              c.world.dimensions) <= act.areaRadius) {
        spawnTalismanFireballVisual(a, other);
        typedDamage(other, fbDmg, DamageKind::fire, a.ai.owner,
                    int(a.ai.slot), true);
        ++hits;
      }
    }
    return hits > 0u ? ArtifactUseOutcome::triggered
                     : ArtifactUseOutcome::notTriggered;
  }
  case game::Pe32ObjectDispatchKind::syrinxPipes: {
    // Chaos.exe 0x004677f0: permanent charm within Data1 (5) tiles using
    // hyperbolic threshold floor((Data2 * 100) / (Data2 + stat_0x84)).
    const int strength = act.charmStrength > 0 ? act.charmStrength : 80;
    const int casterStat84 = int(p->native.types.at(a.ai.type).magicResist);
    const int threshold =
        game::pe32SyrinxPipesCharmChancePct(strength, casterStat84);
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (m::isWizardKind(other.ai.kind))
        continue;
      if (c.world.relation.at(unsigned(a.ai.owner))
              .at(unsigned(other.ai.owner)) != 0)
        continue;
      if (m::creatureDistance(a.ai.position, other.ai.position,
                              c.world.dimensions) > act.areaRadius)
        continue;
      const unsigned roll =
          c.native.wizards
              ? (m::nextRandom(c.native.wizards->random) % 100u)
              : ((c.native.tick * 37u + other.ai.slot * 17u) % 100u);
      if (int(roll) <= threshold) {
        other.ai.owner = a.ai.owner;
        if (commands)
          commands->reset(other);
        for (auto &peer : c.world.creatures) {
          if (peer.ai.active && peer.ai.target == int(other.ai.slot) &&
              c.world.relation.at(unsigned(peer.ai.owner))
                      .at(unsigned(other.ai.owner)) != 0) {
            if (commands)
              commands->reset(peer);
          }
        }
        if (c.native.ownerVisibility) {
          const auto &sharing = c.native.ownerVisibility->sharing;
          const unsigned newOwner = unsigned(other.ai.owner);
          for (unsigned obs = 0; obs < 8; ++obs) {
            other.ai.visible[obs] =
                (obs == newOwner ||
                 (c.world.relation[newOwner][obs] &&
                  sharing[newOwner][obs]))
                    ? 30
                    : 0;
          }
        }
        cs::updateNativeWorldPlannerSources(c);
        if (c.native.wizards)
          ++c.native.wizards->subversions;
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::dragonsTeeth:
  case game::Pe32ObjectDispatchKind::summoningStatue: {
    // Chaos.exe 0x004672c0 (Skeleton 11) & 0x00467b60 (28..49 -> 1..22, 58 -> 23).
    if (commands && act.summonSpeciesId &&
        performArtifactSummon(c, *p, *commands, a.ai.slot,
                              *act.summonSpeciesId, a.ai.position)) {
      return ArtifactUseOutcome::triggered;
    }
    return ArtifactUseOutcome::notTriggered;
  }
  case game::Pe32ObjectDispatchKind::creatureEffigy: {
    // Chaos.exe 0x00468d6b: hit all living actors of species (id - 61) with atoi(Data1).
    if (act.effigySpeciesId && act.areaDamage > 0) {
      for (auto &other : c.world.creatures) {
        if (!other.ai.active || !other.ai.health)
          continue;
        if (other.ai.type == *act.effigySpeciesId) {
          typedDamage(other, act.areaDamage, DamageKind::magic,
                      a.ai.owner, int(a.ai.slot), true);
        }
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::drumOfConvocation: {
    // Chaos.exe 0x00468c4d: recall all living friendly non-wizard creatures.
    if (commands) {
      for (auto &other : c.world.creatures) {
        if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
          continue;
        if (other.ai.owner != a.ai.owner || m::isWizardKind(other.ai.kind))
          continue;
        performTeleport(c, *p, *commands, other.ai.slot, a.ai.position);
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::shiftingSands: {
    // Chaos.exe 0x00466d70: random teleport within +/-Data1 (20) tiles clamped to map.
    if (commands) {
      const int radius = act.areaRadius > 0 ? act.areaRadius : 20;
      const auto dims = c.world.dimensions;
      const int minX = std::max(1, a.ai.position.x - radius);
      const int maxX = std::min(std::max(1, dims.x - 2), a.ai.position.x + radius);
      const int minY = std::max(1, a.ai.position.y - radius);
      const int maxY = std::min(std::max(1, dims.y - 2), a.ai.position.y + radius);
      const unsigned spanX = unsigned(std::max(1, maxX - minX + 1));
      const unsigned spanY = unsigned(std::max(1, maxY - minY + 1));
      const unsigned rx =
          c.native.wizards ? m::nextRandom(c.native.wizards->random)
                           : (c.native.tick * 1103515245u + 12345u);
      const unsigned ry =
          c.native.wizards ? m::nextRandom(c.native.wizards->random)
                           : (rx * 1103515245u + 12345u);
      m::Cell dest{minX + int(rx % spanX), minY + int(ry % spanY),
                   a.ai.position.z};
      if (performTeleport(c, *p, *commands, a.ai.slot, dest))
        return ArtifactUseOutcome::triggered;
    }
    return ArtifactUseOutcome::notTriggered;
  }
  case game::Pe32ObjectDispatchKind::tangleSeed: {
    // Chaos.exe 0x00467ce0: place Tangle Vine trap 1 tile behind caster.
    if (spawnTangleSeedTrap(c, *p, a.ai.slot, act.trapDurationTicks))
      return ArtifactUseOutcome::triggered;
    return ArtifactUseOutcome::notTriggered;
  }
  case game::Pe32ObjectDispatchKind::scroll: {
    const unsigned scrollId =
        artSpec.objectId >= 53u && artSpec.objectId <= 56u
            ? (artSpec.objectId - 52u)
            : 1u;
    if (aux->scrollEvents.size() < 128u) {
      aux->scrollEvents.push_back(
          CollectedScrollEvent{scrollId, a.ai.slot, a.ai.owner, c.native.tick});
    }
    if (objMagnitude > 0u || objSpellGrant > 0u)
      grantOwnerMana(a.ai.owner, objMagnitude, objSpellGrant);
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::campaignRelic:
    if (objMagnitude > 0u || objSpellGrant > 0u)
      grantOwnerMana(a.ai.owner, objMagnitude, objSpellGrant);
    return ArtifactUseOutcome::triggered;
  case game::Pe32ObjectDispatchKind::keyUnlock:
  case game::Pe32ObjectDispatchKind::chest:
  case game::Pe32ObjectDispatchKind::errorBuzzer:
  case game::Pe32ObjectDispatchKind::noOp:
    return ArtifactUseOutcome::notTriggered;
  }
  return ArtifactUseOutcome::notTriggered;
}

bool Combat::activateInventorySlot(unsigned actorSlot, unsigned invIndex) {
  if (actorSlot >= c.world.creatures.size())
    return false;
  auto &a = c.world.creatures[actorSlot];
  if (!a.ai.active || !a.ai.health || invIndex >= a.inventory.size())
    return false;
  auto &slot = a.inventory[invIndex];
  if (!slot.available || slot.count == 0u)
    return false;
  const game::ArtifactRuleSpec *artSpec =
      slot.kind <= 122u ? p->artifactCatalog.find(slot.kind) : nullptr;
  if (!artSpec)
    return false;
  const auto outcome = executeArtifactEffect(
      a, *artSpec, slot.magnitude, /*objSpellGrant=*/0u, /*fromInventory=*/true);
  if (outcome != ArtifactUseOutcome::triggered)
    return false;
  --slot.count;
  if (slot.count == 0u) {
    slot.available = 0u;
    slot.kind = 0u;
    slot.magnitude = 0u;
    if (a.inventoryCount > 0u)
      --a.inventoryCount;
  }
  count(5);
  return true;
}

void Combat::advanceWorldObjects() {
  if (c.native.worldObjects.empty())
    return;
  for (int maxDist : {0, 1}) {
    for (auto &a : c.world.creatures) {
      if (!a.ai.active || !a.ai.health)
        continue;
      const auto &nt = p->native.types.at(a.ai.type);
      const unsigned mask = nt.artifactUseMask;
      if (!mask)
        continue;
      for (auto &obj : c.native.worldObjects) {
        if (!obj.active)
          continue;
        const int dxy = std::max(std::abs(a.ai.position.x - obj.position.x),
                                 std::abs(a.ai.position.y - obj.position.y));
        const int dz = std::abs(a.ai.position.z - obj.position.z);
        if (dxy > maxDist || dz > maxDist)
          continue;
        const game::ArtifactRuleSpec *artSpec =
            obj.objectType <= 122u ? p->artifactCatalog.find(obj.objectType) : nullptr;
        const bool specialWorldKind =
            obj.category == cs::NativeWorldObjectKind::talisman ||
            obj.category == cs::NativeWorldObjectKind::chest ||
            obj.category == cs::NativeWorldObjectKind::destructible;
        const bool pe32ActiveArtifact =
            !specialWorldKind && artSpec != nullptr &&
            artSpec->dispatchKind != game::Pe32ObjectDispatchKind::food &&
            artSpec->dispatchKind != game::Pe32ObjectDispatchKind::manaSprite &&
            artSpec->dispatchKind != game::Pe32ObjectDispatchKind::chest &&
            artSpec->dispatchKind != game::Pe32ObjectDispatchKind::noOp;
        if (pe32ActiveArtifact) {
          if (mask & (ArtifactUsePickup | ArtifactUseCollect)) {
            auto markConsumed = [&] {
              obj.active = false;
              if (c.native.wizards)
                ++c.native.wizards->strategic.itemsCollected;
              count(5);
            };
            if (artSpec->dispatchKind == game::Pe32ObjectDispatchKind::keyUnlock) {
              if (addToInventory(a, obj.objectType, 1u,
                                 std::max(1u, artSpec->initialCharges))) {
                markConsumed();
              }
              continue;
            }
            const auto outcome = executeArtifactEffect(
                a, *artSpec, obj.magnitude, obj.spellGrant, /*fromInventory=*/false);
            if (outcome == ArtifactUseOutcome::errorBuzzer)
              continue;
            if (outcome == ArtifactUseOutcome::triggered) {
              // Preserve remaining Data4 multi-charges (initialCharges - 1) in inventory.
              if (artSpec->initialCharges > 1u &&
                  artSpec->dispatchKind != game::Pe32ObjectDispatchKind::scroll &&
                  artSpec->dispatchKind != game::Pe32ObjectDispatchKind::campaignRelic) {
                addToInventory(a, artSpec->objectId, 1u,
                               artSpec->initialCharges - 1u);
              }
              markConsumed();
            } else if (artSpec->dispatchKind == game::Pe32ObjectDispatchKind::thorsHammer ||
                       artSpec->dispatchKind == game::Pe32ObjectDispatchKind::talismanOfSpite ||
                       artSpec->dispatchKind == game::Pe32ObjectDispatchKind::dragonsTeeth ||
                       artSpec->dispatchKind == game::Pe32ObjectDispatchKind::summoningStatue) {
              // Store full Data4 charges in inventory when carrying for on-demand activation.
              if (addToInventory(a, artSpec->objectId, 1u,
                                 std::max(1u, artSpec->initialCharges))) {
                markConsumed();
              }
            }
          }
        } else if (obj.category == cs::NativeWorldObjectKind::food) {
          const unsigned healAmt =
              obj.magnitude > 0
                  ? obj.magnitude
                  : (artSpec && artSpec->healthRestore > 0
                         ? unsigned(artSpec->healthRestore)
                         : 15u);
          if ((mask & ArtifactUseEat) && a.ai.health < a.ai.maximumHealth) {
            health(a, m::Entry::signedHealth, int(healAmt), a.ai.owner,
                   int(a.ai.slot), false);
            obj.active = false;
            if (c.native.wizards)
              ++c.native.wizards->strategic.itemsCollected;
            count(5);
          } else if ((mask & ArtifactUsePickup) &&
                     addToInventory(a, obj.objectType <= 6 ? obj.objectType : 1u,
                                    healAmt)) {
            obj.active = false;
            if (c.native.wizards)
              ++c.native.wizards->strategic.itemsCollected;
            count(5);
          }
        } else if (obj.category == cs::NativeWorldObjectKind::manaArtifact) {
          const unsigned manaAmt =
              obj.magnitude > 0
                  ? obj.magnitude
                  : (artSpec && artSpec->manaRestore > 0
                         ? unsigned(artSpec->manaRestore)
                         : 30u);
          if (mask & (ArtifactUsePickup | ArtifactUseCollect)) {
            if (a.ai.type == 0 && c.native.wizards) {
              grantOwnerMana(a.ai.owner, manaAmt, obj.spellGrant);
              obj.active = false;
              ++c.native.wizards->strategic.itemsCollected;
              count(5);
            } else if (addToInventory(a, 19u, manaAmt)) {
              grantOwnerMana(a.ai.owner, manaAmt, obj.spellGrant);
              obj.active = false;
              if (c.native.wizards)
                ++c.native.wizards->strategic.itemsCollected;
              count(5);
            }
          }
        } else if (obj.category == cs::NativeWorldObjectKind::talisman) {
          if (mask & (ArtifactUsePickup | ArtifactUseCollect)) {
            if (addToInventory(a, 20u, obj.spellGrant)) {
              grantOwnerMana(a.ai.owner, obj.magnitude, obj.spellGrant);
              obj.active = false;
              if (c.native.wizards)
                ++c.native.wizards->strategic.itemsCollected;
              count(5);
            }
          }
        } else if (obj.category == cs::NativeWorldObjectKind::chest) {
          if (mask & ArtifactUseOpenChest) {
            // Locked chest (health > 0 or empty-reward chest object 50): requires
            // Chest Key (52) or Hand of Glory (16) per Chaos.exe OpenChest 0x004681f0.
            const bool locked =
                obj.health > 0u || (obj.spellGrant == 0u && obj.magnitude == 0u);
            if (locked) {
              if (!consumeLockedChestKey(a))
                continue;
              obj.health = 0u;
            }
            if (obj.magnitude > 0u || obj.spellGrant > 0u) {
              grantOwnerMana(a.ai.owner, obj.magnitude, obj.spellGrant);
              if (obj.magnitude > 0u && a.ai.health < a.ai.maximumHealth)
                health(a, m::Entry::signedHealth, int(obj.magnitude), a.ai.owner,
                       int(a.ai.slot), false);
            } else {
              grantWeightedChestLoot(a);
            }
            unlinkActionObject(c, obj.position,
                               obj.objectType ? obj.objectType : 62u);
            obj.active = false;
            if (c.native.wizards)
              ++c.native.wizards->strategic.itemsCollected;
            count(5);
          }
        }
      }
    }
  }
}

void Combat::advancePreCreatureSystems() {
  ensureArtifactSlots();
  for (unsigned slot = 0; slot < aux->actorArtifacts.size(); ++slot) {
    auto &effects = aux->actorArtifacts[slot];
    if (!effects.empty())
      game::tickActiveArtifactEffects(effects, 1u);
    syncSlotArtifactsFromMaintenance(slot);
  }
}

void Combat::advanceCreatureDrowning() {
  if (p->waterLevel == 0u || p->pe32WaterDrowning.rateOfDrowning <= 0)
    return;
  const std::int32_t waterLevel = static_cast<std::int32_t>(p->waterLevel);
  const std::int32_t rate = p->pe32WaterDrowning.rateOfDrowning;
  const auto dims = c.world.dimensions;
  const bool hasCells =
      dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      c.native.cells.size() ==
          std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z);
  auto hasSurfaceSupport = [&](const auto &pos) -> bool {
    if (!hasCells || pos.x < 0 || pos.x >= dims.x || pos.y < 0 ||
        pos.y >= dims.y)
      return false;
    const int checkZ = pos.z - 1;
    if (checkZ < 0 || checkZ >= dims.z)
      return false;
    const auto &cell =
        c.native.cells[cellIndex(dims, {pos.x, pos.y, checkZ})];
    return cell.kind != 0u;
  };
  for (auto &a : c.world.creatures) {
    if (!a.ai.active || !a.ai.health || a.ai.flying)
      continue;
    const std::int32_t height =
        static_cast<std::int32_t>(std::max(1u, a.height));
    const std::int32_t swim = static_cast<std::int32_t>(a.movementKind);
    const std::int32_t delta = game::pe32ComputeDrowningHealthDelta(
        a.ai.position.z, height, waterLevel, swim,
        hasSurfaceSupport(a.ai.position), rate);
    if (delta < 0)
      health(a, m::Entry::signedHealth, delta, -1, -1, true);
  }
}

void Combat::advanceCreatureMrRecovery() {
  if (!c.native.wizards)
    return;
  const unsigned delay =
      unsigned(std::max<std::int32_t>(1, p->pe32StatusTick.mrRecoveryDelay));
  for (auto &a : c.world.creatures) {
    if (!a.ai.active || !a.ai.health || a.ai.type >= p->native.types.size())
      continue;
    // Exact Chaos.exe Creature::Update MR recovery (0x4f9e90..0x4f9ecb):
    // compares creature+0x84 against CreatureDef[species].MagicResist (+0x28; 50 for wizards).
    unsigned maxMr = p->native.types[a.ai.type].magicResist;
    if (!m::isWizardKind(a.ai.kind) && isCombatCreature(a.ai.type) &&
        isVeterancyBattle(p->bytes) && c.backend.size() > xpOffset(c, 0)) {
      const unsigned rank =
          pe32CreatureRank(c, *p, {a.ai.slot, c.generations.at(a.ai.slot)});
      if (rank > 0u) {
        maxMr = unsigned(std::max<std::int32_t>(
            0, game::pe32ApplyCreatureRankBooster(int(maxMr), rank, p->pe32ManaSystemRules)));
      }
    }
    auto &e = c.execution.at(a.ai.slot);
    auto &m = c.maintenance.at(a.ai.slot);
    if (e.power84 < maxMr && c.native.tick > m.powerDeadline) {
      ++e.power84;
      m.powerDeadline = c.native.tick + delay;
    }
  }
}

void Combat::advanceActiveArtifactTimers() {
  ensureArtifactSlots();
  const std::size_t countSlots =
      std::min(aux->actorArtifacts.size(), c.world.creatures.size());
  for (std::size_t slot = 0u; slot < countSlots; ++slot) {
    if (!aux->actorArtifacts[slot].empty()) {
      game::tickActiveArtifactEffects(aux->actorArtifacts[slot], 1u);
    }
    syncSlotArtifactsFromMaintenance(static_cast<unsigned>(slot));
  }
}

void Combat::advancePostCreatureSystems() {
  for (auto &mt : c.maintenance) {
    if (mt.status780 == 0u && mt.statusEffect == 50u)
      mt.statusEffect.reset();
  }
  advanceActiveArtifactTimers();
  advanceCreatureMrRecovery();
  advanceCreatureDrowning();
  advanceScythianBow();
  advanceCreatureProjectiles();
  advanceWorldObjects();
}

void Combat::advanceWorldSystems() {
  advancePreCreatureSystems();
  advancePostCreatureSystems();
}

} // namespace mnm::encounter::combat_detail
