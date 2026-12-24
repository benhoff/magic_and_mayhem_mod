#include "spell_catalog_internal.hpp"
#include "../../reconstruction/animation/controller.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_regional_graph.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace mnm::encounter::spell_detail {

struct SpecialSummonSelection {
  bool valid = false;
  unsigned speciesType = 0u;
  bool prefersCorpse = false;
  int lifespanTicks = 0;
  bool cloneWizard = false;
};

using SpecialSummonSelectFn = SpecialSummonSelection (*)(
    cs::Continuation &c, const Profile &profile,
    cs::NativeWizardState &s, unsigned target);

SpecialSummonSelection selectIllusionSpecies(cs::Continuation &c,
                                             const Profile &profile,
                                             cs::NativeWizardState &,
                                             unsigned target) {
  if (target >= c.world.creatures.size() || !living(c.world.creatures.at(target)))
    return {};
  const auto &tgt = c.world.creatures.at(target);
  const unsigned targetSpecies = tgt.ai.type;
  if (profile.dynamicSpecies.count(targetSpecies) != 0)
    return {true, targetSpecies, false, int(pe32SpellDescriptor(86u).defaultDuration), false};
  if (m::isWizardKind(tgt.ai.kind))
    return {true, targetSpecies, false, int(pe32SpellDescriptor(86u).defaultDuration), true};
  return {true, profile.dynamicSpecies.begin()->first, false,
          int(pe32SpellDescriptor(86u).defaultDuration), false};
}

SpecialSummonSelection selectRaiseDeadSpecies(cs::Continuation &c,
                                              const Profile &profile,
                                              cs::NativeWizardState &,
                                              unsigned) {
  // Exact Chaos.exe 0x0048c763: draws from world simulation PRNG (0x006e1ac8 = c.native.random).
  const unsigned rolled = game::pe32RollRaiseDeadSpecies(m::nextRandom(c.native.random));
  if (profile.dynamicSpecies.count(rolled) != 0)
    return {true, rolled, true, 0};
  for (unsigned undeadId : {game::kPe32SpeciesSkeleton, game::kPe32SpeciesZombie,
                            game::kPe32SpeciesWraith}) {
    if (profile.dynamicSpecies.count(undeadId) != 0)
      return {true, undeadId, true, 0};
  }
  return {true, profile.dynamicSpecies.begin()->first, true, 0};
}

const std::array<SpecialSummonSelectFn, kHandlerKindCount> &
specialSummonSelectTable() {
  static const auto table = [] {
    std::array<SpecialSummonSelectFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::illusion)] = &selectIllusionSpecies;
    t[kindIdx(Pe32SpellHandlerKind::raiseDead)] = &selectRaiseDeadSpecies;
    return t;
  }();
  return table;
}

void configureLightningEffect(const Pe32SpellDescriptor &desc,
                              const cs::NativeWizardSpell &sp,
                              cs::NativeExtendedEffect &ex) {
  ex.kind = cs::NativeExtendedEffectKind::lightning;
  if (desc.kind == Pe32SpellHandlerKind::lightning) {
    // Chaos.exe SPELL_72 Lightning descends for 6 ticks before striking on t+6
    // and morphing into SPELL_58 Fire (0x0048dc89..0x0048dd6a).
    ex.remainingTicks = 7u;
    ex.pulseInterval = desc.pulseInterval;
    ex.hopsRemaining = 1u;
  } else if (desc.kind == Pe32SpellHandlerKind::chainLightning) {
    // Chaos.exe SPELL_87 Chain Lightning (0x0048dd6f -> 0x0048f120 -> 0x0048f3cd):
    // Primary bolt strikes at cast+5 ticks; each bounce arrives +6 ticks later
    // with damage decayed by SPELL[87].DamageDecay (10) until damage <= 2.
    ex.remainingTicks = 64u;
    ex.pulseInterval = 6u;
    ex.hopsRemaining = 20u;
  } else {
    ex.remainingTicks = unsigned(std::max(3, sp.duration > 0 ? sp.duration : int(desc.defaultDuration)));
    ex.pulseInterval = desc.pulseInterval;
    ex.hopsRemaining = 1u;
  }
  ex.pulseCounter = 0u;
}

void configureBombardmentEffect(const Pe32SpellDescriptor &desc,
                                const cs::NativeWizardSpell &sp,
                                cs::NativeExtendedEffect &ex) {
  ex.kind = cs::NativeExtendedEffectKind::bombardment;
  const int rawDur = sp.duration > 0 ? sp.duration : int(desc.defaultDuration);
  ex.remainingTicks = unsigned(std::clamp(rawDur, int(desc.minDuration), int(desc.maxDuration)));
  ex.pulseInterval = desc.pulseInterval;
  ex.pulseCounter = 0u;
}


void setCastDeliveryPlacement(const cs::Continuation &c,
                              cs::NativeWizardEffect &e, int fx, int fy, int fz,
                              std::array<int, 3> startFine,
                              std::array<int, 3> endFine, int arcPeakZ) {
  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const unsigned uFx = unsigned(wrapCoord(fx, spanFx));
  const unsigned uFy = unsigned(wrapCoord(fy, spanFy));
  const unsigned uFz = unsigned(std::clamp(fz, 0, maxFz));
  const unsigned cx = uFx >> 5;
  const unsigned cy = uFy >> 5;
  const unsigned cz = uFz >> 4;
  auto &p = e.placement;
  p.active = true;
  p.initialized = true;
  p.type = e.extended ? e.extended->hopsRemaining : 6u;
  p.units = {uFx, uFy, uFz};
  p.position = {cx, cy, cz};
  p.cell = (cz * unsigned(dims.y) + cy) * unsigned(dims.x) + cx;
  p.parameters[0] = unsigned(wrapCoord(startFine[0], spanFx));
  p.parameters[1] = unsigned(wrapCoord(startFine[1], spanFy));
  p.parameters[2] = unsigned(std::clamp(startFine[2], 0, maxFz));
  p.parameters[3] = unsigned(wrapCoord(endFine[0], spanFx));
  p.parameters[4] = unsigned(wrapCoord(endFine[1], spanFy));
  p.parameters[5] = unsigned(std::clamp(endFine[2], 0, maxFz));
  p.parameters[6] = unsigned(std::max(0, arcPeakZ));
}

