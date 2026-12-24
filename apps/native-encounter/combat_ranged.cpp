#include "combat_internal.hpp"
#include "../../game/simulation/pe32_spell_handlers.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_route.hpp"
#include "../../reconstruction/rendering/effect_creature_collision.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::combat_detail {
namespace {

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

bool pe32WithinFineRange(const cs::Continuation &c, const Profile &p,
                         const m::AutonomousCreature &a,
                         const m::AutonomousCreature &b, unsigned rangeFine) {
  // Exact Chaos.exe Creature::HasClearShot (0x00515620) -> 0x004e1400:
  // wrapped 3D fine-coordinate Euclidean distance from attacker's muzzle to target's aim center
  // must be strictly less than rangeFine (FireRange << 5).
  return pe32FineDistance3D(c, p, a, b) < int(rangeFine);
}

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

} // namespace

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

void Combat::fireCreatureProjectile(m::AutonomousCreature &a,
                            std::optional<unsigned> overrideTarget) {
  const auto &nt = p->native.types.at(a.ai.type);
  const unsigned spell = effectiveRangedSpell(a);
  if (spell < 93u || spell > 102u)
    return;
  const bool scythianBowShot = (nt.rangedSpell == 0u && spell == 98u);
  const bool originalRules = c.native.wizards && c.native.wizards->economy.originalRules;
  const auto dims = c.world.dimensions;
  const unsigned dir = c.actions.motion.at(a.ai.slot).direction & 7u;
  const auto offset = nt.muzzleOffsets.at(dir);
  auto wrapFine = [](int v, int span) -> unsigned {
    if (span <= 0)
      return 0u;
    int m = v % span;
    return unsigned(m < 0 ? m + span : m);
  };
  auto clampFine = [](int v, int limit) -> unsigned {
    return unsigned(std::clamp(v, 0, std::max(0, limit - 1)));
  };
  const unsigned sx = wrapFine(a.finePosition.x + a.aimXY + offset.x, dims.x * 32);
  const unsigned sy = wrapFine(a.finePosition.y + a.aimXY + offset.y, dims.y * 32);
  const unsigned sz = clampFine(a.finePosition.z + a.aimZ + offset.z, dims.z * 16);
  unsigned tx = sx, ty = sy, tz = sz;
  unsigned targetSlot = UINT32_MAX;
  int damage = 6;
  DamageKind kind = DamageKind::physical;
  const int chosenTarget =
      overrideTarget ? int(*overrideTarget) : a.ai.target;
  if (chosenTarget >= 0 && unsigned(chosenTarget) < c.world.creatures.size() &&
      c.world.creatures[unsigned(chosenTarget)].ai.active &&
      c.world.creatures[unsigned(chosenTarget)].ai.health) {
    auto &b = c.world.creatures[unsigned(chosenTarget)];
    targetSlot = b.ai.slot;
    tx = wrapFine(b.finePosition.x + b.aimXY, dims.x * 32);
    ty = wrapFine(b.finePosition.y + b.aimXY, dims.y * 32);
    tz = clampFine(b.finePosition.z + b.aimZ, dims.z * 16);
    const int rawLrc = nt.lrc.at(b.ai.type);
    const bool targetUndead = p->native.types.at(b.ai.type).isUndead;
    // Exact Chaos.exe 0x0048e5ca -> EffectType 0x22 (instant beam resolved in EffectManager::Update
    // on the same tick AFTER Creature::Update finishes all actors' idle ticks) ->
    // 0x005159c0 -> 0x00515e2a (Black Dog, SPELL_97, mode=0) / 0x00515e49 (Champion of Law, SPELL_101, mode=2).
    if (originalRules && (spell == 97u || spell == 101u)) {
      damage = rawLrc > 0 ? rawLrc : (spell == 101u ? 2500 : 1000);
      kind = DamageKind::gaze;
    } else if (spell == 97u || spell == 101u) {
      damage = 0;
      kind = DamageKind::gaze;
    } else if (spell == 98u) {
      if (scythianBowShot) {
        const int bowBase = (c.native.wizards &&
                             c.native.wizards->spellMeta.size() > 78u &&
                             c.native.wizards->spellMeta[78].damage > 0)
                                ? c.native.wizards->spellMeta[78].damage
                                : 9;
        damage = bowBase + (targetUndead ? 15 : 0);
      } else {
        damage = (rawLrc >= 1000 || rawLrc <= 0 ? 20 : rawLrc) +
                 (targetUndead ? 15 : 0);
      }
      kind = DamageKind::magic;
    } else if (spell == 99u) {
      damage = rawLrc > 0 ? rawLrc : 20;
      kind = DamageKind::fire;
    } else if (spell == 100u || spell == 102u) {
      damage = rawLrc > 0 ? rawLrc : 20;
      kind = DamageKind::magic;
    } else {
      damage = rawLrc > 0 ? rawLrc : 6;
      kind = DamageKind::physical;
    }
    // Exact 0x00515d05..0x00515dc0: defer the R250 LRC damage roll & ground-vs-flying /3
    // to projectile impact in advanceCreatureProjectiles() so PRNG draw ticks match Chaos.exe.
  } else if (a.ai.action == 9) {
    const auto &aim = c.execution.at(a.ai.slot).castAim;
    tx = clampFine(aim.x, dims.x * 32);
    ty = clampFine(aim.y, dims.y * 32);
    tz = clampFine(aim.z, dims.z * 16);
    if (spell == 99u) {
      damage = 20;
      kind = DamageKind::fire;
    } else if (spell == 98u || spell == 100u || spell == 102u) {
      damage = scythianBowShot ? 9 : 20;
      kind = DamageKind::magic;
    }
  } else {
    return;
  }
  if (sx == tx && sy == ty && sz == tz)
    return;
  const std::size_t startIdx =
      (std::size_t(sz >> 4) * std::size_t(dims.y) + std::size_t(sy >> 5)) *
          std::size_t(dims.x) +
      std::size_t(sx >> 5);
  if (c.native.cells.at(startIdx).flags & 0x4000u)
    return;
  cs::NativeCreatureProjectile *slotPtr = nullptr;
  for (auto &pr : c.native.projectiles) {
    if (!pr.active) {
      slotPtr = &pr;
      break;
    }
  }
  if (!slotPtr) {
    if (c.native.projectiles.size() >= 64)
      return;
    c.native.projectiles.emplace_back();
    slotPtr = &c.native.projectiles.back();
  }
  const unsigned nextGen = slotPtr->generation + 1u;
  *slotPtr = {};
  slotPtr->active = true;
  slotPtr->generation = nextGen ? nextGen : 1u;
  slotPtr->spell = spell;
  slotPtr->attacker = a.ai.slot;
  slotPtr->target = targetSlot;
  slotPtr->owner = a.ai.owner;
  slotPtr->damage = damage;
  slotPtr->damageKind = unsigned(kind);
  slotPtr->remaining = 48u;

  const unsigned speed =
      (c.native.wizards && spell < c.native.wizards->spells.size() &&
       c.native.wizards->spells[spell].speed > 0)
          ? unsigned(std::clamp(c.native.wizards->spells[spell].speed, 4, 64))
          : (spell == 94u ? 16u : 28u);
  unsigned rangeTiles = unsigned(game::pe32DefaultCreatureProjectileRangeTiles(spell));
  if (c.native.wizards && spell < c.native.wizards->spells.size() &&
      c.native.wizards->spells[spell].range > 0) {
    rangeTiles = unsigned(c.native.wizards->spells[spell].range);
  }
  if (a.rangedDistance > 0) {
    rangeTiles = std::max(rangeTiles, unsigned(a.rangedDistance));
  }

  std::array<std::uint32_t, 63> input{};
  input[0] = sx;
  input[1] = sy;
  input[2] = sz;
  input[3] = tx;
  input[4] = ty;
  input[5] = tz;
  input[6] = a.ai.slot;
  input[7] = targetSlot;
  input[8] = 73; // Type-3 projectile collision kind in transitionEffectCreatureCatalog.
  input[9] = speed;
  initializeCreatureProjectile(c, *p, spell, rangeTiles, input,
                               slotPtr->placement,
                               slotPtr->movement.movement);
  count(5);
}

