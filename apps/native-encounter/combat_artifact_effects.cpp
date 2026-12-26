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
    // Exact Chaos.exe 0x00468e1b: PlaySound3D(0x2eb = 747) on Gauntlet of Might activation.
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::artifactAudio, 747u,
            a.ai.slot, 0u, a.ai.position});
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
    // Exact Chaos.exe 0x0046701b -> 0x00515620 -> 0x005158e2 -> 0x004e1740:
    // muzzle-offset 3D direct-ray shot checking both terrain voxels and creature hitboxes.
    return pe32HasClearDirectRayShot(c, *p, a, other, unsigned(maxSubRange));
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
    if (ws.economy.originalRules && pe32DynamicEffectPoolUsed(ws, c.native.tick) >= 1875u) {
      if (fromInventory)
        count(5);
      return ArtifactUseOutcome::notTriggered;
    }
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
    // Exact Chaos.exe 0x004962de (ET 0x39 Effect::Init): start looping 3D sound
    // 0x2c6 (710) once on spawn; subsequent flight ticks call FollowSound3D.
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::artifactAudio, 710u,
            a.ai.slot, 0u, a.ai.position});
    return ArtifactUseOutcome::triggered;
  }

  typedDamage(*nearest, act.areaDamage > 0 ? act.areaDamage : 29, DamageKind::magic, a.ai.owner,
              int(a.ai.slot), true);
  return ArtifactUseOutcome::triggered;
}

