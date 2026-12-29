#include "wizards_projectiles_internal.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_kinematics_pushback.hpp"
#include "../../game/simulation/pe32_los_raycast.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../../reconstruction/rendering/effect_trajectory_initializer.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace mnm::encounter::projectile_detail {

using detail::living;

game::Pe32VoxelSolidProbe makeProjectileVoxelProbe(
    const cs::Continuation &c, const Profile &profile,
    unsigned excludeSource, unsigned excludeTarget) {
  const auto dims = c.world.dimensions;
  const unsigned w = unsigned(dims.x), h = unsigned(dims.y), l = unsigned(dims.z);
  const std::int32_t wSub = std::int32_t(w * 32u);
  const std::int32_t hSub = std::int32_t(h * 32u);
  const auto terrainCount = profile.native.terrain.size();
  return [&c, &profile, w, h, l, wSub, hSub, terrainCount, excludeSource,
          excludeTarget](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                         std::int32_t vx, std::int32_t vy,
                         std::int32_t vz) -> bool {
    if (tz < 0 || tz >= std::int32_t(l) || tx < 0 || tx >= std::int32_t(w) ||
        ty < 0 || ty >= std::int32_t(h)) {
      return false;
    }
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(h) + std::size_t(ty)) * std::size_t(w) +
        std::size_t(tx);
    if (idx >= c.native.cells.size())
      return false;
    const auto &cell = c.native.cells[idx];
    // Exact Chaos.exe 0x004e2642..0x004e2889 (fineCheck == true):
    // test intervening creature 3D hitbox (+0xb97 footprint mask) along the arc.
    if (excludeSource != UINT32_MAX && (cell.flags & 0x03u) != 0u &&
        cell.occupant != 0xffffu) {
      const unsigned occSlot = unsigned(cell.occupant - 1u);
      if (occSlot != excludeSource && occSlot != excludeTarget &&
          occSlot < c.world.creatures.size()) {
        const auto &occ = c.world.creatures[occSlot];
        if (living(occ)) {
          const std::int32_t px = tx * 32 + (vx & 7) * 4;
          const std::int32_t py = ty * 32 + (vy & 7) * 4;
          const std::int32_t pz = tz * 16 + (vz & 3) * 4;
          const std::int32_t dx =
              game::pe32TorusSignedDelta(px, occ.finePosition.x, wSub);
          const std::int32_t dy =
              game::pe32TorusSignedDelta(py, occ.finePosition.y, hSub);
          const std::int32_t dz = pz - occ.finePosition.z;
          const auto hb =
              game::Pe32CreatureHitbox::init(int(occ.height), occ.width == 2u);
          if (hb.contains(dx, dy, dz))
            return true;
        }
      }
    }
    if ((cell.flags & 0x4000u) != 0u)
      return true;
    if (cell.kind >= terrainCount)
      return false;
    return terrainSubcellOccupied(
        profile, cell.kind,
        {unsigned(vx & 7), unsigned(vy & 7), unsigned(vz & 3)});
  };
}

game::Pe32BallisticCreatureProbe makeBallisticCreatureProbe(
    const cs::Continuation &c, unsigned excludeSource, unsigned excludeTarget,
    game::Pe32IntVec3 aim) {
  const auto dims = c.world.dimensions;
  return [&c, dims, excludeSource, excludeTarget, aim](
             std::int32_t cx, std::int32_t cy, std::int32_t zCell,
             std::int32_t cellGx, std::int32_t cellGy, bool isFine,
             const std::function<void(std::int32_t, std::int32_t)> &blockSpan) {
    if (zCell < 0 || zCell >= dims.z || cx < 0 || cx >= dims.x || cy < 0 ||
        cy >= dims.y)
      return;
    const std::size_t idx =
        (std::size_t(zCell) * std::size_t(dims.y) + std::size_t(cy)) *
            std::size_t(dims.x) +
        std::size_t(cx);
    if (idx >= c.native.cells.size())
      return;
    const auto &cell = c.native.cells[idx];
    if ((cell.flags & 0x3u) == 0u || cell.occupant == 0xffffu)
      return;
    const unsigned ordinal = unsigned(cell.occupant - 1u);
    if (ordinal == excludeSource ||
        (excludeTarget != UINT32_MAX && ordinal == excludeTarget) ||
        ordinal >= c.world.creatures.size())
      return;
    const auto &actor = c.world.creatures[ordinal];
    // Exact Chaos.exe 0x004e2678: 0x004e1db0 checks cell.occupant without requiring
    // health > 0, so falling airborne corpses (beh 16) still deflect throw arcs.
    if (!actor.ai.active || actor.ai.type == 27u)
      return;
    const std::int32_t wSub = dims.x * 32;
    const std::int32_t hSub = dims.y * 32;
    auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
      if (span <= 0)
        return v;
      std::int32_t rem = v % span;
      return rem < 0 ? rem + span : rem;
    };
    const std::int32_t cAimX = wrapSub(actor.finePosition.x + actor.aimXY, wSub);
    const std::int32_t cAimY = wrapSub(actor.finePosition.y + actor.aimXY, hSub);
    const std::int32_t cAimZ = actor.finePosition.z + actor.aimZ;
    // Exact Chaos.exe 0x004e26a8..0x004e26e9: skip the creature only when its
    // live aim cell (fine + aim) matches aim's cell in X, Y, AND Z.
    if (((cAimX ^ aim.x) & ~31) == 0 && ((cAimY ^ aim.y) & ~31) == 0 &&
        ((cAimZ ^ aim.z) & ~15) == 0)
      return;
    const std::int32_t zPx = zCell * 16;
    if (!isFine) {
      blockSpan(zPx, 16);
      return;
    }
    const std::int32_t dx =
        game::pe32TorusSignedDelta(cellGx, actor.finePosition.x, wSub);
    const std::int32_t dy =
        game::pe32TorusSignedDelta(cellGy, actor.finePosition.y, hSub);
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
    const auto footprint =
        reconstruction::initializeCreatureFootprint(actor.height, actor.width == 2);
    for (std::int32_t zi = zLo; zi < zHi; zi += 4) {
      const std::int32_t dz = zi - actor.finePosition.z;
      if (dz >= 0 && dz < int(actor.height) * 16 &&
          footprint.occupied(dx, dy, dz)) {
        blockSpan(zi, 4);
      }
    }
  };
}

} // namespace mnm::encounter::projectile_detail

