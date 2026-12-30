#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_spatial_types.hpp"
#include "../../reconstruction/animation/controller.hpp"
#include "../command-session/native_owner_sources.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mnm::encounter {
using namespace spell_detail;

bool spawnTangleSeedTrap(cs::Continuation &c, const Profile &profile,
                         unsigned actor, unsigned durationTicks) {
  if (!c.native.wizards || actor >= c.world.creatures.size())
    return false;
  auto &s = *c.native.wizards;
  auto freeIt = std::find_if(s.effects.begin(), s.effects.end(),
                             [](const auto &ef) { return !ef.active; });
  if (freeIt == s.effects.end())
    return false;
  const auto &caster = c.world.creatures.at(actor);
  const auto dims = c.world.dimensions;
  // Chaos.exe 0x00467d5f..0x00467da4: 1 tile behind caster facing direction (dir - 4) mod 8.
  constexpr int kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
  constexpr int kDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
  const unsigned behindDir = (c.actions.motion.at(actor).direction + 4u) & 7u;
  auto wrapAxis = [](int v, int span) {
    if (span <= 0)
      return 0;
    int r = v % span;
    return r < 0 ? r + span : r;
  };
  const int bx = profile.navigationSeal.empty()
                     ? wrapAxis(caster.ai.position.x + kDx[behindDir], dims.x)
                     : std::clamp(caster.ai.position.x + kDx[behindDir], 0,
                                  std::max(0, dims.x - 1));
  const int by = profile.navigationSeal.empty()
                     ? wrapAxis(caster.ai.position.y + kDy[behindDir], dims.y)
                     : std::clamp(caster.ai.position.y + kDy[behindDir], 0,
                                  std::max(0, dims.y - 1));
  int bz = std::clamp(caster.ai.position.z, 0, std::max(0, dims.z - 1));
  const bool hasCells =
      dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      c.native.cells.size() ==
          std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z);
  auto cellKindAt = [&](int z) -> std::uint16_t {
    if (!hasCells || z < 0 || z >= dims.z)
      return 0u;
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(by)) *
            std::size_t(dims.x) +
        std::size_t(bx);
    return idx < c.native.cells.size() ? c.native.cells[idx].kind : 0u;
  };
  auto isFullSolidAt = [&](int z) -> bool {
    const std::uint16_t k = cellKindAt(z);
    return k != 0u && k < profile.native.terrain.size() &&
           profile.native.terrain[k].classification_94 == 0x10;
  };
  // Exact Chaos.exe 0x00467e0e (G04): drop downward through air (tileId == 0).
  while (bz > 0 && cellKindAt(bz) == 0u)
    --bz;
  // Exact Chaos.exe 0x00467e4e / 0x00467e9b (G05/G06): climb above full-height 0x10 solid blocks.
  while (bz + 1 < dims.z && isFullSolidAt(bz))
    ++bz;
  const m::Cell behind{bx, by, bz};
  const auto &desc35 = pe32SpellDescriptor(35u);
  const auto &meta35 = spellMetaFor(s, 35u);
  const int chainLen =
      spellData1(profile, 35u, desc35.defaultData1 > 0 ? desc35.defaultData1 : 5);
  const unsigned gen = freeIt->generation;
  *freeIt = {};
  freeIt->generation = gen;
  increment(freeIt->generation);
  freeIt->active = true;
  freeIt->spell = 35u; // Tangle Vine (EffectType 0x38)
  // Exact Chaos.exe 0x00467eed: Tangle Seed sets effect->flags (+0x5c) = 4 so
  // 0x00492389 uses stored orientation instead of live caster position.
  freeIt->placement.parameters[54] = 4u;
  cs::NativeExtendedEffect ex;
  ex.kind = cs::NativeExtendedEffectKind::persistentZone;
  ex.source = actor;
  ex.owner = unsigned(caster.ai.owner);
  ex.origin = caster.ai.position;
  ex.aim = behind;
  ex.radius = 2u;
  // Exact Chaos.exe 0x00467eed..0x00467ef9: Tangle Seed item hardcodes
  // wingDir = -1 (damage = 0) and chainCount = 4 (4 wings = hopsRemaining 3..0).
  ex.damage = 0;
  ex.strength = std::max(1, meta35.strength > 0 ? meta35.strength : desc35.defaultStrength);
  ex.hopsRemaining = s.economy.originalRules ? 3u : unsigned(std::max(0, chainLen - 1));
  ex.appliedCount = 0u;
  const unsigned fuseTicks = durationTicks > 0u ? durationTicks : 100u;
  if (s.economy.originalRules) {
    // Exact Chaos.exe 0x00467f0a / 0x00498f30 (EffectType 0x38 Tangle Seed):
    // Data1 (100) is the germination fuse countdown (+0x1d2) before sprouting
    // SPELL_35 Tangle Vine (zero vine growth / zero PRNG draws during fuse).
    ex.pulseInterval = 1u;
    ex.pulseCounter = fuseTicks;
    ex.remainingTicks = fuseTicks + 40u;
  } else {
    ex.remainingTicks = fuseTicks;
    ex.pulseInterval = 5u;
    ex.pulseCounter = 0u;
  }
  ex.trailCells = {behind};
  freeIt->extended = std::move(ex);

  // Exact Chaos.exe 0x00467f1e..0x00467f36 (G07): optional secondary EffectType 0x28 burst (param 0x1f).
  auto fxIt = std::find_if(s.effects.begin(), s.effects.end(),
                           [](const auto &ef) { return !ef.active; });
  if (fxIt != s.effects.end()) {
    const unsigned fxGen = fxIt->generation;
    *fxIt = {};
    fxIt->generation = fxGen;
    increment(fxIt->generation);
    fxIt->active = true;
    fxIt->spell = 35u;
    fxIt->placement.active = true;
    fxIt->placement.initialized = true;
    fxIt->placement.type = 0x28u;
    fxIt->placement.units = {
        static_cast<std::uint32_t>(behind.x * 32 + 16),
        static_cast<std::uint32_t>(behind.y * 32 + 16),
        static_cast<std::uint32_t>(behind.z * 16),
    };
    fxIt->placement.parameters[0] = 0x1fu;
    cs::NativeExtendedEffect burst;
    burst.kind = cs::NativeExtendedEffectKind::terrainEdit;
    burst.resolved = true;
    burst.source = actor;
    burst.owner = unsigned(caster.ai.owner);
    burst.origin = behind;
    burst.aim = behind;
    burst.damage = 0x1f;
    // Exact Chaos.exe 0x00498dfd / 0x004994f0 (ET 0x28): loops until parent ET 0x38
    // Tangle Seed fuse expires (fuseTicks = 100) and sets breakFlag (+0x180) = 1.
    burst.remainingTicks = s.economy.originalRules ? fuseTicks : 8u;
    burst.pulseInterval = 1u;
    fxIt->extended = std::move(burst);
  }
  return true;
}