void Combat::advanceScythianBow() {
  // Exact Chaos.exe 0x004970e0 (cases 0x33/0x34) + 0x00491b30 + 0x004919d0:
  //   - Hovering Scythian Bow turret operates autonomously while the owner moves or casts
  //   - Scans on 30-tick cadence (kPe32ScythianBowScanIntervalTicks)
  //   - Uses range = SPELL[78].Damage << 5 (9 * 32 = 288 fine units), ballistic arc when
  //     fineDist < (rangeFine >> 1), and scores candidates with
  //       max(0, (35 - tileDist) * 20 - hp) + (isWizard ? 100 : 0) + (R250 % 50)
  //   - Launches SPELL_98 (0x62 Magic Arrow) with SPELL[98].Speed (28) into c.native.projectiles.
  const auto dims = c.world.dimensions;
  const int bowRangeTiles =
      (c.native.wizards && c.native.wizards->spellMeta.size() > 78u &&
       c.native.wizards->spellMeta[78].damage > 0)
          ? c.native.wizards->spellMeta[78].damage
          : game::kPe32ScythianBowDefaultRangeTiles;
  const int rangeFine = game::pe32ScythianBowRangeFine(bowRangeTiles);
  const unsigned arrowSpeed =
      (c.native.wizards && c.native.wizards->spells.size() > 98u &&
       c.native.wizards->spells[98].speed > 0)
          ? unsigned(std::clamp(c.native.wizards->spells[98].speed, 4, 64))
          : unsigned(game::kPe32ScythianBowArrowSpeed);

  auto wrapFine = [](int v, int span) -> unsigned {
    if (span <= 0)
      return 0u;
    int m = v % span;
    return unsigned(m < 0 ? m + span : m);
  };
  auto clampFine = [](int v, int limit) -> unsigned {
    return unsigned(std::clamp(v, 0, std::max(0, limit - 1)));
  };

  for (auto &a : c.world.creatures) {
    if (!a.ai.active || !a.ai.health || a.block7c)
      continue;
    if (a.ai.slot >= c.maintenance.size() ||
        c.maintenance[a.ai.slot].status8c5 == 0u || a.rangedDistance <= 0)
      continue;
    // Amulet of Protection (21) uses status8c5 without rangedDistance; skip non-bow equips.
    if (hasActiveArtifactEffect(c, a.ai.slot, 21u))
      continue;
    auto &exec = c.execution.at(a.ai.slot);
    if (exec.rangedDeadline > c.native.tick)
      continue;
    // Exact 0x00498c84: reset scan timer to 30 ticks (0x1e).
    exec.rangedDeadline = c.native.tick + game::kPe32ScythianBowScanIntervalTicks;

    const bool origRules = c.native.wizards && c.native.wizards->economy.originalRules;
    const auto &nt = p->native.types.at(a.ai.type);
    const unsigned dir = c.actions.motion.at(a.ai.slot).direction & 7u;
    const auto offset = nt.muzzleOffsets.at(dir);
    const unsigned sx = wrapFine(a.finePosition.x + a.aimXY + (origRules ? 0 : offset.x), dims.x * 32);
    const unsigned sy = wrapFine(a.finePosition.y + a.aimXY + (origRules ? 0 : offset.y), dims.y * 32);
    const unsigned sz = clampFine(origRules ? (a.finePosition.z + 64) : (a.finePosition.z + a.aimZ + offset.z),
                                  dims.z * 16);

    std::vector<game::Pe32ScythianBowCandidate> candidates;
    candidates.reserve(c.world.creatures.size());
    for (const auto &b : c.world.creatures) {
      if (!b.ai.active || !b.ai.health || b.ai.slot == a.ai.slot)
        continue;
      if (a.ai.owner < 0 || a.ai.owner >= 8 || b.ai.owner < 0 || b.ai.owner >= 8)
        continue;
      game::Pe32ScythianBowCandidate cand;
      cand.slot = b.ai.slot;
      cand.tileDist = m::creatureDistance(a.ai.position, b.ai.position, dims);
      if (origRules) {
        // Exact Chaos.exe 0x00491e47..0x00491e7a -> 0x004e1400 (CheckFineRange3D):
        // measures from hovering bow (sx, sy, sz) = (wiz.fine + 16, wiz.fine + 16, wiz.fine.z + 64)
        // to target aim center (b.fine + aimXY, b.fine + aimXY, b.fine.z + aimZ).
        const int tx = int(wrapFine(b.finePosition.x + b.aimXY, dims.x * 32));
        const int ty = int(wrapFine(b.finePosition.y + b.aimXY, dims.y * 32));
        const int tz = int(clampFine(b.finePosition.z + b.aimZ, dims.z * 16));
        const int dx = game::pe32TorusSignedDelta(tx, int(sx), dims.x * 32);
        const int dy = game::pe32TorusSignedDelta(ty, int(sy), dims.y * 32);
        const int dz = tz - int(sz);
        cand.fineDist = static_cast<std::int32_t>(
            std::sqrt(double(dx) * dx + double(dy) * dy + double(dz) * dz));
      } else {
        cand.fineDist = pe32FineDistance3D(c, *p, a, b);
      }
      cand.hp = static_cast<std::int32_t>(b.ai.health);
      cand.speciesId = static_cast<std::int32_t>(b.ai.type);
      cand.active = b.ai.active;
      cand.hostile =
          c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(b.ai.owner)) == 0;
      cand.visibleToOwner = b.ai.visible.at(unsigned(a.ai.owner)) != 0;
      candidates.push_back(cand);
    }

    const bool preferForced = (a.ai.behavior == 3u) || (a.block784 != 0u);
    const std::optional<std::uint32_t> forcedTarget =
        (preferForced && a.ai.target >= 0)
            ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(a.ai.target))
            : std::nullopt;
    const auto sel = game::pe32SelectScythianBowTarget(
        candidates, forcedTarget, preferForced, rangeFine,
        [&]() { return m::nextRandom(c.native.random); },
        [&](std::uint32_t slot, bool ballisticArc) {
          // Exact Chaos.exe 0x00491d0f / 0x00491ed4 -> 0x004e1db0:
          // Scythian Bow always traces parabolic throw arc (0x4e1db0) and
          // passes fineCheck = (fineDist < rangeFine/2) (`ballisticArc`).
          return hasClearProjectileShotFrom(
              c, *p, a.ai.slot, slot, game::kPe32ScythianBowArrowSpellId,
              {int(sx), int(sy), int(sz)}, true, ballisticArc);
        });
    if (!sel.found || sel.targetSlot >= c.world.creatures.size())
      continue;

    // Exact 0x004919d0 (FireScythianBowArrow): launch SPELL_98 Magic Arrow at SPELL[98].Speed (28)
    // from hovering turret position (wiz.fine.x + 16, wiz.fine.y + 16, wiz.fine.z + 64).
    // In originalRules, EffectType 0x33 plays a 31-tick draw animation (0x00498cb3) before releasing.
    const auto &b = c.world.creatures[sel.targetSlot];
    const unsigned tx = wrapFine(b.finePosition.x + b.aimXY, dims.x * 32);
    const unsigned ty = wrapFine(b.finePosition.y + b.aimXY, dims.y * 32);
    const unsigned tz = clampFine(b.finePosition.z + b.aimZ, dims.z * 16);
    if (sx == tx && sy == ty && sz == tz)
      continue;
    const std::size_t startIdx =
        (std::size_t(sz >> 4) * std::size_t(dims.y) + std::size_t(sy >> 5)) *
            std::size_t(dims.x) +
        std::size_t(sx >> 5);
    if (startIdx >= c.native.cells.size() || (c.native.cells[startIdx].flags & 0x4000u))
      continue;

    cs::NativeCreatureProjectile *slotPtr = nullptr;
    for (auto &pr : c.native.projectiles) {
      if (!pr.active) {
        slotPtr = &pr;
        break;
      }
    }
    if (!slotPtr) {
      if (c.native.projectiles.size() >= 64u)
        continue;
      c.native.projectiles.emplace_back();
      slotPtr = &c.native.projectiles.back();
    }
    const bool targetUndead = p->native.types.at(b.ai.type).isUndead;
    const unsigned nextGen = slotPtr->generation + 1u;
    *slotPtr = {};
    slotPtr->active = true;
    slotPtr->generation = nextGen ? nextGen : 1u;
    slotPtr->spell = game::kPe32ScythianBowArrowSpellId;
    slotPtr->attacker = a.ai.slot;
    slotPtr->target = b.ai.slot;
    slotPtr->owner = a.ai.owner;
    slotPtr->damage = bowRangeTiles + (targetUndead ? 15 : 0);
    slotPtr->damageKind = unsigned(DamageKind::magic);
    slotPtr->remaining = 48u;

    std::array<std::uint32_t, 63> input{};
    input[0] = sx;
    input[1] = sy;
    input[2] = sz;
    input[3] = tx;
    input[4] = ty;
    input[5] = tz;
    input[6] = a.ai.slot;
    input[7] = b.ai.slot;
    input[8] = 73u;
    input[9] = arrowSpeed;
    initializeCreatureProjectile(c, *p, game::kPe32ScythianBowArrowSpellId,
                                 unsigned(std::max(1, bowRangeTiles)), input,
                                 slotPtr->placement,
                                 slotPtr->movement.movement);
    if (origRules) {
      // Hold in EffectType 0x33 draw state for 31 ticks (0x00498cb3) before releasing arrow:
      // +1 for same-tick advanceCreatureProjectiles() decrement, +1 so release tick t+31
      // enters flightTick=1 on t+32 (matching Chaos.exe t=35 -> t=66 release -> t=67 step 1).
      slotPtr->placement.parameters[62] = 33u;
      exec.rangedDeadline = c.native.tick + 31u + game::kPe32ScythianBowScanIntervalTicks;
    }
    count(5);
  }
}