namespace mnm::encounter {
namespace {

namespace r = reconstruction;
using namespace projectile_detail;

std::uint32_t floatToBits(float v) noexcept {
  std::uint32_t bits = 0u;
  std::memcpy(&bits, &v, sizeof(bits));
  return bits;
}

float bitsToFloat(std::uint32_t bits) noexcept {
  float v = 0.0f;
  std::memcpy(&v, &bits, sizeof(bits));
  return v;
}

template <typename CellHeadList>
std::size_t validateSparsePoolStepPreconditions(
    unsigned slot, const r::EffectCreatureTransitionState &state,
    const cs::Continuation &c, const Profile &profile, unsigned width,
    unsigned height, unsigned layers,
    const std::vector<r::EffectPlacementRecord> &records,
    const CellHeadList &cellHeads, std::size_t creatureCount) {
  const auto terrainCount = profile.native.terrain.size();
  if (terrainCount == 0 || terrainCount > 4096)
    throw std::invalid_argument("Effect terrain catalog bound");
  if (c.native.cells.size() != std::size_t(width) * height * layers ||
      slot >= records.size() || creatureCount > 65535 ||
      (state.candidate != r::NoCreature && state.candidate >= creatureCount))
    throw std::invalid_argument("Creature collision world outside owned bounds");
  const auto &rec = records[slot];
  const auto iterations = rec.parameters[9];
  const auto kind = rec.parameters[8];
  if (kind > 103u)
    throw std::invalid_argument("Unsupported creature collision kind");
  const bool validType =
      (rec.type == 2u || rec.type == 3u || rec.type == 4u || rec.type == 5u ||
       rec.type == 23u || rec.type == 34u || rec.type == 46u ||
       rec.type == 57u || rec.type == 71u);
  if (!rec.active || !rec.initialized || !validType || iterations > 64 ||
      state.movement.motion.changes > 8192)
    throw std::invalid_argument("Effect projection outside empty-cell movement scope");
  if (rec.units[0] >= width * 32u || rec.units[1] >= height * 32u ||
      rec.units[2] >= layers * 16u ||
      rec.position != std::array<unsigned, 3>{rec.units[0] >> 5,
                                              rec.units[1] >> 5,
                                              rec.units[2] >> 4} ||
      !std::equal(rec.units.begin(), rec.units.end(), rec.parameters.begin()) ||
      rec.cell != (rec.position[2] * height + rec.position[1]) * width +
                      rec.position[0])
    throw std::invalid_argument("Inconsistent effect projection positions");
  for (auto pos : {rec.initialPosition, state.movement.previousPosition})
    if (pos[0] >= width || pos[1] >= height || pos[2] >= layers)
      throw std::invalid_argument("Effect transition cache outside dimensions");
  if (c.native.cells[rec.cell].kind >= terrainCount)
    throw std::invalid_argument("Effect transition terrain outside owned catalog");
  if (state.movement.terrain != c.native.cells[rec.cell].kind)
    throw std::invalid_argument("Effect transition terrain reference mismatch");

  // Verify sparse membership chains (matches transitionEffectCatalog).
  std::vector<bool> seen(records.size(), false);
  for (const auto &ch : cellHeads) {
    for (unsigned at = ch.head; at != r::NoEffect; at = records[at].next) {
      if (at >= seen.size() || seen[at] || !records[at].active ||
          records[at].cell != ch.cell)
        throw std::invalid_argument("Invalid or duplicate effect membership chain");
      seen[at] = true;
    }
  }
  if (!seen[slot] && !(c.native.cells[rec.cell].flags & 0x4000u))
    throw std::invalid_argument("Moving effect is absent from its cell chain");
  return terrainCount;
}

void gatherPoolCollisionCandidates(
    const cs::Continuation &c, const std::array<unsigned, 3> &position,
    unsigned width, unsigned height, unsigned layers, std::size_t creatureCount,
    unsigned creator, bool skipCreatureCollision, bool allowCreatorSelfHit,
    std::array<unsigned, 27> &candidates) {
  candidates.fill(r::NoCreature);
  if (skipCreatureCollision)
    return;
  for (unsigned i = 0; i < 27; ++i) {
    int x = int(position[0]) + kCollisionNeighbors[i][0];
    int y = int(position[1]) + kCollisionNeighbors[i][1];
    int z = int(position[2]) + kCollisionNeighbors[i][2];
    if (z < 0 || z >= int(layers))
      continue;
    x = (x + int(width)) % int(width);
    y = (y + int(height)) % int(height);
    const auto occ =
        c.native.cells[(unsigned(z) * height + unsigned(y)) * width +
                       unsigned(x)]
            .occupant;
    const auto ordinal = occ == 0xffff ? r::NoEffect : unsigned(occ - 1);
    if (ordinal != r::NoEffect && ordinal < creatureCount &&
        (ordinal != creator || allowCreatorSelfHit))
      candidates[i] = ordinal;
  }
}

template <typename CellHeadList>
void relocateSlotInSparseCellChains(
    unsigned slot, unsigned oldCell, unsigned destination, bool blocked,
    std::vector<r::EffectPlacementRecord> &records, CellHeadList &cellHeads) {
  auto &cur = records[slot];
  // Detach from old cell chain.
  auto oldIt = std::find_if(
      cellHeads.begin(), cellHeads.end(),
      [oldCell](const auto &h) { return h.cell == oldCell; });
  if (oldIt != cellHeads.end()) {
    if (oldIt->head == slot) {
      if (cur.next == r::NoEffect)
        cellHeads.erase(oldIt);
      else
        oldIt->head = cur.next;
    } else {
      unsigned before = oldIt->head;
      while (before != r::NoEffect && records[before].next != slot)
        before = records[before].next;
      if (before != r::NoEffect)
        records[before].next = cur.next;
    }
  }
  cur.next = r::NoEffect;
  if (!blocked) {
    auto newIt = std::find_if(
        cellHeads.begin(), cellHeads.end(),
        [destination](const auto &h) { return h.cell == destination; });
    if (newIt == cellHeads.end()) {
      cellHeads.push_back({destination, std::uint16_t(slot)});
    } else {
      unsigned tail = newIt->head;
      while (records[tail].next != r::NoEffect)
        tail = records[tail].next;
      records[tail].next = std::uint16_t(slot);
    }
  }
}

std::optional<unsigned> checkPoolCreatureHit(
    const std::vector<r::EffectCollisionCreature> &creatures,
    const std::array<std::uint32_t, 3> &units,
    const std::array<unsigned, 27> &candidates, unsigned width, unsigned height,
    unsigned &lastCandidate, bool strictPe32RawSubDelta = false) {
  const auto spanFx = int(width * 32u);
  const auto spanFy = int(height * 32u);
  for (auto ordinal : candidates) {
    lastCandidate = ordinal;
    if (ordinal == r::NoCreature)
      continue;
    const auto &actor = creatures[ordinal];
    if (actor.status == 27)
      continue;
    // Exact Chaos.exe 0x00488a1d..0x00488a3c: subtracts raw fine X/Y without toroidal wrap.
    const auto dx = (!strictPe32RawSubDelta && spanFx > 128)
                        ? game::pe32TorusSignedDelta(int(units[0]), int(actor.units[0]), spanFx)
                        : signedEffectBits(units[0] - actor.units[0]);
    const auto dy = (!strictPe32RawSubDelta && spanFy > 128)
                        ? game::pe32TorusSignedDelta(int(units[1]), int(actor.units[1]), spanFy)
                        : signedEffectBits(units[1] - actor.units[1]);
    if (!actor.footprint.occupied(dx, dy,
                                  signedEffectBits(units[2] - actor.units[2])))
      continue;
    return actor.id;
  }
  return std::nullopt;
}

template <typename ApplyUnitsFn>
unsigned stepBallisticPoolProjectile(r::EffectPlacementRecord &cur,
                                     r::EffectCreatureTransitionState &next,
                                     unsigned width, unsigned height,
                                     unsigned layers,
                                     ApplyUnitsFn &&applySteppedUnits) {
  // Exact 0x00489080 parabolic ballistic step + 0x004883f0 segment sweep.
  const std::int32_t nextTick = std::int32_t(++cur.parameters[19]);
  const game::Pe32IntVec3 origin{
      std::int32_t(cur.parameters[13]),
      std::int32_t(cur.parameters[14]),
      std::int32_t(cur.parameters[15])};
  const float vx = bitsToFloat(cur.parameters[16]);
  const float vy = bitsToFloat(cur.parameters[17]);
  const float vz = bitsToFloat(cur.parameters[18]);
  const auto arc = game::pe32EvalBallisticArcStep(
      origin, vx, vy, vz, nextTick, std::int32_t(layers));
  cur.parameters[11] = std::uint32_t(arc.pitchFrame);
  if (arc.outOfZBounds)
    return 2u;

  const std::int32_t wSub = std::int32_t(width * 32u);
  const std::int32_t hSub = std::int32_t(height * 32u);
  auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
    std::int32_t rem = v % span;
    return rem < 0 ? rem + span : rem;
  };
  std::int32_t x = std::int32_t(cur.units[0]);
  std::int32_t y = std::int32_t(cur.units[1]);
  std::int32_t z = std::int32_t(cur.units[2]);
  const std::int32_t txEnd = wrapSub(arc.nextSubPos.x, wSub);
  const std::int32_t tyEnd = wrapSub(arc.nextSubPos.y, hSub);
  const std::int32_t tzEnd = arc.nextSubPos.z;
  cur.parameters[3] = std::uint32_t(txEnd);
  cur.parameters[4] = std::uint32_t(tyEnd);
  cur.parameters[5] = std::uint32_t(tzEnd);