bool initCastDeliveryFlight(const cs::Continuation &c,
                            const Profile &profile,
                            const cs::NativeWizardState &s,
                            cs::NativeWizardEffect &e,
                            unsigned deliveryType,
                            bool useOriginCell) {
  if (!e.extended || deliveryType == 0u)
    return false;
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  std::array<int, 3> startFine{
      wrapCoord(ex.origin.x * 32 + 16, spanFx),
      wrapCoord(ex.origin.y * 32 + 16, spanFy),
      std::clamp(ex.origin.z * 16 + 16, 0, maxFz)};
  if (!useOriginCell && ex.source < c.world.creatures.size()) {
    const auto &caster = c.world.creatures.at(ex.source);
    startFine = {wrapCoord(caster.finePosition.x + 16, spanFx),
                 wrapCoord(caster.finePosition.y + 16, spanFy),
                 std::clamp(caster.finePosition.z + 16, 0, maxFz)};
  }
  std::array<int, 3> endFine{
      wrapCoord(ex.aim.x * 32 + 16, spanFx),
      wrapCoord(ex.aim.y * 32 + 16, spanFy),
      std::clamp(ex.aim.z * 16 + 16, 0, maxFz)};
  if (spellTracksTargetActor(e.spell) && ex.target < c.world.creatures.size() &&
      living(c.world.creatures.at(ex.target))) {
    const auto &tgt = c.world.creatures.at(ex.target);
    const int tAimXY = (e.spell == 44u && tgt.aimXY > 0) ? int(tgt.aimXY) : 16;
    endFine = {wrapCoord(tgt.finePosition.x + tAimXY, spanFx),
               wrapCoord(tgt.finePosition.y + tAimXY, spanFy),
               std::clamp(tgt.finePosition.z + 16, 0, maxFz)};
  }
  const int dxFine = game::pe32TorusSignedDelta(endFine[0], startFine[0], spanFx);
  const int dyFine = game::pe32TorusSignedDelta(endFine[1], startFine[1], spanFy);
  const double distFine = std::hypot(double(dxFine), double(dyFine));
  if (distFine < 16.0)
    return false;
  const auto &sp = s.spells.at(e.spell);
  const int speed = std::clamp(sp.speed > 0 ? sp.speed : 20, 10, 48);
  unsigned travelTicks =
      unsigned(std::clamp(int(deliveryType == 7u && e.spell != 86u && e.spell != 89u
                                  ? std::ceil(distFine / double(speed))
                                  : std::lround(distFine / double(speed))),
                          2, 20));
  if (e.spell == 44u && deliveryType == 7u && s.economy.originalRules) {
    travelTicks = unsigned(std::clamp(
        int(std::ceil(distFine / std::max(1.0, double(speed - 3)))),
        2, 20));
  } else if (e.spell == 35u) {
    // Exact Chaos.exe SPELL_35 Tangle Vine THROWCAST (Speed=20): arrives at t+7 (tick 13).
    travelTicks = unsigned(std::clamp(int(std::lround(distFine / 20.0)) + 1, 2, 20));
  } else if ((e.spell == 58u || e.spell == 69u || e.spell == 33u) &&
             deliveryType == 6u && s.economy.originalRules &&
             !c.native.cells.empty() && dims.x > 0 && dims.y > 0 && dims.z > 0) {
    // Exact Chaos.exe 0x00488440 -> 0x0048dc0f / 0x0048d85b / 0x0048d92f (THROWCAST):
    // Simulate the ballistic orb with pe32SolveBallisticThrowVelocity + Pe32Ray3D to
    // recover exact flight duration (and for SPELL_58 Fire / SPELL_33 Gooey Blob, the
    // actual impact cell so mid-air obstacles like Totems intercept the arc).
    const std::int32_t casterZ =
        (!useOriginCell && ex.source < c.world.creatures.size())
            ? std::clamp(c.world.creatures.at(ex.source).finePosition.z +
                             int(c.world.creatures.at(ex.source).height) * 8,
                         0, maxFz)
            : startFine[2];
    const game::Pe32IntVec3 bOrigin{startFine[0], startFine[1], casterZ};
    // Exact Chaos.exe 0x0057b9eb..0x0057ba26: when targeting a living creature,
    // aim at (fine.x + width*16, fine.y + width*16, fine.z + height*8); otherwise
    // aim at ground tile center (aim.z*16 + 8).
    game::Pe32IntVec3 bAim{
        endFine[0], endFine[1],
        std::clamp(ex.aim.z * 16 + 8, 0, maxFz)};
    if (ex.target < c.world.creatures.size() &&
        living(c.world.creatures.at(ex.target))) {
      const auto &tgt = c.world.creatures.at(ex.target);
      const int aimXY = tgt.aimXY > 0 ? tgt.aimXY : int(tgt.width) * 16;
      const int aimZ = tgt.aimZ > 0 ? tgt.aimZ : int(tgt.height) * 8;
      bAim = {
          wrapCoord(tgt.finePosition.x + aimXY, spanFx),
          wrapCoord(tgt.finePosition.y + aimXY, spanFy),
          std::clamp(tgt.finePosition.z + aimZ, 0, maxFz)};
    }
    const std::size_t terrainCount = profile.native.terrain.size();
    auto voxelProbe = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                          std::int32_t vx, std::int32_t vy,
                          std::int32_t vz) -> bool {
      if (tz < 0 || tz >= dims.z)
        return true;
      const int wx = wrapCoord(tx, dims.x);
      const int wy = wrapCoord(ty, dims.y);
      const std::size_t idx =
          (std::size_t(tz) * std::size_t(dims.y) + std::size_t(wy)) *
              std::size_t(dims.x) +
          std::size_t(wx);
      if (idx >= c.native.cells.size())
        return false;
      const auto &cell = c.native.cells[idx];
      if (cell.kind == 0u || cell.kind >= terrainCount)
        return false;
      game::Pe32VoxelMask32 mask{};
      for (std::size_t i = 0u; i < 32u; ++i)
        mask[i] = std::to_integer<std::uint8_t>(profile.native.terrain[cell.kind].unknown_00[i]);
      return game::pe32IsTerrainVoxelSolid(mask, vx & 7, vy & 7, vz & 3);
    };
    const auto sol = game::pe32SolveBallisticThrowVelocity(
        bOrigin, bAim, speed, dims.x, dims.y, dims.z, voxelProbe, true,
        game::kPe32BallisticGravity);
    if (sol.clear || sol.vx != 0.0f || sol.vy != 0.0f || sol.vz != 0.0f) {
      std::int32_t x = bOrigin.x, y = bOrigin.y, z = bOrigin.z;
      m::Cell prevCell{x >> 5, y >> 5, z >> 4};
      m::Cell curCell = prevCell;
      bool hit = false;
      unsigned hitFrame = 5u;
      for (std::int32_t frame = 1; frame <= 40 && !hit; ++frame) {
        const auto arc = game::pe32EvalBallisticArcStep(
            bOrigin, sol.vx, sol.vy, sol.vz, frame, dims.z);
        if (arc.outOfZBounds) {
          hitFrame = unsigned(frame);
          hit = true;
          break;
        }
        const std::int32_t nx = wrapCoord(arc.nextSubPos.x, spanFx);
        const std::int32_t ny = wrapCoord(arc.nextSubPos.y, spanFy);
        const std::int32_t nz = arc.nextSubPos.z;
        std::int32_t dummy = 0;
        auto ray = game::Pe32Ray3D::init(x, y, z, nx, ny, nz, dims.x, dims.y, 32, &dummy);
        for (unsigned st = 0u; st < 128u; ++st) {
          if (x == nx && y == ny && z == nz)
            break;
          ray.step(x, y, z, dummy);
          x = wrapCoord(x, spanFx);
          y = wrapCoord(y, spanFy);
          if (z < 0 || z >= dims.z * 16) {
            hitFrame = unsigned(frame);
            hit = true;
            break;
          }
          const m::Cell nextC{x >> 5, y >> 5, z >> 4};
          if (!(nextC == curCell)) {
            prevCell = curCell;
            curCell = nextC;
          }
          if (voxelProbe(curCell.x, curCell.y, curCell.z, (x >> 2) & 7,
                         (y >> 2) & 7, (z >> 2) & 3)) {
            hitFrame = unsigned(frame);
            hit = true;
            break;
          }
          // Exact Chaos.exe 0x00488440: THROWCAST orb also collides with living
          // non-caster creature hitboxes along the flight ray.
          if (e.spell == 33u && curCell.z >= 0 && curCell.z < dims.z) {
            const std::size_t cIdx =
                (std::size_t(curCell.z) * std::size_t(dims.y) +
                 std::size_t(curCell.y)) *
                    std::size_t(dims.x) +
                std::size_t(curCell.x);
            if (cIdx < c.native.cells.size() &&
                c.native.cells[cIdx].occupant != 0xffffu) {
              const unsigned occSlot = unsigned(c.native.cells[cIdx].occupant - 1u);
              if (occSlot < c.world.creatures.size() && occSlot != ex.source) {
                const auto &occ = c.world.creatures[occSlot];
                if (living(occ)) {
                  const int odx =
                      game::pe32TorusSignedDelta(x, occ.finePosition.x, spanFx);
                  const int ody =
                      game::pe32TorusSignedDelta(y, occ.finePosition.y, spanFy);
                  const int odz = z - occ.finePosition.z;
                  const auto hb = game::Pe32CreatureHitbox::init(
                      int(occ.height), occ.width == 2u);
                  if (hb.contains(odx, ody, odz)) {
                    curCell = occ.ai.position;
                    hitFrame = unsigned(frame);
                    hit = true;
                    break;
                  }
                }
              }
            }
          }
        }
      }
      if (hit) {
        travelTicks = std::clamp(hitFrame, 2u, 40u);
        if (e.spell == 58u) {
          ex.aim = prevCell;
        } else if (e.spell == 33u && !(curCell == ex.aim)) {
          // Exact Chaos.exe 0x0048d92f: if ballistic arc hits a mid-air obstacle
          // (e.g. Totem pillar at z=9), Gooey Blob lands on that obstacle cell.
          ex.aim = curCell;
          ex.trailCells = {curCell};
        }
      }
    }
  } else if (e.spell == 46u) {
    // Exact Chaos.exe 0x0057c0f3 (SPELL_46 Gorgon Stare, DeliveryType 3 -> EffectType 0x1e):
    // fixed 10-tick target-link phase + 17-tick EffectType 0x43 (-1 overlap) = 26 ticks total
    // regardless of target distance/footprint (matches Redcap t=6->32 and 2x2 Troll t=8->34).
    travelTicks = 10u;
  } else if (e.spell == 75u) {
    // Exact Chaos.exe SPELL_75 Tornado THROWCAST ballistic arc arrival (+1 tick).
    travelTicks = std::min(20u, travelTicks + 1u);
  } else if ((e.spell == 86u || e.spell == 89u) && travelTicks > 2u)
    travelTicks -= 1u; // Exact Chaos.exe LOF_STRAIGHTCAST target-body hit timing (t+4 -> tick 10)
  const int arcPeakZ =
      deliveryType == 6u
          ? std::clamp(int(std::lround(distFine * 0.05)), 4, 10)
          : 0;
  ex.kind = cs::NativeExtendedEffectKind::castDelivery;
  ex.hopsRemaining = deliveryType;
  ex.pulseInterval = travelTicks;
  ex.pulseCounter = 0u;
  ex.remainingTicks = travelTicks + 1u;
  ex.trailCells.clear();
  ex.trailCells.push_back(ex.origin);
  setCastDeliveryPlacement(c, e, startFine[0], startFine[1], startFine[2],
                           startFine, endFine, arcPeakZ);
  return true;
}

bool activateExtendedSpellPayload(const cs::NativeWizardState &s,
                                  cs::NativeWizardEffect &e) {
  if (!e.extended)
    return false;
  auto &ex = *e.extended;
  const unsigned spell = e.spell;
  const auto &desc = pe32SpellDescriptor(spell);
  const auto &sp = s.spells.at(spell);
  const auto cat = desc.category;
  e.placement = {};
  ex.hopsRemaining = 0u;
  ex.pulseCounter = 0u;
  ex.resolved = false;
  ex.appliedCount = 0u;

  if (cat == cs::NativeSpellCategory::allyBuff ||
      cat == cs::NativeSpellCategory::enemyDebuff ||
      cat == cs::NativeSpellCategory::sacrifice) {
    ex.kind = cat == cs::NativeSpellCategory::allyBuff
                  ? cs::NativeExtendedEffectKind::targetedBuff
                  : cs::NativeExtendedEffectKind::targetedDebuff;
    if (desc.warmupTicks > 0u) {
      ex.pulseCounter = desc.warmupTicks - 1u;
      ex.remainingTicks = desc.warmupTicks + 1u;
    } else {
      ex.remainingTicks = 2u;
    }
    ex.pulseInterval = 1u;
    ex.trailCells.clear();
    return true;
  }

  if (desc.kind == Pe32SpellHandlerKind::superFireball) {
    // Exact Chaos.exe 0x0048b306 -> 0x0049f5c0 -> 0x004a02e0:
    // 19x19x19 3D BlastWave spawns delayed EffectType 0x2c cells that play 9-tick
    // EffectType 0x2d animation before applying 0x00514860 fire blast damage.
    ex.kind = cs::NativeExtendedEffectKind::persistentZone;
    ex.strength = sp.duration > 0 ? sp.duration : int(desc.defaultDuration);
    ex.remainingTicks = 26u;
    ex.pulseInterval = 1u;
    ex.pulseCounter = 0u;
    ex.trailCells.clear();
    ex.trailCells.push_back(ex.aim);
    return true;
  }

  if (cat == cs::NativeSpellCategory::areaHazard) {
    ex.kind = cs::NativeExtendedEffectKind::persistentZone;
    const int rawDur = sp.duration > 0 ? sp.duration : int(desc.defaultDuration);
    ex.remainingTicks = unsigned(std::clamp(
        rawDur * int(desc.durationScale), int(desc.minDuration), int(desc.maxDuration)));
    if (desc.warmupTicks > 0u)
      ex.remainingTicks = std::max(ex.remainingTicks, desc.warmupTicks + 2u);
    ex.pulseInterval = desc.pulseInterval;
    // Delivery tick is tick 0 of the warmup animation, so decrementing
    // warmupTicks - 1 times fires the first active pulse at t + warmupTicks.
    ex.pulseCounter = desc.warmupTicks > 0u ? desc.warmupTicks - 1u : 0u;
    ex.trailCells.clear();
    ex.trailCells.push_back(ex.aim);
    return true;
  }

  if (cat == cs::NativeSpellCategory::totem) {
    ex.kind = cs::NativeExtendedEffectKind::totem;
    const int rawDur = sp.duration > 0 ? sp.duration : int(desc.defaultDuration);
    ex.remainingTicks = unsigned(std::clamp(
        rawDur * int(desc.durationScale), int(desc.minDuration), int(desc.maxDuration)));
    ex.pulseInterval = desc.pulseInterval;
    ex.pulseCounter = desc.warmupTicks > 0u ? desc.warmupTicks - 1u : 0u;
    ex.trailCells.clear();
    ex.trailCells.push_back(ex.aim);
    return true;
  }

  if (cat == cs::NativeSpellCategory::terrain) {
    ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
    const int rawDur = sp.duration > 0 ? sp.duration : int(desc.defaultDuration);
    ex.remainingTicks = unsigned(std::clamp(
        rawDur * int(desc.durationScale), int(desc.minDuration), int(desc.maxDuration)));
    if (desc.warmupTicks > 0u) {
      ex.pulseCounter = desc.warmupTicks - 1u;
      ex.remainingTicks = std::max(ex.remainingTicks, desc.warmupTicks + 1u);
    }
    ex.pulseInterval = desc.pulseInterval;
    ex.trailCells.clear();
    return true;
  }
  return false;
}

