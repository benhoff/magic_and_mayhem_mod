#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_los_raycast.hpp"
#include "../../game/simulation/pe32_spell_mechanics.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../../reconstruction/animation/controller.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_regional_graph.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace mnm::encounter::spell_detail {

void configureLightningEffect(const cs::Continuation &c,
                              const Profile &profile,
                              const Pe32SpellDescriptor &desc,
                              const cs::NativeWizardSpell &sp,
                              cs::NativeExtendedEffect &ex,
                              reconstruction::EffectPlacementRecord *placement) {
  ex.kind = cs::NativeExtendedEffectKind::lightning;
  if (desc.kind == Pe32SpellHandlerKind::lightning) {
    // Chaos.exe SPELL_72 Lightning (EffectType 0x15, 0x00494221 -> 0x0048a270):
    // traces straight down from mapDepth*16 - 1 through 8x8x4 terrain voxels and
    // 27-neighbor 3D creature hitboxes before descending for 6 ticks and striking
    // on t+6 (0x0048dc89..0x0048dd6a). Roofs/ceilings block the bolt above indoor
    // targets and receive the impact + fire morph instead of the sheltered target.
    const auto dims = c.world.dimensions;
    if (c.native.wizards && c.native.wizards->economy.originalRules) {
      resolvePe32SkyLightningColumn(c, profile, ex, placement);
    } else if (dims.x > 0 && dims.y > 0 && dims.z > 0 && !c.native.cells.empty()) {
      game::Pe32IntVec3 targetSub{
          wrapCoord(ex.aim.x, dims.x) * 32 + 16,
          wrapCoord(ex.aim.y, dims.y) * 32 + 16,
          std::clamp(ex.aim.z, 0, dims.z - 1) * 16};
      if (ex.target < c.world.creatures.size() && living(c.world.creatures.at(ex.target))) {
        const auto &tgt = c.world.creatures.at(ex.target);
        const int aimXY = tgt.aimXY > 0 ? tgt.aimXY : int(tgt.width) * 16;
        targetSub.x = wrapCoord(tgt.finePosition.x + aimXY, dims.x * 32);
        targetSub.y = wrapCoord(tgt.finePosition.y + aimXY, dims.y * 32);
        targetSub.z = std::clamp(tgt.finePosition.z, 0, dims.z * 16 - 1);
      }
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
      const int casterSlot =
          ex.source < c.world.creatures.size() ? int(ex.source) : -1;
      const auto sky = game::pe32TraceSkyDropImpact(
          targetSub, casterSlot, dims.x, dims.y, dims.z, getSkyCell,
          isSkyVoxelSolid, lookupSkyCreature);
      if (sky.valid) {
        const int impactFx = wrapCoord(targetSub.x, dims.x * 32);
        const int impactFy = wrapCoord(targetSub.y, dims.y * 32);
        const int impactFz = std::clamp(sky.impactFineZ, 0, dims.z * 16 - 1);
        const m::Cell impactCell{
            impactFx >> 5,
            impactFy >> 5,
            std::clamp(impactFz >> 4, 0, dims.z - 1)};
        if (placement != nullptr) {
          placement->units = {unsigned(impactFx), unsigned(impactFy), unsigned(impactFz)};
          placement->position = {unsigned(impactCell.x), unsigned(impactCell.y),
                                 unsigned(impactCell.z)};
          placement->cell = (unsigned(impactCell.z) * unsigned(dims.y) + unsigned(impactCell.y)) *
                                unsigned(dims.x) +
                            unsigned(impactCell.x);
        }
        if (sky.hitCreatureSlot >= 0 &&
            std::size_t(sky.hitCreatureSlot) < c.world.creatures.size()) {
          ex.target = unsigned(sky.hitCreatureSlot);
          ex.aim = impactCell;
        } else if (sky.hitTerrainVoxel) {
          // Blocked by roof/ceiling/terrain above the target: divert strike to terrain.
          ex.target = UINT32_MAX;
          ex.aim = impactCell;
        }
      }
    }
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
  } else if (desc.kind == Pe32SpellHandlerKind::boltLightning &&
             c.native.wizards && c.native.wizards->economy.originalRules) {
    // Exact Chaos.exe 0x00498a9c (ET 46, SPELL_100 Bolt Lightning):
    // fires on its very first EffectManager::Update tick for SPELL[70].Damage
    // (0x006bd8eb = 24) and immediately frees itself.
    ex.remainingTicks = 1u;
    ex.pulseInterval = 1u;
    ex.hopsRemaining = 1u;
    const auto &g70 = spellMetaFor(*c.native.wizards, 70u);
    ex.damage = g70.damage > 0 ? g70.damage : 24;
  } else {
    ex.remainingTicks = unsigned(std::max(3, sp.duration > 0 ? sp.duration : int(desc.defaultDuration)));
    ex.pulseInterval = desc.pulseInterval;
    ex.hopsRemaining = 1u;
  }
  ex.pulseCounter = 0u;
}

void resolvePe32SkyLightningColumn(const cs::Continuation &c,
                                   const Profile &profile,
                                   cs::NativeExtendedEffect &ex,
                                   reconstruction::EffectPlacementRecord *placement) {
  // Exact Chaos.exe 0x0048a270 (Effect::Init ET 21 sky-down raycast):
  // Delegates to game::pe32TraceSkyDropImpact so direct Lightning shares one
  // voxel/hitbox raymarcher with Storm Lightning (including living(cr) gating),
  // using strictPe32CenterCellOnly under originalRules to match the 0x0048a3ed
  // uninitialized-offset quirk on ebx==1..26.
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.native.cells.empty())
    return;
  const int spanFx = dims.x * 32;
  const int spanFy = dims.y * 32;
  const int maxFz = dims.z * 16 - 1;
  game::Pe32IntVec3 targetSub{
      wrapCoord(ex.aim.x * 32 + 16, spanFx),
      wrapCoord(ex.aim.y * 32 + 16, spanFy),
      std::clamp(ex.aim.z * 16 + 8, 0, maxFz)};
  if (ex.target < c.world.creatures.size() && living(c.world.creatures.at(ex.target))) {
    const auto &tgt = c.world.creatures.at(ex.target);
    const int aimXY = tgt.aimXY > 0 ? tgt.aimXY : int(tgt.width) * 16;
    const int aimZ = tgt.aimZ > 0 ? tgt.aimZ : int(tgt.height) * 8;
    targetSub.x = wrapCoord(tgt.finePosition.x + aimXY, spanFx);
    targetSub.y = wrapCoord(tgt.finePosition.y + aimXY, spanFy);
    targetSub.z = std::clamp(tgt.finePosition.z + aimZ, 0, maxFz);
  }
  const bool origRules =
      c.native.wizards && c.native.wizards->economy.originalRules;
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
    const auto *mask = reinterpret_cast<const game::Pe32VoxelMask32 *>(
        profile.native.terrain[tileId].unknown_00.data());
    return game::pe32IsTerrainVoxelSolid(*mask, vx, vy, vz);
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
    t.hitbox = game::Pe32CreatureHitbox::init(int(cr.height), cr.width == 2u);
    return t;
  };
  const int casterSlot =
      ex.source < c.world.creatures.size() ? int(ex.source) : -1;
  const auto sky = game::pe32TraceSkyDropImpact(
      targetSub, casterSlot, dims.x, dims.y, dims.z, getSkyCell,
      isSkyVoxelSolid, lookupSkyCreature, std::nullopt, origRules);
  if (!sky.valid)
    return;
  const int tx = targetSub.x >> 5;
  const int ty = targetSub.y >> 5;
  const int impactFz = std::clamp(sky.impactFineZ, 0, maxFz);
  const int impactZ = std::clamp(impactFz >> 4, 0, dims.z - 1);
  ex.aim = {tx, ty, impactZ};
  if (placement != nullptr) {
    // Exact Chaos.exe 0x0049422e..0x0049426f: record ET 21 sky-drop strike fine/cell
    // coordinates ([ebp+0x14..0x1c] / [ebp+0x08..0x10]) from 0x0048a270 without
    // setting placement.active so the renderer's forked-bolt VFX path stays unchanged.
    placement->units = {unsigned(targetSub.x), unsigned(targetSub.y), unsigned(impactFz)};
    placement->position = {unsigned(tx), unsigned(ty), unsigned(impactZ)};
    placement->cell =
        (unsigned(impactZ) * unsigned(dims.y) + unsigned(ty)) * unsigned(dims.x) + unsigned(tx);
  }
  if (sky.hitCreatureSlot >= 0 &&
      std::size_t(sky.hitCreatureSlot) < c.world.creatures.size()) {
    ex.target = unsigned(sky.hitCreatureSlot);
  } else {
    ex.target = UINT32_MAX;
  }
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
  p.type = e.extended
               ? (e.spell == 89u ? 2u
                                 : (e.spell == 62u ? 5u : e.extended->hopsRemaining))
               : 6u;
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

