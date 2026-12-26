#include "combat_internal.hpp"
#include "encounter_projectiles.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_kinematics_pushback.hpp"
#include "../../game/simulation/pe32_los_raycast.hpp"
#include "../command-session/native_geometry.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::combat_detail {

int pe32FineDistance3D(const cs::Continuation &c, const Profile &p,
                       const m::AutonomousCreature &a,
                       const m::AutonomousCreature &b) {
  const auto dims = c.world.dimensions;
  const int spanX = dims.x * 32;
  const int spanY = dims.y * 32;
  const unsigned dir =
      a.ai.slot < c.actions.motion.size() ? (c.actions.motion[a.ai.slot].direction & 7u) : 0u;
  const auto offset = p.native.types.at(a.ai.type).muzzleOffsets.at(dir);
  auto wrapCoord = [](int v, int span) {
    if (span <= 0)
      return v;
    int m = v % span;
    return m < 0 ? m + span : m;
  };
  auto wrapDiff = [](int u, int v, int span) {
    if (span <= 0)
      return v - u;
    int d = v - u;
    if (d > span / 2)
      d -= span;
    else if (d < -span / 2)
      d += span;
    return d;
  };
  const int sx = wrapCoord(a.finePosition.x + a.aimXY + offset.x, spanX);
  const int sy = wrapCoord(a.finePosition.y + a.aimXY + offset.y, spanY);
  const int sz = a.finePosition.z + a.aimZ + offset.z;
  const int tx = wrapCoord(b.finePosition.x + b.aimXY, spanX);
  const int ty = wrapCoord(b.finePosition.y + b.aimXY, spanY);
  const int tz = b.finePosition.z + b.aimZ;
  const std::int64_t dx = wrapDiff(sx, tx, spanX);
  const std::int64_t dy = wrapDiff(sy, ty, spanY);
  const std::int64_t dz = std::int64_t(tz) - std::int64_t(sz);
  return int(std::sqrt(double(dx * dx + dy * dy + dz * dz)));
}

namespace {

bool pe32WithinFineRange(const cs::Continuation &c, const Profile &p,
                         const m::AutonomousCreature &a,
                         const m::AutonomousCreature &b, unsigned rangeFine) {
  // Exact Chaos.exe Creature::HasClearShot (0x00515620) -> 0x004e1400:
  // wrapped 3D fine-coordinate Euclidean distance from attacker's muzzle to target's aim center
  // must be strictly less than rangeFine (FireRange << 5).
  return pe32FineDistance3D(c, p, a, b) < int(rangeFine);
}

} // namespace