void markFireCellHazardFlags(cs::Continuation &c, const Profile &profile,
                             m::Cell fc) {
  // Exact Chaos.exe 0x00495135..0x004951f8 (Effect::Init(0x0e) Fire):
  // Always mark (fc.x, fc.y, fc.z) with map-cell hazard bit 0x10.
  // Only when terrain[cell(fc).kind].classification_94 == 16 (ground/floor) AND
  // cell(fc.x, fc.y, fc.z + 1) is air (kind == 0) or has classification_94 != 16,
  // also mark (fc.x, fc.y, fc.z + 1) with 0x10. Vertical foliage/tree voxels
  // (classification_94 != 16) MUST NOT pre-mark z+1 or BlastWave cannot ignite them!
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.native.cells.empty())
    return;
  if (fc.x < 0 || fc.x >= dims.x || fc.y < 0 || fc.y >= dims.y ||
      fc.z < 0 || fc.z >= dims.z)
    return;
  const std::size_t idx =
      (std::size_t(fc.z) * std::size_t(dims.y) + std::size_t(fc.y)) *
          std::size_t(dims.x) +
      std::size_t(fc.x);
  if (idx >= c.native.cells.size())
    return;
  c.native.cells[idx].flags |= 0x10u;
  const std::uint16_t baseKind = c.native.cells[idx].kind;
  const bool baseIsGround16 =
      baseKind != 0u && baseKind < profile.native.terrain.size() &&
      profile.native.terrain[baseKind].classification_94 == 16;
  if (!baseIsGround16 || fc.z + 1 >= dims.z)
    return;
  const std::size_t aboveIdx =
      (std::size_t(fc.z + 1) * std::size_t(dims.y) + std::size_t(fc.y)) *
          std::size_t(dims.x) +
      std::size_t(fc.x);
  if (aboveIdx >= c.native.cells.size())
    return;
  const std::uint16_t aboveKind = c.native.cells[aboveIdx].kind;
  const bool aboveIsGround16 =
      aboveKind != 0u && aboveKind < profile.native.terrain.size() &&
      profile.native.terrain[aboveKind].classification_94 == 16;
  if (!aboveIsGround16)
    c.native.cells[aboveIdx].flags |= 0x10u;
}

void clearFireHazardFlags(cs::Continuation &c, const Profile &profile,
                          const cs::NativeWizardEffect &expiring) {
  if (!expiring.extended || expiring.spell != 58u)
    return;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.native.cells.empty())
    return;
  const auto &ex = *expiring.extended;
  auto coveredByOtherFire = [&](int x, int y, int z) -> bool {
    if (!c.native.wizards)
      return false;
    for (const auto &other : c.native.wizards->effects) {
      if (&other == &expiring || !other.active || other.spell != 58u ||
          !other.extended ||
          other.extended->kind != cs::NativeExtendedEffectKind::persistentZone) {
        continue;
      }
      const auto &oex = *other.extended;
      if (!oex.trailCells.empty()) {
        for (const auto &tc : oex.trailCells) {
          if (tc.x == x && tc.y == y && (z == tc.z || z == tc.z + 1))
            return true;
        }
      } else if (oex.aim.x == x && oex.aim.y == y &&
                 (z == oex.aim.z || z == oex.aim.z + 1)) {
        return true;
      }
    }
    return false;
  };
  auto clearOne = [&](m::Cell fc) {
    if (fc.x < 0 || fc.x >= dims.x || fc.y < 0 || fc.y >= dims.y)
      return;
    for (int dz = 0; dz <= 1; ++dz) {
      const int z = fc.z + dz;
      if (z < 0 || z >= dims.z)
        continue;
      if (profile.waterLevel > 0u && z < int(profile.waterLevel))
        continue;
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(fc.y)) *
              std::size_t(dims.x) +
          std::size_t(fc.x);
      if (idx >= c.native.cells.size())
        continue;
      const unsigned kind = c.native.cells[idx].kind;
      if (kind < profile.native.terrain.size() &&
          (profile.native.terrain[kind].flags_b0 & 2u) != 0u) {
        continue;
      }
      if (!coveredByOtherFire(fc.x, fc.y, z))
        c.native.cells[idx].flags &= static_cast<std::uint16_t>(~0x10u);
    }
  };
  if (!ex.trailCells.empty()) {
    for (const auto &fc : ex.trailCells)
      clearOne(fc);
  } else {
    clearOne(ex.aim);
  }
}

bool validateAndDropFireAnchor(cs::Continuation &c, const Profile &profile,
                               cs::NativeWizardEffect &e) {
  if (!e.extended)
    return true;
  const auto &desc = pe32SpellDescriptor(e.spell);
  if (desc.kind != Pe32SpellHandlerKind::fireTile)
    return true;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 1 || c.native.cells.empty())
    return true;
  auto &ex = *e.extended;
  auto probeCell = [&](std::int32_t x, std::int32_t y,
                       std::int32_t z) -> game::Pe32FirePlacementCellInfo {
    game::Pe32FirePlacementCellInfo info;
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
    info.cellFlags = cell.flags;
    info.burnTime = terrainBurnTimeC4(profile, cell.kind);
    if (cell.kind < profile.native.terrain.size())
      info.flagsB0 = profile.native.terrain[cell.kind].flags_b0;
    return info;
  };
  const auto res = game::pe32ValidateAndDropFirePlacement(
      {ex.aim.x, ex.aim.y, ex.aim.z}, {dims.x, dims.y, dims.z},
      static_cast<std::int32_t>(profile.waterLevel), probeCell);
  if (!res.valid)
    return false;
  ex.aim = {res.landedCell.x, res.landedCell.y, res.landedCell.z};
  if (!ex.trailCells.empty())
    ex.trailCells[0] = ex.aim;
  else
    ex.trailCells.push_back(ex.aim);
  markFireCellHazardFlags(c, profile, ex.aim);
  return true;
}

bool validateTotemPlacementAndClearHazards(cs::Continuation &c, const Profile &profile,
                                           cs::NativeWizardState &s,
                                           cs::NativeWizardEffect &e) {
  if (!e.extended || !s.economy.originalRules)
    return true;
  const auto spec = game::pe32TotemPillarSpec(e.spell);
  if (!spec.valid)
    return true;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 1 || c.native.cells.empty())
    return true;
  auto &ex = *e.extended;
  if (ex.aim.x < 0 || ex.aim.x >= dims.x || ex.aim.y < 0 || ex.aim.y >= dims.y ||
      ex.aim.z < 0 || ex.aim.z >= dims.z)
    return false;
  auto cellAt = [&](int x, int y, int z) -> const cs::NativeGeometryCell * {
    if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
      return nullptr;
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
        std::size_t(x);
    return idx < c.native.cells.size() ? &c.native.cells[idx] : nullptr;
  };
  const auto *baseCell = cellAt(ex.aim.x, ex.aim.y, ex.aim.z);
  const auto *belowCell = cellAt(ex.aim.x, ex.aim.y, ex.aim.z - 1);
  if (!baseCell)
    return false;
  bool baseHasCreature = false;
  for (const auto &a : c.world.creatures) {
    if (!living(a))
      continue;
    if (a.ai.position.x == ex.aim.x && a.ai.position.y == ex.aim.y &&
        a.ai.position.z == ex.aim.z) {
      baseHasCreature = true;
      break;
    }
  }
  const auto isClearAirAtZ = [&](std::int32_t z) -> bool {
    const auto *cell = cellAt(ex.aim.x, ex.aim.y, z);
    if (!cell)
      return false;
    if ((cell->flags & 0x4000u) != 0u)
      return false;
    if (cell->kind != 0u &&
        (cell->kind >= profile.native.terrain.size() ||
         (profile.native.terrain[cell->kind].flags_b0 & 1u) == 0u))
      return false;
    for (const auto &a : c.world.creatures) {
      if (living(a) && a.ai.position.x == ex.aim.x && a.ai.position.y == ex.aim.y &&
          a.ai.position.z == z)
        return false;
    }
    return true;
  };
  // Exact Chaos.exe 0x004915d0 (Effect::CanPlaceTotem):
  //   1. 1x1 Map::CanPlace(x, y, z, {1, 1, 0, 0}) via 0x004f4330.
  //   2. Support tile check (allows air, non-totem, or the 5 base tiles; rejects upper slices).
  //   3. 8-neighbor dz in [-8..+7] adjacent totem tile [0x14d..0x16e] exclusion.
  const bool wrapToroidal = profile.navigationSeal.empty();
  cs::NativeCreatureGeometry geom(c, profile.native);
  const auto mh = geom.movement();
  r::CreatureMovementParameters p1x1{};
  p1x1.type_0c = 1;
  p1x1.type_08 = 1;
  const bool canPlace1x1 =
      mh.record({ex.aim.x, ex.aim.y, ex.aim.z}, p1x1) != 0u;
  const auto tileIdAt = [&](std::int32_t x, std::int32_t y,
                            std::int32_t z) -> std::uint16_t {
    const auto *cell = cellAt(x, y, z);
    return cell ? std::uint16_t(cell->kind) : 0u;
  };
  const bool spacingOk = game::pe32CanPlaceTotem(
      {ex.aim.x, ex.aim.y, ex.aim.z}, {dims.x, dims.y, dims.z},
      canPlace1x1, tileIdAt, wrapToroidal);

  const auto check = game::pe32ValidateTotemPlacement(
      e.spell, ex.aim.z, dims.z, baseHasCreature,
      std::uint16_t(baseCell->kind),
      std::uint16_t(belowCell ? belowCell->kind : 0u),
      isClearAirAtZ);
  if (!spacingOk || !check.valid) {
    // Exact Chaos.exe 0x0048e462 / 0x00495aac..0x00495b58 (ET 64 cast-failure refund gates):
    // refund ManaCost << 8 only for valid wizard species {0, 24, 25, 26} when not free/artifact cast.
    const int cost =
        e.spell < s.admission.spells.size() ? int(s.admission.spells[e.spell].cost) : 0;
    const bool casterValid = ex.source < c.world.creatures.size();
    const std::int32_t casterSpecies =
        casterValid ? static_cast<std::int32_t>(c.world.creatures[ex.source].ai.type) : -1;
    const std::uint32_t flag5c = (cost <= 0) ? 4u : 0u;
    const auto failOut = game::pe32EvaluateEffect64CastFailure(
        true, false, casterValid, flag5c, casterSpecies, cost);
    if (failOut.playFailSound) {
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::artifactAudio, failOut.soundId,
              ex.source, 0u, ex.aim});
    }
    if (failOut.manaRefundFp8 > 0u)
      addWizardMana(s, ex.source, failOut.manaRefundFp8);
    return false;
  }
  // Exact Chaos.exe 0x0048fdd0: rising totem cancels overlapping Fire (58) and Gooey Blob (33).
  bool cancelledHazard = false;
  for (auto &other : s.effects) {
    if (&other == &e || !other.active || !other.extended)
      continue;
    if (other.spell != 58u && other.spell != 33u)
      continue;
    auto &oex = *other.extended;
    if (other.spell == 58u && oex.hopsRemaining == 64u) {
      // Multi-tile SPELL_58 Fire BlastWave cluster: extinguish only the overlapping tile(s).
      std::size_t writeIdx = 0u;
      for (std::size_t k = 0u; k < oex.trailCells.size(); ++k) {
        const auto &tc = oex.trailCells[k];
        if (tc.x == ex.aim.x && tc.y == ex.aim.y &&
            std::abs(tc.z - ex.aim.z) <= 1) {
          cancelledHazard = true;
          for (int dz = 0; dz <= 1; ++dz) {
            const int tz = tc.z + dz;
            if (tc.x >= 0 && tc.x < dims.x && tc.y >= 0 && tc.y < dims.y &&
                tz >= 0 && tz < dims.z) {
              const std::size_t idx =
                  (std::size_t(tz) * std::size_t(dims.y) + std::size_t(tc.y)) *
                      std::size_t(dims.x) +
                  std::size_t(tc.x);
              if (idx < c.native.cells.size())
                c.native.cells[idx].flags &= ~0x10u;
            }
          }
          continue;
        }
        if (writeIdx != k) {
          oex.trailCells[writeIdx] = tc;
          if (writeIdx < other.placement.parameters.size() &&
              k < other.placement.parameters.size()) {
            other.placement.parameters[writeIdx] = other.placement.parameters[k];
          }
        }
        ++writeIdx;
      }
      oex.trailCells.resize(writeIdx);
      continue;
    }
    if (oex.aim.x == ex.aim.x && oex.aim.y == ex.aim.y &&
        std::abs(oex.aim.z - ex.aim.z) <= 1) {
      cancelledHazard = true;
      if (other.spell == 58u)
        clearFireHazardFlags(c, profile, other);
      other.active = false;
      other.extended.reset();
    }
  }
  if (cancelledHazard && e.spell == 69u && ex.pulseCounter > 0u) {
    // Exact Chaos.exe EffectManager slot reuse: cancelling an earlier Fire/Blob tile
    // frees a lower slot that ET=33 recycles, so ET=42 allocates above ET=33 and heals
    // on the same tick (7 ticks after ET=32 instead of 8).
    --ex.pulseCounter;
  }
  return true;
}

