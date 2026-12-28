#include "wizards_projectiles_internal.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_ai_tactical.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mnm::encounter {
namespace {

namespace m = cs::model;
namespace r = reconstruction;
namespace cast = reconstruction::casting;
using detail::living;
using namespace projectile_detail;

unsigned wrapProjectileSubCoord(std::int32_t v, std::int32_t span) {
  std::int32_t rem = v % span;
  return unsigned(rem < 0 ? rem + span : rem);
}

unsigned resolveCreatureProjectileRangeTiles(const cs::Continuation &c,
                                             const m::AutonomousCreature &shooter,
                                             unsigned spell) {
  // Exact Chaos.exe 0x0051678c..0x00516794 -> 0x00515620 -> 0x004e1db0:
  // Creature ranged LOS uses CreatureDef.FireRange (shooter.rangedDistance, e.g.
  // Brownie = 8, Elf = 9) directly rather than max(SpellDef.Range, FireRange).
  if (shooter.rangedDistance > 0 && spell != 73u) {
    return unsigned(shooter.rangedDistance);
  }
  unsigned rangeTiles = unsigned(game::pe32DefaultCreatureProjectileRangeTiles(spell));
  if (c.native.wizards && spell < c.native.wizards->spells.size() &&
      c.native.wizards->spells[spell].range > 0) {
    rangeTiles = unsigned(c.native.wizards->spells[spell].range);
  }
  return rangeTiles;
}

game::Pe32CoarseTerrainHeightProbe makeCoarseProjectileTerrainHeightProbe(
    const cs::Continuation &c, const Profile &profile, unsigned w, unsigned h,
    unsigned l, std::size_t terrainCount) {
  return [&c, &profile, w, h, l, terrainCount](
             std::int32_t tx, std::int32_t ty, std::int32_t tz) -> std::int32_t {
    if (tz < 0 || tz >= std::int32_t(l) || tx < 0 ||
        tx >= std::int32_t(w) || ty < 0 || ty >= std::int32_t(h))
      return -1;
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(h) + std::size_t(ty)) *
            std::size_t(w) +
        std::size_t(tx);
    if (idx >= c.native.cells.size())
      return -1;
    const auto &cell = c.native.cells[idx];
    // Exact Chaos.exe 0x004e289f..0x004e2988:
    // skip empty (kind == 0) or non-blocking (flags & 0x8000); otherwise
    // return TerrainDef[kind].classification_94 directly as the Z height.
    if (cell.kind == 0u || (cell.flags & 0x8000u) != 0u ||
        cell.kind >= terrainCount)
      return -1;
    return static_cast<std::int32_t>(profile.native.terrain[cell.kind].classification_94);
  };
}

bool hasClearBallisticProjectileShot(const cs::Continuation &c,
                                     const Profile &profile, unsigned source,
                                     unsigned spell, unsigned speed,
                                     const cast::CastEffectDescriptor &d,
                                     std::size_t terrainCount,
                                     std::optional<bool> fineCheckOverride) {
  const auto &a = c.world.creatures.at(source);
  const auto dims = c.world.dimensions;
  const unsigned w = unsigned(dims.x), h = unsigned(dims.y), l = unsigned(dims.z);
  const unsigned rangeTiles = resolveCreatureProjectileRangeTiles(c, a, spell);
  const game::Pe32IntVec3 origin{
      std::int32_t(d[0]), std::int32_t(d[1]), std::int32_t(d[2])};
  const game::Pe32IntVec3 aim{
      std::int32_t(d[3]), std::int32_t(d[4]), std::int32_t(d[5])};
  const std::int32_t maxSubRange = std::int32_t(std::max(1u, rangeTiles) * 32u);
  // Exact Chaos.exe Creature::HasClearShot (0x00515746..0x005157ec):
  // 1. Reject if target is outside full 3D sub-tile range (0x004e1400).
  // 2. For idle/ranged behaviors (1 or 10), downgrade ballistic sweep to
  //    coarse tile-step (fineCheck = false) when outside 3/5 of range.
  if (!game::pe32IsWithinSubTileRange3D(origin, aim, maxSubRange, dims.x, dims.y))
    return false;
  bool fineCheck = true;
  if (fineCheckOverride.has_value()) {
    fineCheck = *fineCheckOverride;
  } else if ((a.ai.behavior == 1u || a.ai.behavior == 10u) &&
             !game::pe32IsWithinSubTileRange3D(
                 origin, aim, (maxSubRange * 3) / 5, dims.x, dims.y)) {
    fineCheck = false;
  }
  const auto voxelProbe =
      fineCheck ? makeProjectileVoxelProbe(c, profile)
                : game::Pe32VoxelSolidProbe{};
  const auto coarseProbe =
      fineCheck ? game::Pe32CoarseTerrainHeightProbe{}
                : makeCoarseProjectileTerrainHeightProbe(c, profile, w, h, l, terrainCount);
  const auto creatureProbe =
      makeBallisticCreatureProbe(c, source, d[7], aim);
  // Exact Chaos.exe Creature::HasClearShot (0x005158bf..0x005158cb):
  // For ballistic creature spells (93..96), 0x004e1db0 already checks both
  // terrain voxels and blocking creatures; return sol.clear directly.
  const auto sol = game::pe32SolveBallisticThrowVelocity(
      origin, aim, std::int32_t(speed), dims.x, dims.y, dims.z, voxelProbe,
      fineCheck, game::kPe32BallisticGravity, nullptr, creatureProbe, coarseProbe);
  return sol.clear;
}