namespace {

void resolveCastDeliveryEndpoints(const cs::Continuation &c,
                                  const cs::NativeWizardEffect &e,
                                  bool useOriginCell,
                                  std::array<int, 3> &startFine,
                                  std::array<int, 3> &endFine) {
  const auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  startFine = {wrapCoord(ex.origin.x * 32 + 16, spanFx),
               wrapCoord(ex.origin.y * 32 + 16, spanFy),
               std::clamp(ex.origin.z * 16 + 16, 0, maxFz)};
  if (!useOriginCell && ex.source < c.world.creatures.size()) {
    const auto &caster = c.world.creatures.at(ex.source);
    startFine = {wrapCoord(caster.finePosition.x + 16, spanFx),
                 wrapCoord(caster.finePosition.y + 16, spanFy),
                 std::clamp(caster.finePosition.z + 16, 0, maxFz)};
  }
  endFine = {wrapCoord(ex.aim.x * 32 + 16, spanFx),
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
}

bool refineStraightCastTravelAndCollision(const cs::Continuation &c,
                                          const Profile &profile,
                                          const cs::NativeWizardState &s,
                                          cs::NativeWizardEffect &e,
                                          bool useOriginCell,
                                          std::array<int, 3> &startFine,
                                          std::array<int, 3> &endFine,
                                          int speed, double distFine,
                                          unsigned &travelTicks) {
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);

  // Exact Chaos.exe ET 7 (LOF_STRAIGHTCAST):
  // Step Pe32Ray3D against solid terrain/totems AND all living non-caster creatures'
  // hitboxes (27-neighbor occupant scan) so intervening creatures intercept the beam
  // and arrival ticks match Chaos.exe (for SPELL_46 Gorgon Stare, ceil(steps / speed)).
  const bool largeEarthbind =
      e.spell == 44u && ex.target < c.world.creatures.size() &&
      living(c.world.creatures.at(ex.target)) &&
      c.world.creatures.at(ex.target).width == 2u;
  const double effDist = std::max(0.0, distFine - (largeEarthbind ? 32.0 : 0.0));
  const int minRayTicks = 1;
  travelTicks = unsigned(std::clamp(int(std::floor(effDist / double(speed))), minRayTicks, 20));
  if (c.native.cells.empty() || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return false;
  std::int32_t rx = startFine[0], ry = startFine[1];
  std::int32_t rz =
      (!useOriginCell && ex.source < c.world.creatures.size())
          ? std::clamp(c.world.creatures.at(ex.source).finePosition.z +
                           int(c.world.creatures.at(ex.source).height) * 8 + 8,
                       0, maxFz)
          : startFine[2];
  if ((e.spell == 44u || e.spell == 46u || e.spell == 54u || e.spell == 86u ||
       e.spell == 89u) &&
      !useOriginCell && ex.source < c.world.creatures.size()) {
    // Exact Chaos.exe 0x0057b915..0x0057b99e (ET 2/7 launch origin):
    // finePosition + aim + CreatureDef.muzzleOffsets[facing].
    const auto &src = c.world.creatures.at(ex.source);
    const unsigned dir = ex.source < c.actions.motion.size()
                             ? (c.actions.motion[ex.source].direction & 7u)
                             : 0u;
    const m::Cell off =
        src.ai.type < profile.native.types.size()
            ? profile.native.types[src.ai.type].muzzleOffsets.at(dir)
            : m::Cell{};
    const int aimXY = src.aimXY > 0 ? src.aimXY : int(src.width) * 16;
    const int aimZ = src.aimZ > 0 ? src.aimZ : int(src.height) * 8;
    rx = wrapCoord(src.finePosition.x + aimXY + off.x, spanFx);
    ry = wrapCoord(src.finePosition.y + aimXY + off.y, spanFy);
    rz = std::clamp(src.finePosition.z + aimZ + off.z, 0, maxFz);
  }
  std::int32_t tx = endFine[0], ty = endFine[1], tz = endFine[2];
  const bool targetLiving =
      ex.target < c.world.creatures.size() && living(c.world.creatures.at(ex.target));
  const bool targetDeadCorpseSuperFireball =
      e.spell == 89u && ex.target < c.world.creatures.size() && !targetLiving &&
      c.world.creatures.at(ex.target).ai.active;
  const bool useTargetAim = targetLiving;
  if ((e.spell == 89u || e.spell == 86u || e.spell == 54u || e.spell == 46u || e.spell == 44u) &&
      !useTargetAim) {
    // Exact Chaos.exe 0x0057ba26: ground-targeted (or dead-target) ET 2/7
    // aims at tile center (x*32 + 16, y*32 + 16, z*16 + 8).
    if (targetDeadCorpseSuperFireball) {
      const auto &tgt = c.world.creatures.at(ex.target);
      tx = wrapCoord(tgt.ai.position.x * 32 + 16, spanFx);
      ty = wrapCoord(tgt.ai.position.y * 32 + 16, spanFy);
      tz = std::clamp(tgt.ai.position.z * 16 + 8, 0, maxFz);
    } else {
      tz = std::clamp(ex.aim.z * 16 + 8, 0, maxFz);
    }
  }
  if (useTargetAim) {
    const auto &tgt = c.world.creatures.at(ex.target);
    const int aimXY = tgt.aimXY > 0 ? tgt.aimXY : int(tgt.width) * 16;
    const int maxHitZ = std::max(1, int(tgt.height) * 16);
    const int aimZ =
        (tgt.aimZ > 0 && tgt.aimZ < maxHitZ) ? tgt.aimZ : int(tgt.height) * 8;
    tx = wrapCoord(tgt.finePosition.x + aimXY, spanFx);
    ty = wrapCoord(tgt.finePosition.y + aimXY, spanFy);
    tz = std::clamp(tgt.finePosition.z + aimZ, 0, maxFz);
  }
  if (e.spell == 89u || e.spell == 86u || e.spell == 54u || e.spell == 46u || e.spell == 44u) {
    // Preserve exact launch-tick ET 2/7 muzzle origin and target aim in
    // e.placement.parameters[0..5] so live straight-ray stepping follows the
    // exact launch ray (including aimZ for height-1 targets).
    startFine = {rx, ry, rz};
    endFine = {tx, ty, tz};
  }
  const std::size_t terrainCount = profile.native.terrain.size();
  const auto &sp = s.spells.at(e.spell);
  const std::int32_t spellSubRange =
      static_cast<std::int32_t>(sp.range > 0 ? sp.range : 12) * 32;
  std::int32_t accDist = 0;
  auto ray = game::Pe32Ray3D::init(rx, ry, rz, tx, ty, tz, dims.x, dims.y, 32, &accDist);
  m::Cell curCell{rx >> 5, ry >> 5, rz >> 4};
  m::Cell prevCell = curCell;
  m::Cell lastBlastCell = curCell;
  for (unsigned st = 1u; st <= 2048u; ++st) {
    if (rx == tx && ry == ty && rz == tz)
      break;
    ray.step(rx, ry, rz, accDist);
    rx = wrapCoord(rx, spanFx);
    ry = wrapCoord(ry, spanFy);
    if (rz < 0 || rz >= dims.z * 16)
      break;
    const int cx = rx >> 5;
    const int cy = ry >> 5;
    const int cz = rz >> 4;
    if (cx != curCell.x || cy != curCell.y || cz != curCell.z) {
      prevCell = curCell;
      curCell = {cx, cy, cz};
      // Exact Chaos.exe 0x004886bf..0x004887e4 -> 0x004ead30:
      // Effect+0x1f6/+0x1fa/+0x1fe (lastBlastCell) updates to prevCell only
      // when curCell leaves the 3D Chebyshev-1 neighborhood of lastBlastCell.
      const int ldx = std::abs(game::pe32TorusSignedDelta(cx, lastBlastCell.x, dims.x));
      const int ldy = std::abs(game::pe32TorusSignedDelta(cy, lastBlastCell.y, dims.y));
      const int ldz = std::abs(cz - lastBlastCell.z);
      if (ldx > 1 || ldy > 1 || ldz > 1)
        lastBlastCell = prevCell;
    }
    const std::size_t idx =
        (std::size_t(cz) * std::size_t(dims.y) + std::size_t(cy)) *
            std::size_t(dims.x) +
        std::size_t(cx);
    if (idx < c.native.cells.size()) {
      const auto &cell = c.native.cells[idx];
      bool blocked = (cell.flags & 0x4000u) != 0u;
      if (!blocked && cell.kind != 0u && cell.kind < terrainCount) {
        game::Pe32VoxelMask32 mask{};
        for (std::size_t i = 0u; i < 32u; ++i)
          mask[i] = std::to_integer<std::uint8_t>(
              profile.native.terrain[cell.kind].unknown_00[i]);
        blocked = game::pe32IsTerrainVoxelSolid(mask, (rx >> 2) & 7, (ry >> 2) & 7,
                                                (rz >> 2) & 3);
      }
      if (blocked) {
        const double hitDist = std::hypot(
            double(game::pe32TorusSignedDelta(rx, startFine[0], spanFx)),
            double(game::pe32TorusSignedDelta(ry, startFine[1], spanFy)));
        travelTicks = (e.spell == 46u || e.spell == 54u || e.spell == 89u)
                          ? unsigned(std::clamp(int((st + unsigned(speed) - 1u) / unsigned(speed)), 1, 20))
                          : unsigned(std::clamp(int(std::floor(hitDist / double(speed))), 1, 20));
        ex.target = UINT32_MAX;
        ex.aim = (e.spell == 89u) ? lastBlastCell : m::Cell{cx, cy, cz};
        break;
      }
    }
    unsigned hitSlot = UINT32_MAX;
    for (std::size_t n = 0u; n < 27u && hitSlot == UINT32_MAX; ++n) {
      const game::Pe32IntVec3 off =
          (n == 0u) ? game::Pe32IntVec3{0, 0, 0} : game::kPe32NeighborOffsets27[n];
      const int nzCell = cz + off.z;
      if (nzCell < 0 || nzCell >= dims.z)
        continue;
      const int nxCell = wrapCoord(cx + off.x, dims.x);
      const int nyCell = wrapCoord(cy + off.y, dims.y);
      const std::size_t nIdx =
          (std::size_t(nzCell) * std::size_t(dims.y) + std::size_t(nyCell)) *
              std::size_t(dims.x) +
          std::size_t(nxCell);
      if (nIdx >= c.native.cells.size())
        continue;
      const std::uint16_t occVal = c.native.cells[nIdx].occupant;
      if (occVal == 0xffffu)
        continue;
      const unsigned occSlot = unsigned(occVal - 1u);
      if (occSlot >= c.world.creatures.size() || occSlot == ex.source)
        continue;
      const auto &occ = c.world.creatures[occSlot];
      if (!living(occ) || (e.spell != 86u && occ.ai.type == 27u))
        continue;
      const std::int32_t hdx =
          game::pe32TorusSignedDelta(rx, occ.finePosition.x, spanFx);
      const std::int32_t hdy =
          game::pe32TorusSignedDelta(ry, occ.finePosition.y, spanFy);
      const std::int32_t hdz = rz - occ.finePosition.z;
      const auto hb = game::Pe32CreatureHitbox::init(
          int(occ.height), occ.width == 2u);
      if (hb.contains(hdx, hdy, hdz)) {
        hitSlot = occSlot;
        break;
      }
    }
    if (hitSlot != UINT32_MAX) {
      const bool intercepted = (hitSlot != ex.target);
      if (e.spell == 89u) {
        if (intercepted) {
          ex.target = UINT32_MAX;
          ex.aim = lastBlastCell;
        }
        travelTicks = unsigned(std::clamp(
            int((st + unsigned(speed) - 1u) / unsigned(speed)), 1, 20));
        break;
      }
      ex.target = hitSlot;
      ex.aim = c.world.creatures[hitSlot].ai.position;
      if (e.spell == 44u || e.spell == 46u || e.spell == 54u || e.spell == 86u) {
        travelTicks = unsigned(std::clamp(
            int((st + unsigned(speed) - 1u) / unsigned(speed)), 1, 20));
      } else {
        const double hitDist = std::hypot(
            double(game::pe32TorusSignedDelta(rx, startFine[0], spanFx)),
            double(game::pe32TorusSignedDelta(ry, startFine[1], spanFy)));
        travelTicks = unsigned(std::clamp(int(std::floor(hitDist / double(speed))), minRayTicks, 20));
      }
      break;
    }
    // Exact Chaos.exe 0x00488b19..0x00488b51 -> return 4 -> 0x0049712f -> 0x00499bcf:
    // ET 7 straight-cast ray expires once (accDist / 2) > (spell.Range * 32 + 32)
    // and destroys the effect WITHOUT calling 0x0048b0f0 (no mana refund).
    if (sp.range > 0 && (accDist / 2) > (spellSubRange + 32)) {
      travelTicks = unsigned(std::clamp(
          int((st + unsigned(speed) - 1u) / unsigned(speed)), 1, 40));
      ex.target = UINT32_MAX;
      ex.aim = m::Cell{cx, cy, cz};
      ex.appliedCount = 1u;
      return true;
    }
  }
  return false;
}

bool isLiveBallisticSpell(unsigned spell) {
  return spell == 33u || spell == 35u || spell == 38u || spell == 43u ||
         spell == 50u || spell == 52u || spell == 58u || spell == 62u ||
         spell == 65u || spell == 68u || spell == 69u || spell == 70u ||
         spell == 75u || spell == 76u || spell == 77u || spell == 81u ||
         spell == 91u || spell == 92u;
}

void computeBallisticOriginAndAim(const cs::Continuation &c,
                                  const Profile &profile,
                                  const cs::NativeWizardEffect &e,
                                  bool useOriginCell,
                                  std::array<int, 3> startFine,
                                  std::array<int, 3> endFine,
                                  game::Pe32IntVec3 &bOrigin,
                                  game::Pe32IntVec3 &bAim) {
  const auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);

  const std::int32_t casterZ =
      (!useOriginCell && ex.source < c.world.creatures.size())
          ? std::clamp(c.world.creatures.at(ex.source).finePosition.z +
                           int(c.world.creatures.at(ex.source).height) * 8,
                       0, maxFz)
          : startFine[2];
  bOrigin = {startFine[0], startFine[1], casterZ};
  if (isLiveBallisticSpell(e.spell) &&
      !useOriginCell && ex.source < c.world.creatures.size()) {
    // Exact Chaos.exe 0x0057b915..0x0057b99e (ET 6 launch origin):
    // finePosition + aim + CreatureDef.muzzleOffsets[facing].
    const auto &src = c.world.creatures.at(ex.source);
    const unsigned dir = ex.source < c.actions.motion.size()
                             ? (c.actions.motion[ex.source].direction & 7u)
                             : 0u;
    const m::Cell off =
        src.ai.type < profile.native.types.size()
            ? profile.native.types[src.ai.type].muzzleOffsets.at(dir)
            : m::Cell{};
    const int aimXY = src.aimXY > 0 ? src.aimXY : int(src.width) * 16;
    const int aimZ = src.aimZ > 0 ? src.aimZ : int(src.height) * 8;
    bOrigin = {
        wrapCoord(src.finePosition.x + aimXY + off.x, spanFx),
        wrapCoord(src.finePosition.y + aimXY + off.y, spanFy),
        std::clamp(src.finePosition.z + aimZ + off.z, 0, maxFz)};
  }
  // Exact Chaos.exe 0x0057b9eb..0x0057ba26: when targeting a living creature,
  // aim at (fine.x + width*16, fine.y + width*16, fine.z + height*8); otherwise
  // aim at ground tile center (aim.z*16 + 8).
  bAim = {endFine[0], endFine[1], std::clamp(ex.aim.z * 16 + 8, 0, maxFz)};
  if (ex.target < c.world.creatures.size() &&
      (living(c.world.creatures.at(ex.target)) ||
       (e.spell == 52u && c.world.creatures.at(ex.target).ai.active &&
        (c.world.creatures.at(ex.target).ai.corpseA != 0u ||
         c.world.creatures.at(ex.target).ai.corpseB != 0u)))) {
    const auto &tgt = c.world.creatures.at(ex.target);
    const int aimXY = tgt.aimXY > 0 ? tgt.aimXY : int(tgt.width) * 16;
    const int aimZ = tgt.aimZ > 0 ? tgt.aimZ : int(tgt.height) * 8;
    bAim = {
        wrapCoord(tgt.finePosition.x + aimXY, spanFx),
        wrapCoord(tgt.finePosition.y + aimXY, spanFy),
        std::clamp(tgt.finePosition.z + aimZ, 0, maxFz)};
  }
}

bool isBallisticTerrainVoxelSolid(const cs::Continuation &c,
                                  const Profile &profile,
                                  std::int32_t tx, std::int32_t ty, std::int32_t tz,
                                  std::int32_t vx, std::int32_t vy, std::int32_t vz) {
  const auto dims = c.world.dimensions;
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
  if (cell.kind == 0u || cell.kind >= profile.native.terrain.size())
    return false;
  game::Pe32VoxelMask32 mask{};
  for (std::size_t i = 0u; i < 32u; ++i)
    mask[i] = std::to_integer<std::uint8_t>(profile.native.terrain[cell.kind].unknown_00[i]);
  return game::pe32IsTerrainVoxelSolid(mask, vx & 7, vy & 7, vz & 3);
}

void probeBallisticCreatureSpan(
    const cs::Continuation &c, const cs::NativeExtendedEffect &ex,
    const game::Pe32IntVec3 &bAim,
    std::int32_t cx, std::int32_t cy, std::int32_t zCell,
    std::int32_t cellGx, std::int32_t cellGy, bool isFine,
    const std::function<void(std::int32_t, std::int32_t)> &blockSpan) {
  const auto dims = c.world.dimensions;
  if (zCell < 0 || zCell >= dims.z)
    return;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int wx = wrapCoord(cx, dims.x);
  const int wy = wrapCoord(cy, dims.y);
  const std::size_t idx =
      (std::size_t(zCell) * std::size_t(dims.y) + std::size_t(wy)) *
          std::size_t(dims.x) +
      std::size_t(wx);
  if (idx >= c.native.cells.size())
    return;
  const auto &cell = c.native.cells[idx];
  if ((cell.flags & 0x3u) == 0u || cell.occupant == 0xffffu)
    return;
  const unsigned ordinal = unsigned(cell.occupant - 1u);
  if (ordinal == ex.source || ordinal >= c.world.creatures.size())
    return;
  if (ex.target < c.world.creatures.size() && ordinal == ex.target)
    return;
  const auto &actor = c.world.creatures[ordinal];
  // Exact Chaos.exe 0x004e2678: 0x004e1db0 does NOT filter on health > 0, so
  // falling airborne corpses (behavior 16, hp == 0) that still occupy cell.occupant
  // deflect parabolic throw arcs identically to living creatures.
  if (!actor.ai.active || actor.ai.type == 27u)
    return;
  const std::int32_t cAimX = wrapCoord(actor.finePosition.x + actor.aimXY, spanFx);
  const std::int32_t cAimY = wrapCoord(actor.finePosition.y + actor.aimXY, spanFy);
  const std::int32_t cAimZ = actor.finePosition.z + actor.aimZ;
  if (((cAimX ^ bAim.x) & ~31) == 0 &&
      ((cAimY ^ bAim.y) & ~31) == 0 &&
      ((cAimZ ^ bAim.z) & ~15) == 0)
    return;
  const std::int32_t zPx = zCell * 16;
  if (!isFine) {
    blockSpan(zPx, 16);
    return;
  }
  const std::int32_t dx =
      game::pe32TorusSignedDelta(cellGx, actor.finePosition.x, spanFx);
  const std::int32_t dy =
      game::pe32TorusSignedDelta(cellGy, actor.finePosition.y, spanFy);
  const std::int32_t boundXY = std::min<std::int32_t>(64, int(actor.width) * 32);
  if (dx < 0 || dx >= boundXY || dy < 0 || dy >= boundXY)
    return;
  const std::int32_t actorTop = actor.finePosition.z + int(actor.height) * 16;
  const std::int32_t zLo = std::max(zPx, actor.finePosition.z);
  std::int32_t zHi = actorTop;
  if (std::uint32_t(zPx) <= std::uint32_t(actorTop - 31))
    zHi = zPx + 16;
  zHi = std::min<std::int32_t>(zHi, dims.z * 16);
  if (zLo >= zHi)
    return;
  const auto hb = game::Pe32CreatureHitbox::init(
      int(actor.height), actor.width == 2u);
  for (std::int32_t zi = zLo; zi < zHi; zi += 4) {
    const std::int32_t dz = zi - actor.finePosition.z;
    if (hb.contains(dx, dy, dz))
      blockSpan(zi, 4);
  }
}

void initLiveBallisticDelivery(const cs::Continuation &c,
                               cs::NativeWizardEffect &e,
                               unsigned deliveryType,
                               const game::Pe32IntVec3 &bOrigin,
                               std::array<int, 3> startFine,
                               std::array<int, 3> endFine,
                               const game::Pe32BallisticLaunchSolution &sol) {
  auto &ex = *e.extended;
  // Exact Chaos.exe 0x004970e0 case 6 -> 0x00489080 -> 0x004883f0(1):
  // Step ET 6 ballistic orb live each tick against current creature hitboxes,
  // solid terrain/totems, Z bounds (return 2 -> no refund), and max range.
  ex.kind = cs::NativeExtendedEffectKind::castDelivery;
  ex.hopsRemaining = deliveryType;
  ex.pulseInterval = 80u;
  ex.pulseCounter = 0u;
  ex.remainingTicks = 85u;
  ex.trailCells.clear();
  ex.trailCells.push_back(ex.origin);
  setCastDeliveryPlacement(c, e, bOrigin.x, bOrigin.y, bOrigin.z,
                           startFine, endFine, 0);
  auto floatBits = [](float v) -> std::uint32_t {
    std::uint32_t u = 0u;
    std::memcpy(&u, &v, sizeof(u));
    return u;
  };
  e.placement.parameters[0] = static_cast<std::uint32_t>(bOrigin.x);
  e.placement.parameters[1] = static_cast<std::uint32_t>(bOrigin.y);
  e.placement.parameters[2] = static_cast<std::uint32_t>(bOrigin.z);
  e.placement.parameters[3] = floatBits(sol.vx);
  e.placement.parameters[4] = floatBits(sol.vy);
  e.placement.parameters[5] = floatBits(sol.vz);
  e.placement.parameters[6] = 0u; // accumulated distance (+0x1ce)
  e.placement.parameters[7] = 1u; // live ballistic ET 6 flag
  // Exact Chaos.exe Effect+0x1f6/+0x1fa/+0x1fe (lastBlastCell), updated via 0x004887bd -> 0x004ead30.
  e.placement.parameters[8] = static_cast<std::uint32_t>(std::max(0, bOrigin.x >> 5));
  e.placement.parameters[9] = static_cast<std::uint32_t>(std::max(0, bOrigin.y >> 5));
  e.placement.parameters[10] = static_cast<std::uint32_t>(std::max(0, bOrigin.z >> 4));
}

void traceStaticBallisticArc(const cs::Continuation &c,
                             const Profile &profile,
                             cs::NativeWizardEffect &e,
                             const game::Pe32IntVec3 &bOrigin,
                             const game::Pe32BallisticLaunchSolution &sol,
                             unsigned &travelTicks) {
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  std::int32_t x = bOrigin.x, y = bOrigin.y, z = bOrigin.z;
  m::Cell prevCell{x >> 5, y >> 5, z >> 4};
  m::Cell curCell = prevCell;
  bool hit = false;
  unsigned hitFrame = 5u;
  unsigned hitCreatureSlot = UINT32_MAX;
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
      if (isBallisticTerrainVoxelSolid(c, profile, curCell.x, curCell.y, curCell.z,
                                       (x >> 2) & 7, (y >> 2) & 7, (z >> 2) & 3)) {
        hitFrame = unsigned(frame);
        hit = true;
        break;
      }
      // Exact Chaos.exe 0x00488440: THROWCAST orb also collides with living
      // non-caster creature hitboxes along the flight ray.
      if ((e.spell == 33u || e.spell == 50u) && curCell.z >= 0 && curCell.z < dims.z) {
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
                if (e.spell != 33u)
                  curCell = occ.ai.position;
                hitCreatureSlot = occSlot;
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
  if (!hit)
    return;
  travelTicks = std::clamp(hitFrame, 2u, 40u);
  if (e.spell == 58u) {
    ex.aim = prevCell;
  } else if (e.spell == 33u && !(curCell == ex.aim)) {
    // Exact Chaos.exe 0x0048d92f: if ballistic arc hits a mid-air obstacle
    // (e.g. Totem pillar at z=9), Gooey Blob lands on that obstacle cell.
    ex.aim = curCell;
    ex.trailCells = {curCell};
  } else if (e.spell == 50u && hitCreatureSlot < c.world.creatures.size()) {
    // Exact Chaos.exe 0x00488440 -> 0x0048d033 (SPELL_50 Lure THROWCAST):
    // An intervening creature hitbox intercepts the throw-arc and receives Lure.
    ex.target = hitCreatureSlot;
    ex.aim = curCell;
  }
}

bool initBallisticThrowCast(const cs::Continuation &c,
                            const Profile &profile,
                            cs::NativeWizardEffect &e,
                            unsigned deliveryType,
                            bool useOriginCell,
                            std::array<int, 3> startFine,
                            std::array<int, 3> endFine,
                            int speed,
                            unsigned &travelTicks) {
  // Exact Chaos.exe 0x00488440 -> 0x0048dc0f / 0x0048d85b / 0x0048d92f (THROWCAST):
  // Simulate the ballistic orb with pe32SolveBallisticThrowVelocity + Pe32Ray3D to
  // recover exact flight duration (and for SPELL_58 Fire / SPELL_33 Gooey Blob / SPELL_65
  // Pestilence, the actual impact cell so mid-air obstacles & creatures intercept the arc).
  const auto dims = c.world.dimensions;
  game::Pe32IntVec3 bOrigin{};
  game::Pe32IntVec3 bAim{};
  computeBallisticOriginAndAim(c, profile, e, useOriginCell, startFine, endFine, bOrigin, bAim);

  auto voxelProbe = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                        std::int32_t vx, std::int32_t vy,
                        std::int32_t vz) -> bool {
    return isBallisticTerrainVoxelSolid(c, profile, tx, ty, tz, vx, vy, vz);
  };
  const bool useLiveBallistic = isLiveBallisticSpell(e.spell);
  game::Pe32BallisticCreatureProbe creatureProbe;
  if (useLiveBallistic || e.spell == 33u || e.spell == 76u) {
    creatureProbe = [&](std::int32_t cx, std::int32_t cy, std::int32_t zCell,
                        std::int32_t cellGx, std::int32_t cellGy, bool isFine,
                        const std::function<void(std::int32_t, std::int32_t)> &blockSpan) {
      probeBallisticCreatureSpan(c, *e.extended, bAim, cx, cy, zCell, cellGx, cellGy,
                                 isFine, blockSpan);
    };
  }
  const auto &ex = *e.extended;
  game::Pe32MovingCasterLeadInput lead{};
  const game::Pe32MovingCasterLeadInput *leadPtr = nullptr;
  if (ex.target < c.world.creatures.size() &&
      ex.target < c.execution.size() &&
      ex.target < c.actions.segments.size()) {
    const auto &tgt = c.world.creatures[ex.target];
    const auto &seg = c.actions.segments[ex.target];
    if (tgt.ai.active && tgt.ai.action == 2u && seg.cursor < seg.count) {
      const auto &wp = seg.route.at(seg.cursor).position;
      lead.casterAction = std::int32_t(tgt.ai.action);
      lead.motionSpeed = std::int32_t(c.execution[ex.target].moveVariant);
      lead.casterTile = {tgt.ai.position.x, tgt.ai.position.y, tgt.ai.position.z};
      lead.nextWaypoint = {wp.x, wp.y, wp.z};
      lead.mapWidthTiles = dims.x;
      lead.mapHeightTiles = dims.y;
      leadPtr = &lead;
    }
  }
  const auto sol = game::pe32SolveBallisticThrowVelocity(
      bOrigin, bAim, speed, dims.x, dims.y, dims.z, voxelProbe, true,
      game::kPe32BallisticGravity, leadPtr, creatureProbe);
  const bool hasSolution =
      sol.clear || sol.vx != 0.0f || sol.vy != 0.0f || sol.vz != 0.0f;
  if (!hasSolution)
    return false;
  if (useLiveBallistic) {
    initLiveBallisticDelivery(c, e, deliveryType, bOrigin, startFine, endFine, sol);
    return true;
  }
  traceStaticBallisticArc(c, profile, e, bOrigin, sol, travelTicks);
  return false;
}

bool isBallisticThrowSpell(unsigned spell) {
  return spell == 35u || spell == 38u || spell == 43u || spell == 52u ||
         spell == 58u || spell == 62u || spell == 65u || spell == 68u ||
         spell == 69u || spell == 70u || spell == 76u || spell == 81u ||
         spell == 91u || spell == 92u || spell == 33u || spell == 50u ||
         spell == 75u || spell == 77u;
}

void adjustSpellSpecificTravelTicks(const cs::Continuation &c,
                                    const cs::NativeWizardState &s,
                                    const cs::NativeWizardEffect &e,
                                    double distFine, int speed,
                                    unsigned &travelTicks) {
  const auto &ex = *e.extended;
  if (e.spell == 46u && !s.economy.originalRules) {
    travelTicks = std::max(10u, unsigned(std::clamp(
                                    int(std::ceil(distFine / double(speed))), 10, 20)));
  } else if (e.spell == 75u) {
    // Exact Chaos.exe SPELL_75 Tornado THROWCAST ballistic arc arrival (+1 tick).
    travelTicks = std::min(20u, travelTicks + 1u);
  } else if ((e.spell == 86u || e.spell == 89u) && !s.economy.originalRules &&
             travelTicks > 2u && ex.target < c.world.creatures.size()) {
    // Exact Chaos.exe LOF_STRAIGHTCAST target-body hit timing: 1x1 hits 1 tick early,
    // 2x2 footprint (e.g. Dragon) enters the closer edge 1 additional tick earlier.
    const bool largeTarget =
        (e.spell == 86u || e.spell == 89u) && s.economy.originalRules &&
        ex.target < c.world.creatures.size() &&
        living(c.world.creatures.at(ex.target)) &&
        c.world.creatures.at(ex.target).width == 2u;
    travelTicks -= (largeTarget && travelTicks > 3u) ? 2u : 1u;
  }
}

} // namespace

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
  std::array<int, 3> startFine{};
  std::array<int, 3> endFine{};
  resolveCastDeliveryEndpoints(c, e, useOriginCell, startFine, endFine);

  const int dxFine = game::pe32TorusSignedDelta(endFine[0], startFine[0], spanFx);
  const int dyFine = game::pe32TorusSignedDelta(endFine[1], startFine[1], spanFy);
  const double distFine = std::hypot(double(dxFine), double(dyFine));
  if (deliveryType == 30u && s.economy.originalRules && dims.z > 0) {
    // Exact Chaos.exe 0x00495807..0x0049582e (Effect::SetType(0x1e) ET 30 AGENT3)
    // + 0x004980e8 (Effect::Tick case 0x1e) + 0x004e6950 (effects.cfg [SPELL_CAST_EFFECT]
    // IndirectSpellParticlePeriod = 3 -> ds:0x5e147c):
    // pure countdown timer independent of horizontal distance:
    //   timer = ((dims.z * 16 + targetAimXY - startFineZ) / 12) + 3.
    const int targetAimXY =
        (ex.target < c.world.creatures.size() && c.world.creatures.at(ex.target).aimXY > 0)
            ? c.world.creatures.at(ex.target).aimXY
            : 16;
    const int casterStartZ =
        (ex.source < c.world.creatures.size())
            ? (c.world.creatures.at(ex.source).finePosition.z +
               (c.world.creatures.at(ex.source).aimZ > 0
                    ? c.world.creatures.at(ex.source).aimZ
                    : int(c.world.creatures.at(ex.source).height) * 8))
            : startFine[2];
    const int startZ = std::clamp(casterStartZ, 0, std::max(0, dims.z * 16 - 1));
    const int num = std::max(0, dims.z * 16 + targetAimXY - startZ);
    // 0x004980e8 tests `timer > 0` before decrementing (timer..1 = timer ticks), then
    // fires 0x0048b0f0 when timer == 0 on tick (spawnTick + timer + 1).
    const unsigned et30Ticks = std::max(1u, unsigned(num / 12) + 4u);
    // Exact Chaos.exe 0x0057b9eb..0x0057ba26 + 0x0049422e..0x00494272:
    // ET 30 (AGENT3) spawns stationary at target's aim center
    // (target.fine + [aimXY, aimXY, aimZ]), not at the caster's origin.
    const int maxFz = std::max(0, dims.z * 16 - 1);
    std::array<int, 3> et30Pos = endFine;
    if (ex.target < c.world.creatures.size() && living(c.world.creatures.at(ex.target))) {
      const auto &tgt = c.world.creatures.at(ex.target);
      const int tAimXY = tgt.aimXY > 0 ? tgt.aimXY : int(tgt.width) * 16;
      const int tAimZ = tgt.aimZ > 0 ? tgt.aimZ : int(tgt.height) * 8;
      et30Pos = {wrapCoord(tgt.finePosition.x + tAimXY, spanFx),
                 wrapCoord(tgt.finePosition.y + tAimXY, spanFy),
                 std::clamp(tgt.finePosition.z + tAimZ, 0, maxFz)};
    } else if (s.economy.originalRules) {
      // Exact Chaos.exe 0x0057ba2c: ground/corpse aim snaps to cell center (z*16 + 8).
      et30Pos = {wrapCoord(ex.aim.x * 32 + 16, spanFx),
                 wrapCoord(ex.aim.y * 32 + 16, spanFy),
                 std::clamp(ex.aim.z * 16 + 8, 0, maxFz)};
    }
    ex.kind = cs::NativeExtendedEffectKind::castDelivery;
    ex.hopsRemaining = 30u;
    ex.pulseInterval = et30Ticks;
    ex.pulseCounter = 0u;
    ex.remainingTicks = et30Ticks + 1u;
    ex.trailCells.clear();
    ex.trailCells.push_back(ex.origin);
    setCastDeliveryPlacement(c, e, et30Pos[0], et30Pos[1], et30Pos[2],
                             startFine, et30Pos, 0);
    return true;
  }
  const auto &sp = s.spells.at(e.spell);
  const int speed = std::clamp(sp.speed > 0 ? sp.speed : 20, 10, 48);
  if (distFine < 16.0) {
    if (isBallisticThrowSpell(e.spell) && deliveryType == 6u && s.economy.originalRules &&
        !c.native.cells.empty() && dims.x > 0 && dims.y > 0 && dims.z > 0) {
      unsigned verticalTravel = 16u;
      if (initBallisticThrowCast(c, profile, e, deliveryType, useOriginCell, startFine, endFine,
                                 speed, verticalTravel)) {
        return true;
      }
    }
    return false;
  }
  unsigned travelTicks =
      unsigned(std::clamp(int((deliveryType == 7u || e.spell == 60u || e.spell == 85u) &&
                                      e.spell != 86u && e.spell != 89u
                                  ? std::ceil(distFine / double(speed))
                                  : std::lround(distFine / double(speed))),
                          2, 20));
  bool straightCastExpiredOutOfRange = false;
  if (deliveryType == 7u &&
      (e.spell == 44u || e.spell == 46u || e.spell == 54u || e.spell == 86u ||
       e.spell == 89u) &&
      s.economy.originalRules) {
    straightCastExpiredOutOfRange = refineStraightCastTravelAndCollision(
        c, profile, s, e, useOriginCell, startFine, endFine,
        speed, distFine, travelTicks);
  }
  if (isBallisticThrowSpell(e.spell) && deliveryType == 6u && s.economy.originalRules &&
      !c.native.cells.empty() && dims.x > 0 && dims.y > 0 && dims.z > 0) {
    if (initBallisticThrowCast(c, profile, e, deliveryType, useOriginCell, startFine, endFine,
                               speed, travelTicks)) {
      return true;
    }
  } else {
    adjustSpellSpecificTravelTicks(c, s, e, distFine, speed, travelTicks);
  }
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
  if (straightCastExpiredOutOfRange)
    e.placement.parameters[7] = 2u;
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
  const std::uint32_t savedFireClusterOrd =
      e.placement.parameters[kPe32FireClusterOrdParam];
  const std::uint32_t savedCastPoolUsed =
      e.placement.parameters[kPe32CastPoolUsedParam];
  const auto savedUnits = e.placement.units;
  e.placement = {};
  if (spell == 68u)
    e.placement.units = savedUnits;
  e.placement.parameters[kPe32FireClusterOrdParam] = savedFireClusterOrd;
  e.placement.parameters[kPe32CastPoolUsedParam] = savedCastPoolUsed;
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
    if (desc.warmupTicks > 0u && ex.target != UINT32_MAX) {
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
    if (desc.warmupTicks > 0u) {
      // Exact Chaos.exe 0x00494ab0 case 0x45 (ET 69 Judgement, ANI_58 = Effects10.ani seq 1):
      // 43 ANI records total — fires event 2 (0x00493a20 sky bolts) at record 19 (t+20)
      // and plays 22 trailing frames before opcode 6 frees the EffectManager slot at t+43.
      // Exact Chaos.exe 0x00496844 (ET 18 Terror, [ANI_50] Effects8.ani seq 0):
      // speed=2, 7 intro frames (event 2 at t+14) + 37 outro frames + STOP = 89 ticks.
      if (s.economy.originalRules && desc.kind == Pe32SpellHandlerKind::judgement) {
        ex.remainingTicks = 43u;
      } else if (s.economy.originalRules && desc.kind == Pe32SpellHandlerKind::terror) {
        ex.remainingTicks = std::max(ex.remainingTicks, 89u);
      } else {
        ex.remainingTicks = std::max(ex.remainingTicks, desc.warmupTicks + 2u);
      }
    }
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
  ++c.native.cellEpoch;
  cs::NativeCreatureGeometry geom(c, profile.native);
  geom.syncEditedCell(idx);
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
  if (!aboveIsGround16) {
    c.native.cells[aboveIdx].flags |= 0x10u;
    ++c.native.cellEpoch;
    geom.syncEditedCell(aboveIdx);
  }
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
      if (!coveredByOtherFire(fc.x, fc.y, z)) {
        c.native.cells[idx].flags &= static_cast<std::uint16_t>(~0x10u);
        ++c.native.cellEpoch;
        cs::NativeCreatureGeometry(c, profile.native).syncEditedCell(idx);
      }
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

} // namespace mnm::encounter::spell_detail