bool pe32HasClearDirectRayShot(const cs::Continuation &c, const Profile &p,
                               const m::AutonomousCreature &a,
                               const m::AutonomousCreature &b,
                               unsigned rangeFine) {
  // Exact Chaos.exe Creature::HasClearShot (0x005158e2) -> 0x004e1740 for non-ballistic
  // creature ranged spells (spell > 96: 97 Black Dog Gaze, 98..102):
  // marches Pe32Ray3D from muzzle to target aim center with (dist / 2) < rangeFine,
  // checking 8x8x4 terrain voxels and creature 3D hitboxes (after 32-step grace),
  // returning true on 0 (reached target cell) or 5 (hit hostile creature).
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || rangeFine == 0u)
    return false;
  const int wSub = dims.x * 32;
  const int hSub = dims.y * 32;
  auto wrapSub = [](int v, int span) -> int {
    int m = v % span;
    return m < 0 ? m + span : m;
  };
  const unsigned dir =
      a.ai.slot < c.actions.motion.size() ? (c.actions.motion[a.ai.slot].direction & 7u) : 0u;
  const auto offset = p.native.types.at(a.ai.type).muzzleOffsets.at(dir);
  int x = wrapSub(a.finePosition.x + a.aimXY + offset.x, wSub);
  int y = wrapSub(a.finePosition.y + a.aimXY + offset.y, hSub);
  int z = a.finePosition.z + a.aimZ + offset.z;
  const int tx = wrapSub(b.finePosition.x + b.aimXY, wSub);
  const int ty = wrapSub(b.finePosition.y + b.aimXY, hSub);
  const int tz = b.finePosition.z + b.aimZ;
  if (z < 0 || z >= dims.z * 16 || tz < 0 || tz >= dims.z * 16)
    return false;
  if (x == tx && y == ty && z == tz)
    return true;
  const int endCx = tx >> 5;
  const int endCy = ty >> 5;
  const int endCz = tz >> 4;
  std::int32_t dist = 0;
  auto ray = game::Pe32Ray3D::init(x, y, z, tx, ty, tz, dims.x, dims.y, 32, &dist);
  int curCx = x >> 5;
  int curCy = y >> 5;
  int curCz = z >> 4;
  int lastVx = -1, lastVy = -1, lastVz = -1;
  int graceSteps = 32; // Exact 0x004e18a6: [esp+0x60] = 0x20.
  const std::size_t terrainCount = p.native.terrain.size();
  while ((dist / 2) < int(rangeFine)) {
    ray.step(x, y, z, dist);
    x = wrapSub(x, wSub);
    y = wrapSub(y, hSub);
    const int cx = x >> 5;
    const int cy = y >> 5;
    const int cz = z >> 4;
    if (cx != curCx || cy != curCy || cz != curCz) {
      if (cz < 0 || cz >= dims.z)
        return false;
      curCx = cx;
      curCy = cy;
      curCz = cz;
    }
    if (cx == endCx && cy == endCy && cz == endCz)
      return true;
    const std::size_t cellIdx =
        (std::size_t(curCz) * std::size_t(dims.y) + std::size_t(curCy)) *
            std::size_t(dims.x) +
        std::size_t(curCx);
    if (cellIdx >= c.native.cells.size())
      return false;
    const auto &cell = c.native.cells[cellIdx];
    if ((cell.flags & 0x4000u) != 0u)
      return false;
    const int vx = (x >> 2) & 7;
    const int vy = (y >> 2) & 7;
    const int vz = (z >> 2) & 3;
    if (cell.occupant != 0xffffu || cell.kind != 0u) {
      if (vx != lastVx || vy != lastVy || vz != lastVz) {
        if (cell.kind != 0u && cell.kind < terrainCount) {
          const auto &tr = p.native.terrain[cell.kind];
          game::Pe32VoxelMask32 mask{};
          for (std::size_t i = 0; i < 32u; ++i)
            mask[i] = std::to_integer<std::uint8_t>(tr.unknown_00[i]);
          if (game::pe32IsTerrainVoxelSolid(mask, vx, vy, vz))
            return false;
        }
        lastVx = vx;
        lastVy = vy;
        lastVz = vz;
      }
      // Exact Chaos.exe 0x004e1a27..0x004e1a99: graceSteps only decrements on
      // cells with terrain or a creature occupant (empty air jumps to 0x4e1b2f).
      --graceSteps;
      if (graceSteps <= 0 && cell.occupant != 0xffffu) {
        const unsigned occSlot = unsigned(cell.occupant - 1u);
        if (occSlot < c.world.creatures.size() && occSlot != a.ai.slot) {
          const auto &occ = c.world.creatures[occSlot];
          if (occ.ai.active && occ.ai.health) {
            const int dx = game::pe32TorusSignedDelta(x, occ.finePosition.x, wSub);
            const int dy = game::pe32TorusSignedDelta(y, occ.finePosition.y, hSub);
            const int dz = z - occ.finePosition.z;
            const auto hb = game::Pe32CreatureHitbox::init(int(occ.height), occ.width == 2u);
            if (hb.contains(dx, dy, dz))
              return c.world.relation.at(unsigned(a.ai.owner))
                         .at(unsigned(occ.ai.owner)) == 0;
          }
        }
      }
    }
  }
  return false;
}

unsigned Combat::effectiveRangedSpell(const m::AutonomousCreature &a) const {
  const auto &nt = p->native.types.at(a.ai.type);
  if (nt.rangedSpell >= 93u && nt.rangedSpell <= 102u)
    return nt.rangedSpell;
  // Exact Chaos.exe 0x004970e0 (states 0x33/0x34): Scythian Bow (SPELL_78) is an
  // autonomous hovering turret handled independently in advanceScythianBow(), never
  // hijacking the equipped wizard/creature's combat FSM.
  return 0u;
}