  unsigned result = 3u;
  // Exact Chaos.exe 0x004891c3 -> 0x004df3a0 (Pe32Ray3D::init at 0x004df4f2):
  // Effect::StepBallistic passes &effect->dist into Ray3D::init each tick,
  // resetting dist to 0 per tick rather than accumulating across flight ticks.
  std::int32_t dist = 0;
  const std::int32_t maxSubRange = std::int32_t(cur.parameters[20]);
  if (x != txEnd || y != tyEnd || z != tzEnd) {
    auto ray = game::Pe32Ray3D::init(
        x, y, z, txEnd, tyEnd, tzEnd,
        std::int32_t(width), std::int32_t(height), 32, &dist);
    constexpr unsigned kMaxSegmentSteps = 256u;
    for (unsigned stepIdx = 0; stepIdx < kMaxSegmentSteps; ++stepIdx) {
      next.movement.motion.previousUnits = cur.units;
      ray.step(x, y, z, dist);
      if (z < 0 || z >= std::int32_t(layers * 16u)) {
        result = 2u;
        break;
      }
      x = wrapSub(x, wSub);
      y = wrapSub(y, hSub);
      result = applySteppedUnits({std::uint32_t(x), std::uint32_t(y),
                                  std::uint32_t(z)});
      if (result != 3u)
        break;
      if (x == txEnd && y == tyEnd && z == tzEnd)
        break;
      if ((dist / 2) > (maxSubRange + 32)) {
        result = 4u;
        break;
      }
    }
  }
  cur.parameters[21] = std::uint32_t(std::max<std::int32_t>(0, dist));
  return result;
}

template <typename ApplyUnitsFn>
unsigned stepLinearPoolProjectile(r::EffectPlacementRecord &cur,
                                  r::EffectCreatureTransitionState &next,
                                  const Profile &profile, unsigned layers,
                                  unsigned iterations,
                                  ApplyUnitsFn &&applySteppedUnits) {
  // Exact Chaos.exe 0x00488ae6..0x00488b53 (G07):
  // - EffectTypes 0x03 (3), 0x17 (23), and 0x47 (71) are exempt from the range cutoff.
  // - EffectType 0x39 (57, Thrown Thor's Hammer) uses (OBJECT[10].Data1 + 1) << 5.
  const bool rangeExempt =
      (cur.type == 3u || cur.type == 23u || cur.type == 71u);
  std::uint32_t effectiveRangeLimit =
      cur.parameters[20] > 0u ? (cur.parameters[20] + 32u) : 0u;
  if (cur.type == 0x39u) {
    if (const auto *hammerSpec = profile.artifactCatalog.find(10u);
        hammerSpec && hammerSpec->data1 > 0) {
      effectiveRangeLimit =
          (static_cast<std::uint32_t>(hammerSpec->data1) + 1u) << 5u;
    }
  }
  unsigned result = 3u;
  for (unsigned stepIdx = 0; stepIdx < iterations; ++stepIdx) {
    if (next.movement.motion.changes > 8192)
      throw std::invalid_argument("Effect projection outside empty-cell movement scope");
    next.movement.motion.previousUnits = cur.units;
    std::array<std::uint32_t, 3> units{cur.parameters[0], cur.parameters[1],
                                       cur.parameters[2]};
    next.movement.motion.trajectory.step(units, next.movement.motion.changes);
    if (units[2] >= layers * 16u) {
      std::copy(units.begin(), units.end(), cur.parameters.begin());
      result = 2u;
      break;
    }
    const unsigned stepRes = applySteppedUnits(units);
    if (stepRes == 0u) {
      // Exact Chaos.exe 0x00488a58..0x00488a6e (G06):
      // EffectType 3 (Magic Sphere) latches returnCode=0 and finishes remaining
      // sub-steps; all other effect types return 0 immediately on hit.
      result = 0u;
      if (cur.type != 3u)
        break;
    } else if (stepRes != 3u) {
      result = stepRes;
      break;
    }
    if (!rangeExempt && effectiveRangeLimit > 0u &&
        (next.movement.motion.changes / 2u) > effectiveRangeLimit) {
      result = 4u;
      break;
    }
  }
  return result;
}

} // namespace