namespace mnm::encounter {

void resolvePe32DragonFireTerrainImpact(cs::Continuation &c, const Profile &profile,
                                        cs::NativeWizardState &s, unsigned source,
                                        unsigned owner, cs::model::Cell impactCell,
                                        int damage, unsigned preferredEffSlot) {
  const auto dims = c.world.dimensions;
  const bool inBounds = impactCell.x >= 0 && impactCell.x < dims.x &&
                        impactCell.y >= 0 && impactCell.y < dims.y &&
                        impactCell.z >= 0 && impactCell.z < dims.z;
  if (inBounds) {
    game::Pe32BlastWaveGrid singleCell{};
    singleCell.center = {impactCell.x, impactCell.y, impactCell.z};
    singleCell.power[game::Pe32BlastWaveGrid::index(
        game::kPe32BlastGridCenter, game::kPe32BlastGridCenter,
        game::kPe32BlastGridCenter)] = std::max(1, damage);
    (void)applyNativeBlastWaveGridTerrainDamage(c, profile, singleCell);
  }
  const unsigned roll =
      (cs::model::nextRandom(c.native.random) & 0x7fffffffu) % 99u + 1u;
  if (!inBounds)
    return;
  const std::size_t idx =
      (std::size_t(impactCell.z) * std::size_t(dims.y) + std::size_t(impactCell.y)) *
          std::size_t(dims.x) +
      std::size_t(impactCell.x);
  if (idx >= c.native.cells.size())
    return;
  const auto &cell = c.native.cells[idx];
  if (cell.kind == 0u || (cell.flags & 0x10u) != 0u)
    return;
  const unsigned threshold =
      (99u < s.spells.size() && s.spells[99u].duration > 0)
          ? unsigned(s.spells[99u].duration)
          : 0u;
  if (roll < threshold)
    return;

  unsigned chosenSlot = UINT32_MAX;
  if (preferredEffSlot < s.effects.size() && !s.effects[preferredEffSlot].active &&
      !isPe32EffectSlotBusy(c, preferredEffSlot)) {
    chosenSlot = preferredEffSlot;
  } else {
    for (unsigned j = 0u; j < s.effects.size(); ++j) {
      if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
        chosenSlot = j;
        break;
      }
    }
  }
  const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
  if (chosenSlot == UINT32_MAX && s.effects.size() < cap) {
    chosenSlot = unsigned(s.effects.size());
    s.effects.emplace_back();
  }
  if (chosenSlot == UINT32_MAX)
    return;

