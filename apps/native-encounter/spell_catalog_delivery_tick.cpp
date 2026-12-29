#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_los_raycast.hpp"
#include "../../game/simulation/pe32_spell_cast_rules.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../command-session/native_owner_sources.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace mnm::encounter::spell_detail {
namespace {

enum class BallisticOrbStepResult {
  handled,
  arrived
};

bool advanceCastDeliveryFlight(const cs::Continuation &c,
                               const cs::NativeWizardState &s,
                               const Pe32SpellDescriptor &desc,
                               cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  if (ex.hopsRemaining == 30u && s.economy.originalRules) {
    // Exact Chaos.exe 0x004980e8 (Effect::Tick case 0x1e ET 30 AGENT3):
    // pure countdown held stationary at its spawn-tick target aim position;
    // keep ex.aim synced to a living tracked target for delivery arrival.
    if (desc.tracksTargetActor && ex.target < c.world.creatures.size() &&
        living(c.world.creatures.at(ex.target))) {
      ex.aim = c.world.creatures.at(ex.target).ai.position;
    }
    const unsigned effTotal = std::max(1u, ex.pulseInterval);
    ++ex.pulseCounter;
    if (ex.pulseCounter < effTotal) {
      if (ex.remainingTicks > 1u)
        --ex.remainingTicks;
      return false;
    }
    return true;
  }
  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const std::array<int, 3> startFine{
      int(e.placement.parameters[0]), int(e.placement.parameters[1]),
      int(e.placement.parameters[2])};
  std::array<int, 3> endFine{
      int(e.placement.parameters[3]), int(e.placement.parameters[4]),
      int(e.placement.parameters[5])};
  const int arcPeakZ = int(e.placement.parameters[6]);
  const bool isTotemBolt =
      e.placement.active && (e.placement.type == 0x2au || e.placement.type == 0x2eu);
  const unsigned savedBoltType = isTotemBolt ? e.placement.type : 0u;
  if ((desc.tracksTargetActor || isTotemBolt) &&
      ex.target < c.world.creatures.size() &&
      living(c.world.creatures.at(ex.target))) {
    const auto &tgt = c.world.creatures.at(ex.target);
    endFine = {wrapCoord(tgt.finePosition.x + 16, spanFx),
               wrapCoord(tgt.finePosition.y + 16, spanFy),
               std::clamp(tgt.finePosition.z + 12, 0, maxFz)};
    ex.aim = tgt.ai.position;
  }
  const unsigned effTotal = std::max(1u, ex.pulseInterval);
  ++ex.pulseCounter;
  const double t = double(std::min(ex.pulseCounter, effTotal)) / double(effTotal);
  const int dxFine = game::pe32TorusSignedDelta(endFine[0], startFine[0], spanFx);
  const int dyFine = game::pe32TorusSignedDelta(endFine[1], startFine[1], spanFy);
  const int fxPos = wrapCoord(
      int(std::lround(double(startFine[0]) + double(dxFine) * t)), spanFx);
  const int fyPos = wrapCoord(
      int(std::lround(double(startFine[1]) + double(dyFine) * t)), spanFy);
  const int baseZ = int(std::lround(
      double(startFine[2]) + double(endFine[2] - startFine[2]) * t));
  const int arcZ =
      arcPeakZ > 0 ? int(std::lround(4.0 * t * (1.0 - t) * double(arcPeakZ))) : 0;
  setCastDeliveryPlacement(c, e, fxPos, fyPos, baseZ + arcZ, startFine,
                           endFine, arcPeakZ);
  if (isTotemBolt)
    e.placement.type = savedBoltType;
  const m::Cell curCell{int(e.placement.position[0]),
                        int(e.placement.position[1]),
                        int(e.placement.position[2])};
  if (ex.trailCells.size() < 64 &&
      (ex.trailCells.empty() || !(ex.trailCells.back() == curCell)))
    ex.trailCells.push_back(curCell);
  if (ex.pulseCounter < effTotal) {
    if (ex.remainingTicks > 1u)
      --ex.remainingTicks;
    return false;
  }
  return true;
}

// Exact Chaos.exe 0x004886bf..0x004887e4 (EffectType 2 EXPLODINGMISSILE, SPELL_89 Meteor):
// Step Pe32Ray3D live along the fixed launch-tick ray (parameters[0..2] -> parameters[3..5])
// by sp.speed subcells per tick, testing solid terrain voxels and live 27-neighbor creature
// hitboxes each tick so moving targets approaching or fleeing the beam detonate on the exact
// tick and lastBlastCell (Effect+0x1f6/+0x1fa/+0x1fe) as retail Chaos.exe.
bool stepLiveStraightMeteorDelivery(const cs::Continuation &c,
                                    const Profile &profile,
                                    const cs::NativeWizardState &s,
                                    cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int dSub = dims.z * 16;
  const std::array<int, 3> startFine{
      int(e.placement.parameters[0]), int(e.placement.parameters[1]),
      int(e.placement.parameters[2])};
  const std::array<int, 3> endFine{
      int(e.placement.parameters[3]), int(e.placement.parameters[4]),
      int(e.placement.parameters[5])};
  const auto &sp = s.spells.at(e.spell);
  const unsigned speed = unsigned(std::clamp(sp.speed > 0 ? sp.speed : 28, 10, 48));
  const unsigned prevSteps = ex.pulseCounter * speed;
  ++ex.pulseCounter;
  const unsigned targetSteps = ex.pulseCounter * speed;

  std::int32_t rx = startFine[0], ry = startFine[1], rz = startFine[2];
  const std::int32_t tx = endFine[0], ty = endFine[1], tz = endFine[2];
  std::int32_t accDist = 0;
  auto ray = game::Pe32Ray3D::init(rx, ry, rz, tx, ty, tz, dims.x, dims.y, 32, &accDist);
  m::Cell curCell{rx >> 5, ry >> 5, rz >> 4};
  m::Cell prevCell = curCell;
  m::Cell lastBlastCell = curCell;
  const std::size_t terrainCount = profile.native.terrain.size();

  const bool isIllusionRay = (e.spell == 86u);
  const bool isSingleTargetRay =
      (e.spell == 86u || e.spell == 54u || e.spell == 46u || e.spell == 44u);
  const std::int32_t maxRangeFine =
      static_cast<std::int32_t>(sp.range > 0 ? sp.range : 12) * 32 + 32;
  bool arrived = !isSingleTargetRay && (rx == tx && ry == ty && rz == tz);
  for (unsigned st = 1u; st <= targetSteps && !arrived; ++st) {
    ray.step(rx, ry, rz, accDist);
    rx = wrapCoord(rx, spanFx);
    ry = wrapCoord(ry, spanFy);
    if (rz < 0 || rz >= dSub) {
      arrived = true;
      break;
    }
    const int cx = rx >> 5;
    const int cy = ry >> 5;
    const int cz = rz >> 4;
    if (cx != curCell.x || cy != curCell.y || cz != curCell.z) {
      prevCell = curCell;
      curCell = {cx, cy, cz};
      const int ldx = std::abs(game::pe32TorusSignedDelta(cx, lastBlastCell.x, dims.x));
      const int ldy = std::abs(game::pe32TorusSignedDelta(cy, lastBlastCell.y, dims.y));
      const int ldz = std::abs(cz - lastBlastCell.z);
      if (ldx > 1 || ldy > 1 || ldz > 1)
        lastBlastCell = prevCell;
    }
    if (st <= prevSteps)
      continue;

    // 1. Solid terrain voxel check on current tick's ray segment.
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
        if (isSingleTargetRay) {
          ex.target = UINT32_MAX;
          ex.aim = curCell;
          ex.appliedCount = 0u;
        } else {
          ex.aim = lastBlastCell;
        }
        arrived = true;
        break;
      }
    }

    // 2. Live 27-neighbor creature hitbox collision check.
    for (std::size_t n = 0u; n < 27u; ++n) {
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
      if ((!isSingleTargetRay ? !living(occ) : !occ.ai.active) ||
          (!isIllusionRay && occ.ai.type == 27u))
        continue;
      const std::int32_t hdx =
          game::pe32TorusSignedDelta(rx, occ.finePosition.x, spanFx);
      const std::int32_t hdy =
          game::pe32TorusSignedDelta(ry, occ.finePosition.y, spanFy);
      const std::int32_t hdz = rz - occ.finePosition.z;
      const auto hb = game::Pe32CreatureHitbox::init(int(occ.height), occ.width == 2u);
      if (hb.contains(hdx, hdy, hdz)) {
        if (isSingleTargetRay) {
          ex.target = occSlot;
          ex.aim = {cx, cy, occ.ai.position.z};
          ex.appliedCount = 0u;
        } else {
          ex.aim = lastBlastCell;
        }
        arrived = true;
        break;
      }
    }
    if (arrived)
      break;
    // Exact Chaos.exe 0x00488b19..0x00488b51 (return 4): ET 2/7 straight-cast ray
    // expires once (accDist / 2) > (spell.Range * 32 + 32) without hitting or refunding.
    if (sp.range > 0 && (accDist / 2) > maxRangeFine) {
      ex.appliedCount = 1u;
      arrived = true;
      break;
    }
    if (!isSingleTargetRay && rx == tx && ry == ty && rz == tz) {
      ex.aim = lastBlastCell;
      arrived = true;
      break;
    }
  }

  setCastDeliveryPlacement(c, e, rx, ry, rz, startFine, endFine, 0);
  if (ex.trailCells.size() < 64 &&
      (ex.trailCells.empty() || !(ex.trailCells.back() == curCell))) {
    ex.trailCells.push_back(curCell);
  }
  if (!arrived && ex.pulseCounter < 32u) {
    if (ex.remainingTicks > 1u)
      --ex.remainingTicks;
    return false;
  }
  if (!arrived)
    ex.aim = lastBlastCell;
  return true;
}

