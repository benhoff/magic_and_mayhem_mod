#include "combat_internal.hpp"
#include "encounter_projectiles.hpp"
#include "../../game/simulation/pe32_los_raycast.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_regional_graph.hpp"
#include "../command-session/native_route.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include <algorithm>

namespace mnm::encounter::combat_detail {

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

void Combat::applyTimedArtifactBuff(m::AutonomousCreature &a,
                                    const game::ArtifactRuleSpec &artSpec) {
  if (artSpec.durationTicks == 0u)
    return;
  auto &mt = c.maintenance.at(a.ai.slot);
  switch (artSpec.dispatchKind) {
  case game::Pe32ObjectDispatchKind::gauntletOfMight:
    // Exact PE32 +0x81d (do NOT overwrite +0x821 Hex Pendant!).
    mt.status81d = std::max(mt.status81d, artSpec.durationTicks);
    break;
  case game::Pe32ObjectDispatchKind::cloakOfInvisibility:
    a.specialVision = std::max(a.specialVision, artSpec.durationTicks);
    break;
  case game::Pe32ObjectDispatchKind::hexPendant:
    // Exact PE32 +0x821 magic immunity.
    mt.status821 = std::max(mt.status821, artSpec.durationTicks);
    break;
  case game::Pe32ObjectDispatchKind::amuletOfProtection:
    // Exact PE32 +0x8c5 damage invulnerability (does not set rangedDistance).
    mt.status8c5 = std::max(mt.status8c5, artSpec.durationTicks);
    break;
  case game::Pe32ObjectDispatchKind::salamanderSkin:
    // Exact PE32 +0x8c9 fire immunity (read by spell_catalog.cpp + typedDamage).
    a.protection8c9 = std::max(a.protection8c9, artSpec.durationTicks);
    break;
  case game::Pe32ObjectDispatchKind::sevenLeagueBoots:
    mt.status778 = std::max(mt.status778, artSpec.durationTicks);
    mt.status77c = 0u;
    break;
  case game::Pe32ObjectDispatchKind::glassesOfVision:
    // Do NOT touch mt.status819 (used for Levitate); expand live sight radius cleanly
    // and persist savedBaseRange in c.native.wizards->glassesSavedRange.
    if (c.native.ownerVisibility && a.ai.slot < c.native.ownerVisibility->definitions.size() &&
        artSpec.viewRangeBonus > 0) {
      auto &def = c.native.ownerVisibility->definitions[a.ai.slot];
      int baseRange = def.range;
      if (c.native.wizards) {
        auto &gs = c.native.wizards->glassesSavedRange;
        auto it = gs.find(a.ai.slot);
        if (it != gs.end())
          baseRange = it->second;
        else
          gs.emplace(a.ai.slot, baseRange);
      } else {
        if (aux->glassesSavedSightRange.find(a.ai.slot) == aux->glassesSavedSightRange.end())
          aux->glassesSavedSightRange[a.ai.slot] = baseRange;
        baseRange = aux->glassesSavedSightRange[a.ai.slot];
      }
      aux->glassesSavedSightRange[a.ai.slot] = baseRange;
      def.range = std::min(128, baseRange + artSpec.viewRangeBonus);
    }
    break;
  default:
    break;
  }
  c.execution.at(a.ai.slot).dirtyValue = 1;
}

Combat::ArtifactUseOutcome Combat::executeThorsHammerArtifact(
    m::AutonomousCreature &a, const game::ArtifactRuleSpec &artSpec,
    const game::ArtifactActivationResult &act, bool fromInventory) {
  // Exact Chaos.exe 0x00466f40 (Artifact::UseThorsHammer):
  // 1. Scan living hostiles within Data2 (20) tiles (0x004e1380) passing
  //    Creature::HasClearShotAtCreature (0x00515620: visibility + clear 3D LOS
  //    at rangeTiles << 5), picking strictly nearest (init bestDist=2000).
  // 2. Allocate free effect slot (0x00467063) and spawn EffectType 0x39 (57) thrown
  //    hammer projectile with OBJECT[10].Data3 (10) and speed 0x14 (20).
  const auto dims = c.world.dimensions;
  const int rangeTiles = act.areaRadius > 0 ? act.areaRadius : 20;
  const std::int32_t maxSubRange = static_cast<std::int32_t>(rangeTiles) << 5;
  const game::Pe32IntVec3 startSub{a.finePosition.x + a.aimXY, a.finePosition.y + a.aimXY,
                                   a.finePosition.z + a.aimZ};
  auto hasClearLosTo = [&](const m::AutonomousCreature &other) -> bool {
    if (c.native.cells.empty() || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
      return true;
    const game::Pe32IntVec3 endSub{other.finePosition.x + other.aimXY,
                                   other.finePosition.y + other.aimXY,
                                   other.finePosition.z + other.aimZ};
    const auto terrainCount = p->native.terrain.size();
    auto probeVoxelBlocked = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                                 std::int32_t vx, std::int32_t vy, std::int32_t vz) -> bool {
      if (tz < 0 || tz >= dims.z)
        return true;
      std::int32_t wx = tx % dims.x;
      if (wx < 0)
        wx += dims.x;
      std::int32_t wy = ty % dims.y;
      if (wy < 0)
        wy += dims.y;
      const std::size_t idx =
          (std::size_t(tz) * std::size_t(dims.y) + std::size_t(wy)) * std::size_t(dims.x) +
          std::size_t(wx);
      if (idx >= c.native.cells.size())
        return true;
      const auto &cell = c.native.cells[idx];
      if ((cell.flags & 0x4000u) != 0u)
        return true;
      if (cell.kind == 0u || (cell.flags & 0x80u) != 0u || cell.kind >= terrainCount)
        return false;
      const auto *mask = reinterpret_cast<const game::Pe32VoxelMask32 *>(
          p->native.terrain[cell.kind].unknown_00.data());
      return game::pe32IsTerrainVoxelSolid(*mask, vx, vy, vz);
    };
    auto probeMist = [&](std::int32_t, std::int32_t, std::int32_t) -> bool { return false; };
    return game::pe32TraceLineOfSightQuarterSub(startSub, endSub, maxSubRange, dims.x, dims.y,
                                                probeVoxelBlocked, probeMist, a.ai.type == 22u);
  };

  m::AutonomousCreature *nearest = nullptr;
  int bestDist = 2000;
  for (auto &other : c.world.creatures) {
    if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
      continue;
    if (c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(other.ai.owner)) != 0)
      continue;
    if (a.ai.owner < 0 || a.ai.owner >= 8 || !other.ai.visible.at(unsigned(a.ai.owner)))
      continue;
    const auto rCheck = game::pe32CheckTileRange3D(
        {a.ai.position.x, a.ai.position.y, a.ai.position.z},
        {other.ai.position.x, other.ai.position.y, other.ai.position.z}, rangeTiles, dims.x,
        dims.y);
    if (!rCheck.withinRange || !hasClearLosTo(other))
      continue;
    if (rCheck.distTiles < bestDist) {
      bestDist = rCheck.distTiles;
      nearest = &other;
    }
  }
  if (!nearest) {
    if (fromInventory)
      count(5);
    return ArtifactUseOutcome::notTriggered;
  }