bool snapGroundSpellAnchor25(cs::Continuation &c, const Profile &profile,
                             cs::NativeWizardEffect &e) {
  if (!e.extended)
    return true;
  const auto &desc = pe32SpellDescriptor(e.spell);
  // Exact Chaos.exe 0x00493530 callers: Judgement (SPELL_81 @ 0x48d5e7) and
  // Terror ground-cast (SPELL_76 @ 0x48e8d9), which always call 0x0048a0c0 first.
  if (desc.kind != Pe32SpellHandlerKind::judgement &&
      desc.kind != Pe32SpellHandlerKind::terror) {
    return true;
  }
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 1)
    return true;
  auto &ex = *e.extended;

  // Exact 0x0049353a -> 0x0048a0c0 Effect::DropToGroundSurface() pre-snap.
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
      {ex.aim.x, ex.aim.y, ex.aim.z}, {dims.x, dims.y, dims.z}, probeDrop);
  if (drop.released)
    return false;
  ex.aim = {drop.landedCell.x, drop.landedCell.y, drop.landedCell.z};
  if (e.placement.active)
    e.placement.units[2] = static_cast<std::uint32_t>(std::max<std::int32_t>(0, drop.fineZ));
  if (!ex.trailCells.empty())
    ex.trailCells[0] = ex.aim;
  else
    ex.trailCells.push_back(ex.aim);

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
      {ex.aim.x, ex.aim.y, ex.aim.z}, {dims.x, dims.y, dims.z}, probeCell,
      wrapToroidal);
  if (snap.found) {
    ex.aim = {snap.snappedCell.x, snap.snappedCell.y, snap.snappedCell.z};
    if (!ex.trailCells.empty())
      ex.trailCells[0] = ex.aim;
    else
      ex.trailCells.push_back(ex.aim);
  }
  // Exact 0x0048e8de..0x0048e8e0 (Terror ground-cast): after DropToGroundSurface +
  // SnapToNearestValidGroundCell25, invoke Effect::StepUpOneZCell (0x004937c0).
  if (desc.kind == Pe32SpellHandlerKind::terror && ex.aim.z + 1 < dims.z &&
      ex.aim.x >= 0 && ex.aim.x < dims.x && ex.aim.y >= 0 && ex.aim.y < dims.y &&
      ex.aim.z >= 0) {
    const std::size_t oldIdx =
        (std::size_t(ex.aim.z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ex.aim.x);
    const std::size_t newIdx =
        (std::size_t(ex.aim.z + 1) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ex.aim.x);
    game::Pe32EffectMapCellLinkState oldLink{};
    game::Pe32EffectMapCellLinkState newLink{};
    std::uint16_t newTileId = 0u;
    if (oldIdx < c.native.cells.size()) {
      oldLink.links8 = c.native.cells[oldIdx].links;
      oldLink.flagsA = c.native.cells[oldIdx].flags;
    }
    if (newIdx < c.native.cells.size()) {
      newLink.links8 = c.native.cells[newIdx].links;
      newLink.flagsA = c.native.cells[newIdx].flags;
      newTileId = c.native.cells[newIdx].kind;
    }
    std::vector<game::Pe32EffectLinkNode> pool(1u);
    oldLink.effectHead = 0u;
    const auto stepUp = game::pe32StepEffectUpOneZCell(
        {ex.aim.x, ex.aim.y, ex.aim.z}, dims.z, 0u, oldLink, newLink, newTileId, pool);
    if (stepUp.stepped) {
      ex.aim = {stepUp.newCell.x, stepUp.newCell.y, stepUp.newCell.z};
      if (e.placement.active)
        e.placement.units[2] = static_cast<std::uint32_t>(std::max<std::int32_t>(0, stepUp.newSubZ));
      if (!ex.trailCells.empty())
        ex.trailCells[0] = ex.aim;
      if (stepUp.linkedNewCell && newIdx < c.native.cells.size()) {
        c.native.cells[newIdx].links = newLink.links8;
        ++c.native.cellEpoch;
      }
    }
  }
  return true;
}

void expandGooeyBlob2x2Footprint(cs::Continuation &c, const Profile &profile,
                                 cs::NativeExtendedEffect &ex) {
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  if (ex.hopsRemaining == game::kPe32GooeyBlob2x2SiblingCount)
    return;
  const bool wrapToroidal = profile.navigationSeal.empty();
  const bool originalRules = c.native.wizards && c.native.wizards->economy.originalRules;
  const int spellStr = pe32SpellDescriptor(33u).defaultStrength;
  for (const auto &a : c.world.creatures) {
    if (!living(a) || a.width != 2u)
      continue;
    // Exact Chaos.exe 0x0048ad20 does not filter wizards/allies/MR when wrapping 2x2 footprints.
    if (!originalRules &&
        (m::isWizardKind(a.ai.kind) || isAllied(c, int(ex.owner), a.ai.owner) ||
         isTargetMagicImmune(c, a.ai.slot, &profile))) {
      continue;
    }
    bool overlaps = false;
    for (int dy = 0; dy < 2 && !overlaps; ++dy) {
      for (int dx = 0; dx < 2 && !overlaps; ++dx) {
        const int fx = wrapToroidal
                           ? wrapCoord(a.ai.position.x + dx, dims.x)
                           : std::clamp(a.ai.position.x + dx, 0, dims.x - 1);
        const int fy = wrapToroidal
                           ? wrapCoord(a.ai.position.y + dy, dims.y)
                           : std::clamp(a.ai.position.y + dy, 0, dims.y - 1);
        for (const auto &tc : ex.trailCells) {
          if (tc.x == fx && tc.y == fy && std::abs(tc.z - a.ai.position.z) <= 1) {
            overlaps = true;
            break;
          }
        }
      }
    }
    if (!overlaps)
      continue;
    // Exact Chaos.exe 0x0048adbf (G02) & 0x0048addb (G03): when 2x2 creature is
    // mid-move (+0x618 != 0), relocate parent blob to active route step route[+0x977].
    bool isMoving = false;
    game::Pe32TileCoord3 routeStep{a.ai.position.x, a.ai.position.y, a.ai.position.z};
    if (a.ai.motion && a.ai.slot < c.actions.segments.size()) {
      const auto &seg = c.actions.segments[a.ai.slot];
      if (seg.cursor < seg.count) {
        const auto &wp = seg.route.at(seg.cursor).position;
        isMoving = true;
        routeStep = {wp.x, wp.y, wp.z};
      }
    }
    const auto wrap = game::pe32EvaluateGooeyBlob2x2Wrap(
        {a.ai.position.x, a.ai.position.y, a.ai.position.z}, a.width,
        ex.hopsRemaining, int(ex.remainingTicks), spellStr,
        {dims.x, dims.y, dims.z}, wrapToroidal, isMoving, routeStep);
    if (!wrap.expanded)
      continue;
    const m::Cell rootCell{wrap.coveredCells[0].x, wrap.coveredCells[0].y, wrap.coveredCells[0].z};
    if (wrap.relocatedParent)
      ex.aim = rootCell;
    // Exact 0x0048af0f (G05) & 0x0048af92 (G07): reserve up to 3 independent sibling
    // EffectType 0x19 slots (breaking early if pool exhausted) and initialize each
    // non-null sibling with decayed duration = parentDur - SpellStrength.
    if (c.native.wizards) {
      auto &ws = *c.native.wizards;
      std::array<unsigned, game::kPe32GooeyBlob2x2SiblingCount> reservedSlots{
          UINT32_MAX, UINT32_MAX, UINT32_MAX};
      unsigned reservedCount = 0u;
      for (unsigned k = 0u; k < game::kPe32GooeyBlob2x2SiblingCount; ++k) {
        unsigned freeSlot = UINT32_MAX;
        for (unsigned si = 0u; si < ws.effects.size(); ++si) {
          if (!ws.effects[si].active) {
            bool alreadyReserved = false;
            for (unsigned r = 0u; r < reservedCount; ++r) {
              if (reservedSlots[r] == si) {
                alreadyReserved = true;
                break;
              }
            }
            if (!alreadyReserved) {
              freeSlot = si;
              break;
            }
          }
        }
        if (freeSlot == UINT32_MAX)
          break; // Exact G05 (0x0048af0f): pool exhausted, break reservation loop.
        reservedSlots[reservedCount++] = freeSlot;
      }
      ex.hopsRemaining = reservedCount;
      const unsigned siblingDur =
          unsigned(std::max<int>(1, wrap.childStrength));
      for (unsigned k = 0u; k < game::kPe32GooeyBlob2x2SiblingCount; ++k) {
        if (reservedSlots[k] == UINT32_MAX)
          break; // Exact G07 (0x0048af92): null sibling pointer terminates init loop early.
        const auto &sc = wrap.coveredCells[k + 1u];
        const m::Cell sibCell{sc.x, sc.y, sc.z};
        auto &sib = ws.effects[reservedSlots[k]];
        const unsigned gen = sib.generation;
        sib = {};
        sib.generation = gen;
        increment(sib.generation);
        sib.active = true;
        sib.spell = 33u;
        cs::NativeExtendedEffect sex = ex;
        sex.aim = sibCell;
        sex.remainingTicks = siblingDur;
        sex.hopsRemaining = game::kPe32GooeyBlob2x2SiblingCount;
        sex.trailCells.clear();
        sex.trailCells.push_back(sibCell);
        sib.extended = std::move(sex);
      }
    }
    for (const auto &cc : wrap.coveredCells) {
      const m::Cell cell{cc.x, cc.y, cc.z};
      if (std::find(ex.trailCells.begin(), ex.trailCells.end(), cell) ==
          ex.trailCells.end()) {
        ex.trailCells.push_back(cell);
      }
    }
    break;
  }
}

} // namespace mnm::encounter::spell_detail