bool hasClearDirectCastRayShot(const cs::Continuation &c,
                               const Profile &profile, unsigned source,
                               unsigned target, unsigned spell,
                               const cast::CastEffectDescriptor &d) {
  // Exact Chaos.exe 0x00515620 G8 (Creature::HasClearShotAtCreature direct-fire):
  // Non-ballistic creature ranged fire calls 0x004e1740 straight-cast ray and
  // accepts code 0 (clear) or 5 (intervening hostile creature), rejecting ally
  // blockers (4), solid terrain (3), and mist/range exhaustion (1).
  const auto &a = c.world.creatures.at(source);
  const unsigned rangeTiles = resolveCreatureProjectileRangeTiles(c, a, spell);
  const int rayRc = tracePe32StraightCastRay(
      c, profile, source,
      {std::int32_t(d[3]), std::int32_t(d[4]), std::int32_t(d[5])},
      std::int32_t(std::max(1u, rangeTiles) * 32u), target, std::nullopt,
      std::array<std::int32_t, 3>{std::int32_t(d[0]), std::int32_t(d[1]),
                                  std::int32_t(d[2])});
  return rayRc == 0 || rayRc == 5;
}

void gatherProjectileCollisionCandidates(
    const cs::Continuation &c, const std::array<unsigned, 3> &position,
    unsigned source, unsigned w, unsigned h, unsigned l,
    std::array<unsigned, 27> &candidates) {
  candidates.fill(r::NoCreature);
  for (unsigned i = 0; i < 27; ++i) {
    int x = int(position[0]) + kCollisionNeighbors[i][0];
    int y = int(position[1]) + kCollisionNeighbors[i][1];
    int z = int(position[2]) + kCollisionNeighbors[i][2];
    if (z < 0 || z >= int(l))
      continue;
    x = (x + int(w)) % int(w);
    y = (y + int(h)) % int(h);
    const auto occ =
        c.native.cells[(unsigned(z) * h + unsigned(y)) * w + unsigned(x)]
            .occupant;
    const auto ordinal = occ == 0xffff ? r::NoEffect : unsigned(occ - 1);
    if (ordinal != r::NoEffect && ordinal < c.world.creatures.size() &&
        ordinal != source)
      candidates[i] = ordinal;
  }
}

std::optional<unsigned> findHitCreatureAtProjectileUnits(
    const cs::Continuation &c, const std::array<std::uint32_t, 3> &units,
    const std::array<unsigned, 27> &candidates, unsigned w, unsigned h) {
  const auto spanFx = int(w * 32u);
  const auto spanFy = int(h * 32u);
  for (auto ordinal : candidates) {
    if (ordinal == r::NoCreature)
      continue;
    const auto &actor = c.world.creatures[ordinal];
    if (!living(actor) || actor.ai.type == 27)
      continue;
    const auto dx = spanFx > 128
                        ? game::pe32TorusSignedDelta(int(units[0]),
                                                     actor.finePosition.x, spanFx)
                        : signedEffectBits(units[0] - unsigned(actor.finePosition.x));
    const auto dy = spanFy > 128
                        ? game::pe32TorusSignedDelta(int(units[1]),
                                                     actor.finePosition.y, spanFy)
                        : signedEffectBits(units[1] - unsigned(actor.finePosition.y));
    const auto dz = signedEffectBits(units[2] - unsigned(actor.finePosition.z));
    if (dx < 0 || dx >= 64 || dy < 0 || dy >= 64 || dz < 0 ||
        std::uint32_t(dz) >= (actor.height << 4))
      continue;
    const auto footprint =
        r::initializeCreatureFootprint(actor.height, actor.width == 2);
    if (!footprint.occupied(dx, dy, dz))
      continue;
    return actor.ai.slot;
  }
  return std::nullopt;
}