  if (c.native.wizards) {
    auto &ws = *c.native.wizards;
    const std::size_t cap = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
    std::size_t chosen = ws.effects.size();
    for (std::size_t slot = 0u; slot < ws.effects.size(); ++slot) {
      if (!ws.effects[slot].active) {
        chosen = slot;
        break;
      }
    }
    if (chosen == ws.effects.size() && ws.effects.size() < cap)
      ws.effects.emplace_back();
    if (chosen >= ws.effects.size()) {
      if (fromInventory)
        count(5);
      return ArtifactUseOutcome::notTriggered;
    }
    auto &ef = ws.effects[chosen];
    const unsigned prevGen = ef.generation;
    ef = {};
    ef.generation = prevGen + 1u;
    if (ef.generation == 0u)
      ef.generation = 1u;
    ef.active = true;
    ef.spell = 71u; // Extended areaProjectile driver (ex.hopsRemaining == 0x39u routes to ET 57)
    ef.movement.candidate = reconstruction::NoCreature;
    std::array<std::uint32_t, 63> input{};
    const int maxFineZ = std::max(1, dims.z * 16 - 1);
    auto wrapFine = [](int v, int span) -> unsigned {
      if (span <= 0)
        return 0u;
      int m = v % span;
      return static_cast<unsigned>(m < 0 ? m + span : m);
    };
    input[0] = wrapFine(startSub.x, std::max(1, dims.x * 32));
    input[1] = wrapFine(startSub.y, std::max(1, dims.y * 32));
    input[2] = static_cast<std::uint32_t>(std::clamp(startSub.z, 0, maxFineZ));
    input[3] = wrapFine(nearest->finePosition.x + nearest->aimXY, std::max(1, dims.x * 32));
    input[4] = wrapFine(nearest->finePosition.y + nearest->aimXY, std::max(1, dims.y * 32));
    input[5] = static_cast<std::uint32_t>(
        std::clamp(nearest->finePosition.z + nearest->aimZ, 0, maxFineZ));
    input[6] = a.ai.slot;
    input[7] = nearest->ai.slot;
    input[8] = 73u;   // Type-3 linear projectile collision kind
    input[9] = 0x14u; // Speed = 20 (0x00467193)
    initializeType3Projectile(c, input, ef.placement, ef.movement.movement);
    // Exact Chaos.exe 0x00467063 / 0x00488af2: EffectType 0x39 (57) thrown hammer
    // uses (OBJECT[10].Data1 + 1) << 5 range check in StepLinearProjectile.
    ef.placement.type = 0x39u;
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
    ex.source = a.ai.slot;
    ex.target = nearest->ai.slot;
    ex.owner = static_cast<unsigned>(a.ai.owner);
    ex.origin = a.ai.position;
    ex.aim = nearest->ai.position;
    ex.radius = 20u; // Exact Chaos.exe 0x00467164: 0x14 speed/param
    ex.damage = act.areaDamage > 0 ? act.areaDamage : 29;
    // Exact 0x00467164..0x00467183: OBJECT[10].Data3 (10 = Thor's Hammer drop ID).
    ex.strength = artSpec.effectParam > 0 ? artSpec.effectParam : 10;
    ex.hopsRemaining = 0x39u; // Tag: ET 57 (0x39) thrown artifact projectile
    ex.remainingTicks = 48u;
    ex.pulseInterval = 1u;
    ef.extended = std::move(ex);
    return ArtifactUseOutcome::triggered;
  }

