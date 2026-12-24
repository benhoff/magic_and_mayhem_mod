#include "wizards_internal.hpp"
#include "../../game/simulation/pe32_doors_traps_ai.hpp"
#include "../../game/simulation/pe32_los_projectile.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../../reconstruction/rendering/effect_trajectory_initializer.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace mnm::encounter {
namespace {

namespace m = cs::model;
namespace r = reconstruction;
namespace cast = reconstruction::casting;
using detail::living;

constexpr int kCollisionNeighbors[27][3] = {
    {0, 0, 0},   {0, -1, 0},  {1, -1, 0},  {1, 0, 0},   {1, 1, 0},   {0, 1, 0},
    {-1, 1, 0},  {-1, 0, 0},  {-1, -1, 0}, {0, 0, 1},   {0, -1, 1},  {1, -1, 1},
    {1, 0, 1},   {1, 1, 1},   {0, 1, 1},   {-1, 1, 1},  {-1, 0, 1},  {-1, -1, 1},
    {0, 0, -1},  {0, -1, -1}, {1, -1, -1}, {1, 0, -1},  {1, 1, -1},  {0, 1, -1},
    {-1, 1, -1}, {-1, 0, -1}, {-1, -1, -1}};

std::int64_t signedEffectWord(std::uint32_t n) {
  return n <= 0x7fffffffu ? std::int64_t(n) : std::int64_t(n) - 0x100000000ll;
}

std::int32_t signedEffectBits(std::uint32_t n) {
  return n < 0x80000000u ? std::int32_t(n)
                         : std::int32_t(std::int64_t(n) - 0x100000000ll);
}

unsigned wrapEffectCoord(std::uint32_t n, unsigned period, const char *why) {
  auto value = signedEffectWord(n);
  if (value < -std::int64_t(period) || value >= 2 * std::int64_t(period))
    throw std::invalid_argument(why);
  if (value < 0)
    value += period;
  if (value >= period)
    value -= period;
  return unsigned(value);
}

bool nearEffectCell(std::array<unsigned, 3> a, std::array<unsigned, 3> b,
                    unsigned w, unsigned h) {
  auto delta = [](unsigned x, unsigned y) { return x > y ? x - y : y - x; };
  const auto dx = delta(a[0], b[0]), dy = delta(a[1], b[1]);
  return std::min(dx, w - dx) <= 1 && std::min(dy, h - dy) <= 1 &&
         delta(a[2], b[2]) <= 1;
}

bool terrainSubcellOccupied(const Profile &profile, unsigned terrain,
                            std::array<unsigned, 3> local) {
  const auto byte = std::to_integer<std::uint8_t>(
      profile.native.terrain[terrain].unknown_00[local[1] + local[2] * 8]);
  return (byte & (0x80u >> local[0])) != 0;
}

std::uint32_t floatToBits(float v) noexcept {
  std::uint32_t bits = 0u;
  std::memcpy(&bits, &v, sizeof(bits));
  return bits;
}

float bitsToFloat(std::uint32_t bits) noexcept {
  float v = 0.0f;
  std::memcpy(&v, &bits, sizeof(v));
  return v;
}

game::Pe32VoxelSolidProbe makeProjectileVoxelProbe(
    const cs::Continuation &c, const Profile &profile,
    unsigned excludeSource = UINT32_MAX, unsigned excludeTarget = UINT32_MAX) {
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

  auto isSubSolid = [&](std::int32_t subX, std::int32_t subY,
                        std::int32_t subZ) -> bool {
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
    if ((cell.flags & 0x30u) == 0x20u || (cell.flags & 0x4000u) != 0u)
      return true;
    if (cell.kind == 0u || (cell.flags & 0x80u) != 0u || cell.kind >= terrainCount)
      return false;
    return terrainSubcellOccupied(
        profile, cell.kind,
        {unsigned((subX >> 2) & 7), unsigned((subY >> 2) & 7),
         unsigned((subZ >> 2) & 3)});
  };

  const auto ricochet = game::pe32ComputeRicochetTrajectory(
      prevOpenSub, hitSub, segOrigin, segTarget, dims.x, dims.y, dims.z,
      isSubSolid, 1.0f, 0);

  // Exact 0x0048ee5d..0x0048f104: always snap/re-initialize the reflected
  // trajectory BEFORE decrementing remaining (+0x50) so releaseOnExpire==false
  // retains the reflected ray even on bounce exhaustion; 0x4000 cell flag only
  // skips cell-list relink (0x0048eec1) rather than aborting reflection, and
  // creator slot (+0x44 / nextParams[6]) is preserved.
  bool reflectedUpdated = false;
  if (ricochet.reflected && ricochet.nextTargetSub != ricochet.nextStartSub) {
    const unsigned startTx = unsigned(ricochet.nextStartSub.x) >> 5;
    const unsigned startTy = unsigned(ricochet.nextStartSub.y) >> 5;
    const unsigned startTz = unsigned(ricochet.nextStartSub.z) >> 4;
    if (startTx < w && startTy < h && startTz < l) {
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
      if (!releaseOnExpire)
        effect.placement.next = savedNext;
      effect.movement.candidate = r::NoCreature;
      reflectedUpdated = true;
    }
  }

  // Exact 0x0048f0f1..0x0048f104: decrement remaining counter (+0x50) after
  // reflection; caller destroys effect iff return is false && releaseOnExpire.
  --effect.projectile.remaining;
  return reflectedUpdated && signedEffectBits(effect.projectile.remaining) > 0;
}

void initializeCreatureProjectile(
    const cs::Continuation &c, const Profile &profile, unsigned spell,
    unsigned rangeTiles, const std::array<std::uint32_t, 63> &input,
    r::EffectPlacementRecord &placement, r::EffectTransitionState &movement) {
  initializeType3Projectile(c, input, placement, movement);
  const std::uint32_t effectType = game::pe32CreatureProjectileEffectType(spell);
  placement.type = effectType;
  const unsigned maxSubRange = std::max(1u, rangeTiles) * 32u;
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
    const unsigned sourceSlot = input[6];
    const auto creatureProbe = [&](std::int32_t cx, std::int32_t cy,
                                   std::int32_t zCell, std::int32_t cellGx,
                                   std::int32_t cellGy, bool isFine,
                                   const std::function<void(std::int32_t, std::int32_t)>
                                       &blockSpan) {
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
      if (ordinal == sourceSlot || ordinal == targetSlot ||
          ordinal >= c.world.creatures.size())
        return;
      const auto &actor = c.world.creatures[ordinal];
      if (!living(actor) || actor.ai.type == 27u)
        return;
      const std::int32_t wSub = dims.x * 32;
      const std::int32_t hSub = dims.y * 32;
      auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
        if (span <= 0)
          return v;
        std::int32_t m = v % span;
        return m < 0 ? m + span : m;
      };
      const std::int32_t cAimX = wrapSub(actor.finePosition.x + actor.aimXY, wSub);
      const std::int32_t cAimY = wrapSub(actor.finePosition.y + actor.aimXY, hSub);
      const std::int32_t cAimZ = actor.finePosition.z + actor.aimZ;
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
          r::initializeCreatureFootprint(actor.height, actor.width == 2);
      for (std::int32_t zi = zLo; zi < zHi; zi += 4) {
        const std::int32_t dz = zi - actor.finePosition.z;
        if (dz >= 0 && dz < int(actor.height) * 16 &&
            footprint.occupied(dx, dy, dz)) {
          blockSpan(zi, 4);
        }
      }
    };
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
  }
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