bool hasClearType3SimulatedProjectileShot(const cs::Continuation &c,
                                          const Profile &profile,
                                          unsigned source, unsigned target,
                                          unsigned maxFrames,
                                          const cast::CastEffectDescriptor &d,
                                          std::size_t terrainCount) {
  const auto dims = c.world.dimensions;
  const unsigned w = unsigned(dims.x), h = unsigned(dims.y), l = unsigned(dims.z);
  r::EffectPlacementRecord cur{};
  r::EffectTransitionState mov{};
  initializeType3Projectile(c, d, cur, mov);
  if (c.native.cells[cur.cell].kind >= terrainCount)
    throw std::invalid_argument("Effect transition terrain outside owned catalog");

  const unsigned iterations = cur.parameters[9];
  if (iterations > 64)
    throw std::invalid_argument("Creature collision iteration bound exceeded");

  std::array<unsigned, 27> candidates;
  gatherProjectileCollisionCandidates(c, cur.position, source, w, h, l, candidates);

  for (unsigned frame = 0; frame < maxFrames; ++frame) {
    unsigned result = 3;
    for (unsigned stepIdx = 0; stepIdx < iterations; ++stepIdx) {
      if (mov.motion.changes > 8192)
        throw std::invalid_argument(
            "Effect projection outside empty-cell movement scope");
      const auto previousCell = cur.position;
      mov.motion.previousUnits = cur.units;
      std::array<std::uint32_t, 3> units{cur.parameters[0], cur.parameters[1],
                                         cur.parameters[2]};
      mov.motion.trajectory.step(units, mov.motion.changes);
      if (units[2] >= l * 16u) {
        std::copy(units.begin(), units.end(), cur.parameters.begin());
        result = 2;
        break;
      }
      units[0] = wrapEffectCoord(
          units[0], w * 32u,
          "Effect transition exceeds one-period wrapping scope");
      units[1] = wrapEffectCoord(
          units[1], h * 32u,
          "Effect transition exceeds one-period wrapping scope");
      const std::array<unsigned, 3> position{units[0] >> 5, units[1] >> 5,
                                             units[2] >> 4};
      cur.units = units;
      std::copy(units.begin(), units.end(), cur.parameters.begin());
      for (unsigned k = 0; k < 3; ++k)
        cur.sentinels[6 + k] = position[k];
      if (position != cur.position) {
        const auto destination = (position[2] * h + position[1]) * w + position[0];
        if (c.native.cells[destination].kind >= terrainCount)
          throw std::invalid_argument(
              "Effect transition terrain outside owned catalog");
        mov.previousPosition = cur.position;
        cur.position = position;
        cur.cell = destination;
        mov.terrain = c.native.cells[destination].kind;
        if (!nearEffectCell(cur.position, cur.initialPosition, w, h))
          cur.initialPosition = mov.previousPosition;
        if (c.native.cells[destination].flags & 0x4000u) {
          cur.parameters[7] = 0xffffffffu;
          result = 1;
          break;
        }
      }
      const std::array<unsigned, 3> local{(units[0] >> 2) & 7,
                                          (units[1] >> 2) & 7,
                                          (units[2] >> 2) & 3};
      if (!std::equal(local.begin(), local.end(), cur.sentinels.begin())) {
        if (terrainSubcellOccupied(profile, mov.terrain, local)) {
          cur.parameters[7] = 0xffffffffu;
          result = 1;
          break;
        }
        std::copy(local.begin(), local.end(), cur.sentinels.begin());
      }
      if (previousCell != cur.position) {
        gatherProjectileCollisionCandidates(c, cur.position, source, w, h, l,
                                            candidates);
      }
      if (const auto hitSlot =
              findHitCreatureAtProjectileUnits(c, cur.units, candidates, w, h)) {
        cur.parameters[7] = *hitSlot;
        result = 0;
        break;
      }
    }
    if (result == 0)
      return cur.parameters[7] == target;
    if (result != 3)
      return false;
  }
  return false;
}

} // namespace