  typedDamage(*nearest, act.areaDamage > 0 ? act.areaDamage : 29, DamageKind::magic, a.ai.owner,
              int(a.ai.slot), true);
  return ArtifactUseOutcome::triggered;
}

Combat::ArtifactUseOutcome Combat::executeTalismanOfSpiteArtifact(
    m::AutonomousCreature &a, const game::ArtifactActivationResult &act) {
  // Chaos.exe 0x00467610: cast SPELL_71 Fireball at up to 8 hostiles within Data1 (8) tiles.
  const unsigned maxTargets = act.maxProjectileTargets > 0u ? act.maxProjectileTargets : 8u;
  const int fbDmg = (c.native.wizards && c.native.wizards->spellMeta.size() > 71u &&
                     c.native.wizards->spellMeta[71].damage > 0)
                        ? c.native.wizards->spellMeta[71].damage
                        : 20;
  unsigned hits = 0;
  for (auto &other : c.world.creatures) {
    if (hits >= maxTargets)
      break;
    if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
      continue;
    if (c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(other.ai.owner)) != 0)
      continue;
    if (m::creatureDistance(a.ai.position, other.ai.position, c.world.dimensions) <=
        act.areaRadius) {
      spawnTalismanFireballVisual(a, other);
      typedDamage(other, fbDmg, DamageKind::fire, a.ai.owner, int(a.ai.slot), true);
      ++hits;
    }
  }
  return hits > 0u ? ArtifactUseOutcome::triggered : ArtifactUseOutcome::notTriggered;
}