bool spawnTalismanFireballProjectile(cs::Continuation &c, const Profile &profile,
                                     unsigned casterSlot, unsigned targetSlot) {
  if (!c.native.wizards || casterSlot >= c.world.creatures.size() ||
      targetSlot >= c.world.creatures.size()) {
    return false;
  }
  const auto &caster = c.world.creatures.at(casterSlot);
  const auto &target = c.world.creatures.at(targetSlot);
  if (!living(caster) || !living(target))
    return false;
  auto &s = *c.native.wizards;
  const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
  std::size_t chosen = s.effects.size();
  for (std::size_t i = 0u; i < s.effects.size(); ++i) {
    if (!s.effects[i].active) {
      chosen = i;
      break;
    }
  }
  if (chosen == s.effects.size() && s.effects.size() < cap)
    s.effects.emplace_back();
  if (chosen >= s.effects.size())
    return false;

  const auto dims = c.world.dimensions;
  auto wrapFine = [](int v, int span) -> unsigned {
    if (span <= 0)
      return 0u;
    int r = v % span;
    return static_cast<unsigned>(r < 0 ? r + span : r);
  };
  const int spanX = std::max(1, dims.x * 32);
  const int spanY = std::max(1, dims.y * 32);
  const int maxZ = std::max(1, dims.z * 16 - 1);
  std::array<std::uint32_t, 63> input{};
  input[0] = wrapFine(caster.finePosition.x + caster.aimXY, spanX);
  input[1] = wrapFine(caster.finePosition.y + caster.aimXY, spanY);
  input[2] = static_cast<std::uint32_t>(std::clamp(caster.finePosition.z + caster.aimZ, 0, maxZ));
  input[3] = wrapFine(target.finePosition.x + target.aimXY, spanX);
  input[4] = wrapFine(target.finePosition.y + target.aimXY, spanY);
  input[5] = static_cast<std::uint32_t>(std::clamp(target.finePosition.z + target.aimZ, 0, maxZ));
  input[6] = casterSlot;
  input[7] = targetSlot;

  const auto &sp = s.spells.size() > 71u ? s.spells.at(71u) : cs::NativeWizardSpell{};
  const auto &meta = spellMetaFor(s, 71u);
  const auto &desc = pe32SpellDescriptor(71u);

  auto &e = s.effects[chosen];
  const unsigned prevGen = e.generation;
  e = {};
  e.generation = prevGen + 1u;
  if (e.generation == 0u)
    e.generation = 1u;
  e.active = true;
  e.spell = 71u; // Exact Chaos.exe 0x0046775a: SPELL_71 Fireball
  e.movement.candidate = reconstruction::NoCreature;

  cs::NativeExtendedEffect ex;
  ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
  ex.source = casterSlot;
  ex.target = targetSlot;
  ex.owner = unsigned(std::max(0, caster.ai.owner));
  ex.origin = caster.ai.position;
  ex.aim = target.ai.position;
  ex.radius = std::max(1u, meta.radius > 0 ? meta.radius : desc.defaultRadius);
  ex.damage = meta.damage > 0 ? meta.damage : (sp.magnitude > 0 ? sp.magnitude : 20);
  ex.strength = meta.strength > 0 ? meta.strength : ex.damage;
  ex.remainingTicks = unsigned(std::max(12, sp.duration > 0 ? sp.duration : 60));
  ex.pulseInterval = 1u;
  input[8] = 73u;
  input[9] = unsigned(std::clamp(sp.speed > 0 ? sp.speed : 24, 4, 64));
  initializeType3Projectile(c, input, e.placement, e.movement.movement);
  if (s.economy.originalRules) {
    e.placement.type = 2u; // Exact ET 2 Fireball
    if (sp.range > 0)
      e.placement.parameters[20] = unsigned(sp.range) * 32u;
  }
  e.extended = std::move(ex);
  // Exact Chaos.exe 0x0046775a -> 0x0057b710 -> PlaySpellCastSound(71):
  // each Talisman of Spite Fireball emits spell cast audio (71 -> 708).
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::cast, 71u, casterSlot, 0u,
          caster.ai.position});
  (void)profile;
  return true;
}