bool hasClearProjectileShotFrom(const cs::Continuation &c,
                                const Profile &profile, unsigned source,
                                unsigned target, unsigned spell,
                                std::array<std::int32_t, 3> originSub,
                                bool ballisticMode,
                                std::optional<bool> fineCheckOverride) {
  if (source >= c.world.creatures.size() || target >= c.world.creatures.size() ||
      source == target)
    return false;
  const auto &a = c.world.creatures.at(source), &b = c.world.creatures.at(target);
  if (!living(a) || !living(b))
    return false;
  const unsigned speed =
      (c.native.wizards && spell < c.native.wizards->spells.size() &&
       c.native.wizards->spells[spell].speed > 0)
          ? unsigned(c.native.wizards->spells[spell].speed)
          : (spell == 94 ? 16u : 28u);
  const unsigned maxFrames =
      (c.native.wizards && spell == 73 && c.native.wizards->spells[73].duration > 0)
          ? unsigned(c.native.wizards->spells[73].duration)
          : 48u;
  const auto dims = c.world.dimensions;
  const unsigned w = unsigned(dims.x), h = unsigned(dims.y), l = unsigned(dims.z);
  if (originSub[2] < 0 || originSub[2] >= int(l * 16u))
    return false;
  cast::CastEffectDescriptor d{};
  d[0] = wrapProjectileSubCoord(originSub[0], int(w * 32u));
  d[1] = wrapProjectileSubCoord(originSub[1], int(h * 32u));
  d[2] = unsigned(originSub[2]);
  d[3] = wrapProjectileSubCoord(b.finePosition.x + b.aimXY, int(w * 32u));
  d[4] = wrapProjectileSubCoord(b.finePosition.y + b.aimXY, int(h * 32u));
  d[5] = unsigned(b.finePosition.z + b.aimZ);
  d[6] = source;
  d[7] = target;
  d[8] = 73; // Type-3 projectile collision kind in transitionEffectCreatureCatalog.
  d[9] = speed;
  if (d[0] >= w * 32u || d[1] >= h * 32u || d[2] >= l * 16u ||
      d[3] >= w * 32u || d[4] >= h * 32u || d[5] >= l * 16u)
    return false;
  const std::size_t startIdx =
      (std::size_t(d[2] >> 4) * std::size_t(h) + std::size_t(d[1] >> 5)) *
          std::size_t(w) +
      std::size_t(d[0] >> 5);
  if (c.native.cells.at(startIdx).flags & 0x4000u)
    return false;
  const auto terrainCount = profile.native.terrain.size();
  if (terrainCount == 0 || terrainCount > 4096)
    throw std::invalid_argument("Effect terrain catalog bound");

  if (ballisticMode) {
    return hasClearBallisticProjectileShot(c, profile, source, spell, speed, d,
                                           terrainCount, fineCheckOverride);
  }
  if (spell != 73u && c.native.wizards && c.native.wizards->economy.originalRules) {
    return hasClearDirectCastRayShot(c, profile, source, target, spell, d);
  }
  return hasClearType3SimulatedProjectileShot(c, profile, source, target,
                                              maxFrames, d, terrainCount);
}

bool hasClearProjectileShot(const cs::Continuation &c, const Profile &profile,
                            unsigned source, unsigned target, unsigned spell) {
  if (source >= c.world.creatures.size() || target >= c.world.creatures.size() ||
      source == target)
    return false;
  const auto &a = c.world.creatures.at(source), &b = c.world.creatures.at(target);
  if (!living(a) || !living(b))
    return false;
  const unsigned dir = c.actions.motion.at(source).direction & 7u;
  m::Cell offset{};
  if (c.native.wizards && spell == 73)
    offset = c.native.wizards->admission.muzzle.at(a.ai.type).at(dir);
  else
    offset = profile.native.types.at(a.ai.type).muzzleOffsets.at(dir);
  const std::array<std::int32_t, 3> originSub{
      a.finePosition.x + a.aimXY + offset.x,
      a.finePosition.y + a.aimXY + offset.y,
      a.finePosition.z + a.aimZ + offset.z};
  return hasClearProjectileShotFrom(c, profile, source, target, spell, originSub,
                                    game::pe32IsBallisticCreatureSpell(spell));
}