int Combat::bestRangedOpponentSlot(const m::AutonomousCreature &a,
                                   unsigned spell) {
  // Exact Chaos.exe Creature::FindRangedOpponent (0x005164f0..0x005167fe):
  //   - Pre-scan guards (0x00516512..0x0051656c): mode == 0, non-levitated (or flier/anim3),
  //     blockDE3 == 0, non-airborne Dragon (18), rangedDistance > 0.
  //   - stopOnFirst (0x00516583..0x005165a3): when cooldown/readiness/motion is active,
  //     probe only the first candidate passing score > bestScore, then exit (0x005167b3).
  //   - bestScore initializes to -1 (0x00516506) so valid score == 0 targets are admitted.
  if (a.mode != 0u || a.blockDE3 != 0u)
    return -1;
  const bool levitated =
      (a.form != 0u) ||
      (a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].status819 > 0u);
  if (levitated && !a.formCapability && a.animationKind != 3u)
    return -1;
  if (a.ai.type == 18u && a.ai.flying)
    return -1;
  const int maxDist = a.rangedDistance;
  if (maxDist <= 0)
    return -1;
  const bool stopOnFirst = !canPe32ActorFireRanged(c, *p, a.ai.slot);
  const auto &nt = p->native.types.at(a.ai.type);
  int bestSlot = -1;
  int bestScore = -1;
  for (const auto &b : c.world.creatures) {
    if (!b.ai.active || !b.ai.health || b.ai.slot == a.ai.slot)
      continue;
    if (c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(b.ai.owner)) != 0)
      continue;
    if (a.ai.owner < 0 || a.ai.owner >= 8 || !b.ai.visible.at(unsigned(a.ai.owner)))
      continue;
    const int dist = m::creatureDistance(a.ai.position, b.ai.position,
                                         c.world.dimensions);
    int score = 700 - int(b.ai.health) - dist * 20;
    if (score < 0)
      score = 0;
    int lrcVal = 0;
    if (a.ai.type == 8u || a.ai.type == 20u) {
      lrcVal = 10;
    } else {
      lrcVal = nt.lrc.at(b.ai.type);
      if (b.ai.physical && !a.ai.physical)
        lrcVal /= 3;
    }
    score += lrcVal * 5;
    if (m::isWizardKind(b.ai.kind))
      score += 100;
    score += int((m::nextRandom(c.native.random) & 0x7fffffffu) % 50u);
    if (score <= bestScore)
      continue;
    const unsigned rangeFine = unsigned(maxDist) * 32u;
    // Exact Chaos.exe 0x00515620 (Creature::HasClearShotAtCreature):
    // full 3D fine range + 3/5-range coarse downgrade + creatureProbe (0x004e1db0).
    const bool clearShot =
        (spell >= 93u && spell <= 96u)
            ? (pe32WithinFineRange(c, *p, a, b, rangeFine) &&
               hasClearProjectileShot(c, *p, a.ai.slot, b.ai.slot, spell))
            : pe32HasClearDirectRayShot(c, *p, a, b, rangeFine);
    if (clearShot) {
      bestScore = score;
      bestSlot = int(b.ai.slot);
    }
    if (stopOnFirst)
      break;
  }
  return bestSlot;
}

bool Combat::findRangedOpponent(m::AutonomousCreature &a) {
  const unsigned spell = effectiveRangedSpell(a);
  if (!spell)
    return false;
  const int bestSlot = bestRangedOpponentSlot(a, spell);
  if (bestSlot < 0)
    return false;
  a.ai.target = bestSlot;
  // Exact Chaos.exe 0x005167e0: FindRangedOpponent latches castTarget (+0x63c) alongside target (+0x64c).
  a.castTarget = bestSlot;
  return true;
}

bool Combat::rangedInRange(const m::AutonomousCreature &a,
                   const m::AutonomousCreature &target, unsigned rangeFine) {
  const unsigned spell = effectiveRangedSpell(a);
  if (!spell || !target.ai.active || !target.ai.health)
    return false;
  // Exact Chaos.exe Creature::HasClearShotAtCreature (0x00515680..0x00515694):
  // require valid attacker owner [0..7] and target visible to attacker's owner.
  if (a.ai.owner < 0 || a.ai.owner >= 8 || !target.ai.visible.at(unsigned(a.ai.owner)))
    return false;
  if (spell >= 93u && spell <= 96u) {
    if (!pe32WithinFineRange(c, *p, a, target, rangeFine))
      return false;
    return hasClearProjectileShot(c, *p, a.ai.slot, target.ai.slot, spell);
  }
  return pe32HasClearDirectRayShot(c, *p, a, target, rangeFine);
}