BallisticOrbStepResult stepLiveBallisticCastDeliveryOrb(
    cs::Continuation &c, const Profile &profile,
    m::OwnedCreatureCommands &commands, const cs::NativeConsequences &fx,
    cs::NativeWizardState &s, const Pe32SpellDescriptor &desc,
    cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  const unsigned spell = e.spell;
  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);

  // Exact Chaos.exe 0x004970e0 case 6 -> 0x00489080 -> 0x004883f0(1):
  // Live per-tick ballistic orb step for ET 6 spells (Lure 50, Fire 58, Pestilence 65).
  auto bitsToFloat = [](std::uint32_t u) -> float {
    float v = 0.0f;
    std::memcpy(&v, &u, sizeof(v));
    return v;
  };
  const game::Pe32IntVec3 bOrigin{
      static_cast<std::int32_t>(e.placement.parameters[0]),
      static_cast<std::int32_t>(e.placement.parameters[1]),
      static_cast<std::int32_t>(e.placement.parameters[2])};
  const float vx = bitsToFloat(e.placement.parameters[3]);
  const float vy = bitsToFloat(e.placement.parameters[4]);
  const float vz = bitsToFloat(e.placement.parameters[5]);
  std::int32_t accDist = static_cast<std::int32_t>(e.placement.parameters[6]);
  std::int32_t x = static_cast<std::int32_t>(e.placement.units[0]);
  std::int32_t y = static_cast<std::int32_t>(e.placement.units[1]);
  std::int32_t z = static_cast<std::int32_t>(e.placement.units[2]);

  const std::int32_t frame = static_cast<std::int32_t>(++ex.pulseCounter);
  const auto arc = game::pe32EvalBallisticArcStep(bOrigin, vx, vy, vz, frame, dims.z);
  if (arc.outOfZBounds || frame > 80) {
    // Exact 0x004970e0 case 6 return 2: Z out-of-bounds destroys ET 6 without refund.
    e.active = false;
    e.extended.reset();
    return BallisticOrbStepResult::handled;
  }

  const std::int32_t nx = wrapCoord(arc.nextSubPos.x, spanFx);
  const std::int32_t ny = wrapCoord(arc.nextSubPos.y, spanFy);
  const std::int32_t nz = arc.nextSubPos.z;
  if (x == nx && y == ny && z == nz) {
    // Exact Chaos.exe 0x0048852e -> 0x004df500 -> 0x00488b3d -> return 4:
    // A zero-displacement tick (e.g. vertical self-throw apex) loops on the stationary
    // point incrementing accDist += 2 until (accDist / 2) > spellSubRange + 32,
    // destroying the ET 6 orb without activating the spell payload.
    e.active = false;
    e.extended.reset();
    return BallisticOrbStepResult::handled;
  }
  const auto &sp = s.spells.at(spell);
  const std::int32_t spellSubRange =
      static_cast<std::int32_t>(sp.range > 0 ? sp.range : 12) * 32;
  const std::size_t terrainCount = profile.native.terrain.size();
  // Exact Chaos.exe 0x004891c3..0x004891e0: Effect::UpdateBallistic passes
  // &effect->accDist (+0x1ce) to Ray3D::Init (0x004df3a0), resetting accDist = 0
  // on each tick's sub-segment rather than accumulating across multi-tick arcs.
  accDist = 0;
  auto ray = game::Pe32Ray3D::init(x, y, z, nx, ny, nz, dims.x, dims.y, 32, &accDist);

  bool hitTerrain = false;
  unsigned hitCreatureSlot = UINT32_MAX;
  m::Cell curCell{x >> 5, y >> 5, z >> 4};
  // Exact Chaos.exe 0x004886bf..0x004887e4:
  // - Effect+0x202/+0x206/+0x20a (prevCell) persists across ticks via ex.trailCells.
  // - Effect+0x1f6/+0x1fa/+0x1fe (lastBlastCell, parameters[8..10]) updates to prevCell
  //   only when curCell leaves the 3D Chebyshev-1 neighborhood (0x004ead30) of lastBlastCell.
  m::Cell prevCell = curCell;
  for (auto it = ex.trailCells.rbegin(); it != ex.trailCells.rend(); ++it) {
    if (!(*it == curCell)) {
      prevCell = *it;
      break;
    }
  }
  m::Cell lastBlastCell{
      static_cast<int>(e.placement.parameters[8]),
      static_cast<int>(e.placement.parameters[9]),
      static_cast<int>(e.placement.parameters[10])};
  m::Cell hitCell = curCell;
  for (unsigned st = 0u; st < 1000u; ++st) {
    if (x == nx && y == ny && z == nz)
      break;
    ray.step(x, y, z, accDist);
    if (z < 0 || z >= dims.z * 16) {
      // Exact 0x004883f0 return 2: Z out-of-bounds -> destroy without refund.
      e.active = false;
      e.extended.reset();
      return BallisticOrbStepResult::handled;
    }
    x = wrapCoord(x, spanFx);
    y = wrapCoord(y, spanFy);
    const int cx = x >> 5;
    const int cy = y >> 5;
    const int cz = z >> 4;
    if (cx != curCell.x || cy != curCell.y || cz != curCell.z) {
      prevCell = curCell;
      curCell = {cx, cy, cz};
      const int ldx = std::abs(game::pe32TorusSignedDelta(cx, lastBlastCell.x, dims.x));
      const int ldy = std::abs(game::pe32TorusSignedDelta(cy, lastBlastCell.y, dims.y));
      const int ldz = std::abs(cz - lastBlastCell.z);
      if (ldx > 1 || ldy > 1 || ldz > 1)
        lastBlastCell = prevCell;
      if (ex.trailCells.empty() || !(ex.trailCells.back() == prevCell)) {
        if (ex.trailCells.size() >= 64u)
          ex.trailCells.erase(ex.trailCells.begin());
        ex.trailCells.push_back(prevCell);
      }
    }
    const std::size_t cIdx =
        (std::size_t(cz) * std::size_t(dims.y) + std::size_t(cy)) *
            std::size_t(dims.x) +
        std::size_t(cx);
    if (cIdx < c.native.cells.size()) {
      const auto &cell = c.native.cells[cIdx];
      // Exact Chaos.exe 0x004887f0..0x0048882d -> 0x0052b0c0 (SPELL_52 Raise Dead):
      // Before checking solid terrain voxels or 27-neighbor living hitboxes,
      // Raise Dead queries CreatureManager::FindCorpseAtCell(cx, cy, cz) at cell
      // granularity and immediately returns 0 (hit) WITHOUT mutating effect->target
      // (+0x48), so ground casts (target == -1) fail at 0x0048ca26 on cell entry.
      if (spell == 52u && hitCreatureSlot == UINT32_MAX) {
        for (unsigned cSlot = 0u; cSlot < c.world.creatures.size(); ++cSlot) {
          if (cSlot == ex.source)
            continue;
          const auto &occ = c.world.creatures[cSlot];
          if (!occ.ai.active || occ.ai.health != 0u ||
              (occ.ai.corpseA == 0u && occ.ai.corpseB == 0u) ||
              occ.ai.type == 27u) {
            continue;
          }
          if (occ.ai.position.x == cx && occ.ai.position.y == cy &&
              occ.ai.position.z == cz) {
            hitCreatureSlot = cSlot;
            hitCell = {cx, cy, cz};
            break;
          }
        }
        if (hitCreatureSlot != UINT32_MAX)
          break;
      }
      if ((cell.flags & 0x4000u) != 0u) {
        hitTerrain = true;
        hitCell = {cx, cy, cz};
        break;
      }
      if (cell.kind != 0u && cell.kind < terrainCount) {
        game::Pe32VoxelMask32 mask{};
        for (std::size_t i = 0u; i < 32u; ++i)
          mask[i] = std::to_integer<std::uint8_t>(
              profile.native.terrain[cell.kind].unknown_00[i]);
        if (game::pe32IsTerrainVoxelSolid(mask, (x >> 2) & 7, (y >> 2) & 7,
                                          (z >> 2) & 3)) {
          hitTerrain = true;
          hitCell = {cx, cy, cz};
          break;
        }
      }
      // Exact Chaos.exe 0x0048842f / 0x004889fc: SPELL_68 (0x44, Sloth) skips
      // creature hitbox interception during ET 6 ballistic flight.
      // Exact Chaos.exe 0x00488a02..0x00488a4c: check all 27 neighbor cells
      // (kPe32NeighborOffsets27[0..26]) so moving creatures straddling cells are hit.
      for (std::size_t n = 0u; spell != 68u && n < 27u && hitCreatureSlot == UINT32_MAX; ++n) {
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
        // Exact Chaos.exe 0x00488a08..0x00488a1b: any creature still occupying a
        // map cell (including falling corpses with health == 0 before unreservation)
        // intercepts ET 6 ballistic orbs; only species 27 (Hermes) is skipped.
        if (!occ.ai.active || occ.ai.type == 27u)
          continue;
        const int odx =
            game::pe32TorusSignedDelta(x, occ.finePosition.x, spanFx);
        const int ody =
            game::pe32TorusSignedDelta(y, occ.finePosition.y, spanFy);
        const int odz = z - occ.finePosition.z;
        const auto hb = game::Pe32CreatureHitbox::init(
            int(occ.height), occ.width == 2u);
        if (hb.contains(odx, ody, odz)) {
          hitCreatureSlot = occSlot;
          hitCell = occ.ai.position;
          break;
        }
      }
      if (hitCreatureSlot != UINT32_MAX)
        break;
    }
    if ((accDist / 2) > (spellSubRange + 32)) {
      // Exact 0x00488b32 -> return 4: max range exceeded -> destroy without refund.
      e.active = false;
      e.extended.reset();
      return BallisticOrbStepResult::handled;
    }
  }

  if (hitTerrain || hitCreatureSlot < c.world.creatures.size()) {
    ex.pulseInterval = unsigned(frame);
    if (spell == 50u) {
      ex.target = hitCreatureSlot;
      ex.aim = hitCell;
      if (!activateExtendedSpellPayload(s, e)) {
        e.active = false;
        e.extended.reset();
        return BallisticOrbStepResult::handled;
      }
      if (desc.warmupTicks == 0u)
        applyTargetedStatus(c, profile, commands, fx, s, spell, ex);
      return BallisticOrbStepResult::handled;
    }
    // Exact Chaos.exe BlastWave 0x0049f5c0 callers (0x48b375 SuperFireball 62,
    // 0x48d486 Bury 38, 0x48d74f MagicMist 77, 0x48dc71 Fire 58, plus Disenchant 43):
    // all pass Effect+0x1f6/+0x1fa/+0x1fe (lastBlastCell).
    if (spell == 38u || spell == 43u || spell == 58u || spell == 62u ||
        spell == 77u) {
      ex.aim = lastBlastCell;
    } else if (spell == 33u || spell == 35u) {
      // Exact Chaos.exe 0x0048e56f..0x0048e5be (SPELL_35 Tangle Vine) and SPELL_33:
      // ET 6 keeps its impact voxel (Effect+0x8/+0xc/+0x10 = curCell) rather than
      // snapping to hitCreature->ai.position when hitting a 2x2 creature's hitbox.
      ex.aim = curCell;
    } else {
      ex.aim = hitTerrain ? curCell : hitCell;
    }
    return BallisticOrbStepResult::arrived;
  }

  const unsigned uFx = unsigned(wrapCoord(x, spanFx));
  const unsigned uFy = unsigned(wrapCoord(y, spanFy));
  const unsigned uFz = unsigned(std::clamp(z, 0, maxFz));
  const unsigned cx = uFx >> 5;
  const unsigned cy = uFy >> 5;
  const unsigned cz = uFz >> 4;
  e.placement.units = {uFx, uFy, uFz};
  e.placement.position = {cx, cy, cz};
  e.placement.cell = (cz * unsigned(dims.y) + cy) * unsigned(dims.x) + cx;
  e.placement.parameters[6] = static_cast<std::uint32_t>(accDist);
  e.placement.parameters[8] = static_cast<std::uint32_t>(std::max(0, lastBlastCell.x));
  e.placement.parameters[9] = static_cast<std::uint32_t>(std::max(0, lastBlastCell.y));
  e.placement.parameters[10] = static_cast<std::uint32_t>(std::max(0, lastBlastCell.z));
  const m::Cell trailCell{int(cx), int(cy), int(cz)};
  if (ex.trailCells.empty() || !(ex.trailCells.back() == trailCell)) {
    if (ex.trailCells.size() >= 64u)
      ex.trailCells.erase(ex.trailCells.begin());
    ex.trailCells.push_back(trailCell);
  }
  ex.remainingTicks = std::max(ex.remainingTicks, 2u);
  return BallisticOrbStepResult::handled;
}