void initializeType3Projectile(
    const cs::Continuation &c, const std::array<std::uint32_t, 63> &input,
    r::EffectPlacementRecord &placement, r::EffectTransitionState &movement) {
  const auto dims = c.world.dimensions;
  const unsigned w = unsigned(dims.x), h = unsigned(dims.y),
                 l = unsigned(dims.z);
  if (!w || !h || !l || w > 128 || h > 128 || l > 32 ||
      c.native.cells.size() != std::size_t(w) * h * l)
    throw std::invalid_argument("Effect placement exceeds owned bounds");
  r::EffectPlacementRecord candidate{};
  candidate.parameters = input;
  for (unsigned at : {0u, 3u}) {
    candidate.parameters[at] = wrapEffectCoord(
        input[at], w * 32u,
        "Effect coordinate exceeds one-period wrapping scope");
    candidate.parameters[at + 1] = wrapEffectCoord(
        input[at + 1], h * 32u,
        "Effect coordinate exceeds one-period wrapping scope");
    if (signedEffectWord(input[at + 2]) < 0)
      throw std::invalid_argument("Negative effect height");
    candidate.parameters[at + 2] = std::min(input[at + 2], l * 16u - 1u);
  }
  const std::array<std::uint32_t, 3> from{
      candidate.parameters[0], candidate.parameters[1], candidate.parameters[2]};
  const std::array<std::uint32_t, 3> to{
      candidate.parameters[3], candidate.parameters[4], candidate.parameters[5]};
  candidate.units = from;
  candidate.position = {from[0] >> 5, from[1] >> 5, from[2] >> 4};
  candidate.initialPosition = candidate.position;
  candidate.sentinels.fill(0xffffffffu);
  candidate.cell =
      (candidate.position[2] * h + candidate.position[1]) * w +
      candidate.position[0];
  candidate.active = true;
  candidate.initialized = true;
  candidate.type = 3;
  candidate.next = r::NoEffect;
  // Preserve segment launch origin (+0x1de/+0x1e2/+0x1e6) for 0x0048ee40 ricochet reflection.
  candidate.parameters[22] = from[0];
  candidate.parameters[23] = from[1];
  candidate.parameters[24] = from[2];
  candidate.parameters[25] = 1u;

  r::EffectTrajectory trajectory{};
  std::uint32_t changes = 0;
  r::initializeEffectTrajectory(trajectory, from, to, {w, h}, 32, changes);
  placement = candidate;
  movement.motion.trajectory = trajectory;
  movement.motion.changes = changes;
  movement.motion.previousUnits = from;
  movement.terrain = c.native.cells[candidate.cell].kind;
  movement.previousPosition = candidate.position;
}