bool hasClearProjectileShotToPoint(const cs::Continuation &c,
                                   const Profile &profile, unsigned source,
                                   std::array<std::int32_t, 3> targetFine,
                                   unsigned spell, unsigned rangeFine,
                                   std::optional<unsigned> ignoreTarget) {
  if (source >= c.world.creatures.size() || rangeFine == 0u)
    return false;
  const auto &a = c.world.creatures.at(source);
  if (!living(a))
    return false;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return false;
  const unsigned dir =
      source < c.actions.motion.size() ? (c.actions.motion[source].direction & 7u) : 0u;
  m::Cell offset{};
  if (c.native.wizards && spell == 73u)
    offset = c.native.wizards->admission.muzzle.at(a.ai.type).at(dir);
  else
    offset = profile.native.types.at(a.ai.type).muzzleOffsets.at(dir);
  const unsigned speed =
      (c.native.wizards && spell < c.native.wizards->spells.size() &&
       c.native.wizards->spells[spell].speed > 0)
          ? unsigned(c.native.wizards->spells[spell].speed)
          : (spell == 94u ? 16u : 28u);
  game::Pe32CoordRangedFireInput input{};
  input.shooterFinePos = {a.finePosition.x, a.finePosition.y, a.finePosition.z};
  input.shooterAimXY = a.aimXY;
  input.shooterAimZ = a.aimZ;
  input.muzzleOffset = {offset.x, offset.y, offset.z};
  input.targetFinePos = {targetFine[0], targetFine[1], targetFine[2]};
  input.rangeFine = std::int32_t(rangeFine);
  input.rangedSpellId = spell;
  input.projectileSpeed = std::int32_t(speed);
  input.mapWidthTiles = dims.x;
  input.mapHeightTiles = dims.y;
  input.mapDepthTiles = dims.z;
  const auto voxelProbe = makeProjectileVoxelProbe(c, profile);
  const auto terrainCount = profile.native.terrain.size();
  const unsigned w = unsigned(dims.x), h = unsigned(dims.y), l = unsigned(dims.z);
  const game::Pe32DirectRayCheckFn directRayCheck =
      [&c, &profile, source, ignoreTarget, dims, w, h, l, terrainCount](
          game::Pe32IntVec3 muzzleSub, game::Pe32IntVec3 targetSub,
          std::int32_t maxSubRange) -> std::int32_t {
    // Exact 0x00515598 -> 0x004e1740 direct-fire raycheck returning:
    //   0 = clear / reached target, 5 = reached target cell/point,
    //   1 = solid terrain / out of Z bounds, 2 = intervening creature, 3 = out of range.
    if (!game::pe32IsWithinSubTileRange3D(muzzleSub, targetSub, maxSubRange,
                                          dims.x, dims.y)) {
      return 3;
    }
    const std::int32_t wSub = dims.x * 32;
    const std::int32_t hSub = dims.y * 32;
    const std::int32_t dSub = dims.z * 16;
    auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
      std::int32_t m = v % span;
      return m < 0 ? m + span : m;
    };
    std::int32_t x = wrapSub(muzzleSub.x, wSub);
    std::int32_t y = wrapSub(muzzleSub.y, hSub);
    std::int32_t z = muzzleSub.z;
    const std::int32_t txEnd = wrapSub(targetSub.x, wSub);
    const std::int32_t tyEnd = wrapSub(targetSub.y, hSub);
    const std::int32_t tzEnd = targetSub.z;
    if (z < 0 || z >= dSub || tzEnd < 0 || tzEnd >= dSub)
      return 1;
    if (x == txEnd && y == tyEnd && z == tzEnd)
      return 0;

    std::array<unsigned, 3> curPos{
        unsigned(x) >> 5, unsigned(y) >> 5, unsigned(z) >> 4};
    std::array<std::uint32_t, 3> lastLocal{
        (std::uint32_t(x) >> 2) & 7u,
        (std::uint32_t(y) >> 2) & 7u,
        (std::uint32_t(z) >> 2) & 3u};
    std::array<unsigned, 27> candidates;
    auto gatherAt = [&](const std::array<unsigned, 3> &pos) {
      candidates.fill(r::NoCreature);
      for (unsigned i = 0; i < 27; ++i) {
        int cx = int(pos[0]) + kCollisionNeighbors[i][0];
        int cy = int(pos[1]) + kCollisionNeighbors[i][1];
        int cz = int(pos[2]) + kCollisionNeighbors[i][2];
        if (cz < 0 || cz >= int(l))
          continue;
        cx = (cx + int(w)) % int(w);
        cy = (cy + int(h)) % int(h);
        const auto occ =
            c.native.cells[(unsigned(cz) * h + unsigned(cy)) * w + unsigned(cx)]
                .occupant;
        const auto ordinal = occ == 0xffff ? r::NoEffect : unsigned(occ - 1);
        if (ordinal != r::NoEffect && ordinal < c.world.creatures.size() &&
            ordinal != source && (!ignoreTarget || ordinal != *ignoreTarget)) {
          candidates[i] = ordinal;
        }
      }
    };
    gatherAt(curPos);

    std::int32_t dummy = 0;
    std::int32_t dist = 0;
    auto ray = game::Pe32Ray3D::init(
        x, y, z, txEnd, tyEnd, tzEnd, dims.x, dims.y, 32, &dummy);
    const unsigned maxSteps = std::min<unsigned>(4096u, unsigned(maxSubRange) * 4u + 64u);
    for (unsigned stepIdx = 0; stepIdx < maxSteps; ++stepIdx) {
      ray.step(x, y, z, dist);
      if (z < 0 || z >= dSub)
        return 1;
      x = wrapSub(x, wSub);
      y = wrapSub(y, hSub);
      const std::array<unsigned, 3> nextPos{
          unsigned(x) >> 5, unsigned(y) >> 5, unsigned(z) >> 4};
      if (nextPos != curPos) {
        const auto dest = (nextPos[2] * h + nextPos[1]) * w + nextPos[0];
        if (c.native.cells[dest].flags & 0x4000u)
          return 1;
        curPos = nextPos;
        gatherAt(curPos);
      }
      const std::array<std::uint32_t, 3> local{
          (std::uint32_t(x) >> 2) & 7u,
          (std::uint32_t(y) >> 2) & 7u,
          (std::uint32_t(z) >> 2) & 3u};
      if (local != lastLocal) {
        const auto dest = (curPos[2] * h + curPos[1]) * w + curPos[0];
        if (c.native.cells[dest].kind >= terrainCount)
          return 1;
        if (terrainSubcellOccupied(profile, c.native.cells[dest].kind,
                                   {local[0], local[1], local[2]})) {
          return 1;
        }
        lastLocal = local;
      }
      for (auto ordinal : candidates) {
        if (ordinal == r::NoCreature)
          continue;
        const auto &actor = c.world.creatures[ordinal];
        if (!living(actor) || actor.ai.type == 27)
          continue;
        const auto dx = wSub > 128
                            ? game::pe32TorusSignedDelta(x, actor.finePosition.x, wSub)
                            : signedEffectBits(std::uint32_t(x) - unsigned(actor.finePosition.x));
        const auto dy = hSub > 128
                            ? game::pe32TorusSignedDelta(y, actor.finePosition.y, hSub)
                            : signedEffectBits(std::uint32_t(y) - unsigned(actor.finePosition.y));
        const auto dz = signedEffectBits(std::uint32_t(z) - unsigned(actor.finePosition.z));
        if (dx < 0 || dx >= 64 || dy < 0 || dy >= 64 || dz < 0 ||
            std::uint32_t(dz) >= (actor.height << 4))
          continue;
        const auto footprint =
            r::initializeCreatureFootprint(actor.height, actor.width == 2);
        if (footprint.occupied(dx, dy, dz))
          return 2;
      }
      if (x == txEnd && y == tyEnd && z == tzEnd)
        return 5;
      if ((dist / 2) > (maxSubRange + 32))
        return 3;
    }
    return 0;
  };
  return game::pe32CanCreatureFireAtPoint(input, voxelProbe, directRayCheck);
}