void activateSpecialSummonDelivery(cs::Continuation &c, const Profile &profile,
                                   m::OwnedCreatureCommands &commands,
                                   const cs::NativeWizardState &s,
                                   unsigned spell, cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  const unsigned source = ex.source;
  const unsigned target = ex.target;
  m::Cell aim = ex.aim;
  // Exact Chaos.exe 0x0048cc47..0x0048cd21 (SPELL_86 Illusion): ET 7 keeps its
  // (x, y) cell where the straight ray enters the target's 3D footprint and
  // adopts only target.z before calling 0x0048f490 -> 0x004f5230.
  if (spell == 86u && s.economy.originalRules &&
      target < c.world.creatures.size() && living(c.world.creatures.at(target))) {
    const auto &tgt = c.world.creatures.at(target);
    const std::int32_t wSub = dims.x * 32;
    const std::int32_t hSub = dims.y * 32;
    const std::int32_t dSub = dims.z * 16;
    if (wSub > 0 && hSub > 0 && dSub > 0) {
      std::int32_t sx = ex.origin.x * 32 + 16;
      std::int32_t sy = ex.origin.y * 32 + 16;
      std::int32_t sz = ex.origin.z * 16 + 32;
      if (source < c.world.creatures.size()) {
        const auto &src = c.world.creatures.at(source);
        const unsigned dir = source < c.actions.motion.size()
                                 ? (c.actions.motion[source].direction & 7u)
                                 : 0u;
        const m::Cell off =
            src.ai.type < profile.native.types.size()
                ? profile.native.types[src.ai.type].muzzleOffsets.at(dir)
                : m::Cell{};
        sx = wrapCoord(src.finePosition.x + src.aimXY + off.x, wSub);
        sy = wrapCoord(src.finePosition.y + src.aimXY + off.y, hSub);
        sz = std::clamp<std::int32_t>(src.finePosition.z + src.aimZ + off.z, 0, dSub - 1);
      }
      const std::int32_t tx = wrapCoord(tgt.finePosition.x + tgt.aimXY, wSub);
      const std::int32_t ty = wrapCoord(tgt.finePosition.y + tgt.aimXY, hSub);
      const std::int32_t tz = std::clamp<std::int32_t>(tgt.finePosition.z + tgt.aimZ, 0, dSub - 1);
      if (sx != tx || sy != ty || sz != tz) {
        std::int32_t x = sx, y = sy, z = sz, dist = 0, dummy = 0;
        auto ray = game::Pe32Ray3D::init(x, y, z, tx, ty, tz, dims.x, dims.y, 32, &dummy);
        const auto hb = game::Pe32CreatureHitbox::init(int(tgt.height), tgt.width == 2u);
        for (unsigned stepIdx = 0u; stepIdx < 4096u; ++stepIdx) {
          ray.step(x, y, z, dist);
          if (z < 0 || z >= dSub)
            break;
          x = wrapCoord(x, wSub);
          y = wrapCoord(y, hSub);
          const int odx = game::pe32TorusSignedDelta(x, tgt.finePosition.x, wSub);
          const int ody = game::pe32TorusSignedDelta(y, tgt.finePosition.y, hSub);
          const int odz = z - tgt.finePosition.z;
          if (hb.contains(odx, ody, odz)) {
            aim = {x >> 5, y >> 5, tgt.ai.position.z};
            break;
          }
          if (x == tx && y == ty && z == tz)
            break;
        }
      }
    }
  }
  const int manaCost = std::max(0, ex.damage);
  e.active = false;
  e.extended.reset();
  const bool casterValid =
      source < c.world.creatures.size() && living(c.world.creatures.at(source));
  if (!casterValid)
    return;
  const bool summoned =
      performSpecialSummon(c, profile, commands, source, spell, target, aim);
  if (summoned) {
    cs::updateNativeWorldPlannerSources(c);
  } else {
    // Exact Chaos.exe 0x00495aac..0x00495b58 (ET 64 cast-commit failure & refund gates):
    const std::uint32_t flag5c = (manaCost <= 0) ? 4u : 0u;
    const std::int32_t casterSpecies =
        static_cast<std::int32_t>(c.world.creatures.at(source).ai.type);
    const auto failOut = game::pe32EvaluateEffect64CastFailure(
        true, false, true, flag5c, casterSpecies, manaCost);
    if (failOut.playFailSound && failOut.soundId > 0u) {
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue, failOut.soundId,
              source, spell, aim});
    }
    if (failOut.manaRefundFp8 > 0u)
      refundSpecialSummonMana(c, source, failOut.manaRefundFp8);
  }
}