bool Combat::tryRangedIllusionDispel(m::AutonomousCreature &attacker,
                                     m::AutonomousCreature &target) {
  if (!attacker.ai.active || !attacker.ai.health || !target.ai.active || !target.ai.health)
    return false;
  if ((attacker.block7c != 0u) == (target.block7c != 0u))
    return false;
  const int spell86Str =
      (c.native.wizards && c.native.wizards->spellMeta.size() > 86u &&
       c.native.wizards->spellMeta[86u].strength > 0)
          ? c.native.wizards->spellMeta[86u].strength
          : 25;
  const int dist =
      m::creatureDistance(attacker.ai.position, target.ai.position, c.world.dimensions);
  // Exact Chaos.exe 0x00515a06..0x00515cf5:
  // If attacker is illusion (+0x7c != 0) & target is real, roll target's disbelief;
  // else if target is illusion & attacker is real, roll attacker's disbelief.
  const bool attackerIsIllusion = attacker.block7c != 0u;
  auto &illusion = attackerIsIllusion ? attacker : target;
  const auto &observer = attackerIsIllusion ? target : attacker;
  const int observerIt = int(actorIntelligence(observer));
  if (!game::pe32EvaluateRangedIllusionDisbelief(
          m::nextRandom(c.native.random), dist, observerIt, spell86Str))
    return false;
  health(illusion, m::Entry::signedHealth, -int(illusion.ai.health),
         observer.ai.owner, int(observer.ai.slot), true);
  if (c.native.wizards)
    ++c.native.wizards->dispels;
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::actionAudio,
          0x2ddu, attacker.ai.slot, 0u, attacker.ai.position});
  count(5);
  return true;
}