int tracePe32StraightCastRay(
    const cs::Continuation &c, const Profile &profile, unsigned source,
    std::array<std::int32_t, 3> targetFine, int rangeFine,
    unsigned ignoreTarget, std::optional<cs::model::Cell> standOverride,
    std::optional<std::array<std::int32_t, 3>> originOverride) {
  // Exact Chaos.exe 0x004e1740 (Map::TraceStraightCastRay):
  //   0 = clear (reached target cell)
  //   1 = out of range (dist/2 >= rangeFine or rangeFine <= 0)
  //   2 = exited Z bounds
  //   3 = solid terrain voxel
  //   4 = intervening allied creature (after 32 grace steps)
  //   5 = intervening hostile creature (after 32 grace steps)
  if (source >= c.world.creatures.size() || rangeFine <= 0)
    return 1;
  const auto &a = c.world.creatures.at(source);
  if (!living(a))
    return 1;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return 2;
  const std::int32_t wSub = dims.x * 32;
  const std::int32_t hSub = dims.y * 32;
  const std::int32_t dSub = dims.z * 16;
  auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
    std::int32_t m = v % span;
    return m < 0 ? m + span : m;
  };
  const std::int32_t tx = wrapSub(targetFine[0], wSub);
  const std::int32_t ty = wrapSub(targetFine[1], hSub);
  const std::int32_t tz = std::clamp(targetFine[2], 0, dSub - 1);
  std::int32_t sx = 0, sy = 0, sz = 0;
  if (originOverride) {
    sx = wrapSub((*originOverride)[0], wSub);
    sy = wrapSub((*originOverride)[1], hSub);
    sz = std::clamp((*originOverride)[2], 0, dSub - 1);
  } else {
    const std::int32_t baseFx =
        standOverride ? (standOverride->x * 32) : a.finePosition.x;
    const std::int32_t baseFy =
        standOverride ? (standOverride->y * 32) : a.finePosition.y;
    const std::int32_t baseFz =
        standOverride ? (standOverride->z * 16) : a.finePosition.z;
    // Exact Chaos.exe 0x0040ad00 / 0x004eacc0: orient muzzle toward aim point.
    const std::int32_t aimDx = game::pe32TorusSignedDelta(tx, baseFx + a.aimXY, wSub);
    const std::int32_t aimDy = game::pe32TorusSignedDelta(ty, baseFy + a.aimXY, hSub);
    const unsigned dir =
        (aimDx != 0 || aimDy != 0)
            ? unsigned(game::pe32AiCompassDirection8(aimDx, aimDy) & 7)
            : (source < c.actions.motion.size() ? (c.actions.motion[source].direction & 7u) : 0u);
    const m::Cell offset = profile.native.types.at(a.ai.type).muzzleOffsets.at(dir);
    sx = wrapSub(baseFx + a.aimXY + offset.x, wSub);
    sy = wrapSub(baseFy + a.aimXY + offset.y, hSub);
    sz = std::clamp(baseFz + a.aimZ + offset.z, 0, dSub - 1);
  }

  std::int32_t curCx = sx >> 5;
  std::int32_t curCy = sy >> 5;
  std::int32_t curCz = sz >> 4;
  const std::int32_t endCx = tx >> 5;
  const std::int32_t endCy = ty >> 5;
  const std::int32_t endCz = tz >> 4;
  if (curCx == endCx && curCy == endCy && curCz == endCz)
    return 0;

  const auto terrainCount = profile.native.terrain.size();
  const unsigned w = unsigned(dims.x), h = unsigned(dims.y);
  auto cellAt = [&](std::int32_t cx, std::int32_t cy, std::int32_t cz) -> const auto & {
    return c.native.cells[(std::size_t(cz) * std::size_t(h) + std::size_t(cy)) *
                              std::size_t(w) +
                          std::size_t(cx)];
  };

  std::int32_t dummy = 0;
  std::int32_t distSteps = 0;
  auto ray = game::Pe32Ray3D::init(sx, sy, sz, tx, ty, tz, dims.x, dims.y, 32, &dummy);
  std::int32_t graceSteps = 32;
  std::int32_t lastVx = -1, lastVy = -1, lastVz = -1;
  const unsigned maxIters =
      std::min<unsigned>(8192u, unsigned(rangeFine) * 4u + 64u);
  for (unsigned stepIdx = 0; stepIdx < maxIters; ++stepIdx) {
    ray.step(sx, sy, sz, distSteps);
    sx = wrapSub(sx, wSub);
    sy = wrapSub(sy, hSub);
    const std::int32_t ncx = sx >> 5;
    const std::int32_t ncy = sy >> 5;
    const std::int32_t ncz = sz >> 4;
    if (ncx != curCx || ncy != curCy || ncz != curCz) {
      if (ncz < 0 || ncz >= dims.z)
        return 2;
      curCx = ncx;
      curCy = ncy;
      curCz = ncz;
      // Exact Chaos.exe 0x004e19b7 (Map::TraceStraightCastRay G04):
      // Active Magic Mist (EffectType 0xa / SPELL_77) covering the entered cell
      // adds ds:0x6becc6 (SPELL[77].Data1, default 100) to distSteps.
      if (c.native.wizards) {
        const std::int32_t mistPenalty =
            (77u < profile.spellCfg.size() && profile.spellCfg[77].loaded &&
             profile.spellCfg[77].data1 > 0)
                ? profile.spellCfg[77].data1
                : game::kPe32MagicMistLosPenalty;
        for (const auto &ef : c.native.wizards->effects) {
          if (!ef.active || ef.spell != 77u || !ef.extended)
            continue;
          const auto &ex = *ef.extended;
          bool inMist = false;
          if (!ex.trailCells.empty()) {
            for (const auto &mc : ex.trailCells) {
              if (mc.x == curCx && mc.y == curCy && std::abs(mc.z - curCz) <= 2) {
                inMist = true;
                break;
              }
            }
          } else {
            const int dx = game::pe32TorusSignedDelta(curCx, ex.aim.x, dims.x);
            const int dy = game::pe32TorusSignedDelta(curCy, ex.aim.y, dims.y);
            const int r = int(std::max(1u, ex.radius));
            if (dx * dx + dy * dy <= r * r && std::abs(curCz - ex.aim.z) <= 2)
              inMist = true;
          }
          if (inMist)
            distSteps += mistPenalty;
        }
      }
    }
    if (curCx == endCx && curCy == endCy && curCz == endCz)
      return 0;

    const auto &cell = cellAt(curCx, curCy, curCz);
    if ((cell.flags & 0x4000u) != 0u)
      return 3;
    const std::uint16_t occ = cell.occupant;
    if (occ != 0xffffu || cell.kind != 0u) {
      const std::int32_t vx = (sx >> 2) & 7;
      const std::int32_t vy = (sy >> 2) & 7;
      const std::int32_t vz = (sz >> 2) & 3;
      if (vx != lastVx || vy != lastVy || vz != lastVz) {
        if (cell.kind != 0u && (cell.flags & 0x80u) == 0u &&
            cell.kind < terrainCount &&
            terrainSubcellOccupied(profile, cell.kind,
                                   {unsigned(vx), unsigned(vy), unsigned(vz)})) {
          return 3;
        }
        lastVx = vx;
        lastVy = vy;
        lastVz = vz;
      }
      --graceSteps;
      if (occ != 0xffffu && graceSteps <= 0) {
        const unsigned cid = unsigned(occ - 1u);
        if (cid < c.world.creatures.size() && cid != source && cid != ignoreTarget) {
          const auto &cr = c.world.creatures[cid];
          if (living(cr) && cr.ai.type != 27u) {
            const std::int32_t dx =
                wSub > 128 ? game::pe32TorusSignedDelta(sx, cr.finePosition.x, wSub)
                           : signedEffectBits(std::uint32_t(sx) - unsigned(cr.finePosition.x));
            const std::int32_t dy =
                hSub > 128 ? game::pe32TorusSignedDelta(sy, cr.finePosition.y, hSub)
                           : signedEffectBits(std::uint32_t(sy) - unsigned(cr.finePosition.y));
            const std::int32_t dz =
                signedEffectBits(std::uint32_t(sz) - unsigned(cr.finePosition.z));
            if (dx >= 0 && dx < 64 && dy >= 0 && dy < 64 && dz >= 0 &&
                std::uint32_t(dz) < (cr.height << 4)) {
              const auto footprint =
                  r::initializeCreatureFootprint(cr.height, cr.width == 2);
              if (footprint.occupied(dx, dy, dz)) {
                const bool allied =
                    a.ai.owner == cr.ai.owner ||
                    (a.ai.owner >= 0 && cr.ai.owner >= 0 &&
                     unsigned(a.ai.owner) < c.world.relation.size() &&
                     unsigned(cr.ai.owner) < c.world.relation[unsigned(a.ai.owner)].size() &&
                     c.world.relation[unsigned(a.ai.owner)][unsigned(cr.ai.owner)] != 0);
                return allied ? 4 : 5;
              }
            }
          }
        }
      }
    }
    if ((distSteps / 2) >= rangeFine)
      return 1;
  }
  return 1;
}