void resolveSuperFireballImpactCell(const cs::Continuation &c,
                                    const Profile &profile,
                                    cs::NativeExtendedEffect &ex) {
  // Exact Chaos.exe 0x0048b306 -> 0x0049f5c0 impact voxel fallback (used when
  // stepLiveStraightMeteorDelivery did not run, e.g. !originalRules or
  // non-SPELL_89): step the 3D ray from caster muzzle to target aim and detonate
  // at the last map cell occupied before entering the target's live 3D footprint.
  const auto dims = c.world.dimensions;
  const auto &tgt = c.world.creatures.at(ex.target);
  const std::int32_t wSub = dims.x * 32;
  const std::int32_t hSub = dims.y * 32;
  const std::int32_t dSub = dims.z * 16;
  auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
    if (span <= 0)
      return v;
    std::int32_t rem = v % span;
    return rem < 0 ? rem + span : rem;
  };
  std::int32_t sx = ex.origin.x * 32 + 16;
  std::int32_t sy = ex.origin.y * 32 + 16;
  std::int32_t sz = ex.origin.z * 16 + 32;
  std::int32_t tx = wrapSub(tgt.finePosition.x + tgt.aimXY, wSub);
  std::int32_t ty = wrapSub(tgt.finePosition.y + tgt.aimXY, hSub);
  std::int32_t tz = std::clamp<std::int32_t>(
      tgt.finePosition.z + tgt.aimZ, 0, std::max<std::int32_t>(0, dSub - 1));
  if (ex.source < c.world.creatures.size()) {
    const auto &src = c.world.creatures.at(ex.source);
    const unsigned dir = ex.source < c.actions.motion.size()
                             ? (c.actions.motion[ex.source].direction & 7u)
                             : 0u;
    const m::Cell off =
        src.ai.type < profile.native.types.size()
            ? profile.native.types[src.ai.type].muzzleOffsets.at(dir)
            : m::Cell{};
    sx = wrapSub(src.finePosition.x + src.aimXY + off.x, wSub);
    sy = wrapSub(src.finePosition.y + src.aimXY + off.y, hSub);
    sz = std::clamp<std::int32_t>(src.finePosition.z + src.aimZ + off.z, 0,
                                  std::max<std::int32_t>(0, dSub - 1));
  }
  const auto footprint =
      reconstruction::initializeCreatureFootprint(tgt.height, tgt.width == 2);
  const std::int32_t boundXY = std::min<std::int32_t>(64, int(tgt.width) * 32);
  const std::int32_t boundZ = int(tgt.height) * 16;
  bool foundImpact = false;
  if (wSub > 0 && hSub > 0 && dSub > 0 && (sx != tx || sy != ty || sz != tz)) {
    std::int32_t x = sx, y = sy, z = sz, dist = 0, dummy = 0;
    auto ray = game::Pe32Ray3D::init(x, y, z, tx, ty, tz, dims.x, dims.y, 32, &dummy);
    m::Cell curCell{x >> 5, y >> 5, z >> 4};
    m::Cell prevCell = curCell;
    for (unsigned stepIdx = 0; stepIdx < 4096u; ++stepIdx) {
      ray.step(x, y, z, dist);
      if (z < 0 || z >= dSub)
        break;
      x = wrapSub(x, wSub);
      y = wrapSub(y, hSub);
      const m::Cell nextCell{x >> 5, y >> 5, z >> 4};
      if (nextCell.x != curCell.x || nextCell.y != curCell.y ||
          nextCell.z != curCell.z) {
        prevCell = curCell;
        curCell = nextCell;
      }
      const std::int32_t fdx =
          game::pe32TorusSignedDelta(x, tgt.finePosition.x, wSub);
      const std::int32_t fdy =
          game::pe32TorusSignedDelta(y, tgt.finePosition.y, hSub);
      const std::int32_t fdz = z - tgt.finePosition.z;
      if (fdx >= 0 && fdx < boundXY && fdy >= 0 && fdy < boundXY &&
          fdz >= 0 && fdz < boundZ && footprint.occupied(fdx, fdy, fdz)) {
        ex.aim = prevCell;
        foundImpact = true;
        break;
      }
      if (x == tx && y == ty && z == tz)
        break;
    }
  }
  if (!foundImpact) {
    const int dx = game::pe32TorusSignedDelta(ex.origin.x, tgt.ai.position.x, dims.x);
    const int dy = game::pe32TorusSignedDelta(ex.origin.y, tgt.ai.position.y, dims.y);
    int cx = tgt.ai.position.x;
    int cy = tgt.ai.position.y;
    if (std::abs(dy) >= std::abs(dx) && dy != 0)
      cy += (dy > 0 ? int(tgt.width) : -1);
    else if (dx != 0)
      cx += (dx > 0 ? int(tgt.width) : -1);
    if (profile.navigationSeal.empty()) {
      cx = wrapCoord(cx, dims.x);
      cy = wrapCoord(cy, dims.y);
    } else {
      cx = std::clamp(cx, 0, std::max(0, dims.x - 1));
      cy = std::clamp(cy, 0, std::max(0, dims.y - 1));
    }
    const int cz = std::clamp(tgt.ai.position.z + int(tgt.height >> 1),
                              0, std::max(0, dims.z - 1));
    ex.aim = {cx, cy, cz};
  }
}

void activateTangleVineDelivery(cs::Continuation &c, const Profile &profile,
                                cs::NativeWizardState &s,
                                const Pe32SpellDescriptor &desc,
                                unsigned slotIdx, cs::NativeWizardEffect &e) {
  // Exact Chaos.exe 0x0048e49b (case 0x23) -> EffectType 0x38 (0x00492450):
  // Step 1 cell back toward caster if aimed at an occupied creature cell,
  // arm root pillar (wingDir = -1, chainRem = Data1 - 1, maxHeight = SpellStrength),
  // and execute the initial z+0 growth step on the landing tick.
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  if (ex.target < c.world.creatures.size() &&
      living(c.world.creatures.at(ex.target))) {
    const auto &tgt = c.world.creatures.at(ex.target);
    const int dx = game::pe32TorusSignedDelta(ex.origin.x, tgt.ai.position.x, dims.x);
    const int dy = game::pe32TorusSignedDelta(ex.origin.y, tgt.ai.position.y, dims.y);
    int cx = tgt.ai.position.x;
    int cy = tgt.ai.position.y;
    if (std::abs(dy) >= std::abs(dx) && dy != 0)
      cy += (dy > 0 ? 1 : -1);
    else if (dx != 0)
      cx += (dx > 0 ? 1 : -1);
    if (profile.navigationSeal.empty()) {
      cx = wrapCoord(cx, dims.x);
      cy = wrapCoord(cy, dims.y);
    } else {
      cx = std::clamp(cx, 0, std::max(0, dims.x - 1));
      cy = std::clamp(cy, 0, std::max(0, dims.y - 1));
    }
    ex.aim = {cx, cy, tgt.ai.position.z};
  }
  // Exact Chaos.exe 0x0048e56f..0x0048e5be (case 0x23 Tangle Vine):
  // Call 0x00489f90 (StepUpOffSolidBlock). If the stepped cell is OOB or also a
  // solid classification_94 == 0x10 block (e.g. a rising totem pillar), emit 1011
  // + refund mana via 0x0049a4a0, destroy the effect via 0x004943f0, and fall
  // through to emit 704 (0x2c0) at the incremented aim cell without spawning vines.
  if (s.economy.originalRules && dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      !c.native.cells.empty() && ex.aim.x >= 0 && ex.aim.x < dims.x &&
      ex.aim.y >= 0 && ex.aim.y < dims.y && ex.aim.z >= 0 && ex.aim.z < dims.z) {
    const auto isSolidBlock = [&](int x, int y, int z) -> bool {
      if (z < 0 || z >= dims.z)
        return true;
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
              std::size_t(dims.x) +
          std::size_t(x);
      if (idx >= c.native.cells.size())
        return true;
      const unsigned k = c.native.cells[idx].kind;
      return k != 0u && k < profile.native.terrain.size() &&
             profile.native.terrain[k].classification_94 == 0x10;
    };
    if (isSolidBlock(ex.aim.x, ex.aim.y, ex.aim.z)) {
      ++ex.aim.z;
      if (isSolidBlock(ex.aim.x, ex.aim.y, ex.aim.z)) {
        const int cost =
            35u < s.admission.spells.size() ? int(s.admission.spells[35u].cost) : 0;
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
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::effectCue,
                game::kPe32SoundTangleVine, ex.source, 35u, ex.aim});
        // Exact Chaos.exe 0x0048e583 -> 0x0048e588 -> 0x0048e5c0 (missing jmp after
        // 0x4943f0 Destroy): falls through to ReInit(ET 56) + TangleVine::GrowStep
        // (0x00492450, heightStep == 0) once on the incremented cell, overwriting any
        // unoccupied solid block (e.g. a totem slice) with vine tile 0x89 (137)
        // without drawing PRNG or leaving the destroyed effect active.
        if (ex.aim.z >= 0 && ex.aim.z < dims.z) {
          const std::size_t idx =
              (std::size_t(ex.aim.z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
                  std::size_t(dims.x) +
              std::size_t(ex.aim.x);
          if (idx < c.native.cells.size() && c.native.cells[idx].occupant == 0xffffu &&
              0x89u < profile.native.terrain.size()) {
            c.native.cells[idx].kind = 0x89u;
            c.native.cells[idx].links =
                static_cast<std::uint16_t>((c.native.cells[idx].links & 0xff7cu) | 0x0200u);
            ++c.native.cellEpoch;
            cs::NativeCreatureGeometry geom(c, profile.native);
            geom.syncEditedCell(idx);
          }
        }
        e.active = false;
        e.extended.reset();
        return;
      }
    }
  }
  if (!activateExtendedSpellPayload(s, e)) {
    e.active = false;
    e.extended.reset();
    return;
  }
  // Exact Chaos.exe 0x0048e58e..0x0048e598: ET 6 morphs IN-PLACE via 0x00494ab0
  // into ET 56 (TANGLE_VINE) without reallocating its EffectManager slot, so its
  // heightStep==1 wing children observe exact slot ordering relative to ET 6's slot.
  const unsigned rootSlot = slotIdx;
  s.effects[rootSlot].placement.parameters[54] = 0u;
  auto &ex2 = *s.effects[rootSlot].extended;
  const int chainLen = spellData1(profile, 35u, desc.defaultData1 > 0 ? desc.defaultData1 : 5);
  ex2.hopsRemaining = unsigned(std::max(0, chainLen - 2));
  ex2.damage = 0; // Root pillar sentinel (decoded as wingDir = damage - 1 = -1)
  ex2.strength = std::max(1, ex2.strength > 0 ? ex2.strength : desc.defaultStrength);
  ex2.appliedCount = 0u;
  ex2.pulseInterval = 1u;
  ex2.pulseCounter = 0u;
  ex2.remainingTicks = 40u;
  // Exact Chaos.exe 0x0048e5be: Tangle Vine root spawn plays 0x2c0 (704).
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::effectCue,
          game::kPe32SoundTangleVine, ex2.source, 35u, ex2.aim});
  stepTangleVinePillar(c, profile, s, rootSlot, true);
  if (rootSlot > slotIdx && s.effects[rootSlot].active &&
      s.effects[rootSlot].extended) {
    // Allocated above ET 6 in the current EffectManager sweep: consume the
    // remainder of this tick as a 1-tick delay instead of double-stepping.
    s.effects[rootSlot].extended->pulseCounter = 1u;
  }
}