namespace mnm::encounter {
using namespace spell_detail;

bool adjustTeleportDestination(const cs::Continuation &c, const Profile &profile,
                               unsigned actor, m::Cell &destination) {
  auto &mutableC = const_cast<cs::Continuation &>(c);
  cs::NativeCreatureGeometry geometry(mutableC, profile.native);
  const auto &a = c.world.creatures.at(actor);
  if (auto stand = findLegalStandNear(geometry, a, destination,
                                      c.world.dimensions, 6,
                                      profile.navigationSeal.empty())) {
    destination = *stand;
    return true;
  }
  return false;
}

bool dispatchCreatureEffectCallback(
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands &commands,
    unsigned actor, unsigned event,
    cs::model::Cell destination, bool airborneDrop,
    int localOwner) {
  if (actor >= c.world.creatures.size())
    return false;
  // Exact Chaos.exe 0x0051e8d5 (G1): cmp (event - 5), 9; ja 0x0051ec4d.
  if (event < 5u || event > 14u)
    return false;
  auto &a = c.world.creatures[actor];
  switch (event) {
  case 5u:
  case 14u:
    // Exact Chaos.exe 0x0051e8ef (G2): test [ebp+0x7c], eax; check localOwner match;
    // push color 12 (species 13) or 7 (others) via 0x54dad0.
    if (a.block7c != 0u && a.ai.owner == localOwner) {
      pushActorColorBit(c, actor, a.ai.type == 13u ? 12u : 7u);
      return true;
    }
    return false;
  case 8u: {
    // Exact Chaos.exe 0x0051e930: clear +0x8cd, force death/removal (0x51f5e0 + 0x506d30).
    cs::NativeCreatureGeometry geometry(c, profile.native);
    if (a.ai.active)
      geometry.reserve(a, a.ai.position, false);
    if (a.ai.motion && actor < c.actions.segments.size()) {
      const auto &seg = c.actions.segments[actor];
      if (seg.cursor < seg.count)
        geometry.reserve(a, seg.route.at(seg.cursor).position, false);
    }
    a.ai.active = false;
    a.ai.health = 0u;
    a.ai.motion = false;
    commands.reset(a);
    return true;
  }
  case 9u:
    return performTeleport(c, profile, commands, actor, destination, airborneDrop);
  default:
    return false;
  }
}

bool performTeleport(cs::Continuation &c, const Profile &profile,
                     m::OwnedCreatureCommands &commands, unsigned actor,
                     m::Cell destination, bool airborneDrop) {
  auto &a = c.world.creatures.at(actor);
  if (!living(a))
    return false;
  cs::NativeCreatureGeometry geometry(c, profile.native);
  // Exact Chaos.exe 0x0051e890 Event 9 (0x0051e952..0x0051ec40):
  // Save flag104; when airborneDrop (+0x718) is active, temporarily force flag104 = 1
  // so 0x4f5230 placement admits mid-air landing cells.
  unsigned savedFlag104 = a.flag104;
  if (airborneDrop)
    a.flag104 = 1u;
  auto stand = findLegalStandNear(geometry, a, destination, c.world.dimensions, 6,
                                  profile.navigationSeal.empty());
  bool relocated = false;
  if (stand) {
    relocated = true;
    geometry.reserve(a, a.ai.position, false);
    if (a.ai.motion) {
      const auto &seg = c.actions.segments.at(actor);
      if (seg.cursor < seg.count)
        geometry.reserve(a, seg.route.at(seg.cursor).position, false);
    }
    a.ai.position = *stand;
    a.destination = *stand;
    a.ai.home = *stand;
    c.execution.at(actor).roamHome = *stand;
    geometry.snap(a, *stand);
    geometry.reserve(a, *stand, true);

    // Exact 0x0051ea19 -> 0x0051aa30 (Creature::CheckStepTileFireAndCrush):
    // 1. Ignite non-fire-immune creatures landing on an active SPELL_58 fire tile.
    if (a.protection8c9 == 0u && c.native.wizards && actor < c.maintenance.size()) {
      const unsigned burnTime =
          a.ai.type < profile.native.types.size() ? profile.native.types[a.ai.type].burnTime : 0u;
      if (burnTime > 0u) {
        for (const auto &ef : c.native.wizards->effects) {
          if (!ef.active || ef.spell != 58u || !ef.extended ||
              ef.extended->kind != cs::NativeExtendedEffectKind::persistentZone)
            continue;
          const auto &ex = *ef.extended;
          const int dx = a.ai.position.x - ex.aim.x;
          const int dy = a.ai.position.y - ex.aim.y;
          const int r = int(std::max(1u, ex.radius));
          if (dx * dx + dy * dy <= r * r && std::abs(a.ai.position.z - ex.aim.z) <= 2) {
            auto &mt = c.maintenance[actor];
            if (mt.status744 == 0u) {
              mt.status744 = burnTime;
              mt.status748 = unsigned(std::max<std::int32_t>(1, profile.pe32StatusTick.spell58FireData1));
              mt.status74c = ex.owner;
            }
            break;
          }
        }
      }
    }
    // 2. Crushable terrain morph (+0xc8 morph kind != -1 -> 0x004eb820).
    {
      const auto d = c.world.dimensions;
      if (d.x > 0 && d.y > 0 && d.z > 0 && !profile.native.terrain.empty()) {
        const int tx = r::normalize_coordinate(a.ai.position.x, d.x);
        const int ty = r::normalize_coordinate(a.ai.position.y, d.y);
        const int tz = a.ai.position.z;
        if (tz >= 0 && tz < d.z) {
          std::size_t idx =
              (std::size_t(tz) * std::size_t(d.y) + std::size_t(ty)) * std::size_t(d.x) +
              std::size_t(tx);
          if (idx < c.native.cells.size()) {
            std::uint16_t kind = c.native.cells[idx].kind;
            if (kind < profile.native.terrain.size() &&
                profile.native.terrain[kind].classification_94 == 16u && tz > 0) {
              idx = (std::size_t(tz - 1) * std::size_t(d.y) + std::size_t(ty)) *
                        std::size_t(d.x) +
                    std::size_t(tx);
              kind = c.native.cells[idx].kind;
            }
            if (kind < profile.native.terrain.size()) {
              std::int32_t morphKind = -1;
              std::memcpy(&morphKind, profile.native.terrain[kind].unknown_b1.data() + 0x17,
                          sizeof(morphKind));
              if (morphKind >= 0 && std::size_t(morphKind) < profile.native.terrain.size() &&
                  std::uint16_t(morphKind) != kind) {
                auto &cell = c.native.cells[idx];
                if (profile.native.terrain[kind].classification_94 == 16u)
                  cell.flags &= static_cast<std::uint16_t>(~0x0001u);
                cell.kind = static_cast<std::uint16_t>(morphKind);
                if (profile.native.terrain[std::size_t(morphKind)].classification_94 == 16u)
                  cell.flags |= 0x0001u;
                else if (morphKind == 0)
                  cell.flags &= static_cast<std::uint16_t>(~0x0003u);
                ++c.native.cellEpoch;
                geometry.syncEditedCell(idx);
              }
            }
          }
        }
      }
    }
    // Exact 0x0051ea24: if the actor deactivated during landing hazard, return
    // immediately without restoring flag104 or resetting behavior.
    if (!a.ai.active || !a.ai.health)
      return true;

    // Exact Chaos.exe 0x0051ea32 -> 0x0051a880 (Creature::ResetVisibilityAfterTeleport):
    // reset visibility to 30 for self and allied vision-sharers, 0 for hostiles, and clear ages.
    if (c.native.ownerVisibility && a.ai.owner >= 0 && a.ai.owner < 8) {
      const unsigned owner = unsigned(a.ai.owner);
      const auto &sharing = c.native.ownerVisibility->sharing;
      for (unsigned obs = 0u; obs < 8u; ++obs) {
        a.ai.visible[obs] =
            (obs == owner ||
             (c.world.relation[owner][obs] && sharing[owner][obs]))
                ? 30u
                : 0u;
        if (actor < c.maintenance.size())
          c.maintenance[actor].visibilityAge[obs] = 0u;
      }
    }

    a.ai.motion = false;
    if (actor < c.actions.segments.size()) {
      c.actions.segments[actor].cursor = 0u;
      c.actions.segments[actor].count = 0u;
    }
    auto &exec = c.execution.at(actor);
    // Exact 0x0051ea46: clear active stun mode (+0xa0) & timer (+0x9c).
    if (a.mode != 0u) {
      a.mode = 0u;
      exec.absorptionTimer = 0u;
    }
    // Exact 0x0051ea6f: clear airborne flag (+0x108).
    a.ai.flying = 0u;
    // Exact 0x0051ea7d: drain active form (+0x798 / Levitate status819) and clear saved flag104.
    const bool hasLevitate =
        actor < c.maintenance.size() && c.maintenance[actor].status819 > 0u;
    if (a.form != 0u || hasLevitate) {
      a.form = 0u;
      if (actor < c.maintenance.size())
        c.maintenance[actor].status819 = 0u;
      savedFlag104 = 0u;
    }
    commands.reset(a);
    // Exact 0x0051eaa1..0x0051eab9: clear forced-move & pushback flags.
    a.blockDE3 = 0u;
    exec.block963 = 0u;
    exec.block962 = 0u;
    a.block723 = 0u;

    if (c.native.route.useRegions && !c.native.regions.empty()) {
      const auto query = cs::nativeRegionalQuery(geometry, a, {actor, a.ai.owner, 0, 0});
      a.region = m::lookupNavigationRegion(
          c.native.regions, a.ai.position, query, c.world.dimensions,
          profile.native.boundary, 0, 0,
          cs::nativeRegionalServices(c, profile.native, geometry, a));
    }
    if (c.native.wizards)
      increment(c.native.wizards->teleports);
  }

  // Exact 0x0051ead6: always restore saved flag104 (even if placement was refused).
  a.flag104 = savedFlag104;

  // Exact 0x0051eae0..0x0051ec40: when airborneDrop (+0x718) is set, re-check
  // landing-cell legality (0x004f4900) under restored flag104; if illegal, type 27
  // resets while all others disengage and enter falling behavior 16 (0x50aa30(16)).
  if (airborneDrop) {
    const bool legalNow =
        geometry.legal(a, a.ai.position) &&
        (a.flag104 != 0u || geometry.ground(a, a.ai.position));
    if (!legalNow) {
      if (a.ai.type == 27u) {
        commands.reset(a);
      } else {
        auto &exec = c.execution.at(actor);
        a.ai.marker = 0u;
        if (actor < c.movement.size())
          c.movement[actor].landingKind = unsigned(std::max(0, a.ai.position.z));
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
        commands.transition(a, 16u);
      }
    }
  }
  return relocated;
}

void triggerSpellAreaBlast(
    cs::Continuation &c,
    const std::function<void(m::AutonomousCreature &, int, int, unsigned)> &applyDmg,
    unsigned source, unsigned owner, m::Cell center, unsigned radius,
    int damage, bool affectAllies, bool affectWizards, bool applyBurn,
    const Profile *profile) {
  if (!c.native.wizards || !applyDmg)
    return;
  applyAreaDamageWithCallback(c, applyDmg, *c.native.wizards, source, owner,
                              center, std::max(2u, radius), std::max(1, damage),
                              affectAllies, affectWizards, applyBurn, false, false,
                              profile);
}

void performCreatureExplosion(cs::Continuation &c, const Profile &profile,
                              const cs::NativeConsequences &fx, unsigned source,
                              unsigned victim, int damage, unsigned radius,
                              int falloff) {
  if (victim >= c.world.creatures.size() || !c.native.wizards)
    return;
  auto &target = c.world.creatures.at(victim);
  auto &s = *c.native.wizards;
  // Exact Chaos.exe 0x0052012a: species 27 (0x1b, Hermes) cannot be exploded or banished.
  if (!living(target) || target.ai.type == 27u ||
      (!s.economy.originalRules && m::isWizardKind(target.ai.kind)))
    return;
  const unsigned owner = unsigned(c.world.creatures.at(source).ai.owner);
  const m::Cell center = target.ai.position;
  const auto dims = c.world.dimensions;
  const std::int32_t wSub = std::max(1, dims.x) * 32;
  const std::int32_t hSub = std::max(1, dims.y) * 32;
  const std::int32_t dSub = std::max(1, dims.z) * 16;
  auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
    const std::int32_t m = v % span;
    return m < 0 ? m + span : m;
  };
  const game::Pe32IntVec3 originSub{
      wrapSub(target.finePosition.x + target.aimXY, wSub),
      wrapSub(target.finePosition.y + target.aimXY, hSub),
      std::clamp<std::int32_t>(target.finePosition.z + target.aimZ, 0,
                               std::max(0, dSub - 1))};
  // Exact Chaos.exe 0x00520160: play explosion sound 0x3ff (1023) for every
  // species except species 6 (Phoenix).
  if (target.ai.type != 6u) {
    SimulationAudioCue cue;
    cue.tick = c.native.tick;
    cue.kind = SimulationCueKind::actionAudio;
    cue.spellOrCueId = 0x3ffu;
    cue.actorSlot = victim;
    cue.auxArg = 0u;
    cue.position = center;
    recordSimulationCue(c, cue);
  }
  if (victim < c.maintenance.size()) {
    c.maintenance[victim].status78c = 0u;
    c.maintenance[victim].status790 = 0u;
    c.maintenance[victim].damageEffect.reset();
  }
  fx.maintenance.health(target, -int(target.ai.health), int(owner), true);
  if (s.economy.originalRules && !living(target)) {
    // Exact Chaos.exe 0x00520100 -> 0x00506d30: exploded creature is removed without leaving a corpse.
    target.ai.corpseA = 0u;
    target.ai.corpseB = 0u;
    if (fx.death.releaseReference)
      fx.death.releaseReference(target);
    if (fx.death.remove) {
      fx.death.remove(target);
    } else {
      cs::NativeCreatureGeometry geom(c, profile.native);
      geom.reserve(target, target.ai.position, false);
      target.ai.active = false;
    }
  }
  // Exact Chaos.exe 0x0052018c (G03): damage <= 0 is vanish-only (no AoE blast).
  if (damage <= 0)
    return;