bool spawnHolyWaterBlastWave(cs::Continuation &c, const Profile &profile,
                             unsigned casterSlot) {
  if (!c.native.wizards || casterSlot >= c.world.creatures.size())
    return false;
  const auto &caster = c.world.creatures.at(casterSlot);
  if (!living(caster))
    return false;
  auto &s = *c.native.wizards;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return false;
  // Exact Chaos.exe 0x00468ea4..0x00468ef8 -> 0x0048d461 -> 0x0049f5c0:
  // Effect 0x0b at (cx, cy, cz+1) launches SPELL_38 Bury BlastWave(mode=2, delay=1,
  // power=SPELL[38].Damage (35), falloff=SPELL[38].Duration (3)) -> plays 0x3f5 (1013)
  // and schedules ET 0x2c -> 0x2d Bury/Banish nodes at (approxDist/2 + 1) + 17 ticks.
  const m::Cell center{caster.ai.position.x, caster.ai.position.y,
                       std::clamp(caster.ai.position.z + 1, 0, std::max(0, dims.z - 1))};
  const int power = (38u < s.spellMeta.size() && s.spellMeta[38].damage > 0)
                        ? s.spellMeta[38].damage
                        : 35;
  const int falloff = (38u < s.spells.size() && s.spells[38].duration > 0)
                          ? s.spells[38].duration
                          : 3;
  const auto wave = propagateNativeBlastWave(c, profile, center, power, falloff, true);
  // Reserve ET 0x2c/0x2d dynamic EffectManager slots in the 1875-slot PE32 pool
  // so subsequent EffectManager::Alloc calls (e.g. Thor's Hammer 10, Meteor 34) honor
  // pool saturation. Exact Chaos.exe 0x00494dc1 -> 0x00489200(38) -> ANI_51
  // (Effects5.ani seq 8 = 12 frames): ring-0 ET 44 (1 tick) + ET 45 (12 ticks) frees at t+13.
  registerPe32BlastPoolLease(c, profile, s, wave, 12u);
  if (!s.economy.originalRules) {
    recordSimulationCue(c, {0u, c.native.tick, SimulationCueKind::effectCue,
                            1013u, casterSlot, 38u, center});
  }
  const bool wrap = profile.navigationSeal.empty();
  const int baseTick = int(c.native.tick);
  for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
    const int p = wave.atOffset(off.x, off.y, off.z);
    if (p <= 0)
      continue;
    const int wz = center.z + off.z;
    if (wz < 0 || wz >= dims.z)
      continue;
    const int wy = wrap ? wrapCoord(center.y + off.y, dims.y) : (center.y + off.y);
    if (wy < 0 || wy >= dims.y)
      continue;
    const int wx = wrap ? wrapCoord(center.x + off.x, dims.x) : (center.x + off.x);
    if (wx < 0 || wx >= dims.x)
      continue;
    // Exact Chaos.exe 0x004a0449 -> 0x004eac10: 2*hi + mid + lo on (|dx|, |dy|, |dz|>>1).
    // Phase-1 c.native.tick is (execTick - 1), so ET 44 spawns at execTick = baseTick + 1,
    // ET 45 spawns (dist >> 1) + 1 ticks later, and ANI_51 fires event 2
    // (0x0048d39b MR roll + 0x00515f30 Bury + SFX 731) 13 ticks later (matching
    // spell_catalog_delivery_tick.cpp:1354..1367).
    int a0 = std::abs(off.x);
    int a1 = std::abs(off.y);
    int a2 = std::abs(off.z) >> 1;
    if (a0 < a1) std::swap(a0, a1);
    if (a1 < a2) std::swap(a1, a2);
    if (a0 < a1) std::swap(a0, a1);
    const int dist = 2 * a0 + a1 + a2;
    const unsigned fireTick = unsigned(baseTick + 1 + (dist >> 1) + 1 + 13);
    if (s.holyWaterNodes.size() < 16384u)
      s.holyWaterNodes.push_back({fireTick, m::Cell{wx, wy, wz}, p, casterSlot});
  }
  return true;
}