bool bounceType3Projectile(const cs::Continuation &c, const Profile &profile,
                           cs::NativeWizardEffect &effect,
                           bool releaseOnExpire,
                           const std::function<void(unsigned)> &onUnlinkCell) {
  // Exact Chaos.exe 0x0048ee40 -> 0x004f6ae0 ricochet reflection & bounce decrement.
  // G1 (0x0048ee4f): when releaseOnExpire (arg0) != 0, unlink effect from previous
  // cell effect list (0x00488330); when == 0, skip unlinking.
  if (releaseOnExpire) {
    if (onUnlinkCell)
      onUnlinkCell(effect.placement.cell);
    effect.placement.next = r::NoEffect;
  }
  const auto dims = c.world.dimensions;
  const unsigned w = unsigned(dims.x), h = unsigned(dims.y), l = unsigned(dims.z);
  const auto terrainCount = profile.native.terrain.size();
  if (!w || !h || !l || !terrainCount)
    return false;

  const auto prevArr = effect.movement.movement.motion.previousUnits;
  const auto hitArr = effect.placement.units;
  const game::Pe32IntVec3 prevOpenSub{
      std::int32_t(prevArr[0]), std::int32_t(prevArr[1]),
      std::clamp<std::int32_t>(std::int32_t(prevArr[2]), 0, std::int32_t(l * 16u - 1u))};
  const game::Pe32IntVec3 hitSub{
      std::int32_t(hitArr[0]), std::int32_t(hitArr[1]),
      std::clamp<std::int32_t>(std::int32_t(hitArr[2]), 0, std::int32_t(l * 16u - 1u))};
  const game::Pe32IntVec3 segOrigin =
      effect.placement.parameters[25] == 1u
          ? game::Pe32IntVec3{std::int32_t(effect.placement.parameters[22]),
                              std::int32_t(effect.placement.parameters[23]),
                              std::int32_t(effect.placement.parameters[24])}
          : prevOpenSub;
  const game::Pe32IntVec3 segTarget{
      std::int32_t(effect.placement.parameters[3]),
      std::int32_t(effect.placement.parameters[4]),
      std::int32_t(effect.placement.parameters[5])};

  const std::int32_t wSub = std::int32_t(w * 32u);
  const std::int32_t hSub = std::int32_t(h * 32u);
  auto isSubSolid = [&](std::int32_t subX, std::int32_t subY,
                        std::int32_t subZ) -> bool {
    // Exact Chaos.exe 0x004f6940 (Map::IsSubVoxelSolidForBounce):
    // 1) (cell.flags & 0x30) == 0x20 -> solid.
    // 2) Creature footprints in (tx, ty, tz) and (tx, ty, tz-1) for tz >= 1 via
    //    (cell.flags & 0x3) && cell.occupant != 0xffff && footprint.occupied(dx, dy, dz).
    // 3) cell.kind != 0 && !(cell.flags & 0x80) && terrainSubcellOccupied(...).
    const std::int32_t tz = subZ >> 4;
    if (tz < 0 || tz >= dims.z)
      return true;
    std::int32_t tx = (subX >> 5) % dims.x;
    if (tx < 0)
      tx += dims.x;
    std::int32_t ty = (subY >> 5) % dims.y;
    if (ty < 0)
      ty += dims.y;
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(h) + std::size_t(ty)) * std::size_t(w) +
        std::size_t(tx);
    const auto &cell = c.native.cells[idx];
    if ((cell.flags & 0x30u) == 0x20u)
      return true;
    const std::int32_t maxDown = (tz >= 1) ? 1 : 0;
    for (std::int32_t dzStep = 0; dzStep <= maxDown; ++dzStep) {
      const std::size_t cidx =
          (std::size_t(tz - dzStep) * std::size_t(h) + std::size_t(ty)) *
              std::size_t(w) +
          std::size_t(tx);
      const auto &ccell = c.native.cells[cidx];
      if ((ccell.flags & 0x03u) != 0u && ccell.occupant != 0xffffu) {
        const unsigned occSlot = unsigned(ccell.occupant - 1u);
        if (occSlot < c.world.creatures.size()) {
          const auto &occ = c.world.creatures[occSlot];
          if (occ.ai.active) {
            const std::int32_t dx =
                game::pe32TorusSignedDelta(subX, occ.finePosition.x, wSub);
            const std::int32_t dy =
                game::pe32TorusSignedDelta(subY, occ.finePosition.y, hSub);
            const std::int32_t dz = subZ - occ.finePosition.z;
            const auto fp =
                r::initializeCreatureFootprint(occ.height, occ.width == 2u);
            if (fp.occupied(dx, dy, dz))
              return true;
          }
        }
      }
    }
    if (cell.kind == 0u || (cell.flags & 0x80u) != 0u || cell.kind >= terrainCount)
      return false;
    return terrainSubcellOccupied(
        profile, cell.kind,
        {unsigned((subX >> 2) & 7), unsigned((subY >> 2) & 7),
         unsigned((subZ >> 2) & 3)});
  };

  const bool strictZeroNormal =
      false;
  const auto ricochet = game::pe32ComputeRicochetTrajectory(
      prevOpenSub, hitSub, segOrigin, segTarget, dims.x, dims.y, dims.z,
      isSubSolid, 1.0f, 0, strictZeroNormal);

  // Exact 0x0048ee5d..0x0048f104: always snap/re-initialize the reflected
  // trajectory BEFORE decrementing remaining (+0x50) so releaseOnExpire==false
  // retains the reflected ray even on bounce exhaustion; 0x4000 cell flag only
  // skips cell-list relink (0x0048eec1) rather than aborting reflection, and
  // creator slot (+0x44 / nextParams[6]) is preserved.
  // Also preserve +0x1de/+0x1e2/+0x1e6 (parameters[22..25]) which 0x0048ee40
  // never overwrites on bounce (only written at spawn 0x0048a9b9).
  bool reflectedUpdated = false;
  if (ricochet.reflected &&
      (strictZeroNormal || ricochet.nextTargetSub != ricochet.nextStartSub)) {
    const unsigned startTx = unsigned(ricochet.nextStartSub.x) >> 5;
    const unsigned startTy = unsigned(ricochet.nextStartSub.y) >> 5;
    const unsigned startTz = unsigned(ricochet.nextStartSub.z) >> 4;
    if (startTx < w && startTy < h && startTz < l) {
      const std::uint32_t savedOriginX = effect.placement.parameters[22];
      const std::uint32_t savedOriginY = effect.placement.parameters[23];
      const std::uint32_t savedOriginZ = effect.placement.parameters[24];
      const std::uint32_t savedOriginFlag = effect.placement.parameters[25];
      auto nextParams = effect.placement.parameters;
      nextParams[0] = unsigned(ricochet.nextStartSub.x);
      nextParams[1] = unsigned(ricochet.nextStartSub.y);
      nextParams[2] = unsigned(ricochet.nextStartSub.z);
      nextParams[3] = unsigned(ricochet.nextTargetSub.x);
      nextParams[4] = unsigned(ricochet.nextTargetSub.y);
      nextParams[5] = unsigned(ricochet.nextTargetSub.z);
      // Preserve nextParams[6] (creator slot) per 0x0048ee40; only clear hit target.
      nextParams[7] = UINT32_MAX;
      const unsigned savedNext = effect.placement.next;
      initializeType3Projectile(c, nextParams, effect.placement,
                                effect.movement.movement);
      if (savedOriginFlag == 1u) {
        effect.placement.parameters[22] = savedOriginX;
        effect.placement.parameters[23] = savedOriginY;
        effect.placement.parameters[24] = savedOriginZ;
        effect.placement.parameters[25] = savedOriginFlag;
      }
      if (!releaseOnExpire)
        effect.placement.next = savedNext;
      effect.movement.candidate = r::NoCreature;
      reflectedUpdated = true;
    }
  }

  // Exact 0x0048f0f1..0x0048f104 & 0x00488402: Effect+0x50 (parameters[9]) is BOTH the
  // remaining bounce counter AND the linear substep iteration count (`iterations`),
  // so Magic Sphere (ET 3) slows by 1 sub-step on every ricochet (20 -> 19 -> ... -> 0).
  // Effect+0x1d2 (effect.projectile.remaining) is decremented once per tick in
  // updateProjectile (0x00497405), NOT in Effect::Bounce (0x0048f0f1).
  if (effect.placement.type == 3u) {
    if (effect.placement.parameters[9] > 0u)
      --effect.placement.parameters[9];
    return reflectedUpdated && effect.placement.parameters[9] > 0u;
  }
  --effect.projectile.remaining;
  return reflectedUpdated && signedEffectBits(effect.projectile.remaining) > 0;
}