  if (s.economy.originalRules && dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      !c.native.cells.empty()) {
    // Exact Chaos.exe 0x005202b0..0x00520468 (G04/G05/G06):
    // Scan all other living creatures (allies and wizards included); compute
    // 0x4eaca0 toroidal 3D octile distance, steps = dist3D / 4; skip if
    // steps >= damage / falloff; trace 0x4e1db0 parabolic LOS (speed = 28,
    // fineCheck = true) between centers; deal linear damage - steps * falloff.
    const int effFalloff =
        falloff > 0 ? falloff : std::max(1, damage / int(std::max(1u, radius)));
    const int maxSteps = damage / std::max(1, effFalloff);
    if (maxSteps <= 0)
      return;
    const auto terrainCount = profile.native.terrain.size();
    const bool wrapToroidal = profile.navigationSeal.empty();
    auto octMetric3 = [](int a, int b, int cc) -> int {
      int v0 = std::abs(a), v1 = std::abs(b), v2 = std::abs(cc);
      if (v0 < v1) std::swap(v0, v1);
      if (v0 < v2) std::swap(v0, v2);
      if (v1 < v2) std::swap(v1, v2);
      return v0 + (v1 >> 1) + (v2 >> 2);
    };
    const game::Pe32VoxelSolidProbe voxelProbe =
        [&c, &profile, dims, terrainCount](std::int32_t tx, std::int32_t ty,
                                           std::int32_t tz, std::int32_t vx,
                                           std::int32_t vy,
                                           std::int32_t vz) -> bool {
      if (tz < 0 || tz >= dims.z || tx < 0 || tx >= dims.x || ty < 0 ||
          ty >= dims.y)
        return false;
      const std::size_t idx =
          (std::size_t(tz) * std::size_t(dims.y) + std::size_t(ty)) *
              std::size_t(dims.x) +
          std::size_t(tx);
      if (idx >= c.native.cells.size())
        return false;
      const auto &cell = c.native.cells[idx];
      if ((cell.flags & 0x4000u) != 0u)
        return true;
      if (cell.kind == 0u || (cell.flags & 0x80u) != 0u || cell.kind >= terrainCount)
        return false;
      const auto byte = std::to_integer<std::uint8_t>(
          profile.native.terrain[cell.kind]
              .unknown_00[unsigned(vy & 7) + unsigned(vz & 3) * 8u]);
      return (byte & (0x80u >> unsigned(vx & 7))) != 0u;
    };

    std::vector<std::pair<unsigned, int>> hits;
    for (const auto &cand : c.world.creatures) {
      if (!living(cand) || cand.ai.slot == victim)
        continue;
      const int dx = wrapToroidal
                         ? r::wrapped_difference(cand.ai.position.x, center.x, dims.x)
                         : (cand.ai.position.x - center.x);
      const int dy = wrapToroidal
                         ? r::wrapped_difference(cand.ai.position.y, center.y, dims.y)
                         : (cand.ai.position.y - center.y);
      const int dz = cand.ai.position.z - center.z;
      const int dist3D = octMetric3(dx * 2, dy * 2, dz);
      const int steps = dist3D / 4;
      if (steps >= maxSteps)
        continue;
      const int dealt = damage - steps * effFalloff;
      if (dealt <= 0)
        continue;
      const game::Pe32IntVec3 aimSub{
          wrapSub(cand.finePosition.x + cand.aimXY, wSub),
          wrapSub(cand.finePosition.y + cand.aimXY, hSub),
          std::clamp<std::int32_t>(cand.finePosition.z + cand.aimZ, 0,
                                   std::max(0, dSub - 1))};
      bool losClear = true;
      if (!(originSub.x == aimSub.x && originSub.y == aimSub.y &&
            originSub.z == aimSub.z)) {
        const auto sol = game::pe32SolveBallisticThrowVelocity(
            originSub, aimSub, /*speed=*/28, dims.x, dims.y, dims.z, voxelProbe,
            /*fineCheck=*/true, game::kPe32BallisticGravity);
        losClear = sol.clear;
      }
      if (!losClear)
        continue;
      hits.emplace_back(cand.ai.slot, dealt);
    }
    for (const auto &[hitSlot, dealt] : hits) {
      if (hitSlot >= c.world.creatures.size())
        continue;
      auto &h = c.world.creatures[hitSlot];
      if (!living(h))
        continue;
      if (fx.damage)
        fx.damage(h, dealt, int(owner), source);
      notifySpellAttackRetaliation(c, h, source);
    }
    return;
  }