  auto &fe = s.effects[chosenSlot];
  const unsigned gen = fe.generation;
  fe = {};
  fe.generation = gen + 1u;
  if (fe.generation == 0u)
    fe.generation = 1u;
  fe.active = true;
  fe.spell = 58u;
  cs::NativeExtendedEffect fex{};
  fex.kind = cs::NativeExtendedEffectKind::persistentZone;
  fex.source = source;
  fex.target = UINT32_MAX;
  fex.owner = owner;
  fex.origin = impactCell;
  fex.aim = impactCell;
  fex.radius = 1u;
  fex.damage = 0;
  fex.remainingTicks = 600u;
  fex.pulseInterval = 1u;
  fex.pulseCounter = 0u;
  fex.appliedCount = 17u;
  fex.hopsRemaining = 64u;
  fex.resolved = false;
  fex.trailCells.push_back(impactCell);
  fe.extended = std::move(fex);
  if (!spell_detail::validateAndDropFireAnchor(c, profile, fe)) {
    fe.active = false;
    fe.extended.reset();
    return;
  }
  const auto &lc = fe.extended->trailCells[0];
  const std::size_t lIdx =
      (std::size_t(lc.z) * std::size_t(dims.y) + std::size_t(lc.y)) *
          std::size_t(dims.x) +
      std::size_t(lc.x);
  const unsigned lBurn =
      lIdx < c.native.cells.size()
          ? std::max(1u, spell_detail::terrainBurnTimeC4(profile, c.native.cells[lIdx].kind))
          : 1u;
  fe.placement.parameters[0] =
      (c.native.tick & 0x7ffu) | ((std::min(lBurn, 0x7ffu) & 0x7ffu) << 11u) |
      ((std::min(chosenSlot, 0x3ffu) & 0x3ffu) << 22u);
  spell_detail::setFireTileBirthTickAt(fe, 0u, c.native.tick);
}

} // namespace mnm::encounter