bool initializeCreatureProjectile(
    const cs::Continuation &c, const Profile &profile, unsigned spell,
    unsigned rangeTiles, const std::array<std::uint32_t, 63> &input,
    r::EffectPlacementRecord &placement, r::EffectTransitionState &movement) {
  initializeType3Projectile(c, input, placement, movement);
  const std::uint32_t effectType = game::pe32CreatureProjectileEffectType(spell);
  placement.type = effectType;
  const bool allowZeroPixelRange =
      c.native.wizards && c.native.wizards->economy.originalRules &&
      spell == 98u && rangeTiles == 0u;
  const unsigned maxSubRange =
      allowZeroPixelRange ? 0u : (std::max(1u, rangeTiles) * 32u);
  placement.parameters[20] = maxSubRange;
  placement.parameters[21] = 0u;
  placement.parameters[11] = 2u; // default level pitch frame

  if (effectType == 4u || effectType == 5u) {
    const auto dims = c.world.dimensions;
    const std::int32_t speed =
        std::clamp<std::int32_t>(std::int32_t(placement.parameters[9]), 4, 64);
    const game::Pe32IntVec3 origin{
        std::int32_t(placement.parameters[0]),
        std::int32_t(placement.parameters[1]),
        std::int32_t(placement.parameters[2])};
    const game::Pe32IntVec3 aim{
        std::int32_t(placement.parameters[3]),
        std::int32_t(placement.parameters[4]),
        std::int32_t(placement.parameters[5])};
    const auto voxelProbe =
        makeProjectileVoxelProbe(c, profile, input[6], input[7]);
    game::Pe32MovingCasterLeadInput lead{};
    const game::Pe32MovingCasterLeadInput *leadPtr = nullptr;
    const unsigned targetSlot = input[7];
    if (targetSlot < c.world.creatures.size() &&
        targetSlot < c.execution.size() &&
        targetSlot < c.actions.segments.size()) {
      const auto &tgt = c.world.creatures[targetSlot];
      const auto &seg = c.actions.segments[targetSlot];
      if (tgt.ai.active && tgt.ai.action == 2u && seg.cursor < seg.count) {
        const auto &wp = seg.route.at(seg.cursor).position;
        lead.casterAction = std::int32_t(tgt.ai.action);
        lead.motionSpeed = std::int32_t(c.execution[targetSlot].moveVariant);
        lead.casterTile = {tgt.ai.position.x, tgt.ai.position.y, tgt.ai.position.z};
        lead.nextWaypoint = {wp.x, wp.y, wp.z};
        lead.mapWidthTiles = dims.x;
        lead.mapHeightTiles = dims.y;
        leadPtr = &lead;
      }
    }
    // Exact Chaos.exe 0x004e26a8..0x004e26e9: 0x004e1db0 only exempts the source
    // creature and whichever creature's live aim cell matches `aim`, never blindly
    // exempting `targetSlot` if the target moved into the path of a delayed shot.
    const unsigned probeExcludeTarget =
        (c.native.wizards && c.native.wizards->economy.originalRules)
            ? UINT32_MAX
            : targetSlot;
    const auto creatureProbe =
        makeBallisticCreatureProbe(c, input[6], probeExcludeTarget, aim);
    const auto sol = game::pe32SolveBallisticThrowVelocity(
        origin, aim, speed, dims.x, dims.y, dims.z, voxelProbe, true,
        game::kPe32BallisticGravity, leadPtr, creatureProbe);
    placement.parameters[13] = placement.parameters[0];
    placement.parameters[14] = placement.parameters[1];
    placement.parameters[15] = placement.parameters[2];
    placement.parameters[16] = floatToBits(sol.vx);
    placement.parameters[17] = floatToBits(sol.vy);
    placement.parameters[18] = floatToBits(sol.vz);
    placement.parameters[19] = 0u; // flightTick (incremented to 1 on first tick)
    const auto initStep = game::pe32EvalBallisticArcStep(
        origin, sol.vx, sol.vy, sol.vz, 0, dims.z);
    placement.parameters[11] = std::uint32_t(initStep.pitchFrame);
    return sol.clear;
  }
  return true;
}