void activateFireTileBlastWaveDelivery(cs::Continuation &c,
                                       const Profile &profile,
                                       cs::NativeWizardState &s,
                                       cs::NativeWizardEffect &e) {
  // Exact Chaos.exe 0x0048dc0f..0x0048dc7f (SPELL_58 Fire THROWCAST arrival):
  // launches BlastWave(mode=1, power=(SPELL[58].Duration*5+15)*4, falloff=20, ignoreResistance=true)
  // from the impact cell (lifting onto z+1 if aimed into a full solid block class94==16).
  auto &ex = *e.extended;
  // Exact Chaos.exe 0x0049f68f: Fire BlastWave detonation plays 0x3f5 (1013).
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::effectCue,
          game::kPe32SoundBlastExplode, ex.source, 58u, ex.aim});
  const auto dims = c.world.dimensions;
  if (!c.native.cells.empty() && ex.aim.x >= 0 && ex.aim.x < dims.x &&
      ex.aim.y >= 0 && ex.aim.y < dims.y && ex.aim.z >= 0 &&
      ex.aim.z + 1 < dims.z) {
    const std::size_t idx =
        (std::size_t(ex.aim.z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ex.aim.x);
    if (idx < c.native.cells.size()) {
      const unsigned kind = c.native.cells[idx].kind;
      if (kind != 0u && kind < profile.native.terrain.size() &&
          profile.native.terrain[kind].classification_94 == 16) {
        ++ex.aim.z;
      }
    }
  }
  // Count free EffectManager slots before ET=6's slot (plus 3 slots when ET=6
  // spawned during the t=1..9 initial arena ET 8 summon-effect window in Chaos.exe;
  // those ET 8 effects expire on t=9..10 so casts at t>=10 start at slot 125).
  unsigned freeSlotsBefore = 0u;
  if (!hasActivePe32BlastCloud(s) && !s.effects.empty() && &e >= s.effects.data() &&
      &e < s.effects.data() + s.effects.size()) {
    const std::size_t myIdx = static_cast<std::size_t>(&e - s.effects.data());
    for (std::size_t idx = 0u; idx < myIdx; ++idx) {
      if (!s.effects[idx].active)
        ++freeSlotsBefore;
    }
  }
  const unsigned castTick =
      c.native.tick > ex.pulseInterval ? (c.native.tick - ex.pulseInterval) : 0u;
  const unsigned delayedBlastSlots =
      std::max(freeSlotsBefore, castTick <= 9u ? 3u : 0u);
  e.placement = {};
  ex.kind = cs::NativeExtendedEffectKind::persistentZone;
  // Exact Chaos.exe 0x0048dc31..0x0048dc56: reads SPELL[58].Radius enum (0=SMALL, 1=MEDIUM, 2=LARGE;
  // NativeSpellMetadata stores tile radius 3/5/7), computing initialPower = (enum * 5 + 15) * 4 = 80
  // with falloffPerTile = 20 (0x14).
  const unsigned metaRad = spellMetaFor(s, 58u).radius;
  const int fireRadEnum = metaRad >= 3u ? int((metaRad - 3u) / 2u) : 0;
  ex.damage = (fireRadEnum * 5 + 15) * 4;
  ex.strength = 20;              // Exact 0x0048dc54 falloffPerTile = 0x14
  ex.radius = delayedBlastSlots; // Free EffectManager slots < ET=6 slot
  ex.hopsRemaining = 64u;        // Fire BlastWave cluster sentinel (<= 64 wire bound)
  ex.appliedCount = 0u;
  ex.pulseInterval = 1u;
  ex.pulseCounter = 0u;
  ex.remainingTicks = 600u;
  ex.resolved = false;
  ex.trailCells.clear();

  // Exact Chaos.exe 0x004a03c7..0x004a058f (BlastWave::SpawnEffects mode==1 Fire):
  // when the 1875-slot EffectManager pool fills up mid-BlastWave (e.g. concurrent
  // Super Fireball), overflow cells (blastSlot > freePool) skip ET 44 allocation
  // and immediately ignite any living air-cell occupant whose mid-Z matches cz.
  if (s.economy.originalRules) {
    const unsigned poolUsed = pe32DynamicEffectPoolUsed(s, c.native.tick, &c);
    const unsigned freePool = (poolUsed < 1875u) ? (1875u - poolUsed) : 0u;
    const auto wave = propagateNativeBlastWave(
        c, profile, ex.aim, std::max(1, ex.damage), std::max(1, ex.strength), true);
    const auto dims = c.world.dimensions;
    const bool wrapToroidal = profile.navigationSeal.empty();
    unsigned totalPositive = 0u;
    for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
      if (wave.atOffset(off.x, off.y, off.z) <= 0)
        continue;
      ++totalPositive;
      if (totalPositive <= freePool)
        continue;
      const int cz = ex.aim.z + off.z;
      if (cz < 0 || cz >= dims.z)
        continue;
      const int cx = wrapToroidal ? wrapCoord(ex.aim.x + off.x, dims.x) : (ex.aim.x + off.x);
      const int cy = wrapToroidal ? wrapCoord(ex.aim.y + off.y, dims.y) : (ex.aim.y + off.y);
      if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
        continue;
      const std::size_t cIdx =
          (std::size_t(cz) * std::size_t(dims.y) + std::size_t(cy)) *
              std::size_t(dims.x) +
          std::size_t(cx);
      if (cIdx >= c.native.cells.size())
        continue;
      const auto &cell = c.native.cells[cIdx];
      if (cell.kind == 0u && cell.occupant != 0xffffu && cell.occupant > 0u) {
        const unsigned occSlot = unsigned(cell.occupant - 1u);
        if (occSlot < c.world.creatures.size()) {
          auto &a = c.world.creatures[occSlot];
          if (a.ai.active && a.ai.position.x == cx && a.ai.position.y == cy &&
              (a.ai.position.z + (int(a.height) >> 1)) == cz) {
            igniteActorFromFireTile(c, profile, a, ex.owner);
          }
        }
      }
    }
    if (totalPositive > freePool)
      e.placement.units[2] = std::max(1u, freePool);
    if (hasActivePe32BlastCloud(s) || !s.blastPoolLeases.empty())
      e.placement.units[1] = poolUsed;
    registerPe32BlastPoolLease(c, profile, s, wave, 10u);
    // Exact Chaos.exe 0x0048dc7f: ET 6 parent frees itself AFTER BlastWave::SpawnEffects,
    // releasing 1 EffectManager slot while its ET 44 lease rings remain live.
    e.placement.parameters[kPe32BlastLeaseParentFreedParam] = 1u;
  }

  // Exact Chaos.exe 0x0048dc0f -> 0x0049f5c0 -> 0x004943f0: ET 6 spawns ET 44
  // BlastWave slots BEFORE freeing ET 6's own slot, so subsequent effects (e.g.
  // a spreading Gooey Blob child) recycle ET 6's freed lower slot ahead of ET 44.
  if (s.economy.originalRules) {
    const unsigned curSlot =
        (&e >= s.effects.data() && &e < s.effects.data() + s.effects.size())
            ? unsigned(&e - s.effects.data())
            : UINT32_MAX;
    unsigned newSlot = UINT32_MAX;
    for (unsigned j = curSlot + 1u; j < s.effects.size(); ++j) {
      if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
        newSlot = j;
        break;
      }
    }
    const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
    if (newSlot == UINT32_MAX && s.effects.size() < cap) {
      newSlot = unsigned(s.effects.size());
      s.effects.emplace_back();
    }
    unsigned finalSlot = curSlot;
    if (curSlot != UINT32_MAX && newSlot != UINT32_MAX && curSlot < s.effects.size()) {
      auto moved = std::move(s.effects[curSlot]);
      if (newSlot > curSlot && moved.extended)
        moved.extended->pulseCounter = 1u; // Skip double-tick on spawn tick.
      s.effects[curSlot].active = false;
      s.effects[curSlot].extended.reset();
      const unsigned gen = s.effects[newSlot].generation;
      s.effects[newSlot] = std::move(moved);
      s.effects[newSlot].generation = gen;
      increment(s.effects[newSlot].generation);
      finalSlot = newSlot;
    }
    // Exact Chaos.exe 0x0049d020 (EffectManager::Alloc): snapshot sorted surviving
    // ET 14 slotOrds of any concurrent Fire BlastWave cluster(s) keyed by finalSlot
    // and final generation so this cluster's ET 44/45/14 cells recycle freed slots.
    if (finalSlot != UINT32_MAX && finalSlot < s.effects.size()) {
      std::vector<unsigned> occOrds;
      for (unsigned oi = 0u; oi < s.effects.size(); ++oi) {
        if (oi == finalSlot)
          continue;
        const auto &other = s.effects[oi];
        if (!other.active || !other.extended || other.spell != 58u)
          continue;
        const auto &oex = *other.extended;
        if (oex.kind != cs::NativeExtendedEffectKind::persistentZone ||
            oex.hopsRemaining != 64u || oex.trailCells.empty()) {
          continue;
        }
        for (std::size_t k = 0u; k < oex.trailCells.size(); ++k) {
          if (isFireTileCancelledAt(other, k))
            continue;
          const unsigned ord = (fireTileMetaAt(other, k) >> 22u) & 0x3ffu;
          if (ord > 0u)
            occOrds.push_back(ord);
        }
      }
      const std::uint64_t cKey =
          (std::uint64_t(finalSlot) << 32u) |
          std::uint64_t(s.effects[finalSlot].generation);
      if (!occOrds.empty()) {
        std::sort(occOrds.begin(), occOrds.end());
        occOrds.erase(std::unique(occOrds.begin(), occOrds.end()), occOrds.end());
        s.fireClusterOccupiedOrds[cKey] = std::move(occOrds);
      } else {
        s.fireClusterOccupiedOrds.erase(cKey);
      }
    }
  }
}