bool hasClearBallisticThrowArc(const cs::Continuation &c, const Profile &profile,
                               unsigned source, cs::model::Cell aimCell,
                               unsigned spell,
                               std::optional<unsigned> targetSlot,
                               int minSpeed,
                               std::optional<cs::model::Cell> aimFineOverride,
                               std::optional<cs::model::Cell> standOverride) {
  if (source >= c.world.creatures.size())
    return false;
  const auto &a = c.world.creatures.at(source);
  if (!living(a))
    return false;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return false;
  const std::int32_t wSub = dims.x * 32;
  const std::int32_t hSub = dims.y * 32;
  auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
    std::int32_t m = v % span;
    return m < 0 ? m + span : m;
  };
  const unsigned dir =
      standOverride
          ? unsigned(game::pe32AiCompassDirection8(aimCell.x - standOverride->x,
                                                   aimCell.y - standOverride->y) &
                     7)
          : (source < c.actions.motion.size() ? (c.actions.motion[source].direction & 7u) : 0u);
  const m::Cell offset = profile.native.types.at(a.ai.type).muzzleOffsets.at(dir);
  const std::int32_t baseFx = standOverride ? (standOverride->x * 32) : a.finePosition.x;
  const std::int32_t baseFy = standOverride ? (standOverride->y * 32) : a.finePosition.y;
  const std::int32_t baseFz = standOverride ? (standOverride->z * 16) : a.finePosition.z;
  const game::Pe32IntVec3 startSub{
      wrapSub(baseFx + a.aimXY + offset.x, wSub),
      wrapSub(baseFy + a.aimXY + offset.y, hSub),
      baseFz + a.aimZ + offset.z};
  // Exact Chaos.exe 0x0057b9eb..0x0057ba26 & 0x0057be09..0x0057be98: when a target
  // creature is specified, CastSpell overwrites dst with target.finePosition +
  // target.aim, and unconditionally calls 0x004e1db0 (no selfCell bypass).
  // When an AI wizard casts a self-aim summon (0x004426d0 -> 0x0057b915,
  // owner_campaign_summon.cpp:200), it submits caster.finePosition (NW corner
  // x*32, y*32, z*16) rather than tile center so the orb arcs onto its adjacent cell.
  const bool aiSelfAimSummon =
      !aimFineOverride.has_value() && cs::isSummonSpell(spell) &&
      !targetSlot.has_value() && aimCell == a.ai.position && a.ai.owner >= 0 &&
      a.ai.owner < int(c.world.human.size()) && !c.world.human[unsigned(a.ai.owner)];
  game::Pe32IntVec3 targetSub =
      aimFineOverride
          ? game::Pe32IntVec3{wrapSub(aimFineOverride->x, wSub),
                              wrapSub(aimFineOverride->y, hSub),
                              aimFineOverride->z}
          : (aiSelfAimSummon
                 ? game::Pe32IntVec3{wrapSub(a.finePosition.x, wSub),
                                     wrapSub(a.finePosition.y, hSub),
                                     a.finePosition.z}
                 : game::Pe32IntVec3{wrapSub(aimCell.x * 32 + 16, wSub),
                                     wrapSub(aimCell.y * 32 + 16, hSub),
                                     aimCell.z * 16 + 8});
  if (!aimFineOverride.has_value() && targetSlot.has_value() &&
      *targetSlot < c.world.creatures.size()) {
    const auto &t = c.world.creatures.at(*targetSlot);
    if (living(t)) {
      targetSub = {
          wrapSub(t.finePosition.x + t.aimXY, wSub),
          wrapSub(t.finePosition.y + t.aimXY, hSub),
          t.finePosition.z + t.aimZ};
    }
  }
  const int baseSpeed =
      (c.native.wizards && spell < c.native.wizards->spells.size() &&
       c.native.wizards->spells[spell].speed > 0)
          ? c.native.wizards->spells[spell].speed
          : 16;
  const int speed = std::max(baseSpeed, minSpeed);
  const auto voxelProbe = makeProjectileVoxelProbe(c, profile);
  const auto creatureProbe = makeBallisticCreatureProbe(
      c, source, targetSlot.value_or(UINT32_MAX), targetSub);
  return game::pe32SolveBallisticThrowVelocity(
             startSub, targetSub, speed, dims.x, dims.y, dims.z, voxelProbe, true,
             game::kPe32BallisticGravity, nullptr, creatureProbe)
      .clear;
}

bool clearSpellShot(const cs::Continuation &c, const Profile &profile,
                    unsigned source, unsigned target) {
  if (!c.native.wizards)
    return false;
  return hasClearProjectileShot(c, profile, source, target, 73);
}

} // namespace mnm::encounter