SparseType3ProjectilePool::SparseType3ProjectilePool(const cs::Continuation &c,
                                                     unsigned capacity)
    : width_(unsigned(c.world.dimensions.x)),
      height_(unsigned(c.world.dimensions.y)),
      layers_(unsigned(c.world.dimensions.z)) {
  if (!width_ || !height_ || !layers_ || width_ > 128 || height_ > 128 ||
      layers_ > 32 || capacity > 65535 ||
      c.native.cells.size() != std::size_t(width_) * height_ * layers_)
    throw std::invalid_argument("Effect placement exceeds owned bounds");
  records_.resize(capacity);
  creatures_.reserve(c.world.creatures.size());
  for (const auto &a : c.world.creatures) {
    r::EffectCollisionCreature out;
    out.id = a.ai.slot;
    // Exact Chaos.exe 0x004930d0: projectile creature-collision skips only Mana Sprite
    // (type 27) and inactive/released slots; dying creatures still playing action 19
    // retain map-cell occupancy and can intercept projectiles (calling 0x00515d4f).
    out.status = a.ai.active ? a.ai.type : 27;
    out.units = {unsigned(a.finePosition.x), unsigned(a.finePosition.y),
                 unsigned(a.finePosition.z)};
    out.footprint = r::initializeCreatureFootprint(a.height, a.width == 2);
    creatures_.push_back(out);
  }
}

void SparseType3ProjectilePool::addSlot(
    unsigned slot, const r::EffectPlacementRecord &saved,
    const cs::Continuation &c) {
  if (slot >= records_.size() || records_[slot].active)
    throw std::invalid_argument("Effect slot unavailable");
  const unsigned x = wrapEffectCoord(
      saved.units[0], width_ * 32u,
      "Effect coordinate exceeds one-period wrapping scope");
  const unsigned y = wrapEffectCoord(
      saved.units[1], height_ * 32u,
      "Effect coordinate exceeds one-period wrapping scope");
  if (signedEffectWord(saved.units[2]) < 0)
    throw std::invalid_argument("Negative effect height");
  const unsigned z = std::min(saved.units[2], layers_ * 16u - 1u);
  const unsigned cell =
      ((z >> 4) * height_ + (y >> 5)) * width_ + (x >> 5);
  records_[slot] = saved;
  records_[slot].next = r::NoEffect;
  if (!(c.native.cells[cell].flags & 0x4000u)) {
    auto it = std::find_if(cellHeads_.begin(), cellHeads_.end(),
                           [cell](const CellHead &h) { return h.cell == cell; });
    if (it == cellHeads_.end()) {
      cellHeads_.push_back({cell, std::uint16_t(slot)});
    } else {
      unsigned at = it->head, steps = 0;
      while (true) {
        if (at >= records_.size() || at == slot || ++steps > records_.size())
          throw std::invalid_argument("Invalid effect cell chain");
        if (records_[at].next == r::NoEffect) {
          records_[at].next = std::uint16_t(slot);
          break;
        }
        at = records_[at].next;
      }
    }
  }
}