bool Combat::tryRangedKiteStep(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0050b650 ranged kiting / back-away selector (called from 0x0050b2c0):
  // scans all 27 3D offsets in 0x005e50a0, computes min 0x004eac10 distance across all
  // visible hostiles within 20, applies the 2/3/4 step-cost divisor, and verifies ranged
  // shot/LOS from the candidate cell's muzzle toward a.ai.target.
  if (!a.ai.active || !a.ai.health || a.ai.owner < 0 || a.ai.owner >= 8)
    return false;
  if (a.ai.target < 0 || unsigned(a.ai.target) >= c.world.creatures.size())
    return false;
  const auto &target = c.world.creatures[unsigned(a.ai.target)];
  if (!target.ai.active || !target.ai.health)
    return false;
  const unsigned spell = effectiveRangedSpell(a);
  if (!spell || a.rangedDistance <= 0)
    return false;

  const auto dims = c.world.dimensions;
  const auto &nt = p->native.types.at(a.ai.type);
  auto wrapSub = [](int v, int span) -> int {
    if (span <= 0)
      return v;
    int m = v % span;
    return m < 0 ? m + span : m;
  };

  game::Pe32RangedKiteInput input{};
  input.selfTile = {a.ai.position.x, a.ai.position.y, a.ai.position.z};
  input.targetTile = {target.ai.position.x, target.ai.position.y, target.ai.position.z};
  input.targetAimSub = {
      wrapSub(target.finePosition.x + target.aimXY, dims.x * 32),
      wrapSub(target.finePosition.y + target.aimXY, dims.y * 32),
      target.finePosition.z + target.aimZ};
  input.selfAimXY = a.aimXY;
  input.selfAimZ = a.aimZ;
  for (unsigned dir = 0; dir < 8u; ++dir) {
    const auto &off = nt.muzzleOffsets[dir];
    input.muzzleOffsets[dir] = {off.x, off.y, off.z};
  }
  input.fireRangeTiles = a.rangedDistance;
  input.rangedSpellId = spell;
  input.mapWidthTiles = dims.x;
  input.mapHeightTiles = dims.y;
  input.mapDepthTiles = dims.z;

  std::vector<game::Pe32IntVec3> visibleHostiles;
  visibleHostiles.reserve(c.world.creatures.size());
  for (const auto &other : c.world.creatures) {
    if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
      continue;
    if (other.ai.owner < 0 || other.ai.owner >= 8)
      continue;
    if (c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(other.ai.owner)) != 0)
      continue;
    if (!other.ai.visible.at(unsigned(a.ai.owner)))
      continue;
    visibleHostiles.push_back(
        {other.ai.position.x, other.ai.position.y, other.ai.position.z});
  }

  cs::NativeCreatureGeometry g(c, p->native);
  auto canStepTo = [&](game::Pe32IntVec3 cand) -> bool {
    const m::Cell q{cand.x, cand.y, cand.z};
    unsigned category = 0;
    if (!g.move(a, a.ai.position, q, category))
      return false;
    const std::size_t idx =
        (std::size_t(q.z) * std::size_t(dims.y) + std::size_t(q.y)) *
            std::size_t(dims.x) +
        std::size_t(q.x);
    if (c.native.cells.at(idx).flags & 0x30u)
      return false;
    return true;
  };
  auto hasClearShot = [&](game::Pe32IntVec3, game::Pe32IntVec3 muzzleSub,
                          std::uint32_t, bool ballisticBranch) -> bool {
    if (muzzleSub.z < 0 || muzzleSub.z >= dims.z * 16)
      return false;
    if (!ballisticBranch) {
      if (!game::pe32IsWithinSubTileRange3D(muzzleSub, input.targetAimSub,
                                            input.fireRangeTiles << 5, dims.x,
                                            dims.y)) {
        return false;
      }
    }
    return hasClearProjectileShotFrom(
        c, *p, a.ai.slot, target.ai.slot, spell,
        {muzzleSub.x, muzzleSub.y, muzzleSub.z}, ballisticBranch);
  };

  const auto res = game::pe32SelectRangedKiteStep(
      input, visibleHostiles.data(), visibleHostiles.size(), canStepTo,
      hasClearShot);
  if (!res.found)
    return false;
  a.chosenDestination =
      m::Cell{res.destination.x, res.destination.y, res.destination.z};
  return true;
}

bool Combat::tryKiteStep(m::AutonomousCreature &a, m::Cell threat) {
  cs::NativeCreatureGeometry g(c, p->native);
  const auto d = c.world.dimensions;
  const int curDist = m::creatureDistance(a.ai.position, threat, d);
  bool found = false;
  int bestDist = curDist;
  m::Cell bestCell = a.ai.position;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0)
        continue;
      const int nx = a.ai.position.x + dx;
      const int ny = a.ai.position.y + dy;
      if (nx < 1 || nx >= d.x - int(a.width) || ny < 1 ||
          ny >= d.y - int(a.width))
        continue;
      const m::Cell q{nx, ny, a.ai.position.z};
      if (!g.legal(a, q) || (!a.flag104 && !g.ground(a, q)))
        continue;
      const int nd = m::creatureDistance(q, threat, d);
      if (nd > bestDist) {
        bestDist = nd;
        bestCell = q;
        found = true;
      }
    }
  }
  if (!found)
    return false;
  a.chosenDestination = bestCell;
  return true;
}

} // namespace mnm::encounter::combat_detail