void Combat::advanceCreatureProjectiles() {
  if (std::none_of(c.native.projectiles.begin(), c.native.projectiles.end(),
                   [](const auto &pr) { return pr.active; }))
    return;
  const bool origRules = c.native.wizards && c.native.wizards->economy.originalRules;
  const auto computeAttackerRank = [&](unsigned attackerSlot) -> unsigned {
    if (attackerSlot >= c.world.creatures.size() || !isVeterancyBackend(c))
      return 0u;
    const auto &atk = c.world.creatures[attackerSlot];
    if (!isCombatCreature(atk.ai.type))
      return 0u;
    const game::Handle h{atk.ai.slot, c.generations.at(atk.ai.slot)};
    unsigned rank = pe32CreatureRank(c, *p, h);
    if (rank == 0u &&
        (atk.ai.type >= p->pe32SpeciesRankThresholds.size() ||
         p->pe32SpeciesRankThresholds[atk.ai.type].lordXp == 0)) {
      if (const auto vet = veterancy(c, h))
        rank = std::min(vet->rank, 2u);
    }
    return std::min(rank, 2u);
  };
  const unsigned cap = unsigned(c.native.projectiles.size());
  SparseType3ProjectilePool pool(c, cap);
  for (unsigned i = 0; i < cap; ++i) {
    auto &pr = c.native.projectiles[i];
    if (!pr.active)
      continue;
    // Exact Chaos.exe 0x0048e5ca (EffectType 0x22): resolve Black Dog (97) / Champion of Law (101)
    // instant beam in EffectManager::Update() on the launch tick AFTER all creatures complete Creature::Update().
    if (origRules && (pr.spell == 97u || pr.spell == 101u) && pr.placement.type == 34u) {
      if (pr.target < c.world.creatures.size() && pr.target != pr.attacker) {
        auto &target = c.world.creatures[pr.target];
        if (target.ai.active && target.ai.health) {
          const bool dispelled =
              pr.attacker < c.world.creatures.size() &&
              tryRangedIllusionDispel(c.world.creatures[pr.attacker], target);
          if (!dispelled) {
            game::Pe32RangedDamageInput rIn;
            rIn.baseLrc = pr.damage;
            // Exact 0x00515cff..0x00515d36: Creature+0xf8 (ai.physical) stores IsUndead.
            rIn.attackerUndead =
                pr.attacker < c.world.creatures.size() &&
                c.world.creatures[pr.attacker].ai.physical != 0;
            rIn.defenderUndead = target.ai.physical != 0;
            rIn.attackerRank = computeAttackerRank(pr.attacker);
            const int rolled = game::pe32ComputeRangedDamageFromPrng(
                rIn, m::nextRandom(c.native.random), p->pe32ManaSystemRules);
            target.ai.recent = pr.attacker + 1u;
            target.ai.age = 100;
            // Exact 0x00515e35 / 0x00515e54: divide by dynamic target->+0x84 (power84).
            const unsigned dynMr =
                (pr.target < c.execution.size() && c.execution[pr.target].power84 > 0u)
                    ? c.execution[pr.target].power84
                    : p->native.types.at(target.ai.type).magicResist;
            const unsigned targetMr = std::max(1u, dynMr);
            const unsigned stunLoops = unsigned(std::max(0, rolled)) / targetMr;
            stun(target, stunLoops, pr.spell == 101u ? 2u : 0u);
          }
        }
      }
      pr.active = false;
      continue;
    }
    // Exact Chaos.exe 0x00498cb3 (EffectType 0x33 Scythian Bow draw countdown):
    if (origRules && pr.spell == 98u && pr.placement.parameters[62] > 0u) {
      --pr.placement.parameters[62];
      if (pr.placement.parameters[62] == 0u) {
        // Recompute live launch & target coordinates on release tick (0x004919d0).
        if (pr.attacker >= c.world.creatures.size() || pr.target >= c.world.creatures.size() ||
            !c.world.creatures[pr.attacker].ai.active || !c.world.creatures[pr.attacker].ai.health ||
            !c.world.creatures[pr.target].ai.active || !c.world.creatures[pr.target].ai.health) {
          pr.active = false;
          continue;
        }
        const auto dims = c.world.dimensions;
        auto wrapFine = [](int v, int span) -> unsigned {
          if (span <= 0) return 0u;
          int m = v % span;
          return unsigned(m < 0 ? m + span : m);
        };
        auto clampFine = [](int v, int limit) -> unsigned {
          return unsigned(std::clamp(v, 0, std::max(0, limit - 1)));
        };
        const auto &atk = c.world.creatures[pr.attacker];
        const auto &tgt = c.world.creatures[pr.target];
        std::array<std::uint32_t, 63> input{};
        input[0] = wrapFine(atk.finePosition.x + atk.aimXY, dims.x * 32);
        input[1] = wrapFine(atk.finePosition.y + atk.aimXY, dims.y * 32);
        input[2] = clampFine(atk.finePosition.z + 64, dims.z * 16);
        input[3] = wrapFine(tgt.finePosition.x + tgt.aimXY, dims.x * 32);
        input[4] = wrapFine(tgt.finePosition.y + tgt.aimXY, dims.y * 32);
        input[5] = clampFine(tgt.finePosition.z + tgt.aimZ, dims.z * 16);
        input[6] = pr.attacker;
        input[7] = pr.target;
        input[8] = 73u;
        input[9] = pr.placement.parameters[9] > 0u ? pr.placement.parameters[9] : 28u;
        const unsigned rangeTiles = std::max(1u, pr.placement.parameters[20] / 32u);
        initializeCreatureProjectile(c, *p, 98u, rangeTiles, input,
                                     pr.placement, pr.movement.movement);
      } else {
        continue;
      }
    }
    const auto &saved = pr.placement;
    if (saved.cell >= c.native.cells.size() ||
        (c.native.cells[saved.cell].flags & 0x4000u)) {
      pr.active = false;
      continue;
    }
    pool.addSlot(i, saved, c);
  }
  for (unsigned i = 0; i < cap; ++i) {
    auto &pr = c.native.projectiles[i];
    if (!pr.active)
      continue;
    if (origRules && pr.spell == 98u && pr.placement.parameters[62] > 0u)
      continue;
    const auto code = pool.step(i, pr.movement, c, *p);
    pr.placement = pool.records()[i];
    if (pr.remaining)
      --pr.remaining;
    // Check hit against active destructible world objects at projectile cell.
    bool hitObject = false;
    if (!c.native.worldObjects.empty()) {
      const m::Cell pCell{int(pr.placement.position[0]),
                          int(pr.placement.position[1]),
                          int(pr.placement.position[2])};
      for (const auto &obj : c.native.worldObjects) {
        if (obj.active && obj.category == cs::NativeWorldObjectKind::destructible &&
            obj.position == pCell) {
          damageWorldObject(c, obj.id, unsigned(std::max(1, pr.damage)));
          pr.active = false;
          hitObject = true;
          break;
        }
      }
    }
    if (hitObject)
      continue;
    if (code == 0) {
      const unsigned hitSlot = pr.placement.parameters[7];
      if (hitSlot < c.world.creatures.size() && hitSlot != pr.attacker) {
        auto &target = c.world.creatures[hitSlot];
        const bool origRules = c.native.wizards && c.native.wizards->economy.originalRules;
        const int effectiveOwner =
            (pr.attacker < c.world.creatures.size())
                ? effectiveAttackerOwner(c.world.creatures[pr.attacker])
                : pr.owner;
        // Exact Chaos.exe 0x0048b3ee (SPELL_102 Champion of Chaos Pestilence Bolt) -> 0x00515f70:
        // infects target with Pestilence (status114 != 0, next tick = now + 50) without direct damage,
        // LRC PRNG roll, or retaliation.
        if (origRules && pr.spell == 102u) {
          if (target.ai.active && target.ai.health && hitSlot < c.maintenance.size()) {
            auto &mt = c.maintenance[hitSlot];
            if (mt.status114 == 0u) {
              mt.status114 = 2u;
              mt.status118 = c.native.tick + game::simulation::kPe32PestilenceTickInterval;
              mt.status74c = unsigned(std::max(0, effectiveOwner));
              if (hitSlot < c.execution.size())
                c.execution[hitSlot].dirtyValue = 1;
            }
          }
          pr.active = false;
          continue;
        }
        // Exact Chaos.exe 0x00515a0b / 0x00515b64: ranged illusion disbelief checks
        // (only invoked when attacker or target is an illusion, zero PRNG impact otherwise).
        if (origRules && pr.spell != 98u && pr.attacker < c.world.creatures.size() &&
            tryRangedIllusionDispel(c.world.creatures[pr.attacker], target)) {
          pr.active = false;
          continue;
        }
        int dealtDamage = pr.damage;
        bool rankApplied = false;
        const auto kind = static_cast<DamageKind>(pr.damageKind);
        // Exact Chaos.exe 0x0048b449 (SPELL_98 Scythian Bow Magic Arrow):
        // flat SPELL[98].Damage (10) via Creature::TakeDamage without LRC PRNG roll.
        if (origRules && pr.spell == 98u) {
          dealtDamage = (c.native.wizards && c.native.wizards->spellMeta.size() > 98u &&
                         c.native.wizards->spellMeta[98].damage > 0)
                            ? c.native.wizards->spellMeta[98].damage
                            : 10;
        } else if (kind != DamageKind::gaze && dealtDamage > 0 && origRules) {
          // Exact Chaos.exe Creature::ResolveRangedHit (0x00515cff..0x00515dc0):
          // roll R250 LRC variance, living-vs-undead (+0xf8) /3, and Lord/King rank boost on impact.
          game::Pe32RangedDamageInput rIn;
          rIn.baseLrc = dealtDamage;
          rIn.attackerUndead =
              pr.attacker < c.world.creatures.size() &&
              c.world.creatures[pr.attacker].ai.physical != 0;
          rIn.defenderUndead = target.ai.physical != 0;
          rIn.attackerRank = computeAttackerRank(pr.attacker);
          dealtDamage = game::pe32ComputeRangedDamageFromPrng(
              rIn, m::nextRandom(c.native.random), p->pe32ManaSystemRules);
          rankApplied = true;
        }
        // Exact 0x00515e68..0x00515e89: if species 23 ever resolves through 0x005159c0
        // (non-SPELL_102 projectile), accumulate rolled damage into target poison (+0x8d5/+0x8dd).
        const bool isSpecies23ResolveRangedPoison =
            origRules && pr.spell != 98u && pr.attacker < c.world.creatures.size() &&
            c.world.creatures[pr.attacker].ai.type == 23u;
        if (isSpecies23ResolveRangedPoison) {
          if (target.ai.active && target.ai.health && dealtDamage > 0 &&
              hitSlot < c.maintenance.size()) {
            auto &mt = c.maintenance[hitSlot];
            // Exact Chaos.exe 0x00515e75..0x00515e89: accumulate +0x8d5 and set owner +0x8dd
            // without overwriting +0x8d9.
            mt.status8d5 += unsigned(dealtDamage);
            mt.status8dd = unsigned(std::max(0, effectiveOwner));
          }
        } else {
          // Exact 0x0048b2a0 -> 0x005159c0 -> 0x00515e8b -> 0x00514860:
          // Dragon Fire Attack (SPELL_99) calls TakeDamage directly without igniting onFire.
          const bool igniteOnFire = !(origRules && pr.spell == 99u);
          typedDamage(target, dealtDamage, kind, effectiveOwner, int(pr.attacker),
                      true, igniteOnFire, rankApplied);
        }
        // Exact 0x00515ee8..0x00515ef6 (1-2KB #31 G08): AddCreatureExperience(attacker, hit)
        // on ranged damage to non-allies, excluding species 8 (Black Dog) & 20 (Champion of Law).
        if (dealtDamage > 0 && isVeterancyBattle(p->bytes) &&
            pr.attacker < c.world.creatures.size() &&
            c.backend.size() >= xpOffset(c, unsigned(c.world.creatures.size()))) {
          const auto &atk = c.world.creatures[pr.attacker];
          if (atk.ai.active && atk.ai.health && isCombatCreature(atk.ai.type) &&
              atk.ai.type != 8u && atk.ai.type != 20u &&
              atk.ai.owner != target.ai.owner &&
              c.world.relation.at(unsigned(atk.ai.owner)).at(unsigned(target.ai.owner)) == 0) {
            const game::Handle atkHandle{atk.ai.slot, c.generations.at(atk.ai.slot)};
            const unsigned oldRank = pe32CreatureRank(c, *p, atkHandle);
            const auto at = xpOffset(c, atk.ai.slot) + 4;
            const auto xp = get(c.backend, at);
            if (unsigned(dealtDamage) <= UINT32_MAX - xp)
              put(c.backend, at, xp + unsigned(dealtDamage));
            const unsigned newRank = pe32CreatureRank(c, *p, atkHandle);
            if (newRank > oldRank)
              applyPe32CreatureRankPromotion(c, *p, atk.ai.slot, oldRank, newRank);
          }
        }
        if (target.ai.active && target.ai.health) {
          target.ai.recent = pr.attacker + 1u;
          target.ai.age = 100;
          // Exact 0x005194e6 ResponsetoLRC_Matrix reaction for idle non-wizard targets.
          if (c.native.wizards && c.native.wizards->economy.originalRules &&
              commands != nullptr && !m::isWizardKind(target.ai.kind) &&
              !target.ai.motion && !target.ai.engaged && target.ai.behavior == 0 &&
              !target.block7c && !target.block723 && !target.block71c &&
              pr.attacker < c.world.creatures.size()) {
            const auto &atk = c.world.creatures[pr.attacker];
            const auto spIt = p->dynamicSpecies.find(target.ai.type);
            if (spIt != p->dynamicSpecies.end() && atk.ai.active && atk.ai.health &&
                atk.ai.type < spIt->second.lrcResponse.size()) {
              const int respVal = spIt->second.lrcResponse[atk.ai.type];
              const bool canEngage = !atk.ai.flying || target.flag104 != 0 || target.ai.ranged != 0;
              const auto mode = game::pe32AiLrcResponseMode(
                  respVal, target.ai.health, target.ai.maximumHealth, canEngage);
              if (mode == game::Pe32LrcResponseMode::engage) {
                commands->target(target, int(pr.attacker));
              } else if (mode == game::Pe32LrcResponseMode::flee &&
                         tryKiteStep(target, atk.ai.position)) {
                commands->move(target, target.chosenDestination);
              }
            }
          }
        }
        if (pr.spell == 99u) {
          const m::Cell impFine{target.finePosition.x + int(target.aimXY),
                                target.finePosition.y + int(target.aimXY),
                                target.finePosition.z + target.aimZ};
          recordEffectImpact(
              c, {0u, c.native.tick, pr.spell, 0x80000000u | i, pr.generation,
                  impFine, target.ai.position, false});
        }
      }
      pr.active = false;
    } else if (code == 1 || code == 2 || code == 4 || pr.remaining == 0) {
      if (pr.spell == 99u) {
        const m::Cell impFine{int(pr.placement.units[0]), int(pr.placement.units[1]),
                              int(pr.placement.units[2])};
        const m::Cell impCell{int(pr.placement.position[0]), int(pr.placement.position[1]),
                              int(pr.placement.position[2])};
        recordEffectImpact(
            c, {0u, c.native.tick, pr.spell, 0x80000000u | i, pr.generation,
                impFine, impCell, false});
      }
      pr.active = false;
    }
  }
}

} // namespace mnm::encounter::combat_detail