Combat::ArtifactUseOutcome Combat::executeSyrinxPipesArtifact(
    m::AutonomousCreature &a, const game::ArtifactActivationResult &act) {
  // Exact Chaos.exe 0x004677f0 (Artifact::UseSyrinxPipes):
  // 1. Validate caster army (0x0046783d) and living owner wizard (0x00467863 -> 0x466870).
  // 2. Scan living hostile non-wizard creatures ({0, 24..26} excluded) within Data1 (5) tiles.
  // 3. Roll hyperbolic charm chance against dynamic runtime caster->+0x84 (e.power84).
  // 4. Enforce wizard creature cap (0x004679c9: army->maxCreatures > wizard->activeCreatures)
  //    before transferring ownership.
  if (a.ai.owner < 0 || a.ai.owner >= 8)
    return ArtifactUseOutcome::notTriggered;
  const auto wizSlot = findOwnerWizardSlot(a.ai.owner);
  if (!wizSlot)
    return ArtifactUseOutcome::notTriggered;
  unsigned maxCreatures = 8u;
  if (c.native.wizards) {
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor == *wizSlot) {
        maxCreatures = ctrl.spellbook.controlLimit;
        break;
      }
    }
  }
  unsigned activeCreatures = 0u;
  for (const auto &unit : c.world.creatures) {
    if (unit.ai.active && unit.ai.health > 0u && unit.ai.owner == a.ai.owner &&
        !m::isWizardKind(unit.ai.kind) && unit.ai.type != 0u && unit.ai.type != 24u &&
        unit.ai.type != 25u && unit.ai.type != 26u) {
      ++activeCreatures;
    }
  }
  const int strength = act.charmStrength > 0 ? act.charmStrength : 80;
  const int casterStat84 = a.ai.slot < c.execution.size()
                               ? int(c.execution[a.ai.slot].power84)
                               : int(p->native.types.at(a.ai.type).magicResist);
  const int threshold = game::pe32SyrinxPipesCharmChancePct(strength, casterStat84);
  for (auto &other : c.world.creatures) {
    if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
      continue;
    if (m::isWizardKind(other.ai.kind) || other.ai.type == 0u || other.ai.type == 24u ||
        other.ai.type == 25u || other.ai.type == 26u)
      continue;
    if (other.ai.owner < 0 || other.ai.owner >= 8 ||
        c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(other.ai.owner)) != 0)
      continue;
    if (m::creatureDistance(a.ai.position, other.ai.position, c.world.dimensions) > act.areaRadius)
      continue;
    const unsigned roll = c.native.wizards
                              ? ((m::nextRandom(c.native.wizards->random) & 0x7fffffffu) % 100u)
                              : ((c.native.tick * 37u + other.ai.slot * 17u) % 100u);
    if (int(roll) > threshold)
      continue;
    // Exact 0x004679c9: refuse charm when activeCreatures >= maxCreatures.
    if (activeCreatures >= maxCreatures)
      continue;
    other.ai.owner = a.ai.owner;
    ++activeCreatures;
    if (other.ai.slot < c.execution.size())
      c.execution[other.ai.slot].dirtyValue = 1u;
    if (commands)
      commands->reset(other);
    for (auto &peer : c.world.creatures) {
      if (peer.ai.active && peer.ai.target == int(other.ai.slot) && peer.ai.owner >= 0 &&
          peer.ai.owner < 8 &&
          c.world.relation.at(unsigned(peer.ai.owner)).at(unsigned(other.ai.owner)) != 0) {
        if (commands)
          commands->reset(peer);
      }
    }
    if (c.native.ownerVisibility) {
      const auto &sharing = c.native.ownerVisibility->sharing;
      const unsigned newOwner = unsigned(other.ai.owner);
      for (unsigned obs = 0; obs < 8; ++obs) {
        other.ai.visible[obs] =
            (obs == newOwner || (c.world.relation[newOwner][obs] && sharing[newOwner][obs])) ? 30
                                                                                             : 0;
      }
    }
    // Exact Chaos.exe 0x00467a2f..0x00467b26 (G08): if charmed creature is visible
    // to local player [0x644520], emit (width * (height + 1) + 1) * 6 charm particles
    // (type 0x19 = 25); skip when not visible to local player.
    const int localOwner = p->native.maintenance.localOwner;
    const bool visibleToLocal =
        (localOwner >= 0 && localOwner < 8 && other.ai.visible[unsigned(localOwner)] != 0u);
    const std::uint32_t charmParticles =
        game::pe32SyrinxCharmParticleCount(visibleToLocal, other.width, other.height);
    if (charmParticles > 0u) {
      recordSimulationCue(c, {0u, c.native.tick, SimulationCueKind::effectCue,
                              game::kPe32SyrinxCharmParticleType, other.ai.slot, charmParticles,
                              other.ai.position});
    }
    cs::updateNativeWorldPlannerSources(c);
    if (c.native.wizards)
      ++c.native.wizards->subversions;
  }
  return ArtifactUseOutcome::triggered;
}