namespace {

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
    unsigned &lastCandidate) {
  const auto spanFx = int(width * 32u);
  const auto spanFy = int(height * 32u);
  for (auto ordinal : candidates) {
    lastCandidate = ordinal;
    if (ordinal == r::NoCreature)
      continue;
    const auto &actor = creatures[ordinal];
    if (actor.status == 27)
      continue;
    const auto dx = spanFx > 128
                        ? game::pe32TorusSignedDelta(int(units[0]), int(actor.units[0]), spanFx)
                        : signedEffectBits(units[0] - actor.units[0]);
    const auto dy = spanFy > 128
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
  std::int32_t dist = std::int32_t(cur.parameters[21]);
  const std::int32_t maxSubRange = std::int32_t(cur.parameters[20]);
  if (x != txEnd || y != tyEnd || z != tzEnd) {
    std::int32_t dummy = 0;
    auto ray = game::Pe32Ray3D::init(
        x, y, z, txEnd, tyEnd, tzEnd,
        std::int32_t(width), std::int32_t(height), 32, &dummy);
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
      if (maxSubRange > 0 && (dist / 2) > (maxSubRange + 32)) {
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

unsigned SparseType3ProjectilePool::step(
    unsigned slot, r::EffectCreatureTransitionState &state,
    const cs::Continuation &c, const Profile &profile) {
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
      if (const auto hitId = checkPoolCreatureHit(
              creatures_, cur.units, candidates, width_, height_,
              next.candidate)) {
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

namespace {

unsigned wrapProjectileSubCoord(std::int32_t v, std::int32_t span) {
  std::int32_t rem = v % span;
  return unsigned(rem < 0 ? rem + span : rem);
}

unsigned resolveCreatureProjectileRangeTiles(const cs::Continuation &c,
                                             const m::AutonomousCreature &shooter,
                                             unsigned spell) {
  // Exact Chaos.exe 0x0051678c..0x00516794 -> 0x00515620 -> 0x004e1db0:
  // Creature ranged LOS uses CreatureDef.FireRange (shooter.rangedDistance, e.g. Brownie = 8)
  // rather than capping to SpellDef[94].Range (6).
  unsigned rangeTiles = unsigned(game::pe32DefaultCreatureProjectileRangeTiles(spell));
  if (c.native.wizards && spell < c.native.wizards->spells.size() &&
      c.native.wizards->spells[spell].range > 0) {
    rangeTiles = unsigned(c.native.wizards->spells[spell].range);
  }
  if (shooter.rangedDistance > 0) {
    rangeTiles = std::max(rangeTiles, unsigned(shooter.rangedDistance));
  }
  return rangeTiles;
}

game::Pe32VoxelSolidProbe makeCoarseProjectileVoxelProbe(
    const cs::Continuation &c, const Profile &profile, unsigned w, unsigned h,
    unsigned l, std::size_t terrainCount) {
  return [&c, &profile, w, h, l, terrainCount](
             std::int32_t tx, std::int32_t ty, std::int32_t tz,
             std::int32_t, std::int32_t, std::int32_t vz) -> bool {
    if (tz < 0 || tz >= std::int32_t(l) || tx < 0 ||
        tx >= std::int32_t(w) || ty < 0 || ty >= std::int32_t(h))
      return false;
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(h) + std::size_t(ty)) *
            std::size_t(w) +
        std::size_t(tx);
    if (idx >= c.native.cells.size())
      return false;
    const auto &cell = c.native.cells[idx];
    if ((cell.flags & 0x4000u) != 0u)
      return true;
    if (cell.kind == 0u || (cell.flags & 0x8000u) != 0u ||
        cell.kind >= terrainCount)
      return false;
    return (vz * 4) < int(profile.native.terrain[cell.kind].classification_94);
  };
}

game::Pe32BallisticCreatureProbe makeBallisticCreatureProbe(
    const cs::Continuation &c, unsigned source, unsigned w, unsigned h,
    unsigned l, game::Pe32IntVec3 aim) {
  return [&c, source, w, h, l, aim](
             std::int32_t cx, std::int32_t cy, std::int32_t zCell,
             std::int32_t cellGx, std::int32_t cellGy, bool isFine,
             const std::function<void(std::int32_t, std::int32_t)> &blockSpan) {
    if (zCell < 0 || zCell >= int(l) || cx < 0 || cx >= int(w) || cy < 0 ||
        cy >= int(h))
      return;
    const std::size_t idx =
        (std::size_t(zCell) * std::size_t(h) + std::size_t(cy)) *
            std::size_t(w) +
        std::size_t(cx);
    if (idx >= c.native.cells.size())
      return;
    const auto &cell = c.native.cells[idx];
    if ((cell.flags & 0x3u) == 0u || cell.occupant == 0xffffu)
      return;
    const unsigned ordinal = unsigned(cell.occupant - 1u);
    if (ordinal == source || ordinal >= c.world.creatures.size())
      return;
    const auto &actor = c.world.creatures[ordinal];
    if (!living(actor) || actor.ai.type == 27u)
      return;
    const std::int32_t wSub = std::int32_t(w * 32u);
    const std::int32_t hSub = std::int32_t(h * 32u);
    const std::int32_t cAimX =
        int(wrapProjectileSubCoord(actor.finePosition.x + actor.aimXY, wSub));
    const std::int32_t cAimY =
        int(wrapProjectileSubCoord(actor.finePosition.y + actor.aimXY, hSub));
    const std::int32_t cAimZ = actor.finePosition.z + actor.aimZ;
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
    zHi = std::min<std::int32_t>(zHi, int(l * 16u));
    if (zLo >= zHi)
      return;
    const auto footprint =
        r::initializeCreatureFootprint(actor.height, actor.width == 2);
    for (std::int32_t zi = zLo; zi < zHi; zi += 4) {
      const std::int32_t dz = zi - actor.finePosition.z;
      if (dz >= 0 && dz < int(actor.height) * 16 &&
          footprint.occupied(dx, dy, dz)) {
        blockSpan(zi, 4);
      }
    }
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
                : makeCoarseProjectileVoxelProbe(c, profile, w, h, l, terrainCount);
  const auto creatureProbe = makeBallisticCreatureProbe(c, source, w, h, l, aim);
  // Exact Chaos.exe Creature::HasClearShot (0x005158bf..0x005158cb):
  // For ballistic creature spells (93..96), 0x004e1db0 already checks both
  // terrain voxels and blocking creatures; return sol.clear directly.
  const auto sol = game::pe32SolveBallisticThrowVelocity(
      origin, aim, std::int32_t(speed), dims.x, dims.y, dims.z, voxelProbe,
      fineCheck, game::kPe32BallisticGravity, nullptr, creatureProbe);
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
                               std::optional<unsigned> targetSlot) {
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
      source < c.actions.motion.size() ? (c.actions.motion[source].direction & 7u) : 0u;
  const m::Cell offset = profile.native.types.at(a.ai.type).muzzleOffsets.at(dir);
  const game::Pe32IntVec3 startSub{
      wrapSub(a.finePosition.x + a.aimXY + offset.x, wSub),
      wrapSub(a.finePosition.y + a.aimXY + offset.y, hSub),
      a.finePosition.z + a.aimZ + offset.z};
  // Exact Chaos.exe 0x0057b9eb..0x0057ba26: when a target creature is specified,
  // CastSpell overwrites dst with target.finePosition + target.aim (not the raw
  // ground cell in the command packet).
  game::Pe32IntVec3 targetSub{
      wrapSub(aimCell.x * 32 + 16, wSub),
      wrapSub(aimCell.y * 32 + 16, hSub),
      aimCell.z * 16 + 8};
  bool selfCell = (aimCell.x == a.ai.position.x && aimCell.y == a.ai.position.y &&
                   std::abs(aimCell.z - a.ai.position.z) <= 1);
  if (targetSlot.has_value() && *targetSlot < c.world.creatures.size()) {
    const auto &t = c.world.creatures.at(*targetSlot);
    if (living(t)) {
      targetSub = {
          wrapSub(t.finePosition.x + t.aimXY, wSub),
          wrapSub(t.finePosition.y + t.aimXY, hSub),
          t.finePosition.z + t.aimZ};
      selfCell = (*targetSlot == source);
    }
  }
  if (selfCell)
    return true;
  const int speed =
      (c.native.wizards && spell < c.native.wizards->spells.size() &&
       c.native.wizards->spells[spell].speed > 0)
          ? c.native.wizards->spells[spell].speed
          : 16;
  const auto voxelProbe = makeProjectileVoxelProbe(c, profile);
  const auto creatureProbe = [&](std::int32_t cx, std::int32_t cy,
                                 std::int32_t zCell, std::int32_t cellGx,
                                 std::int32_t cellGy, bool isFine,
                                 const std::function<void(std::int32_t, std::int32_t)>
                                     &blockSpan) {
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
    if (ordinal == source || ordinal >= c.world.creatures.size())
      return;
    if (targetSlot.has_value() && ordinal == *targetSlot)
      return;
    const auto &actor = c.world.creatures[ordinal];
    if (!living(actor) || actor.ai.type == 27u)
      return;
    const std::int32_t cAimX = wrapSub(actor.finePosition.x + actor.aimXY, wSub);
    const std::int32_t cAimY = wrapSub(actor.finePosition.y + actor.aimXY, hSub);
    const std::int32_t cAimZ = actor.finePosition.z + actor.aimZ;
    // Exact Chaos.exe 0x004e26a8..0x004e26e9: skip the creature only when its
    // live aim cell (fine + aim) matches targetSub's cell in X, Y, AND Z.
    // Ground-targeted throw arcs (targetSlot == nullopt, targetSub.z = z*16+8)
    // do NOT skip creatures standing on the target ground tile when cAimZ lies
    // in a higher Z cell (e.g. Mandrake/Troll at (8,67,4) blocking Fire/MagicMist).
    if (((cAimX ^ targetSub.x) & ~31) == 0 &&
        ((cAimY ^ targetSub.y) & ~31) == 0 &&
        ((cAimZ ^ targetSub.z) & ~15) == 0)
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
        r::initializeCreatureFootprint(actor.height, actor.width == 2);
    for (std::int32_t zi = zLo; zi < zHi; zi += 4) {
      const std::int32_t dz = zi - actor.finePosition.z;
      if (dz >= 0 && dz < int(actor.height) * 16 &&
          footprint.occupied(dx, dy, dz)) {
        blockSpan(zi, 4);
      }
    }
  };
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