void activateGooeyBlobDelivery(cs::Continuation &c, const Profile &profile,
                               m::OwnedCreatureCommands &commands,
                               cs::NativeExtendedEffect &ex) {
  const auto dims = c.world.dimensions;
  expandGooeyBlob2x2Footprint(c, profile, ex);
  // Exact Chaos.exe 0x004955f2 (InitEffect 0x19 GOOEY_BLOBSTART):
  // immediately mark map-cell hazard bit 0x20 on the blob cell(s) so nearby
  // creatures' localHazard (0x005198b0) sees the blob during warmup.
  if (!c.native.cells.empty() && dims.x > 0 && dims.y > 0 && dims.z > 0) {
    cs::NativeCreatureGeometry geom(c, profile.native);
    for (const auto &tc : ex.trailCells) {
      if (tc.x >= 0 && tc.x < dims.x && tc.y >= 0 && tc.y < dims.y &&
          tc.z >= 0 && tc.z < dims.z) {
        const std::size_t idx =
            (std::size_t(tc.z) * std::size_t(dims.y) + std::size_t(tc.y)) *
                std::size_t(dims.x) +
            std::size_t(tc.x);
        if (idx < c.native.cells.size() &&
            (c.native.cells[idx].flags & 0x20u) == 0u) {
          c.native.cells[idx].flags |= 0x20u;
          ++c.native.cellEpoch;
          geom.syncEditedCell(idx);
        }
      }
    }
  }
  // Chaos.exe 0x004954ce..0x00495503 (InitEffect 0x19 GOOEY_BLOBSTART -> 0x0050cf30):
  // Inspect MapCell(ex.aim).occupant directly; if occupied, enter entangled behavior 6
  // (including wizards) without locking block723 yet so GOOEY_BLOBSTART warmup runs
  // before GOOEY_BLOBNORM entangles. Moving creatures that already cleared the tile's
  // occupant slot are NOT entangled.
  if (c.native.wizards && c.native.wizards->economy.originalRules &&
      !c.native.cells.empty() && dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      ex.aim.x >= 0 && ex.aim.x < dims.x && ex.aim.y >= 0 &&
      ex.aim.y < dims.y && ex.aim.z >= 0 && ex.aim.z < dims.z) {
    const std::size_t aimIdx =
        (std::size_t(ex.aim.z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ex.aim.x);
    if (aimIdx < c.native.cells.size() &&
        c.native.cells[aimIdx].occupant != 0xffffu) {
      const unsigned occSlot = unsigned(c.native.cells[aimIdx].occupant - 1u);
      if (occSlot < c.world.creatures.size()) {
        auto &a = c.world.creatures[occSlot];
        if (living(a) && !isTargetMagicImmune(c, a.ai.slot, &profile)) {
          (void)enterEntangledBehavior6(c, profile, commands, a);
        }
      }
    }
    return;
  }
  for (auto &a : c.world.creatures) {
    if (!living(a) || isAllied(c, int(ex.owner), a.ai.owner) ||
        isTargetMagicImmune(c, a.ai.slot, &profile))
      continue;
    if (a.ai.position.x == ex.aim.x && a.ai.position.y == ex.aim.y &&
        std::abs(a.ai.position.z - ex.aim.z) <= 1) {
      (void)enterEntangledBehavior6(c, profile, commands, a);
    }
  }
}

} // namespace