unsigned SparseType3ProjectilePool::step(
    unsigned slot, r::EffectCreatureTransitionState &state,
    const cs::Continuation &c, const Profile &profile) {
  // Dynamic terrain mutations (doors, script traps, Fire burn-out, BlastWave collapse)
  // can update c.native.cells[rec.cell].kind while a projectile is in flight.
  // Chaos.exe reads live MapCell::kind directly; refresh the cached terrain id
  // before precondition validation so valid terrain mutations never throw.
  if (slot < records_.size() && records_[slot].active &&
      records_[slot].cell < c.native.cells.size()) {
    state.movement.terrain = c.native.cells[records_[slot].cell].kind;
  }
  const auto terrainCount = validateSparsePoolStepPreconditions(
      slot, state, c, profile, width_, height_, layers_, records_, cellHeads_,
      creatures_.size());

  const auto &rec = records_[slot];
  const auto creator = rec.parameters[6];
  const auto iterations = rec.parameters[9];
  const auto kind = rec.parameters[8];
  const bool isBallistic = (rec.type == 4u || rec.type == 5u);

  auto candidateRecords = records_;
  auto candidateHeads = cellHeads_;
  auto next = state;
  auto &cur = candidateRecords[slot];

  std::array<unsigned, 27> candidates;
  candidates.fill(r::NoCreature);
  // Exact Chaos.exe 0x0048843d / 0x00488501 (G01):
  // SPELL_68 (0x44) skips the 27-neighbor creature scan entirely;
  // SPELL_34 (0x22) admits self-collision with creator.
  const bool skipCreatureCollision = (kind == 68u);
  const bool allowCreatorSelfHit = (kind == 34u);
  if (!skipCreatureCollision) {
    gatherPoolCollisionCandidates(c, cur.position, width_, height_, layers_,
                                  creatures_.size(), creator,
                                  skipCreatureCollision, allowCreatorSelfHit,
                                  candidates);
  }

  auto applySteppedUnits = [&](std::array<std::uint32_t, 3> units) -> unsigned {
    const auto previousCell = cur.position;
    if (units[2] >= layers_ * 16u)
      return 2u;
    units[0] = wrapEffectCoord(
        units[0], width_ * 32u,
        "Effect transition exceeds one-period wrapping scope");
    units[1] = wrapEffectCoord(
        units[1], height_ * 32u,
        "Effect transition exceeds one-period wrapping scope");
    const std::array<unsigned, 3> position{units[0] >> 5, units[1] >> 5,
                                           units[2] >> 4};
    cur.units = units;
    std::copy(units.begin(), units.end(), cur.parameters.begin());
    for (unsigned k = 0; k < 3; ++k)
      cur.sentinels[6 + k] = position[k];
    if (position != cur.position) {
      const auto destination =
          (position[2] * height_ + position[1]) * width_ + position[0];
      if (c.native.cells[destination].kind >= terrainCount)
        throw std::invalid_argument(
            "Effect transition terrain outside owned catalog");
      const bool blocked = (c.native.cells[destination].flags & 0x4000u) != 0;
      relocateSlotInSparseCellChains(slot, cur.cell, destination, blocked,
                                     candidateRecords, candidateHeads);
      next.movement.previousPosition = cur.position;
      cur.position = position;
      cur.cell = destination;
      next.movement.terrain = c.native.cells[destination].kind;
      if (!nearEffectCell(cur.position, cur.initialPosition, width_, height_))
        cur.initialPosition = next.movement.previousPosition;
      if (blocked) {
        cur.parameters[7] = 0xffffffffu;
        return 1u;
      }
    }
    const std::array<unsigned, 3> local{(units[0] >> 2) & 7,
                                        (units[1] >> 2) & 7,
                                        (units[2] >> 2) & 3};
    if (!std::equal(local.begin(), local.end(), cur.sentinels.begin())) {
      if (terrainSubcellOccupied(profile, next.movement.terrain, local)) {
        cur.parameters[7] = 0xffffffffu;
        return 1u;
      }
      std::copy(local.begin(), local.end(), cur.sentinels.begin());
    }
    if (previousCell != cur.position && !skipCreatureCollision) {
      gatherPoolCollisionCandidates(c, cur.position, width_, height_, layers_,
                                    creatures_.size(), creator,
                                    skipCreatureCollision, allowCreatorSelfHit,
                                    candidates);
    }
    if (!skipCreatureCollision) {
      const bool strictRawSubDelta =
          c.native.wizards && c.native.wizards->economy.originalRules;
      if (const auto hitId = checkPoolCreatureHit(
              creatures_, cur.units, candidates, width_, height_,
              next.candidate, strictRawSubDelta)) {
        cur.parameters[7] = *hitId;
        return 0u;
      }
    }
    return 3u;
  };

  const unsigned result =
      isBallistic
          ? stepBallisticPoolProjectile(cur, next, width_, height_, layers_,
                                        applySteppedUnits)
          : stepLinearPoolProjectile(cur, next, profile, layers_, iterations,
                                     applySteppedUnits);
  records_ = std::move(candidateRecords);
  cellHeads_ = std::move(candidateHeads);
  state = std::move(next);
  return result;
}

} // namespace mnm::encounter