bool launchSpecialSummonDelivery(cs::Continuation &c, const Profile &profile,
                                 m::OwnedCreatureCommands &commands,
                                 unsigned slot, unsigned actor, unsigned spell,
                                 unsigned target, m::Cell aim,
                                 unsigned refundCost) {
  if (!c.native.wizards || profile.dynamicSpecies.empty())
    return false;
  const auto &desc = pe32SpellDescriptor(spell);
  const bool allowEmptyIllusionRay =
      spell == 86u && c.native.wizards->economy.originalRules && target == UINT32_MAX;
  if (desc.tracksTargetActor && !allowEmptyIllusionRay &&
      (target >= c.world.creatures.size() || !living(c.world.creatures.at(target))))
    return false;
  const bool isCorpseRaiseDead =
      spell == 52u && target < c.world.creatures.size() &&
      c.world.creatures[target].ai.active &&
      c.world.creatures[target].ai.health == 0u &&
      (c.world.creatures[target].ai.corpseA != 0u ||
       c.world.creatures[target].ai.corpseB != 0u);
  const bool hasFreeSlot = isCorpseRaiseDead || std::any_of(
      c.world.creatures.begin(), c.world.creatures.end(),
      [&](const auto &a) { return cs::nativeWorldSummonAvailable(c, a.ai.slot); });
  if (!hasFreeSlot)
    return false;

  const unsigned castDeliv = cs::pe32SpellCastDeliveryType(spell, actor, target);
  auto &s = *c.native.wizards;
  if (castDeliv != 0u && slot < s.effects.size() && !s.effects[slot].active) {
    auto &e = s.effects[slot];
    const unsigned generation = e.generation;
    e = {};
    e.generation = generation;
    increment(e.generation);
    e.active = true;
    e.spell = spell;
    cs::NativeExtendedEffect ex;
    ex.source = actor;
    ex.target = (desc.tracksTargetActor || isCorpseRaiseDead) ? target : UINT32_MAX;
    ex.owner = unsigned(c.world.creatures.at(actor).ai.owner);
    ex.origin = c.world.creatures.at(actor).ai.position;
    ex.aim = ((desc.tracksTargetActor || isCorpseRaiseDead) &&
              target < c.world.creatures.size())
                 ? c.world.creatures.at(target).ai.position
                 : aim;
    ex.radius = 1u;
    ex.damage = int(std::min<unsigned>(refundCost, 100000u));
    e.extended = std::move(ex);
    if (initCastDeliveryFlight(c, profile, s, e, castDeliv)) {
      if (s.economy.originalRules) {
        e.placement.parameters[kPe32FireClusterOrdParam] =
            allocatePe32FireClusterOrd(s, c.native.tick, 2u, &c.native.projectiles);
        e.placement.parameters[kPe32CastPoolUsedParam] =
            pe32DynamicEffectPoolContiguousPrefix(s, c.native.tick);
        // Exact Chaos.exe World::Update (0x0046afc0) phase order:
        // Phase 5 OwnerBrain::Update (0x0046b5a2) and Phase 12 Creature::Update
        // (0x0046b7a9) both run BEFORE Phase 15 EffectManager::Update (0x0046b805),
        // so an AI-cast ET 7 (SPELL_86 Illusion) spawned under Pe32DualOwnerBrain
        // steps on its cast tick. Retain the legacy defer only when Pe32DualOwnerBrain
        // is disabled (legacy non-lockstep AI cast timing).
        const int owner = c.world.creatures.at(actor).ai.owner;
        const bool isHumanCaster =
            owner >= 0 && unsigned(owner) < c.world.human.size() &&
            c.world.human[unsigned(owner)];
        if (spell == 86u && castDeliv == 7u && !isHumanCaster &&
            !profile.pe32DualOwnerBrain)
          e.placement.parameters[kPe32CastDeferTickParam] = c.native.tick + 1u;
      }
      return true;
    }
    e.active = false;
    e.extended.reset();
  }
  return performSpecialSummon(c, profile, commands, actor, spell, target, aim);
}