Combat::ArtifactUseOutcome Combat::executeTalismanOfSpiteArtifact(
    m::AutonomousCreature &a, const game::ArtifactActivationResult &act) {
  // Exact Chaos.exe 0x00467610 (Artifact::UseTalismanOfSpite):
  // Scan living hostiles within Data1 (8) tiles (0x004e1380) passing visibility +
  // clear 3D LOS at (Data1 << 5) subcells (0x00515620), buffering up to 8 targets
  // and launching a real SPELL_71 Fireball (ET 2) projectile at each via 0x0057b710.
  const unsigned maxTargets = act.maxProjectileTargets > 0u ? act.maxProjectileTargets : 8u;
  const int rangeTiles = act.areaRadius > 0 ? act.areaRadius : 8;
  const auto dims = c.world.dimensions;
  const std::int32_t maxSubRange = static_cast<std::int32_t>(rangeTiles) << 5;
  auto hasClearLosTo = [&](const m::AutonomousCreature &other) -> bool {
    if (c.native.cells.empty() || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
      return true;
    // Exact Chaos.exe 0x00467713 -> 0x00515620 -> 0x005158e2 -> 0x004e1740:
    // muzzle-offset 3D direct-ray shot checking both terrain voxels and creature hitboxes.
    return pe32HasClearDirectRayShot(c, *p, a, other, unsigned(maxSubRange));
  };

  std::vector<unsigned> targets;
  targets.reserve(maxTargets);
  for (const auto &other : c.world.creatures) {
    if (targets.size() >= maxTargets)
      break;
    if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
      continue;
    if (a.ai.owner < 0 || a.ai.owner >= 8 || other.ai.owner < 0 || other.ai.owner >= 8)
      continue;
    if (c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(other.ai.owner)) != 0)
      continue;
    if (!other.ai.visible.at(unsigned(a.ai.owner)))
      continue;
    const auto rCheck = game::pe32CheckTileRange3D(
        {a.ai.position.x, a.ai.position.y, a.ai.position.z},
        {other.ai.position.x, other.ai.position.y, other.ai.position.z}, rangeTiles, dims.x,
        dims.y);
    if (!rCheck.withinRange || !hasClearLosTo(other))
      continue;
    targets.push_back(other.ai.slot);
  }
  if (targets.empty())
    return ArtifactUseOutcome::notTriggered;
  if (c.native.wizards && c.native.wizards->economy.originalRules) {
    for (unsigned tSlot : targets)
      (void)spawnTalismanFireballProjectile(c, *p, a.ai.slot, tSlot);
    return ArtifactUseOutcome::triggered;
  }
  const int fbDmg = (c.native.wizards && c.native.wizards->spellMeta.size() > 71u &&
                     c.native.wizards->spellMeta[71].damage > 0)
                        ? c.native.wizards->spellMeta[71].damage
                        : 20;
  for (unsigned tSlot : targets) {
    auto &other = c.world.creatures.at(tSlot);
    spawnTalismanFireballVisual(a, other);
    typedDamage(other, fbDmg, DamageKind::fire, a.ai.owner, int(a.ai.slot), true);
  }
  return ArtifactUseOutcome::triggered;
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
  // Exact Chaos.exe 0x0046788a: PlaySound3D(0x2e8 = 744) on Syrinx Pipes activation.
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::artifactAudio, 744u,
          a.ai.slot, 0u, a.ai.position});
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
  const auto dims = c.world.dimensions;
  const int rangeTiles = act.areaRadius > 0 ? act.areaRadius : 5;
  const bool origRules = c.native.wizards && c.native.wizards->economy.originalRules;
  for (auto &other : c.world.creatures) {
    if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
      continue;
    if (m::isWizardKind(other.ai.kind) || other.ai.type == 0u || other.ai.type == 24u ||
        other.ai.type == 25u || other.ai.type == 26u)
      continue;
    if (other.ai.owner < 0 || other.ai.owner >= 8 ||
        c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(other.ai.owner)) != 0)
      continue;
    const bool inRange =
        origRules
            ? game::pe32CheckTileRange3D(
                  {a.ai.position.x, a.ai.position.y, a.ai.position.z},
                  {other.ai.position.x, other.ai.position.y, other.ai.position.z},
                  rangeTiles, dims.x, dims.y)
                  .withinRange
            : (m::creatureDistance(a.ai.position, other.ai.position, dims) <= rangeTiles);
    if (!inRange)
      continue;
    // Exact Chaos.exe 0x00467966..0x004679b7: draw from main R250 (0x006e1ac8) and
    // compare against caster (%edi+0x84) magicResist.
    const unsigned roll =
        origRules
            ? ((m::nextRandom(c.native.random) & 0x7fffffffu) % 100u)
            : (c.native.wizards
                   ? ((m::nextRandom(c.native.wizards->random) & 0x7fffffffu) % 100u)
                   : ((c.native.tick * 37u + other.ai.slot * 17u) % 100u));
    if (int(roll) > threshold)
      continue;
    // Exact 0x004679c9: refuse charm when activeCreatures >= maxCreatures.
    if (activeCreatures >= maxCreatures)
      continue;
    other.ai.owner = a.ai.owner;
    ++activeCreatures;
    if (other.ai.slot < c.execution.size())
      c.execution[other.ai.slot].dirtyValue = 1u;
    // Exact Chaos.exe 0x004679ec -> 0x005074f0: preserve stunned behavior (8) on charm.
    if (commands && other.ai.behavior != 8u)
      commands->reset(other);
    for (auto &peer : c.world.creatures) {
      // Exact Chaos.exe 0x0051ec80 -> repairCreatureOwnerTargets: only reset peers
      // actively engaged with the charmed creature (behavior in {3, 9, 10, 11}),
      // never already-idle peers with a stale ai.target.
      const unsigned pb = peer.ai.behavior;
      if (peer.ai.active && peer.ai.target == int(other.ai.slot) &&
          (pb == 3u || pb == 9u || pb == 10u || pb == 11u) &&
          peer.ai.owner >= 0 && peer.ai.owner < 8 &&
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
    // (type 0x19 = 25); skip when not visible to local player. Emit as visibilityNotice
    // (particle VFX cue), NOT effectCue (3D audio), so Sounds.ini ID 25 is never played.
    const int localOwner =
        (c.world.localOwner >= 0 && c.world.localOwner < 8)
            ? c.world.localOwner
            : p->native.maintenance.localOwner;
    const bool visibleToLocal =
        (localOwner >= 0 && localOwner < 8 && other.ai.visible[unsigned(localOwner)] != 0u);
    const std::uint32_t charmParticles =
        game::pe32SyrinxCharmParticleCount(visibleToLocal, other.width, other.height);
    if (charmParticles > 0u) {
      recordSimulationCue(c, {0u, c.native.tick, SimulationCueKind::visibilityNotice,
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
  // Exact Chaos.exe 0x00466d70: draw 3 main-PRNG (0x006e1ac8) coordinates:
  //   X in [max(0, cx - r), min(dims.x, cx + r)),
  //   Y in [max(0, cy - r), min(dims.y, cy + r)),
  //   Z in [0, dims.z),
  // resolve stand via 0x004f5230, then schedule 9-tick fade teleport (0x0051e850).
  if (!commands)
    return ArtifactUseOutcome::notTriggered;
  const int radius = act.areaRadius > 0 ? act.areaRadius : 20;
  const auto dims = c.world.dimensions;
  if (c.native.wizards && c.native.wizards->economy.originalRules) {
    const int minX = std::max(0, a.ai.position.x - radius);
    const int maxX = std::min(dims.x, a.ai.position.x + radius);
    const int tx = (minX == maxX)
                       ? minX
                       : (minX + int((m::nextRandom(c.native.random) & 0x7fffffffu) %
                                     unsigned(maxX - minX)));
    const int minY = std::max(0, a.ai.position.y - radius);
    const int maxY = std::min(dims.y, a.ai.position.y + radius);
    const int ty = (minY == maxY)
                       ? minY
                       : (minY + int((m::nextRandom(c.native.random) & 0x7fffffffu) %
                                     unsigned(maxY - minY)));
    const int tz = (dims.z <= 0)
                       ? 0
                       : int((m::nextRandom(c.native.random) & 0x7fffffffu) % unsigned(dims.z));
    auto resolved = resolvePe32NearestStand(c, *p, a.ai.slot, m::Cell{tx, ty, tz}, false);
    if (!resolved)
      return ArtifactUseOutcome::notTriggered;
    // Phase-1 activation runs before tick t's advanceExtendedWizardEffects decrement,
    // so 10u yields exact 9-tick fade landing on tick (t + 9) matching Chaos.exe 0x0051e850.
    scheduleDelayedTeleport(c, a.ai.slot, *resolved, 10u, false);
    // Exact Chaos.exe 0x0049505b: PlaySound3D(0x2db = 731) on Shifting Sands activation.
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::artifactAudio, 731u,
            a.ai.slot, 0u, a.ai.position});
    return ArtifactUseOutcome::triggered;
  }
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
  // Exact Chaos.exe 0x00468d5d -> 0x00466bb0: activating Door Key (51), Chest Key (52),
  // or Hand of Glory (16) spawns Unlock effect 0x1c/0x1d and consumes 1 charge whenever
  // a free effect slot exists, even with no adjacent locked chest/door.
  if (c.native.wizards && c.native.wizards->economy.originalRules) {
    for (const auto &ef : c.native.wizards->effects) {
      if (!ef.active)
        return ArtifactUseOutcome::triggered;
    }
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
    // Exact Chaos.exe 0x004671fd: PlaySound3D(0x2e9 = 745) on Campaniform Bell activation.
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::artifactAudio, 745u,
            a.ai.slot, 0u, a.ai.position});
    // Exact Chaos.exe 0x004671c0..0x00467291: stun living UNDEAD creatures
    // (Creature+0xf8 != 0 / ai.physical != 0) within Data1 (20) tiles for Data2 (200) ticks.
    const unsigned stunTicks = act.stunDurationTicks > 0u ? act.stunDurationTicks : 200u;
    const auto dims = c.world.dimensions;
    const int rangeTiles = act.areaRadius > 0 ? act.areaRadius : 20;
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
        continue;
      if (other.ai.physical == 0)
        continue;
      const auto rCheck = game::pe32CheckTileRange3D(
          {a.ai.position.x, a.ai.position.y, a.ai.position.z},
          {other.ai.position.x, other.ai.position.y, other.ai.position.z}, rangeTiles, dims.x,
          dims.y);
      if (rCheck.withinRange) {
        stun(other, stunTicks, 0);
      }
    }
    return ArtifactUseOutcome::triggered;
  }
  case game::Pe32ObjectDispatchKind::holyWater: {
    // Exact Chaos.exe 0x00468ea2..0x00468ef8 -> 0x0048d417 -> 0x0049f5c0:
    // Allocate Effect 0x0b (parameters[0]=0x26 SPELL_38) and under PE32 rules
    // launch the expanding BlastWave (mode=2) that buries undead/summoned creatures.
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
        ef.spell = 38u;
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
        burst.aim = m::Cell{a.ai.position.x, a.ai.position.y,
                            std::clamp(a.ai.position.z + 1, 0,
                                       std::max(0, c.world.dimensions.z - 1))};
        // Under originalRules, Effect 0x0b runs its first tick in Phase 2 (t+1)
        // and emits BlastWave sound 1013 (0x0049f68f) there.
        burst.resolved = !c.native.wizards->economy.originalRules;
        burst.remainingTicks = c.native.wizards->economy.originalRules ? 1u : 6u;
        ef.extended = std::move(burst);
        break;
      }
      if (c.native.wizards->economy.originalRules) {
        if (spawnHolyWaterBlastWave(c, *p, a.ai.slot))
          return ArtifactUseOutcome::triggered;
        return ArtifactUseOutcome::errorBuzzer;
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
    // Exact Chaos.exe 0x00468c84: PlaySound3D(0x2ea = 746) on Drum of Convocation activation.
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::artifactAudio, 746u,
            a.ai.slot, 0u, a.ai.position});
    // Exact Chaos.exe 0x00467410..0x0046749b: recall all living friendly non-wizard
    // creatures via Creature::BeginTeleportFade (0x0051e850, 9-tick fade teleport).
    if (commands) {
      const bool useFade = c.native.wizards && c.native.wizards->economy.originalRules;
      for (auto &other : c.world.creatures) {
        if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
          continue;
        if (other.ai.owner != a.ai.owner || m::isWizardKind(other.ai.kind))
          continue;
        if (useFade)
          scheduleDelayedTeleport(c, other.ai.slot, a.ai.position, 10u, false);
        else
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
  // Exact Chaos.exe 0x00509af8 (Creature::UseInventorySlot): objectId > 84 (0x54)
  // (ingredients 97..117 & campaign relics) cannot be activated via use_item.
  if (slot.kind > 84u)
    return false;
  const game::ArtifactRuleSpec *artSpec =
      slot.kind <= 122u ? p->artifactCatalog.find(slot.kind) : nullptr;
  if (!artSpec)
    return false;

  auto hasFreeEffectSlot = [&]() -> bool {
    if (!c.native.wizards)
      return true;
    auto &ws = *c.native.wizards;
    if (ws.economy.originalRules && pe32DynamicEffectPoolUsed(ws, c.native.tick) >= 1875u)
      return false;
    for (const auto &ef : ws.effects) {
      if (!ef.active)
        return true;
    }
    return false;
  };
  auto emitErrorBuzzer = [&]() {
    SimulationAudioCue cue;
    cue.tick = c.native.tick;
    cue.kind = SimulationCueKind::artifactAudio;
    cue.spellOrCueId = 1011u; // Exact Chaos.exe 0x00468f3c 2D PlaySoundId(0x3f3) error buzzer
    cue.actorSlot = a.ai.slot;
    cue.auxArg = 7u; // 2D UI buzzer (not PlaySound3D)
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
    // RBF-16 (Chaos.exe 0x00509b32): retail `cmp objectId, 0x54; jae` skips
    // clearing slot 84 (Champion of Chaos Effigy) at 0 charges; native fixes
    // the leak by default unless strictPe32Effigy84SlotLeak is enabled.
    const bool keepGhostSlot = p->strictPe32Effigy84SlotLeak && usedObjectId >= 84u;
    if (!keepGhostSlot) {
      slot.available = 0u;
      slot.kind = 0u;
      slot.magnitude = 0u;
      if (a.inventoryCount > 0u)
        --a.inventoryCount;
    }
  }
  // Skip generic auxArg=1 activation cue for artifacts that already emit authentic
  // Chaos.exe 3D sound cues inside executeArtifactEffect so Qt never double-plays them.
  const bool emittedAuthentic3dCue =
      usedObjectId == 7u || usedObjectId == 9u || usedObjectId == 10u ||
      usedObjectId == 11u || usedObjectId == 12u || usedObjectId == 13u ||
      usedObjectId == 18u || usedObjectId == 22u || usedObjectId == 27u ||
      (usedObjectId >= 28u && usedObjectId <= 49u) || usedObjectId == 58u;
  if (!emittedAuthentic3dCue) {
    SimulationAudioCue cue;
    cue.tick = c.native.tick;
    cue.kind = SimulationCueKind::artifactAudio;
    cue.spellOrCueId = usedObjectId;
    cue.actorSlot = a.ai.slot;
    cue.auxArg = 1u; // Play object activation sound via SoundCatalog::objectSoundId
    cue.position = a.ai.position;
    recordSimulationCue(c, cue);
  }
  count(5);
  return true;
}

} // namespace mnm::encounter::combat_detail