  // Non-originalRules fallback:
  applyAreaDamageWithCallback(c, fx.damage, s, source, owner, center,
                              std::max(2u, radius), std::max(1, damage), false,
                              true, true, false, false, &profile);
}

bool performSpecialSummon(cs::Continuation &c, const Profile &profile,
                          m::OwnedCreatureCommands &commands, unsigned actor,
                          unsigned spell, unsigned target, m::Cell aim) {
  if (!c.native.wizards || profile.dynamicSpecies.empty())
    return false;
  auto &s = *c.native.wizards;
  const auto &caster = c.world.creatures.at(actor);
  const int owner = caster.ai.owner;
  const auto &desc = pe32SpellDescriptor(spell);
  // Exact Chaos.exe SPELL_52 Raise Dead (0x0048c748 -> 0x0048ca26 -> 0x00518140):
  // On non-graveyard tiles (TTD.flags_b0 & 4 == 0), a targeted corpse with
  // hp == 0 && (corpseA != 0 || corpseB != 0) is resurrected in-place via
  // Creature::Resurrect Phase 1 (owner transfer + 12-tick animation8bd).
  bool isGraveyardTile = false;
  if (spell == 52u) {
    const auto d = c.world.dimensions;
    if (d.x > 0 && d.y > 0 && d.z > 0 && aim.x >= 0 && aim.x < d.x &&
        aim.y >= 0 && aim.y < d.y && aim.z >= 0 && aim.z < d.z) {
      const std::size_t idx =
          (std::size_t(aim.z) * std::size_t(d.y) + std::size_t(aim.y)) *
              std::size_t(d.x) +
          std::size_t(aim.x);
      if (idx < c.native.cells.size()) {
        const unsigned kind = c.native.cells[idx].kind;
        if (kind < profile.native.terrain.size()) {
          isGraveyardTile =
              (profile.native.terrain[kind].flags_b0 & game::kPe32GraveyardTileFlag) != 0u;
        }
      }
    }
    if (target < c.world.creatures.size()) {
      auto &corpse = c.world.creatures.at(target);
      if (!isGraveyardTile && corpse.ai.active && corpse.ai.health == 0u &&
          (corpse.ai.corpseA != 0u || corpse.ai.corpseB != 0u)) {
        if (c.maintenance.at(target).animation8bd != 0u)
          return false;
        cs::NativeCreatureGeometry geometry(c, profile.native);
        if (!geometry.cell(corpse, corpse.ai.position))
          return false;
        corpse.ai.owner = owner;
        // 12-tick resurrection animation (t+12 fires MaintenanceAnimation::owner ev=2).
        c.maintenance.at(target).animation8bd = 13u;
        c.execution.at(target).dirtyValue = 1u;
        increment(s.summons);
        return true;
      }
      // Exact Chaos.exe 0x00518183 -> 0x0051830c..0x005183cf (Creature::Resurrect
      // living-target undead conversion branch): when targeting a living non-wizard
      // creature on a non-graveyard tile, destroy & return false if another actor
      // overlaps its cell (0x004f13f0 != 0); otherwise set +0x98/+0xf8 = 1, scale
      // current HP by SPELL_52.Data1% (min 1), and play stand-up action 22 except
      // undead species {11, 13, 14}.
      if (!isGraveyardTile && target != actor && corpse.ai.active &&
          corpse.ai.health > 0u && !m::isWizardKind(corpse.ai.kind)) {
        cs::NativeCreatureGeometry geometry(c, profile.native);
        if (!geometry.cell(corpse, corpse.ai.position)) {
          geometry.reserve(corpse, corpse.ai.position, false);
          corpse.ai.active = false;
          corpse.ai.health = 0u;
          corpse.ai.motion = false;
          return false;
        }
        const int basePct =
            (profile.spellCfg.size() > 52u && profile.spellCfg[52].loaded &&
             profile.spellCfg[52].data1 > 0)
                ? profile.spellCfg[52].data1
                : 75;
        if (target < c.maintenance.size())
          c.maintenance[target].random98 = 1u;
        corpse.ai.physical = 1u;
        const unsigned scaledHp =
            std::max(1u, (corpse.ai.health * unsigned(basePct)) / 100u);
        corpse.ai.health = scaledHp;
        c.execution.at(target).dirtyValue = 1u;
        if (corpse.ai.type != 11u && corpse.ai.type != 13u &&
            corpse.ai.type != 14u) {
          commands.action(corpse, 22u);
        }
        increment(s.summons);
        return true;
      }
    }
  }
  SpecialSummonSelection sel{true, profile.dynamicSpecies.begin()->first, false, 0};
  if (const auto selectFn = specialSummonSelectTable()[kindIdx(desc.kind)]) {
    sel = selectFn(c, profile, s, target);
    if (!sel.valid)
      return false;
  }
  const LoadedSpecies *spPtr =
      sel.cloneWizard ? nullptr : &profile.dynamicSpecies.at(sel.speciesType);
  const auto *origWizard =
      (sel.cloneWizard && target < c.world.creatures.size())
          ? &c.world.creatures.at(target)
          : nullptr;
  if (!spPtr && !origWizard)
    return false;
  auto at = std::find_if(c.world.creatures.begin(), c.world.creatures.end(),
                         [&](const auto &a) {
                           return cs::nativeWorldSummonAvailable(c, a.ai.slot);
                         });
  if (at == c.world.creatures.end())
    return false;
  const unsigned slot = at->ai.slot;
  const auto savedDormant = *at;
  at->ai.slot = slot;
  if (spPtr) {
    at->ai.type = spPtr->type;
    at->ai.kind = 1;
    at->ai.owner = owner;
    at->width = unsigned(spPtr->nativeType.width);
    at->height = unsigned(spPtr->nativeType.height);
    at->movementKind = unsigned(spPtr->nativeType.movementKind);
  } else {
    at->ai.type = origWizard->ai.type;
    at->ai.kind = origWizard->ai.kind;
    at->ai.owner = owner;
    at->width = origWizard->width;
    at->height = origWizard->height;
    at->movementKind = origWizard->movementKind;
  }
  std::optional<m::Cell> consumedCorpseCell;
  m::Cell spawnAnchor = aim;
  if (sel.prefersCorpse) {
    const auto &rdMeta = spellMetaFor(s, spell);
    const unsigned corpseRadius = std::max(8u, rdMeta.radius * 2u);
    if (auto corpse = findNearestRegisteredCorpse(c, aim, corpseRadius)) {
      consumedCorpseCell = *corpse;
      spawnAnchor = *corpse;
    }
  }
  cs::NativeCreatureGeometry geometry(c, profile.native);
  std::optional<m::Cell> point;
  if (spell == 86u) {
    // Exact Chaos.exe 0x004f5230 concentric ring search with local R250 seeded by
    // cell index, dz in 0..3 (incl z=0), flying/aquatic waterline bypass,
    // downward gravity-drop settle, and species-22 fallback exclusion (GAP-1K-12).
    const auto d = c.world.dimensions;
    const std::uint32_t seedCell = std::uint32_t(
        (std::clamp(spawnAnchor.z, 0, std::max(0, d.z - 1)) * d.y +
         std::clamp(spawnAnchor.y, 0, std::max(0, d.y - 1))) *
            d.x +
        std::clamp(spawnAnchor.x, 0, std::max(0, d.x - 1)));
    auto localRng = m::seedRandom(seedCell);
    game::Pe32NearestPlacementInput pin{};
    pin.anchor = {spawnAnchor.x, spawnAnchor.y, spawnAnchor.z};
    pin.speciesId = int(at->ai.type);
    pin.canFly = at->ai.flying != 0u || (spPtr && spPtr->canFly);
    pin.movementKind = int(at->movementKind);
    pin.waterLevel = int(profile.waterLevel);
    pin.mapWidthTiles = d.x;
    pin.mapHeightTiles = d.y;
    pin.mapDepthTiles = d.z;
    pin.wrapToroidal = profile.navigationSeal.empty();
    const auto placed = game::pe32FindNearestValidPlacement(
        pin,
        [&]() { return m::nextRandom(localRng); },
        [&](game::Pe32IntVec3 q) { return geometry.legal(*at, {q.x, q.y, q.z}); },
        [&](game::Pe32IntVec3 q) { return !geometry.legal(*at, {q.x, q.y, q.z}); },
        [&](game::Pe32IntVec3 q) { return geometry.ground(*at, {q.x, q.y, q.z}); },
        [&](game::Pe32IntVec3 q) { return geometry.legal(*at, {q.x, q.y, q.z}); });
    if (placed.found)
      point = m::Cell{placed.cell.x, placed.cell.y, placed.cell.z};
  }
  if (!point)
    point = findLegalStandNear(geometry, *at, spawnAnchor, c.world.dimensions, 6,
                               profile.navigationSeal.empty());
  *at = savedDormant;
  if (!point)
    return false;
  if (consumedCorpseCell)
    consumeRegisteredCorpse(c, *consumedCorpseCell, &commands);
  cs::reuseNativeWorldSummon(c, profile.initial, slot);
  if (spPtr) {
    applyLoadedSpeciesToActor(c, slot, owner, *spPtr);
  } else {
    auto &clone = c.world.creatures.at(slot);
    const auto &src = c.world.creatures.at(target);
    clone.ai.type = src.ai.type;
    clone.ai.kind = src.ai.kind;
    clone.ai.owner = owner;
    clone.width = src.width;
    clone.height = src.height;
    clone.movementKind = src.movementKind;
    clone.aimXY = src.aimXY;
    clone.aimZ = src.aimZ;
    clone.ai.health = src.ai.health;
    clone.ai.maximumHealth = src.ai.maximumHealth;
    clone.ai.bravery = src.ai.bravery;
    clone.intelligence = src.intelligence;
    clone.ai.hth = src.ai.hth;
    clone.ai.enemyRadius = src.ai.enemyRadius;
    clone.ai.allyRadius = src.ai.allyRadius;
    clone.ai.retaliateThreshold = src.ai.retaliateThreshold;
    clone.block7c = 1u;
  }
  at = c.world.creatures.begin() + std::ptrdiff_t(slot);
  if (c.native.ownerVisibility) {
    if (spPtr) {
      c.native.ownerVisibility->definitions.at(slot) = spPtr->sight;
    } else if (target < c.native.ownerVisibility->definitions.size()) {
      c.native.ownerVisibility->definitions.at(slot) =
          c.native.ownerVisibility->definitions.at(target);
    }
    const auto &sharing = c.native.ownerVisibility->sharing;
    const unsigned actorOwner = unsigned(owner);
    for (unsigned observer = 0; observer < 8; ++observer) {
      at->ai.visible[observer] =
          (observer == actorOwner ||
           (c.world.relation[actorOwner][observer] && sharing[actorOwner][observer]))
              ? 30
              : 0;
    }
  }
  const bool isWizardClone = m::isWizardKind(at->ai.kind);
  if (c.native.worldSummonGenerations)
    c.native.worldSummonGenerations->at(slot) =
        isWizardClone ? 0u : c.generations.at(slot);
  resetCombatSlot(c, slot, spPtr ? spPtr->maximumHealth : at->ai.maximumHealth);
  if (sel.lifespanTicks > 0) {
    c.maintenance.at(slot).lifespan = sel.lifespanTicks;
    c.maintenance.at(slot).marker750 = 0;
  }
  at->ai.active = true;
  if (!isWizardClone)
    s.usedSummonSlots.at(slot) = 1;
  if (!c.native.pe32PhaseSlots.empty() && slot < c.native.pe32PhaseSlots.size() &&
      c.native.pe32PhaseSlots[slot] == UINT32_MAX) {
    c.native.pe32PhaseSlots[slot] = c.native.nextPe32PhaseSlot++;
  }
  at->ai.position = *point;
  at->ai.home = at->destination = *point;
  c.execution.at(slot).roamHome = *point;
  geometry.snap(*at, *point);
  geometry.reserve(*at, *point, true);
  commands.reset(*at);
  increment(s.summons);
  // Exact Chaos.exe 0x0048c9b0 -> 0x00492090 (EffectType 0x18): raising undead from
  // a graveyard tile (TileDef.flags_b0 & 4) spawns a staggered 3-step EffectType 0x18
  // column collapse (interval = 3 ticks): step 1 discovers baseZ, links respecting
  // 0x4000, blasts 0xff, and shifts baseZ+2 -> baseZ+1; step 2 shifts baseZ+1 -> baseZ;
  // step 3 replaces baseZ with TileDef[466].replacement (+0xa4).
  if (spell == 52u && isGraveyardTile && !consumedCorpseCell) {
    unsigned effSlot = UINT32_MAX;
    for (unsigned i = 0u; i < s.effects.size(); ++i) {
      if (!s.effects[i].active) {
        effSlot = i;
        break;
      }
    }
    if (effSlot != UINT32_MAX) {
      auto &ef = s.effects[effSlot];
      const unsigned nextGen = ef.generation + 1u;
      ef = {};
      ef.active = true;
      ef.generation = nextGen ? nextGen : 1u;
      ef.spell = 52u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      ex.source = actor;
      ex.owner = unsigned(std::max(0, owner));
      ex.aim = aim;
      ex.origin = aim;
      ex.hopsRemaining = game::kPe32GraveyardSinkTotalSteps; // 3 -> 2 -> 1 -> 0
      ex.appliedCount = 0u; // firstStepFlag != 0
      ex.pulseInterval = game::kPe32GraveyardSinkStepInterval;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 12u;
      ex.resolved = false;
      ef.extended = ex;
      const cs::NativeConsequences dummyFx{};
      executeRaiseDeadGraveyardCollapse(c, profile, dummyFx, effSlot);
    } else {
      const auto d = c.world.dimensions;
      const std::uint16_t replKind =
          game::kPe32GraveyardReplacementTileIndex < profile.native.terrain.size()
              ? terrainReplacementA4(profile, game::kPe32GraveyardReplacementTileIndex)
              : std::uint16_t(0u);
      auto hasGraveFlag = [&](std::int32_t z) -> bool {
        if (z < 0 || z >= d.z)
          return false;
        const std::size_t idx =
            (std::size_t(z) * std::size_t(d.y) + std::size_t(aim.y)) *
                std::size_t(d.x) +
            std::size_t(aim.x);
        if (idx >= c.native.cells.size())
          return false;
        const unsigned k = c.native.cells[idx].kind;
        return k < profile.native.terrain.size() &&
               (profile.native.terrain[k].flags_b0 & game::kPe32GraveyardTileFlag) != 0u;
      };
      const auto sink =
          game::pe32ComputeGraveyardColumnSink(aim.z, d.z, replKind, hasGraveFlag);
      if (sink.collapsed && sink.editCount > 0u) {
        std::vector<cs::NativeTerrainEdit> edits;
        edits.reserve(sink.editCount);
        for (std::uint32_t ei = 0u; ei < sink.editCount; ++ei) {
          edits.push_back(
              {{aim.x, aim.y, sink.finalEdits[ei].z}, sink.finalEdits[ei].newTileId, 0u, 0u});
        }
        cs::editNativeTerrain(c, profile.native, edits);
        if (c.native.wizards)
          increment(c.native.wizards->terrainEdits);
      }
    }
  }
  return true;
}