void createExtendedSpellEffect(cs::Continuation &c, const Profile &profile,
                               m::OwnedCreatureCommands &commands,
                               const cs::NativeConsequences &fx, unsigned slot,
                               unsigned deliveryType,
                               const cast::CastEffectDescriptor &d) {
  (void)deliveryType;
  auto &s = *c.native.wizards;
  if (s.economy.originalRules &&
      (pe32SpellDescriptor(d[8]).category == cs::NativeSpellCategory::totem ||
       d[8] == 35u || ((d[8] == 78u || d[8] == 71u) && c.native.tick <= 14u))) {
    // Exact Chaos.exe EffectManager slot layout:
    // - During ticks <= 14 while t=1 EVT deployment puffs (ET 0x29/0x08) occupy lower slots,
    //   totems sit at slot >= 2 so once puffs expire their first bolt recycles a lower slot.
    // - Active creature/bow projectiles (c.native.projectiles) also share EffectManager in
    //   Chaos.exe, so skip `activeProj` free slots below the newly cast totem so that once
    //   those projectiles expire a lower slot opens for the totem's next bolt (ET 0x2a/0x2e).
    unsigned activeProj = 0u;
    for (const auto &pr : c.native.projectiles) {
      if (pr.active &&
          pr.placement.parameters[kPe32ProjectileEffSlotParam] == 0u)
        ++activeProj;
    }
    const unsigned minSlot =
        (d[8] == 35u && hasActivePe32BlastCloud(s))
            ? std::min<unsigned>(
                  s.effects.size() > 8u ? unsigned(s.effects.size() - 8u) : 0u, 32u)
            : 0u;
    if (slot < minSlot || activeProj > 0u) {
      unsigned skippedFree = 0u;
      for (unsigned j = minSlot; j < s.effects.size(); ++j) {
        if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
          if (skippedFree >= activeProj) {
            slot = j;
            break;
          }
          ++skippedFree;
        }
      }
    }
  } else if (s.economy.originalRules && d[8] == 78u && slot == 0u &&
             !activeArtifactPickups(c).empty()) {
    // Exact Chaos.exe 0x0049cdb0: an active ET 39 artifact teleport pickup
    // occupies slot 0 while SPELL_78 (ET 30 -> ET 52) spawns in slot >= 1,
    // leaving slot 0 free below ET 52 when ET 39 completes so later ET 4 arrows
    // recycle slot 0 and skip same-tick step.
    for (unsigned j = 1u; j < s.effects.size(); ++j) {
      if (!s.effects[j].active) {
        slot = j;
        break;
      }
    }
  } else if (s.economy.originalRules && isPe32EffectSlotBusy(c, slot)) {
    // Exact Chaos.exe EffectManager::Alloc: active creature projectiles
    // (c.native.projectiles) share the same EffectManager slot table, so skip
    // any slot currently held by a live projectile (e.g. Haste 82 cast while a
    // ranged creature projectile occupies slot 1 allocates slot 2 above it).
    for (unsigned j = 0u; j < s.effects.size(); ++j) {
      if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
        slot = j;
        break;
      }
    }
  }
  auto &e = s.effects.at(slot);
  need(!e.active, "extended wizard effect slot busy");
  const unsigned generation = e.generation;
  e = {};
  e.generation = generation;
  increment(e.generation);
  e.active = true;
  e.spell = d[8];

  const unsigned spell = e.spell;
  const unsigned source = d[6];
  const unsigned target = d[7];
  const unsigned owner = unsigned(c.world.creatures.at(source).ai.owner);
  const auto dims = c.world.dimensions;
  const m::Cell aimCell{
      std::clamp(int(d[3]) / 32, 0, std::max(0, dims.x - 1)),
      std::clamp(int(d[4]) / 32, 0, std::max(0, dims.y - 1)),
      std::clamp(int(d[5]) / 16, 0, std::max(0, dims.z - 1))};
  const auto &desc = pe32SpellDescriptor(spell);
  const auto &sp = s.spells.at(spell);
  const auto &meta = spellMetaFor(s, spell);
  const auto cat = desc.category;

  cs::NativeExtendedEffect ex;
  ex.source = source;
  ex.target = target;
  ex.owner = owner;
  ex.origin = c.world.creatures.at(source).ai.position;
  ex.aim = (target < c.world.creatures.size() &&
            (desc.tracksTargetActor || living(c.world.creatures.at(target))))
               ? c.world.creatures.at(target).ai.position
               : aimCell;
  ex.radius = std::max(1u, meta.radius > 0 ? meta.radius : desc.defaultRadius);
  ex.damage = meta.damage > 0 ? meta.damage : sp.magnitude;
  ex.strength = meta.strength > 0 ? meta.strength : sp.magnitude;

  const unsigned pe32Delivery = cs::pe32SpellCastDeliveryType(spell, source, target);
  if (pe32Delivery != 0u) {
    e.extended = std::move(ex);
    if (initCastDeliveryFlight(c, profile, s, e, pe32Delivery)) {
      if (s.economy.originalRules) {
        const unsigned minOrd =
            (spell == 62u || spell == 89u) ? 0u : (spell == 35u ? 1u : 2u);
        e.placement.parameters[kPe32FireClusterOrdParam] =
            assignPe32FireClusterLowOrd(s, slot, c.native.tick, minOrd,
                                        &c.native.projectiles);
        e.placement.parameters[kPe32CastPoolUsedParam] =
            pe32DynamicEffectPoolContiguousPrefix(s, c.native.tick);
      }
      applySpellAlignmentBalance(s, source, spell);
      return;
    }
    if (activateExtendedSpellPayload(s, e) &&
        validateAndDropFireAnchor(c, profile, e) &&
        validateTotemPlacementAndClearHazards(c, profile, s, e) &&
        snapGroundSpellAnchor25(c, profile, e)) {
      if (desc.kind == Pe32SpellHandlerKind::gooeyBlob && e.extended)
        expandGooeyBlob2x2Footprint(c, profile, *e.extended);
      applySpellAlignmentBalance(s, source, spell);
      return;
    }
    e.active = false;
    e.extended.reset();
    return;
  }

  if (cat == cs::NativeSpellCategory::projectile) {
    ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
    ex.remainingTicks = unsigned(std::max(12, sp.duration > 0 ? sp.duration : 60));
    ex.pulseInterval = 1;
    auto input = d;
    input[8] = 73u; // Reuse recovered type3 projectile creature-collision kernel.
    input[9] = unsigned(std::clamp(sp.speed > 0 ? sp.speed : 24, 4, 64));
    initializeType3Projectile(c, input, e.placement, e.movement.movement);
    if (s.economy.originalRules && spell == 71u) {
      // Exact Chaos.exe 0x00488b19..0x00488b51: SPELL_71 Fireball is EffectType 2
      // (not range-exempt ET 3 Magic Sphere) and expires at SPELL[71].Range*32+32.
      e.placement.type = 2u;
      if (sp.range > 0)
        e.placement.parameters[20] = unsigned(sp.range) * 32u;
    }
    if (s.economy.originalRules && source < c.world.creatures.size()) {
      // Exact Chaos.exe tick phase order: Phase 2 EffectManager::Update runs
      // BEFORE Phase 12 OwnerBrain::Update (AI wizard casts), so an AI-cast
      // ET 2/3 projectile never steps or detonates on its cast tick.
      const int casterOwner = c.world.creatures[source].ai.owner;
      const bool isHumanCaster =
          casterOwner >= 0 && unsigned(casterOwner) < c.world.human.size() &&
          c.world.human[unsigned(casterOwner)];
      if (!isHumanCaster)
        e.placement.parameters[kPe32CastDeferTickParam] = c.native.tick + 1u;
    }
    e.extended = std::move(ex);
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  if (cat == cs::NativeSpellCategory::lightning) {
    configureLightningEffect(c, profile, desc, sp, ex,
                             spell == 72u ? &e.placement : nullptr);
    if (spell == 72u)
      e.placement.type = 21u; // Exact ET 21 LIGHTNING
    // Exact Chaos.exe 0x00495441 (Lightning 72) / 0x00495ea6 (Chain Lightning 87):
    // bolt initialization immediately plays 903 (Thunder) and, when striking a living
    // non-magic-immune target, Creature::Shock (0x0052280e) plays 743 (Shocker).
    if (spell == 72u || spell == 87u) {
      const m::Cell thunderPos = (spell == 87u) ? ex.origin : ex.aim;
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue, 903u,
              source, spell, thunderPos});
      triggerPe32ElectricShock(c, profile, ex.target, spell);
      if (s.economy.originalRules && spell == 72u && ex.target == UINT32_MAX)
        applyPe32LightningGooeyCounterAtSpawn(c, profile, s, ex.aim);
    }
    e.extended = std::move(ex);
    if (s.economy.originalRules) {
      e.placement.parameters[kPe32FireClusterOrdParam] =
          assignPe32FireClusterLowOrd(s, slot, c.native.tick, 1u, &c.native.projectiles);
    }
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  if (cat == cs::NativeSpellCategory::bombardment) {
    configureBombardmentEffect(desc, sp, ex);
    if (s.economy.originalRules) {
      // Exact Chaos.exe 0x0049cdb0: if an active Fire cluster detonated behind a
      // prior BlastWave cloud (units[1] > 0) and that prior cloud has since expired,
      // new bombardment casts recycle a free slot strictly below Fire tile 0 (ord 1023 -> 0).
      unsigned bombardOrd = 0u;
      bool liveLease = false;
      for (const auto &lease : s.blastPoolLeases) {
        for (unsigned dt = 0u; dt < lease.expireHistogram.size(); ++dt) {
          if (lease.expireHistogram[dt] > 0u && lease.startTick + dt > c.native.tick) {
            liveLease = true;
            break;
          }
        }
        if (liveLease)
          break;
      }
      for (unsigned efIdx = 0u; efIdx < s.effects.size(); ++efIdx) {
        auto &ef = s.effects[efIdx];
        if (ef.active && ef.extended && ef.spell == 58u &&
            ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
            ef.extended->hopsRemaining == 64u && ef.extended->damage > 0 &&
            !ef.extended->trailCells.empty()) {
          if (!hasActivePe32BlastCloud(s) && !liveLease && ef.placement.units[1] > 0u) {
            --ef.placement.units[1];
            bombardOrd = 1023u;
            break;
          }
          if (slot < efIdx) {
            unsigned siblingLowPlug = 0u;
            for (const auto &sib : s.effects) {
              if (sib.active && sib.extended && sib.spell == 58u &&
                  sib.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
                  sib.extended->hopsRemaining == 64u &&
                  sib.extended->radius > 0u && sib.extended->appliedCount < 16u) {
                siblingLowPlug += sib.extended->radius;
              }
            }
            bombardOrd = (siblingLowPlug > 0u) ? std::min(siblingLowPlug, 1022u) : 1023u;
            break;
          }
        }
      }
      e.placement.parameters[kPe32FireClusterOrdParam] =
          bombardOrd != 0u
              ? bombardOrd
              : allocatePe32FireClusterOrd(s, c.native.tick, 2u, &c.native.projectiles);
    }
    if ((desc.kind == Pe32SpellHandlerKind::stormLightning ||
         desc.kind == Pe32SpellHandlerKind::meteorShower) &&
        s.economy.originalRules && c.native.tick <= 7u && slot == 0u) {
      // Exact Chaos.exe 0x0048dde1: during ticks <= 12 while t=1 EVT spawn effects
      // occupy lower slots, bombardment casts allocate their persistent cloud
      // in the next free pool slot above slot and free slot 0.
      unsigned cloudSlot = UINT32_MAX;
      for (unsigned j = slot + 1u; j < s.effects.size(); ++j) {
        if (!s.effects[j].active) {
          cloudSlot = j;
          break;
        }
      }
      const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
      if (cloudSlot == UINT32_MAX && s.effects.size() < cap) {
        cloudSlot = unsigned(s.effects.size());
        s.effects.emplace_back();
      }
      if (cloudSlot != UINT32_MAX) {
        const unsigned savedFireClusterOrd =
            s.effects.at(slot).placement.parameters[kPe32FireClusterOrdParam];
        auto &orig = s.effects.at(slot);
        orig.active = false;
        orig.extended.reset();
        auto &ce = s.effects.at(cloudSlot);
        const unsigned cgen = ce.generation;
        ce = {};
        ce.generation = cgen;
        increment(ce.generation);
        ce.active = true;
        ce.spell = spell;
        ce.placement.parameters[kPe32FireClusterOrdParam] = savedFireClusterOrd;
        ce.extended = std::move(ex);
        applySpellAlignmentBalance(s, source, spell);
        return;
      }
    }
    e.extended = std::move(ex);
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  e.extended = std::move(ex);
  if (activateExtendedSpellPayload(s, e) &&
      validateAndDropFireAnchor(c, profile, e) &&
      validateTotemPlacementAndClearHazards(c, profile, s, e) &&
      snapGroundSpellAnchor25(c, profile, e)) {
    if (desc.kind == Pe32SpellHandlerKind::gooeyBlob && e.extended)
      expandGooeyBlob2x2Footprint(c, profile, *e.extended);
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  (void)profile;
  (void)commands;
  (void)fx;
  e.active = false;
  e.extended.reset();
}

bool launchScriptedTrapSpell(cs::Continuation &c, const Profile &profile,
                             unsigned spell, m::Cell srcCell, m::Cell targetCell,
                             std::optional<unsigned> targetActorSlot,
                             unsigned trapAttacker, int trapOwner) {
  if (!c.native.wizards || spell == 0u || spell >= c.native.wizards->spells.size())
    return false;
  auto &s = *c.native.wizards;
  const auto &desc = pe32SpellDescriptor(spell);
  const auto cat = desc.category;
  const bool isSummon = (desc.kind == Pe32SpellHandlerKind::summon) || (spell >= 1u && spell <= 27u);
  const bool isCureOrBlood =
      (desc.kind == Pe32SpellHandlerKind::cure || desc.kind == Pe32SpellHandlerKind::bloodLust);
  const bool isExtendedTrap =
      (cat == cs::NativeSpellCategory::lightning ||
       cat == cs::NativeSpellCategory::bombardment ||
       cat == cs::NativeSpellCategory::allyBuff ||
       cat == cs::NativeSpellCategory::enemyDebuff ||
       cat == cs::NativeSpellCategory::areaHazard ||
       cat == cs::NativeSpellCategory::totem ||
       cat == cs::NativeSpellCategory::terrain);
  if (!isSummon && !isCureOrBlood && !isExtendedTrap)
    return false;

  const std::size_t maxSlots = std::max<std::size_t>(s.effectCapacity, s.effects.size());
  unsigned slot = UINT32_MAX;
  for (unsigned i = 0; i < s.effects.size(); ++i) {
    if (!s.effects[i].active) {
      slot = i;
      break;
    }
  }
  if (slot == UINT32_MAX) {
    if (s.effects.size() < maxSlots) {
      slot = unsigned(s.effects.size());
      s.effects.emplace_back();
    } else {
      // Spell belongs to launchScriptedTrapSpell; do NOT fall through to
      // firing a fallback hostile projectile at slot 0 when effect pool is full.
      return true;
    }
  }

  auto &e = s.effects.at(slot);
  const unsigned generation = e.generation;
  e = {};
  e.generation = generation;
  increment(e.generation);
  e.active = true;
  e.spell = spell;

  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);

  if (isSummon) {
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::summonThrow;
    ex.source = 0u;
    ex.target = UINT32_MAX;
    ex.owner = 0u;
    ex.origin = srcCell;
    ex.aim = targetCell;
    ex.radius = 1u;
    ex.damage = 0;
    const int dxTiles = game::pe32TorusSignedDelta(targetCell.x, srcCell.x, dims.x);
    const int dyTiles = game::pe32TorusSignedDelta(targetCell.y, srcCell.y, dims.y);
    const double distTiles = std::hypot(double(dxTiles), double(dyTiles));
    const unsigned travelTicks =
        unsigned(std::clamp(int(std::lround(distTiles * 2.2)) + 4, 5, 16));
    ex.pulseInterval = travelTicks;
    ex.pulseCounter = 0u;
    ex.remainingTicks = travelTicks;
    const int p0x = wrapCoord(srcCell.x * 32 + 16, spanFx);
    const int p0y = wrapCoord(srcCell.y * 32 + 16, spanFy);
    const int p0z = std::clamp(srcCell.z * 16 + 20, 0, maxFz);
    e.placement.active = true;
    e.placement.initialized = true;
    e.placement.type = 6u; // THROWCAST
    e.placement.units = {std::uint32_t(p0x), std::uint32_t(p0y), std::uint32_t(p0z)};
    e.placement.position = {std::uint32_t(p0x >> 5), std::uint32_t(p0y >> 5),
                            std::uint32_t(p0z >> 4)};
    e.placement.cell =
        (e.placement.position[2] * unsigned(dims.y) + e.placement.position[1]) *
            unsigned(dims.x) +
        e.placement.position[0];
    ex.trailCells.push_back(srcCell);
    e.extended = std::move(ex);
    return true;
  }

  if (isCureOrBlood) {
    const unsigned targetSlot = targetActorSlot.value_or(0u);
    if (targetSlot >= c.world.creatures.size()) {
      e.active = false;
      return false;
    }
    const auto &tgt = c.world.creatures.at(targetSlot);
    e.cure.type = 11u;
    e.cure.spell = spell;
    e.cure.source = 0u;
    e.cure.target = targetSlot;
    e.cure.deliveryMode = 0u;
    e.cure.attribution = 0u;
    e.cure.position = {tgt.finePosition.x + tgt.aimXY, tgt.finePosition.y + tgt.aimXY,
                       tgt.finePosition.z + tgt.aimZ};
    const bool isCure = (desc.kind == Pe32SpellHandlerKind::cure);
    const unsigned asset = isCure ? s.cureAsset : s.bloodLustAsset;
    const unsigned seqIdx = isCure ? s.cureSequence : s.bloodLustSequence;
    if (asset < profile.native.animation.size()) {
      const auto &a = profile.native.animation[asset];
      if (seqIdx + 1u < a.starts.size()) {
        std::vector<assets::AnimationRecord> recs(
            a.records.begin() + a.starts[seqIdx],
            a.records.begin() + a.starts[seqIdx + 1u]);
        r::NoCdAnimationController player(std::move(recs));
        player.start();
        e.animationAsset = asset;
        e.animationSequence = seqIdx;
        e.animation = player.state();
      }
    }
    // Exact Chaos.exe 0x00569ec1 -> 0x0057b710 -> PlaySpellCastSound(spell):
    // scripted Cure (41) / Blood Lust (42) traps emit cast audio at target.
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::cast, spell, trapAttacker, 0u,
            tgt.ai.position});
    return true;
  }

  const auto &sp = s.spells.at(spell);
  const auto &meta = spellMetaFor(s, spell);
  const bool friendlySpell = (cat == cs::NativeSpellCategory::allyBuff);
  const unsigned effSource = friendlySpell ? 0u : trapAttacker;
  const unsigned effOwner =
      friendlySpell ? 0u : static_cast<unsigned>(std::max(0, trapOwner));
  const unsigned effTarget = targetActorSlot.value_or(UINT32_MAX);

  cs::NativeExtendedEffect ex;
  ex.source = effSource;
  ex.target = effTarget;
  ex.owner = effOwner;
  ex.origin = srcCell;
  ex.aim = (effTarget < c.world.creatures.size())
               ? c.world.creatures.at(effTarget).ai.position
               : targetCell;
  ex.radius = std::max(1u, meta.radius > 0 ? meta.radius : desc.defaultRadius);
  ex.damage = meta.damage > 0 ? meta.damage : sp.magnitude;
  ex.strength = meta.strength > 0 ? meta.strength : sp.magnitude;

  const unsigned pe32Delivery = cs::pe32SpellCastDeliveryType(spell, effSource, effTarget);
  if (pe32Delivery != 0u) {
    e.extended = std::move(ex);
    if (initCastDeliveryFlight(c, profile, s, e, pe32Delivery, true)) {
      if (s.economy.originalRules) {
        const unsigned minOrd =
            (spell == 62u || spell == 89u) ? 0u : (spell == 35u ? 1u : 2u);
        e.placement.parameters[kPe32FireClusterOrdParam] =
            assignPe32FireClusterLowOrd(s, slot, c.native.tick, minOrd,
                                        &c.native.projectiles);
        e.placement.parameters[kPe32CastPoolUsedParam] =
            pe32DynamicEffectPoolContiguousPrefix(s, c.native.tick);
      }
      return true;
    }
    if (activateExtendedSpellPayload(s, e) &&
        validateAndDropFireAnchor(c, profile, e) &&
        validateTotemPlacementAndClearHazards(c, profile, s, e) &&
        snapGroundSpellAnchor25(c, profile, e)) {
      if (spell == 78u && s.economy.originalRules && c.native.tick <= 12u && e.extended) {
        // Exact Chaos.exe 0x0049cdb0: while t=1 EVT spawn effects occupy lower slots,
        // ET 30 allocates above slot 0 so ET 52 recycles slot 0 and skips 1 tick (+29t vs +28t).
        ++e.extended->pulseCounter;
        ++e.extended->remainingTicks;
      }
      if (desc.kind == Pe32SpellHandlerKind::gooeyBlob && e.extended)
        expandGooeyBlob2x2Footprint(c, profile, *e.extended);
      return true;
    }
    e.active = false;
    e.extended.reset();
    return true;
  }

  if (cat == cs::NativeSpellCategory::lightning) {
    configureLightningEffect(c, profile, desc, sp, ex,
                             spell == 72u ? &e.placement : nullptr);
    if (spell == 72u)
      e.placement.type = 21u; // Exact ET 21 LIGHTNING
    if (spell == 72u || spell == 87u) {
      const m::Cell thunderPos = (spell == 87u) ? ex.origin : ex.aim;
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue, 903u,
              effSource, spell, thunderPos});
      triggerPe32ElectricShock(c, profile, ex.target, spell);
      if (s.economy.originalRules && spell == 72u && ex.target == UINT32_MAX)
        applyPe32LightningGooeyCounterAtSpawn(c, profile, s, ex.aim);
    }
    e.extended = std::move(ex);
    if (s.economy.originalRules) {
      e.placement.parameters[kPe32FireClusterOrdParam] =
          assignPe32FireClusterLowOrd(s, slot, c.native.tick, 1u, &c.native.projectiles);
    }
    return true;
  }

  if (cat == cs::NativeSpellCategory::bombardment) {
    configureBombardmentEffect(desc, sp, ex);
    if (s.economy.originalRules) {
      // Exact Chaos.exe 0x0049cdb0: if an active Fire cluster detonated behind a
      // prior BlastWave cloud (units[1] > 0) and that prior cloud has since expired,
      // new bombardment casts recycle a free slot strictly below Fire tile 0 (ord 1023 -> 0).
      unsigned bombardOrd = 0u;
      bool liveLease = false;
      for (const auto &lease : s.blastPoolLeases) {
        for (unsigned dt = 0u; dt < lease.expireHistogram.size(); ++dt) {
          if (lease.expireHistogram[dt] > 0u && lease.startTick + dt > c.native.tick) {
            liveLease = true;
            break;
          }
        }
        if (liveLease)
          break;
      }
      for (unsigned efIdx = 0u; efIdx < s.effects.size(); ++efIdx) {
        auto &ef = s.effects[efIdx];
        if (ef.active && ef.extended && ef.spell == 58u &&
            ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
            ef.extended->hopsRemaining == 64u && ef.extended->damage > 0 &&
            !ef.extended->trailCells.empty()) {
          if (!hasActivePe32BlastCloud(s) && !liveLease && ef.placement.units[1] > 0u) {
            --ef.placement.units[1];
            bombardOrd = 1023u;
            break;
          }
          if (slot < efIdx) {
            unsigned siblingLowPlug = 0u;
            for (const auto &sib : s.effects) {
              if (sib.active && sib.extended && sib.spell == 58u &&
                  sib.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
                  sib.extended->hopsRemaining == 64u &&
                  sib.extended->radius > 0u && sib.extended->appliedCount < 16u) {
                siblingLowPlug += sib.extended->radius;
              }
            }
            bombardOrd = (siblingLowPlug > 0u) ? std::min(siblingLowPlug, 1022u) : 1023u;
            break;
          }
        }
      }
      e.placement.parameters[kPe32FireClusterOrdParam] =
          bombardOrd != 0u
              ? bombardOrd
              : allocatePe32FireClusterOrd(s, c.native.tick, 2u, &c.native.projectiles);
    }
    e.extended = std::move(ex);
    return true;
  }

  e.extended = std::move(ex);
  if (activateExtendedSpellPayload(s, e) &&
      validateAndDropFireAnchor(c, profile, e) &&
      snapGroundSpellAnchor25(c, profile, e))
    return true;
  e.active = false;
  e.extended.reset();
  return true;
}

} // namespace mnm::encounter