Combat::ArtifactUseOutcome Combat::executeShiftingSandsArtifact(
    m::AutonomousCreature &a, const game::ArtifactActivationResult &act) {
  // Chaos.exe 0x00466d70: random teleport within +/-Data1 (20) tiles clamped to map.
  if (!commands)
    return ArtifactUseOutcome::notTriggered;
  const int radius = act.areaRadius > 0 ? act.areaRadius : 20;
  const auto dims = c.world.dimensions;
  const int minX = std::max(1, a.ai.position.x - radius);
  const int maxX = std::min(std::max(1, dims.x - 2), a.ai.position.x + radius);
  const int minY = std::max(1, a.ai.position.y - radius);
  const int maxY = std::min(std::max(1, dims.y - 2), a.ai.position.y + radius);
  const unsigned spanX = unsigned(std::max(1, maxX - minX + 1));
  const unsigned spanY = unsigned(std::max(1, maxY - minY + 1));
  const unsigned rx = c.native.wizards ? m::nextRandom(c.native.wizards->random)
                                       : (c.native.tick * 1103515245u + 12345u);
  const unsigned ry = c.native.wizards ? m::nextRandom(c.native.wizards->random)
                                       : (rx * 1103515245u + 12345u);
  m::Cell dest{minX + int(rx % spanX), minY + int(ry % spanY), a.ai.position.z};
  if (performTeleport(c, *p, *commands, a.ai.slot, dest))
    return ArtifactUseOutcome::triggered;
  return ArtifactUseOutcome::notTriggered;
}

Combat::ArtifactUseOutcome Combat::executeKeyUnlockArtifact(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x00468b10 (Hand of Glory 16 / Door Key 51 / Chest Key 52, GAP-1K-14):
  // Unlock the nearest adjacent locked chest within Chebyshev distance 1,
  // granting its loot and unlinking its map object; else play error buzzer 0x3f3.
  for (auto &obj : c.native.worldObjects) {
    if (!obj.active)
      continue;
    const game::ArtifactRuleSpec *objSpec =
        obj.objectType <= 122u ? p->artifactCatalog.find(obj.objectType) : nullptr;
    const bool isChestObj =
        obj.category == cs::NativeWorldObjectKind::chest ||
        (objSpec && objSpec->dispatchKind == game::Pe32ObjectDispatchKind::chest);
    if (!isChestObj)
      continue;
    const bool locked = obj.health > 0u || (obj.spellGrant == 0u && obj.magnitude == 0u);
    if (!locked)
      continue;
    const int dxy = std::max(std::abs(a.ai.position.x - obj.position.x),
                             std::abs(a.ai.position.y - obj.position.y));
    const int dz = std::abs(a.ai.position.z - obj.position.z);
    if (dxy > 1 || dz > 1)
      continue;
    obj.health = 0u;
    if (obj.magnitude > 0u || obj.spellGrant > 0u) {
      grantOwnerMana(a.ai.owner, obj.magnitude, obj.spellGrant);
      if (obj.magnitude > 0u && a.ai.health < a.ai.maximumHealth)
        health(a, m::Entry::signedHealth, int(obj.magnitude), a.ai.owner, int(a.ai.slot), false);
    } else {
      grantWeightedChestLoot(a);
    }
    unlinkActionObject(c, obj.position, obj.objectType ? obj.objectType : 62u);
    obj.active = false;
    if (c.native.wizards)
      ++c.native.wizards->strategic.itemsCollected;
    return ArtifactUseOutcome::triggered;
  }
  return ArtifactUseOutcome::errorBuzzer;
}