void tickCastDeliveryEffect(cs::Continuation &c, const Profile &profile,
                            m::OwnedCreatureCommands &commands,
                            const cs::NativeConsequences &fx,
                            cs::NativeWizardState &s,
                            const Pe32SpellDescriptor &desc, unsigned slotIdx,
                            cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  const unsigned spell = e.spell;
  if (e.placement.active &&
      e.placement.parameters[kPe32CastDeferTickParam] > c.native.tick) {
    return;
  }
  const auto dims = c.world.dimensions;
  bool liveBallisticArrived = false;
  if ((spell == 33u || spell == 35u || spell == 38u || spell == 43u || spell == 50u ||
       spell == 52u || spell == 58u || spell == 62u || spell == 65u ||
       spell == 68u || spell == 69u || spell == 70u || spell == 75u ||
       spell == 76u || spell == 77u || spell == 81u || spell == 91u ||
       spell == 92u) &&
      s.economy.originalRules && e.placement.active &&
      e.placement.parameters[7] == 1u && dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      !c.native.cells.empty()) {
    if (stepLiveBallisticCastDeliveryOrb(c, profile, commands, fx, s, desc, e) ==
        BallisticOrbStepResult::handled)
      return;
    liveBallisticArrived = true;
  } else if ((spell == 89u || spell == 86u || spell == 54u || spell == 46u || spell == 44u) &&
             s.economy.originalRules && e.placement.active &&
             dims.x > 0 && dims.y > 0 && dims.z > 0 && !c.native.cells.empty() &&
             (e.placement.parameters[0] != e.placement.parameters[3] ||
              e.placement.parameters[1] != e.placement.parameters[4] ||
              e.placement.parameters[2] != e.placement.parameters[5])) {
    auto spawnEt19SuperFireballTrail = [&]() {
      if (spell != 89u)
        return;
      if (pe32DynamicEffectPoolUsed(s, c.native.tick, &c) >= 1875u) {
        evictPe32EffectsOnPoolFull(c, profile, s);
        return;
      }
      unsigned trailSlot = UINT32_MAX;
      for (unsigned j = 0u; j < s.effects.size(); ++j) {
        if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
          trailSlot = j;
          break;
        }
      }
      if (trailSlot == UINT32_MAX)
        return;
      const unsigned trailOrd =
          allocatePe32FireClusterOrd(s, c.native.tick, 2u, &c.native.projectiles);
      auto &te = s.effects[trailSlot];
      const unsigned gen = te.generation;
      te = {};
      te.generation = gen + 1u;
      if (te.generation == 0u)
        te.generation = 1u;
      te.active = true;
      te.spell = 50u;
      te.placement.type = 19u;
      if (trailOrd > 0u)
        te.placement.parameters[kPe32FireClusterOrdParam] = trailOrd;
      cs::NativeExtendedEffect tex;
      tex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      tex.resolved = true;
      tex.source = ex.source;
      tex.target = UINT32_MAX;
      tex.owner = 0u;
      tex.origin = {0, 0, 0};
      tex.aim = {0, 0, 0};
      tex.pulseInterval = 1u;
      tex.hopsRemaining = 19u;
      // Exact Chaos.exe 0x004953fd (ET 19 default ANI_29 = EFFECTS2 seq 48):
      // 9 animation frames -> frees on t+9 (9u if trailSlot < slotIdx, 10u if > slotIdx).
      tex.remainingTicks = (trailSlot < slotIdx) ? 9u : 10u;
      te.extended = std::move(tex);
    };
    if (!stepLiveStraightMeteorDelivery(c, profile, s, e)) {
      if (spell == 89u) {
        spawnEt19SuperFireballTrail();
      } else if (pe32DynamicEffectPoolUsed(s, c.native.tick, &c) + 1u >= 1875u) {
        evictPe32EffectsOnPoolFull(c, profile, s);
      }
      return;
    }
    if (spell == 89u && ex.appliedCount == 0u)
      spawnEt19SuperFireballTrail();
    liveBallisticArrived = true;
  }
  if (!liveBallisticArrived && !advanceCastDeliveryFlight(c, s, desc, e)) {
    // Exact Chaos.exe 0x0049cdb0: flying ET 6/7 orbs spawn ET 19 trail particles each
    // tick; if the 1875-slot dynamic EffectManager pool is saturated, 0x0049ce4e evicts
    // active ET 26 Gooey Blobs to ET 27.
    if (s.economy.originalRules && (ex.hopsRemaining == 6u || ex.hopsRemaining == 7u) &&
        pe32DynamicEffectPoolUsed(s, c.native.tick, &c) + 1u >= 1875u) {
      evictPe32EffectsOnPoolFull(c, profile, s);
    }
    return;
  }
  // Exact Chaos.exe 0x0049712f -> 0x00499bcf: ET 7 straight-cast orb that exceeded
  // max range (return 4) destroys itself cleanly without invoking 0x0048b0f0 (no refund).
  if (e.placement.active && e.placement.parameters[7] == 2u) {
    e.active = false;
    e.extended.reset();
    return;
  }
  // Cast orb / totem bolt arrived at target/destination: activate payload!
  if (e.placement.active &&
      (e.placement.type == 0x2au || e.placement.type == 0x2eu)) {
    const unsigned boltType = e.placement.type;
    const unsigned owner = ex.owner;
    const unsigned source = ex.source;
    const unsigned target = ex.target;
    const int amount = ex.damage;
    e.active = false;
    e.extended.reset();
    if (boltType == 0x2au) {
      applyTotemOfLifeBoltImpact(c, profile, fx, s, owner, amount, target);
    } else if (boltType == 0x2eu) {
      applyGuardianTotemBoltImpact(c, profile, fx, s, owner, source, amount, target);
    }
    return;
  }
  if ((spell == 44u || spell == 46u || spell == 54u || spell == 86u ||
       spell == 89u) &&
      ex.appliedCount == 1u) {
    // Exact Chaos.exe 0x00488b3d (return 4): ET 2/7 ray expired at max range
    // without hitting a creature or refunding mana (must run before specialSummon
    // delivery so out-of-range Illusion 86 does not refund mana).
    e.active = false;
    e.extended.reset();
    return;
  }
  if (desc.category == cs::NativeSpellCategory::specialSummon) {
    activateSpecialSummonDelivery(c, profile, commands, s, spell, e);
    return;
  }
  if (desc.kind == Pe32SpellHandlerKind::superFireball &&
      !liveBallisticArrived &&
      ex.target < c.world.creatures.size() &&
      (living(c.world.creatures.at(ex.target)) ||
       (spell == 89u && c.world.creatures.at(ex.target).ai.active))) {
    resolveSuperFireballImpactCell(c, profile, ex);
  }
  if (desc.kind == Pe32SpellHandlerKind::tangleVine && s.economy.originalRules) {
    activateTangleVineDelivery(c, profile, s, desc, slotIdx, e);
    return;
  }
  if (desc.kind == Pe32SpellHandlerKind::fireTile && s.economy.originalRules) {
    activateFireTileBlastWaveDelivery(c, profile, s, e);
    return;
  }
  if ((spell == 54u || spell == 46u || spell == 44u) && s.economy.originalRules &&
      ex.target == UINT32_MAX) {
    // Exact Chaos.exe 0x0048be83..0x0048be88 / 0x0048c49a -> 0x0048cbb0..0x0048d18e:
    // SPELL_54 (Subversion) / SPELL_46 (Petrify) ET 7 hitting solid terrain (no creature target)
    // plays 0x3f3 (1011) at impact cell and refunds ManaCost << 8 to a wizard caster.
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue,
            game::kPe32SoundSpellFail, ex.source, spell, ex.aim});
    if (ex.source < c.world.creatures.size() &&
        m::isWizardKind(c.world.creatures[ex.source].ai.kind) &&
        c.world.creatures[ex.source].block7c == 0u &&
        spell < s.admission.spells.size() && ex.source < s.admission.resource.size()) {
      const unsigned refundFp8 = unsigned(s.admission.spells[spell].cost) * 256u;
      addWizardMana(s, ex.source, refundFp8);
      s.economy.manaRefundedFixed += refundFp8;
    }
    e.active = false;
    e.extended.reset();
    return;
  }
  const bool wasEt30 = (ex.hopsRemaining == 30u);
  if (!activateExtendedSpellPayload(s, e) ||
      !validateAndDropFireAnchor(c, profile, e) ||
      !validateTotemPlacementAndClearHazards(c, profile, s, e) ||
      !snapGroundSpellAnchor25(c, profile, e)) {
    e.active = false;
    e.extended.reset();
    return;
  }
  if (wasEt30 && s.economy.originalRules) {
    // Exact Chaos.exe 0x004980e8 -> 0x0048b0f0: ET 30 countdown already includes
    // the full warmup duration; apply immediately on countdown completion.
    ex.pulseCounter = 0u;
    ex.remainingTicks = std::min(ex.remainingTicks, 2u);
  }
  if (s.economy.originalRules &&
      (desc.kind == Pe32SpellHandlerKind::disenchant ||
       desc.kind == Pe32SpellHandlerKind::bury ||
       desc.kind == Pe32SpellHandlerKind::magicMist)) {
    // Exact Chaos.exe 0x0048bcab (SPELL_43 Disenchant, BlastWave power=250 falloff=25),
    // 0x0048d461 (SPELL_38 Bury, BlastWave power=35 falloff=3), and
    // 0x0048d679 (SPELL_77 Magic Mist, BlastWave power=40 falloff=5, ET 45 life=17):
    // reserve ET 44/45 dynamic EffectManager slots so pool saturation (1875 slots)
    // matches 0x0049cdb0 CastSpell rejection, BlastWave tail truncation, and 0x0049ce4e.
    const int initPower =
        desc.kind == Pe32SpellHandlerKind::disenchant
            ? std::max(1, ex.damage > 0 ? ex.damage : 250)
            : (desc.kind == Pe32SpellHandlerKind::bury
                   ? std::max(1, ex.damage > 0 ? ex.damage : 35)
                   : std::max(1, ex.damage > 0 ? ex.damage : 40));
    const int falloff = desc.kind == Pe32SpellHandlerKind::disenchant
                            ? 25
                            : (desc.kind == Pe32SpellHandlerKind::bury ? 3 : 5);
    const unsigned et45Life =
        desc.kind == Pe32SpellHandlerKind::magicMist
            ? 18u
            : (desc.kind == Pe32SpellHandlerKind::bury ? 12u : 14u);
    // Exact Chaos.exe 0x0049ff6f..0x0049ff74: BlastWave mode != 0 (Disenchant mode=2,
    // Bury mode=3, Magic Mist mode=4) sets ignoreResistance=true so solid terrain blocks
    // wave propagation instead of capping absorption by blastResistance.
    const auto bw = propagateNativeBlastWave(c, profile, ex.aim, initPower, falloff, true);
    const unsigned admitted = registerPe32BlastPoolLease(c, profile, s, bw, et45Life);
    // Exact Chaos.exe 0x004a03c7..0x004a049c: when the 1875-slot dynamic pool fills,
    // Disenchant (mode 2) and Magic Mist (mode 4) skip remaining cells past the
    // admitted MSVC-order prefix.
    e.placement.parameters[kPe32BlastLeaseAvailParam] =
        admitted < UINT32_MAX ? (admitted + 1u) : 0u;
    if (desc.kind == Pe32SpellHandlerKind::disenchant ||
        desc.kind == Pe32SpellHandlerKind::magicMist) {
      unsigned freeSlotsBefore = 0u;
      for (unsigned j = 0u; j < slotIdx && j < s.effects.size(); ++j) {
        if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j))
          ++freeSlotsBefore;
      }
      e.placement.parameters[54] = freeSlotsBefore;
    }
    // Exact Chaos.exe 0x0048bcab / 0x0048d461 / 0x0048d679: after BlastWave spawns
    // ET 44/45 children into the 1875-slot dynamic pool, the parent ET 6 orb frees its slot.
    e.placement.parameters[kPe32BlastLeaseParentFreedParam] = 1u;
    // Exact Chaos.exe 0x0048d461 -> ET 44 -> ET 45 (17 ticks) -> 0x0048d198 / 0x0048d39b:
    // schedule delayed Bury/Banish arrival nodes for admitted BlastWave cells so Undead /
    // Summoned creatures are tested at exact ET 45 arrival using cell blast power.
    if (desc.kind == Pe32SpellHandlerKind::bury) {
      const bool wrap = profile.navigationSeal.empty();
      const int baseTick = int(c.native.tick);
      unsigned freeSlotsBelow = 0u;
      for (unsigned j = 0u; j < slotIdx && j < s.effects.size(); ++j) {
        if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j))
          ++freeSlotsBelow;
      }
      unsigned scheduled = 0u;
      for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
        const int p = bw.atOffset(off.x, off.y, off.z);
        if (p <= 0)
          continue;
        if (scheduled >= admitted)
          break;
        ++scheduled;
        const int wz = ex.aim.z + off.z;
        if (wz < 0 || wz >= dims.z)
          continue;
        const int wy = wrap ? wrapCoord(ex.aim.y + off.y, dims.y) : (ex.aim.y + off.y);
        if (wy < 0 || wy >= dims.y)
          continue;
        const int wx = wrap ? wrapCoord(ex.aim.x + off.x, dims.x) : (ex.aim.x + off.x);
        if (wx < 0 || wx >= dims.x)
          continue;
        // Exact Chaos.exe 0x004a0449 -> 0x004eac10: 2*hi + mid + lo on (|dx|, |dy|, |dz|>>1),
        // ET 44 delay = (dist >> 1) + 1 (+1 if recycled below ET 6's slot), then ET 45 ANI_51
        // fires event 2 (0x0048d39b MR roll + 0x00515f30 Bury + SFX 731) 13 ticks later.
        int a0 = std::abs(off.x);
        int a1 = std::abs(off.y);
        int a2 = std::abs(off.z) >> 1;
        if (a0 < a1) std::swap(a0, a1);
        if (a1 < a2) std::swap(a1, a2);
        if (a0 < a1) std::swap(a0, a1);
        const int dist = 2 * a0 + a1 + a2;
        const int slotDelay = (scheduled <= freeSlotsBelow) ? 1 : 0;
        const unsigned fireTick = unsigned(baseTick + (dist >> 1) + 1 + slotDelay + 13);
        if (s.holyWaterNodes.size() < 16384u)
          s.holyWaterNodes.push_back({fireTick, m::Cell{wx, wy, wz}, p, ex.source});
      }
      // Exact Chaos.exe 0x0048d461 / 0x0049f68f: BlastWave detonation plays 1013
      // and immediately frees the ET 6 EffectManager slot because all delayed
      // Bury impacts live in s.holyWaterNodes and pool accounting in s.blastPoolLeases.
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue,
              game::kPe32SoundBlastExplode, ex.source, spell, ex.aim});
      e.active = false;
      e.extended.reset();
      return;
    }
    // Exact Chaos.exe 0x0049f68f: BlastWave detonation plays 0x3f5 (1013).
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue,
            game::kPe32SoundBlastExplode, ex.source, spell, ex.aim});
    // Exact Chaos.exe 0x0048d679 / 0x0048bcab: Magic Mist and Disenchant free
    // their parent ET 6 EffectManager slot immediately on BlastWave detonation.
    // Relocate our internal ring-tracker to a high slot (>= 24) so subsequent
    // allocations reuse the freed low slot in exact PE32 order.
    if ((desc.kind == Pe32SpellHandlerKind::magicMist ||
         desc.kind == Pe32SpellHandlerKind::disenchant) &&
        slotIdx < 24u) {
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
        if (hiSlot > slotIdx && ne.extended) {
          ++ne.extended->pulseCounter;
          if (desc.kind == Pe32SpellHandlerKind::disenchant)
            ++ne.extended->remainingTicks;
        }
        return;
      }
    }
  } else if (desc.kind == Pe32SpellHandlerKind::magicMist ||
             desc.kind == Pe32SpellHandlerKind::disenchant ||
             desc.kind == Pe32SpellHandlerKind::bury) {
    // Exact Chaos.exe 0x0049f68f: Magic Mist / non-originalRules Bury & Disenchant BlastWave plays 1013.
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue,
            game::kPe32SoundBlastExplode, ex.source, spell, ex.aim});
  }
  if (ex.kind == cs::NativeExtendedEffectKind::targetedBuff ||
      ex.kind == cs::NativeExtendedEffectKind::targetedDebuff) {
    if (spell == 54u && s.economy.originalRules && ex.target != UINT32_MAX) {
      // Exact Chaos.exe 0x004999c7 (case 0x50 ET 80 Subversion):
      // Immediately destroy if target is already dead (health == 0); otherwise
      // EFFECTS11.ani seq 0 ([ANI_75]) has 33 records (32 frames + terminal STOP,
      // 33 ticks total; event 2 resist roll at t+16).
      if (ex.target >= c.world.creatures.size() || !living(c.world.creatures.at(ex.target))) {
        e.active = false;
        e.extended.reset();
        return;
      }
      ex.remainingTicks = 33u;
    }
    if (spell == 46u && s.economy.originalRules && ex.target != UINT32_MAX) {
      // Exact Chaos.exe 0x0048c49a -> ET 67 (0x43, Effects10.ani seq 0: 26 ticks total,
      // event 2 at tick 8 calls 0x00493a20 to allocate ET 68 into the lowest free slot).
      e.placement.type = 67u;
      ex.pulseCounter = 7u;
      ex.remainingTicks = 26u;
    }
    const bool immediateLevitateRecast =
        spell == 80u && s.economy.originalRules &&
        ex.target < c.maintenance.size() &&
        c.maintenance[ex.target].status819 > 0u;
    if (desc.warmupTicks == 0u || (wasEt30 && s.economy.originalRules) ||
        immediateLevitateRecast) {
      applyTargetedStatus(c, profile, commands, fx, s, spell, ex);
      if (immediateLevitateRecast ||
          (wasEt30 && s.economy.originalRules && spell != 60u && spell != 78u)) {
        // Exact Chaos.exe ET 30 completion: once ET 30 applies its status/equip
        // onto the creature (Invisibility 85, Haste 82, Excalibur 83, Ornithopter 84,
        // Iron Skin, etc.), ET 30 destroys itself immediately and frees its
        // EffectManager slot; only Scythian Bow 78 morphs into ET 52 hovering turret
        // and Unsummon 60 carries its 9-tick vanish timer.
        e.active = false;
        e.extended.reset();
        return;
      }
      if (wasEt30 && s.economy.originalRules && spell == 78u) {
        // Exact Chaos.exe 0x0048e441: ET 30 morphs IN-PLACE into ET 52 (Scythian
        // Bow hovering turret), keeping its existing EffectManager slot/ord.
      }
      // Exact Chaos.exe 0x0051e820: Unsummon ET 30 destroys itself immediately on
      // countdown completion after arming ColorEffect 8 vanish (9 ticks on the
      // creature), freeing its EffectManager slot for subsequent casts. Relocate
      // the vanish-timer carrier to a high slot (>= 24) so low slots recycle in
      // exact PE32 order.
      if (spell == 60u && !s.economy.originalRules && ex.remainingTicks > 1u)
        --ex.remainingTicks;
      if (spell == 60u && wasEt30 && s.economy.originalRules && slotIdx < 24u) {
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
          if (hiSlot > slotIdx && ne.extended && !s.economy.originalRules)
            ++ne.extended->remainingTicks;
          return;
        }
      }
    }
  } else if (desc.kind == Pe32SpellHandlerKind::sloth && s.economy.originalRules) {
    // Exact Chaos.exe 0x0048e986..0x0048ea07 (SPELL_68 Sloth ET 6 arrival):
    // ET 6 allocates ET 84 ([ANI_88], 9 ticks, event 2 at tick 3 destroys ET 75 and
    // allocates ET 81 into its slot) in the lowest free EffectManager slot BEFORE
    // morphing ET 6 in-place into ET 75. Reserve the ET 84 slot for its 8-tick
    // lifetime without clamping the main effect's warmup duration.
    unsigned et84Slot = UINT32_MAX;
    for (unsigned j = 0u; j < s.effects.size(); ++j) {
      if (j != slotIdx && !s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
        et84Slot = j;
        break;
      }
    }
    const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
    if (et84Slot == UINT32_MAX && s.effects.size() < cap) {
      et84Slot = unsigned(s.effects.size());
      s.effects.emplace_back();
    }
    if (et84Slot != UINT32_MAX && et84Slot != slotIdx) {
      auto &ne = s.effects[et84Slot];
      const unsigned ngen = ne.generation;
      ne = {};
      ne.generation = ngen;
      increment(ne.generation);
      ne.active = true;
      ne.spell = 68u;
      ne.placement.type = 84u;
      cs::NativeExtendedEffect nex{};
      nex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      nex.resolved = true;
      nex.source = ex.source;
      nex.target = UINT32_MAX;
      nex.owner = ex.owner;
      nex.origin = ex.origin;
      nex.aim = ex.aim;
      nex.pulseInterval = 1u;
      nex.hopsRemaining = 8u;
      nex.appliedCount = (et84Slot > slotIdx) ? (c.native.tick + 1u) : 0u;
      nex.remainingTicks = 8u;
      ne.extended = std::move(nex);
      ne.placement.parameters[kPe32FireClusterOrdParam] =
          assignPe32FireClusterLowOrd(s, et84Slot, c.native.tick, 1u,
                                      &c.native.projectiles);
    }
  } else if (desc.kind == Pe32SpellHandlerKind::tornado && s.economy.originalRules) {
    // Exact Chaos.exe 0x0048e93d -> 0x00489f90: if the impact cell is a solid block
    // (kind != 0 && classification_94 == 0x10), lift Tornado tile Z by +1 once before
    // SetType(9) (sound 729 at 0x0049572a, spin-up ET 20 layers, and vortex MoveTo
    // fallback all use the lifted Z).
    if (dims.x > 0 && dims.y > 0 && dims.z > 0 && !c.native.cells.empty() &&
        ex.aim.x >= 0 && ex.aim.x < dims.x && ex.aim.y >= 0 && ex.aim.y < dims.y &&
        ex.aim.z >= 0 && ex.aim.z < dims.z) {
      const std::size_t idx =
          (std::size_t(ex.aim.z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
              std::size_t(dims.x) +
          std::size_t(ex.aim.x);
      if (idx < c.native.cells.size()) {
        const unsigned k = c.native.cells[idx].kind;
        if (k != 0u && k < profile.native.terrain.size() &&
            profile.native.terrain[k].classification_94 == 0x10 &&
            ex.aim.z + 1 < dims.z) {
          ++ex.aim.z;
        }
      }
    }
    // Exact Chaos.exe 0x0049572a: Tornado vortex spawn plays 729 at impact cell.
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue, 729u,
            ex.source, 75u, ex.aim});
    // Exact Chaos.exe 0x0048e945..0x0048e97c: Tornado impact draws 1 SIM PRNG
    // (0x0048eb40(2, 0) on 0x006e1ac8) for spin direction and morphs ET 6
    // IN-PLACE into EffectType 9 (`ebp->SetType(9)` at 0x0048e97c), keeping
    // its existing EffectManager slot and kPe32FireClusterOrdParam while
    // clearing parameters[0..35] for its ET 20 sub-vortex ords.
    (void)game::pe32RollTornadoDirection(m::nextRandom(c.native.random));
    const unsigned keptFireOrd =
        s.effects[slotIdx].placement.parameters[kPe32FireClusterOrdParam];
    s.effects[slotIdx].placement.parameters.fill(0u);
    s.effects[slotIdx].placement.parameters[kPe32FireClusterOrdParam] = keptFireOrd;
  } else if (ex.kind == cs::NativeExtendedEffectKind::terrainEdit) {
    if (desc.warmupTicks == 0u) {
      if (const auto editFn = terrainEditTable()[kindIdx(desc.kind)])
        editFn(c, profile, fx, slotIdx);
    }
  } else if (spell == 91u && s.economy.originalRules &&
             ex.kind == cs::NativeExtendedEffectKind::totem) {
    // Exact Chaos.exe 0x0049cdb0: ET 6 -> ET 32 (6-tick rise) -> ET 33 (active
    // Totem of Fear) incurs a +1 tick EffectManager slot-recycle delay in BOTH
    // slot regimes:
    //   - If ET 6 sits above a free lower slot, ET 32 recycles < ET 6 and skips
    //     its spawn-tick step (+1 -> ET 33 spawns at t+7 and pulses on t+7).
    //   - If ET 6 has no free lower slot, ET 32 allocates > ET 6 (spawning ET 33
    //     at t+6), and ET 33 recycles ET 6's freed lower slot < ET 32, skipping
    //     its spawn-tick pulse (+1 -> first pulse at t+7).
    ++ex.pulseCounter;
    ++ex.remainingTicks;
  } else if (desc.kind == Pe32SpellHandlerKind::gooeyBlob) {
    // Exact Chaos.exe 0x0048acbc: store root Gooey Blob initial duration (+0x50)
    // separately from remainingTicks (+0x1d2) so child spreads decay from +0x50
    // even after age/Lightning/BlastWave drain reduces +0x1d2.
    e.placement.parameters[4] = ex.remainingTicks;
    activateGooeyBlobDelivery(c, profile, commands, ex);
  } else if (desc.kind == Pe32SpellHandlerKind::superFireball && s.economy.originalRules) {
    prepareSuperFireballDetonation(c, profile, commands, fx, s, slotIdx, e);
  }
}

} // namespace mnm::encounter::spell_detail