namespace mnm::encounter::spell_detail {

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
  if (!baseCell)
    return false;
  // Exact Chaos.exe 0x0048d8cb -> 0x00489f90 (Effect::StepUpOffSolidBlock):
  // If the orb impacted a full solid block (kind != 0 && classification_94 == 0x10),
  // step up 1 Z layer; fail (1011 + refund) if out of Z bounds or the cell above is
  // also a solid block.
  bool stepUpBlocked = false;
  if (baseCell->kind != 0u && baseCell->kind < profile.native.terrain.size() &&
      profile.native.terrain[baseCell->kind].classification_94 == 0x10) {
    ++ex.aim.z;
    if (e.placement.active)
      e.placement.position[2] = unsigned(std::max(0, ex.aim.z));
    const auto *aboveCell = cellAt(ex.aim.x, ex.aim.y, ex.aim.z);
    if (!aboveCell ||
        (aboveCell->kind != 0u && aboveCell->kind < profile.native.terrain.size() &&
         profile.native.terrain[aboveCell->kind].classification_94 == 0x10)) {
      stepUpBlocked = true;
    } else {
      baseCell = aboveCell;
    }
  }
  const auto *belowCell = cellAt(ex.aim.x, ex.aim.y, ex.aim.z - 1);
  if (stepUpBlocked) {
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
  bool baseHasCreature = (baseCell->occupant != 0xffffu);
  for (const auto &a : c.world.creatures) {
    if (baseHasCreature)
      break;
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
    if ((cell->flags & 0x4000u) != 0u || cell->occupant != 0xffffu)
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
  // Exact Chaos.exe 0x0048fdd0: rising totem cancels overlapping non-cluster Fire (58)
  // and Gooey Blob (33) immediately; multi-tile Fire BlastWave clusters (hopsRemaining == 64)
  // are cancelled on slice 0 by stepTotemWarmup (0x0048fdd0) on the next tick.
  for (auto &other : s.effects) {
    if (&other == &e || !other.active || !other.extended)
      continue;
    if (other.spell != 58u && other.spell != 33u)
      continue;
    auto &oex = *other.extended;
    if (other.spell == 58u && oex.hopsRemaining == 64u)
      continue;
    if (oex.aim.x == ex.aim.x && oex.aim.y == ex.aim.y &&
        std::abs(oex.aim.z - ex.aim.z) <= 1) {
      if (other.spell == 58u)
        clearFireHazardFlags(c, profile, other);
      other.active = false;
      other.extended.reset();
    }
  }
  return true;
}

bool snapGroundSpellAnchor25(cs::Continuation &c, const Profile &profile,
                             cs::NativeWizardEffect &e) {
  if (!e.extended)
    return true;
  const auto &desc = pe32SpellDescriptor(e.spell);
  // Exact Chaos.exe 0x00493530 callers: Judgement (SPELL_81 @ 0x48d5e7) and
  // Terror ground-cast (SPELL_76 @ 0x48e8d9), which always call 0x0048a0c0 first;
  // plus Gooey Blob (SPELL_33 @ 0x0048d9b4..0x0048db28), which drops air impacts
  // onto the ground surface before ET 25 (GOOEY_BLOBSTART) init without 25-cell snap.
  if (desc.kind != Pe32SpellHandlerKind::judgement &&
      desc.kind != Pe32SpellHandlerKind::terror &&
      desc.kind != Pe32SpellHandlerKind::gooeyBlob) {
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

  if (desc.kind == Pe32SpellHandlerKind::gooeyBlob) {
    // Exact Chaos.exe 0x0048db13..0x0048db22: abort if landed cell already has blob flag 0x20.
    const std::size_t idx =
        (std::size_t(ex.aim.z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ex.aim.x);
    if (idx < c.native.cells.size() && (c.native.cells[idx].flags & 0x20u) != 0u)
      return false;
    return true;
  }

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
  std::optional<unsigned> exactCellOccupantSlot;
  if (originalRules && !c.native.cells.empty() &&
      ex.aim.x >= 0 && ex.aim.x < dims.x && ex.aim.y >= 0 && ex.aim.y < dims.y &&
      ex.aim.z >= 0 && ex.aim.z < dims.z) {
    const std::size_t aimIdx =
        (std::size_t(ex.aim.z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ex.aim.x);
    if (aimIdx < c.native.cells.size() && c.native.cells[aimIdx].occupant != 0xffffu &&
        c.native.cells[aimIdx].occupant > 0u) {
      exactCellOccupantSlot = unsigned(c.native.cells[aimIdx].occupant - 1u);
    } else {
      return;
    }
  }
  for (const auto &a : c.world.creatures) {
    if (!living(a) || a.width != 2u)
      continue;
    if (exactCellOccupantSlot && a.ai.slot != *exactCellOccupantSlot)
      continue;
    // Exact Chaos.exe 0x0048ad20 does not filter wizards/allies/MR when wrapping 2x2 footprints.
    if (!originalRules &&
        (m::isWizardKind(a.ai.kind) || isAllied(c, int(ex.owner), a.ai.owner) ||
         isTargetMagicImmune(c, a.ai.slot, &profile))) {
      continue;
    }
    bool overlaps = exactCellOccupantSlot.has_value();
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
    // Exact Chaos.exe 0x0048ad90..0x0048ae3b: whenever the parent Gooey Blob is not
    // already on the 2x2 creature's anchor cell (coveredCells[0]), relocate the parent
    // onto coveredCells[0] (whether stationary or moving) so the 3 siblings occupy
    // coveredCells[1..3] without duplicating a corner cell.
    const m::Cell rootCell{wrap.coveredCells[0].x, wrap.coveredCells[0].y, wrap.coveredCells[0].z};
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
        // Exact Chaos.exe 0x0048af92 / 0x0048acbc: record sibling's initial
        // duration (+0x50) so child blobs spread from a 2x2 sibling compute
        // parentInitialDuration - SpellStrength rather than decaying from live remainingTicks.
        sib.placement.parameters[4] = siblingDur;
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

void morphTerrainUnderCreatureFootprint(cs::Continuation &c, const Profile &profile,
                                        const cs::model::AutonomousCreature &a) {
  if (!a.ai.active || !a.ai.health || a.ai.flying)
    return;
  const auto d = c.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 0 || profile.native.terrain.empty())
    return;
  const int z = a.ai.position.z;
  if (z < 0 || z >= d.z)
    return;
  const int w = std::max(1, int(a.width));
  const bool wrapToroidal = profile.navigationSeal.empty();
  cs::NativeCreatureGeometry geometry(c, profile.native);
  for (int oy = 0; oy < w; ++oy) {
    for (int ox = 0; ox < w; ++ox) {
      const int x = wrapToroidal ? spell_detail::wrapCoord(a.ai.position.x + ox, d.x)
                                 : (a.ai.position.x + ox);
      const int y = wrapToroidal ? spell_detail::wrapCoord(a.ai.position.y + oy, d.y)
                                 : (a.ai.position.y + oy);
      if (x < 0 || x >= d.x || y < 0 || y >= d.y)
        continue;
      std::size_t idx =
          (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
          std::size_t(x);
      if (idx >= c.native.cells.size())
        continue;
      std::uint16_t kind = c.native.cells[idx].kind;
      // Exact Chaos.exe 0x0051ab38..0x0051ab72 / 0x0051ac73..0x0051acb2:
      // if cell at (x,y,z) has classification_94 == 16, probe supporting tile (x,y,z-1).
      if (kind < profile.native.terrain.size() &&
          profile.native.terrain[kind].classification_94 == 16u && z > 0) {
        idx = (std::size_t(z - 1) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
              std::size_t(x);
        kind = c.native.cells[idx].kind;
      }
      if (kind >= profile.native.terrain.size())
        continue;
      std::int32_t morphKind = -1;
      std::memcpy(&morphKind, profile.native.terrain[kind].unknown_b1.data() + 0x17,
                  sizeof(morphKind));
      if (morphKind < 0 || std::size_t(morphKind) >= profile.native.terrain.size() ||
          std::uint16_t(morphKind) == kind)
        continue;
      auto &cell = c.native.cells[idx];
      const bool unoccupied = (cell.occupant == 0xffffu);
      if (unoccupied && profile.native.terrain[kind].classification_94 == 16u)
        cell.flags &= static_cast<std::uint16_t>(~0x0001u);
      cell.kind = static_cast<std::uint16_t>(morphKind);
      if (profile.native.terrain[std::size_t(morphKind)].classification_94 == 16u)
        cell.flags |= 0x0001u;
      else if (unoccupied && morphKind == 0)
        cell.flags &= static_cast<std::uint16_t>(~0x0003u);
      ++c.native.cellEpoch;
      geometry.syncEditedCell(idx);
    }
  }
}

} // namespace mnm::encounter