Combat::ArtifactUseOutcome Combat::executeArtifactEffect(m::AutonomousCreature &a,
                                                         const game::ArtifactRuleSpec &artSpec,
                                                         unsigned objMagnitude,
                                                         unsigned objSpellGrant,
                                                         bool fromInventory) {
  ensureArtifactSlots();
  syncSlotArtifactsFromMaintenance(a.ai.slot);
  const auto act = game::activateArtifact(artSpec, a.ai.type == 0, aux->actorArtifacts[a.ai.slot]);
  if (act.playedErrorBuzzer) {
    count(5);
    return ArtifactUseOutcome::errorBuzzer;
  }
  if (!act.applied)
    return ArtifactUseOutcome::notTriggered;
  if (act.timedEffect && c.native.wizards) {
    auto &persisted = c.native.wizards->activeArtifacts[a.ai.slot];
    bool updated = false;
    for (auto &entry : persisted) {
      if (entry.first == act.timedEffect->objectId) {
        entry.second = std::max(entry.second, act.timedEffect->remainingTicks);
        updated = true;
        break;
      }
    }
    if (!updated)
      persisted.emplace_back(act.timedEffect->objectId, act.timedEffect->remainingTicks);
  }
  switch (artSpec.dispatchKind) {
  case game::Pe32ObjectDispatchKind::food: {
    const unsigned healAmt =
        objMagnitude > 0u ? objMagnitude
                          : (artSpec.healthRestore > 0 ? unsigned(artSpec.healthRestore) : 40u);
    health(a, m::Entry::signedHealth, int(healAmt), a.ai.owner, int(a.ai.slot), false);
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::manaSprite: {
    const unsigned manaAmt =
        objMagnitude > 0u ? objMagnitude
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
    applyTimedArtifactBuff(a, artSpec);
    return ArtifactUseOutcome::triggered;
  case game::Pe32ObjectDispatchKind::thorsHammer:
    return executeThorsHammerArtifact(a, artSpec, act, fromInventory);
  case game::Pe32ObjectDispatchKind::campaniformBell: {
    // Chaos.exe 0x004671c0: stun living creatures within Data1 (20) tiles for Data2 (200) ticks.
    const unsigned stunTicks = act.stunDurationTicks > 0u ? act.stunDurationTicks : 200u;
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (m::isWizardKind(other.ai.kind))
        continue;
      if (m::creatureDistance(a.ai.position, other.ai.position, c.world.dimensions) <=
          act.areaRadius) {
        stun(other, stunTicks, 0);
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::holyWater: {
    // Exact Chaos.exe 0x00468ea2..0x00468ec5 (1-2KB #66 G06): allocate EffectType 0x0b
    // (param 0x26) at caster tile alongside radius-6 living undead hostile damage.
    if (c.native.wizards) {
      for (auto &ef : c.native.wizards->effects) {
        if (ef.active)
          continue;
        const unsigned prevGen = ef.generation;
        ef = {};
        ef.generation = prevGen + 1u;
        if (ef.generation == 0u)
          ef.generation = 1u;
        ef.active = true;
        ef.spell = 18u;
        ef.placement.active = true;
        ef.placement.initialized = true;
        ef.placement.type = 0x0bu;
        ef.placement.position = {unsigned(a.ai.position.x), unsigned(a.ai.position.y),
                                 unsigned(a.ai.position.z)};
        ef.placement.units = {unsigned(a.ai.position.x * 32 + 16),
                              unsigned(a.ai.position.y * 32 + 16),
                              unsigned(a.ai.position.z * 16)};
        ef.placement.parameters[0] = 0x26u;
        cs::NativeExtendedEffect burst;
        burst.kind = cs::NativeExtendedEffectKind::terrainEdit;
        burst.owner = unsigned(std::max(0, a.ai.owner));
        burst.source = a.ai.slot;
        burst.origin = a.ai.position;
        burst.aim = a.ai.position;
        burst.resolved = true;
        burst.remainingTicks = 6u;
        ef.extended = std::move(burst);
        break;
      }
    }
    const int radius = act.areaRadius > 0 ? act.areaRadius : 6;
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(other.ai.owner)) != 0)
        continue;
      if (!p->native.types.at(other.ai.type).isUndead)
        continue;
      if (m::creatureDistance(a.ai.position, other.ai.position, c.world.dimensions) <= radius) {
        typedDamage(other, act.areaDamage > 0 ? act.areaDamage : 100, DamageKind::magic,
                    a.ai.owner, int(a.ai.slot), true);
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::talismanOfSpite:
    return executeTalismanOfSpiteArtifact(a, act);
  case game::Pe32ObjectDispatchKind::syrinxPipes:
    return executeSyrinxPipesArtifact(a, act);
  case game::Pe32ObjectDispatchKind::dragonsTeeth:
  case game::Pe32ObjectDispatchKind::summoningStatue: {
    // Chaos.exe 0x004672c0 (Skeleton 11) & 0x00467b60 (28..49 -> 1..22, 58 -> 23).
    if (commands && act.summonSpeciesId &&
        performArtifactSummon(c, *p, *commands, a.ai.slot, *act.summonSpeciesId, a.ai.position)) {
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
          typedDamage(other, act.areaDamage, DamageKind::magic, a.ai.owner, int(a.ai.slot), true);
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
  case game::Pe32ObjectDispatchKind::shiftingSands:
    return executeShiftingSandsArtifact(a, act);
  case game::Pe32ObjectDispatchKind::tangleSeed: {
    // Chaos.exe 0x00467ce0: place Tangle Vine trap 1 tile behind caster.
    if (spawnTangleSeedTrap(c, *p, a.ai.slot, act.trapDurationTicks))
      return ArtifactUseOutcome::triggered;
    return ArtifactUseOutcome::notTriggered;
  }
  case game::Pe32ObjectDispatchKind::scroll: {
    const unsigned scrollId =
        artSpec.objectId >= 53u && artSpec.objectId <= 56u ? (artSpec.objectId - 52u) : 1u;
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
    return executeKeyUnlockArtifact(a);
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

  auto hasFreeEffectSlot = [&]() -> bool {
    if (!c.native.wizards)
      return true;
    for (const auto &ef : c.native.wizards->effects) {
      if (!ef.active)
        return true;
    }
    return false;
  };
  auto emitErrorBuzzer = [&]() {
    SimulationAudioCue cue;
    cue.tick = c.native.tick;
    cue.kind = SimulationCueKind::artifactAudio;
    cue.spellOrCueId = 1011u; // Chaos.exe 0x3f3 error buzzer
    cue.actorSlot = a.ai.slot;
    cue.auxArg = 0u;
    cue.position = a.ai.position;
    recordSimulationCue(c, cue);
  };

  // Chaos.exe UseItem 0x00468b3c / 0x00468b56 (GAP-1K-14): using food from inventory
  // requires a free effect slot (0x26); if full, play error buzzer 0x3f3 without
  // spending the inventory charge.
  if (artSpec->dispatchKind == game::Pe32ObjectDispatchKind::food) {
    if (!hasFreeEffectSlot()) {
      emitErrorBuzzer();
      return false;
    }
    const unsigned foodId = (slot.kind <= 6u && slot.kind != 5u) ? slot.kind : 0u;
    const unsigned healAmt =
        slot.magnitude > 0u
            ? slot.magnitude
            : (artSpec->healthRestore > 0 ? unsigned(artSpec->healthRestore) : 60u);
    spawnArtifactPickupEffect(ArtifactPickupKind::eatFood, foodId, healAmt, 0u,
                              1u, a.ai.slot, a.ai.slot, a.ai.owner);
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

  // Exact Chaos.exe 0x00468ea2 (GAP-1K-14): Holy Water (18) requires a free
  // effect slot (0x0b); if full, play error buzzer 0x3f3 without spending charge.
  if (artSpec->dispatchKind == game::Pe32ObjectDispatchKind::holyWater &&
      !hasFreeEffectSlot()) {
    emitErrorBuzzer();
    return false;
  }

  const auto outcome = executeArtifactEffect(
      a, *artSpec, slot.magnitude, /*objSpellGrant=*/0u, /*fromInventory=*/true);
  if (outcome != ArtifactUseOutcome::triggered) {
    if (outcome == ArtifactUseOutcome::errorBuzzer ||
        artSpec->dispatchKind == game::Pe32ObjectDispatchKind::thorsHammer ||
        artSpec->dispatchKind == game::Pe32ObjectDispatchKind::talismanOfSpite ||
        artSpec->dispatchKind == game::Pe32ObjectDispatchKind::dragonsTeeth ||
        artSpec->dispatchKind == game::Pe32ObjectDispatchKind::summoningStatue) {
      emitErrorBuzzer();
    }
    return false;
  }
  const unsigned usedObjectId = artSpec->objectId;
  --slot.count;
  if (slot.count == 0u) {
    slot.available = 0u;
    slot.kind = 0u;
    slot.magnitude = 0u;
    if (a.inventoryCount > 0u)
      --a.inventoryCount;
  }
  SimulationAudioCue cue;
  cue.tick = c.native.tick;
  cue.kind = SimulationCueKind::artifactAudio;
  cue.spellOrCueId = usedObjectId;
  cue.actorSlot = a.ai.slot;
  cue.auxArg = 1u; // Play object activation sound via SoundCatalog::objectSoundId
  cue.position = a.ai.position;
  recordSimulationCue(c, cue);
  count(5);
  return true;
}

} // namespace mnm::encounter::combat_detail