bool performArtifactSummon(cs::Continuation &c, const Profile &profile,
                           m::OwnedCreatureCommands &commands, unsigned actor,
                           unsigned speciesId, m::Cell aim) {
  if (!c.native.wizards || profile.dynamicSpecies.empty() ||
      actor >= c.world.creatures.size())
    return false;
  auto &s = *c.native.wizards;
  const auto &caster = c.world.creatures.at(actor);
  const int owner = caster.ai.owner;
  unsigned chosenSpecies = speciesId;
  if (profile.dynamicSpecies.count(chosenSpecies) == 0)
    chosenSpecies = profile.dynamicSpecies.begin()->first;
  const auto &sp = profile.dynamicSpecies.at(chosenSpecies);
  auto at = std::find_if(c.world.creatures.begin(), c.world.creatures.end(),
                         [&](const auto &a) {
                           return cs::nativeWorldSummonAvailable(c, a.ai.slot);
                         });
  if (at == c.world.creatures.end())
    return false;
  const unsigned slot = at->ai.slot;
  const auto savedDormant = *at;
  at->ai.slot = slot;
  at->ai.type = sp.type;
  at->ai.kind = 1;
  at->ai.owner = owner;
  at->width = unsigned(sp.nativeType.width);
  at->height = unsigned(sp.nativeType.height);
  at->movementKind = unsigned(sp.nativeType.movementKind);
  cs::NativeCreatureGeometry geometry(c, profile.native);
  const auto point = findLegalStandNear(geometry, *at, aim, c.world.dimensions, 6,
                                        profile.navigationSeal.empty());
  *at = savedDormant;
  if (!point)
    return false;
  cs::reuseNativeWorldSummon(c, profile.initial, slot);
  applyLoadedSpeciesToActor(c, slot, owner, sp);
  at = c.world.creatures.begin() + std::ptrdiff_t(slot);
  if (c.native.ownerVisibility) {
    c.native.ownerVisibility->definitions.at(slot) = sp.sight;
    const auto &sharing = c.native.ownerVisibility->sharing;
    const unsigned actorOwner = unsigned(owner);
    for (unsigned observer = 0; observer < 8; ++observer) {
      at->ai.visible[observer] =
          (observer == actorOwner ||
           (c.world.relation[actorOwner][observer] && sharing[actorOwner][observer]))
              ? 30
              : 0;
    }
  }
  if (c.native.worldSummonGenerations)
    c.native.worldSummonGenerations->at(slot) = c.generations.at(slot);
  resetCombatSlot(c, slot, sp.maximumHealth);
  at->ai.active = true;
  s.usedSummonSlots.at(slot) = 1;
  if (!c.native.pe32PhaseSlots.empty() && slot < c.native.pe32PhaseSlots.size() &&
      c.native.pe32PhaseSlots[slot] == UINT32_MAX) {
    c.native.pe32PhaseSlots[slot] = c.native.nextPe32PhaseSlot++;
  }
  at->ai.position = *point;
  at->ai.home = at->destination = *point;
  c.execution.at(slot).roamHome = *point;
  geometry.snap(*at, *point);
  geometry.reserve(*at, *point, true);
  commands.reset(*at);
  increment(s.summons);
  return true;
}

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
  cs::NativeExtendedEffect ex;
  ex.kind = cs::NativeExtendedEffectKind::persistentZone;
  ex.source = actor;
  ex.owner = unsigned(caster.ai.owner);
  ex.origin = caster.ai.position;
  ex.aim = behind;
  ex.radius = 2u;
  // Exact 0x00467ee5..0x00467ef9: root vine (wingDir=-1 => damage=0), chain length = SPELL[35].Data1.
  ex.damage = 0;
  ex.strength = std::max(1, meta35.strength > 0 ? meta35.strength : desc35.defaultStrength);
  ex.hopsRemaining = unsigned(std::max(0, chainLen));
  ex.appliedCount = 0u;
  ex.remainingTicks = durationTicks > 0u ? durationTicks : 100u;
  ex.pulseInterval = s.economy.originalRules ? 1u : 5u;
  ex.pulseCounter = 0u;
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
    burst.remainingTicks = 8u;
    burst.pulseInterval = 1u;
    fxIt->extended = std::move(burst);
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
  if (desc.tracksTargetActor &&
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
    if (initCastDeliveryFlight(c, profile, s, e, castDeliv))
      return true;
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
    e.extended = std::move(ex);
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  if (cat == cs::NativeSpellCategory::lightning) {
    configureLightningEffect(desc, sp, ex);
    e.extended = std::move(ex);
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  if (cat == cs::NativeSpellCategory::bombardment) {
    configureBombardmentEffect(desc, sp, ex);
    if (desc.kind == Pe32SpellHandlerKind::stormLightning && s.economy.originalRules &&
        c.native.tick <= 12u) {
      // Exact Chaos.exe 0x0048dde1: during ticks <= 12 while t=1 EVT spawn effects
      // occupy lower slots, Storm Lightning spawns its persistent cloud (EffectType 0x16)
      // in the next free pool slot above slot so it ticks once on its spawn tick;
      // after t=12 it reuses slot 0 directly.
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
    if (initCastDeliveryFlight(c, profile, s, e, pe32Delivery, true))
      return true;
    if (activateExtendedSpellPayload(s, e) &&
        validateAndDropFireAnchor(c, profile, e) &&
        validateTotemPlacementAndClearHazards(c, profile, s, e) &&
        snapGroundSpellAnchor25(c, profile, e)) {
      if (desc.kind == Pe32SpellHandlerKind::gooeyBlob && e.extended)
        expandGooeyBlob2x2Footprint(c, profile, *e.extended);
      return true;
    }
    e.active = false;
    e.extended.reset();
    return true;
  }

  if (cat == cs::NativeSpellCategory::lightning) {
    configureLightningEffect(desc, sp, ex);
    e.extended = std::move(ex);
    return true;
  }

  if (cat == cs::NativeSpellCategory::bombardment) {
    configureBombardmentEffect(desc, sp, ex);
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
