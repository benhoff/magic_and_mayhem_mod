#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_kinematics_pushback.hpp"
#include "../../game/simulation/pe32_spell_mechanics.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_regional_graph.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::spell_detail {

bool stepTotemWarmup(cs::Continuation &c, const Profile &profile, cs::NativeWizardState &s,
                     const Pe32SpellDescriptor &desc, cs::NativeWizardEffect &e);

namespace {

void linkGooeyActionObject(cs::Continuation &c, const Profile &profile, m::Cell pos) {
  const auto d = c.world.dimensions;
  if (pos.x < 0 || pos.x >= d.x || pos.y < 0 || pos.y >= d.y ||
      pos.z < 0 || pos.z >= d.z)
    return;
  const std::size_t idx =
      (std::size_t(pos.z) * std::size_t(d.y) + std::size_t(pos.y)) *
          std::size_t(d.x) +
      std::size_t(pos.x);
  if (idx >= c.actions.objects.heads.size())
    return;
  // Exact 0x004882b0 Effect::LinkToMapCell: skip cells with flags & 0x4000, clear links bit 0x80.
  if (idx < c.native.cells.size() &&
      (c.native.cells[idx].flags & game::kPe32MapCellBlockEffectLinkFlag) != 0u) {
    return;
  }
  // Reuse existing kind-26 node on this cell if already linked.
  for (std::uint16_t cur = c.actions.objects.heads[idx];
       cur != 0xffff && cur < c.actions.objects.objects.size();
       cur = c.actions.objects.objects[cur].next) {
    if (c.actions.objects.objects[cur].kind == 26u)
      return;
  }
  // Reuse any unlinked slot (kind == 0 && next == 0xffff) before growing the pool
  // so repeated Gooey Blob placements never exhaust the CMD1 action-object pool cap.
  std::uint16_t newIdx = 0xffffu;
  for (std::uint16_t si = 0u; si < c.actions.objects.objects.size(); ++si) {
    if (c.actions.objects.objects[si].kind == 0u &&
        c.actions.objects.objects[si].next == 0xffffu) {
      newIdx = si;
      c.actions.objects.objects[si] = {26u, c.actions.objects.heads[idx]};
      break;
    }
  }
  if (newIdx == 0xffffu) {
    if (c.actions.objects.objects.size() >= 1024u)
      return;
    newIdx = std::uint16_t(c.actions.objects.objects.size());
    c.actions.objects.objects.push_back({26u, c.actions.objects.heads[idx]});
  }
  c.actions.objects.heads[idx] = newIdx;
  if (idx < c.native.cells.size()) {
    c.native.cells[idx].flags |= 0x20u;
    c.native.cells[idx].links &= static_cast<std::uint16_t>(~game::kPe32MapCellClearOnLinkBit);
    ++c.native.cellEpoch;
    cs::NativeCreatureGeometry geom(c, profile.native);
    geom.syncEditedCell(idx);
  }
}

} // namespace

void unlinkGooeyActionObject(cs::Continuation &c, const Profile &profile, m::Cell pos,
                             bool clearFlag20) {
  const auto d = c.world.dimensions;
  if (pos.x < 0 || pos.x >= d.x || pos.y < 0 || pos.y >= d.y ||
      pos.z < 0 || pos.z >= d.z)
    return;
  const std::size_t idx =
      (std::size_t(pos.z) * std::size_t(d.y) + std::size_t(pos.y)) *
          std::size_t(d.x) +
      std::size_t(pos.x);
  if (idx >= c.actions.objects.heads.size())
    return;
  std::uint16_t prev = 0xffff;
  std::uint16_t cur = c.actions.objects.heads[idx];
  unsigned guard = 0u;
  while (cur != 0xffff && cur < c.actions.objects.objects.size() &&
         guard++ < 128u) {
    auto &node = c.actions.objects.objects[cur];
    if (node.kind == 26u) {
      if (prev == 0xffff)
        c.actions.objects.heads[idx] = node.next;
      else
        c.actions.objects.objects[prev].next = node.next;
      node.next = 0xffff;
      node.kind = 0u;
      bool anotherKind26 = false;
      unsigned g2 = 0u;
      for (std::uint16_t k = c.actions.objects.heads[idx];
           k != 0xffff && k < c.actions.objects.objects.size() && g2++ < 128u;
           k = c.actions.objects.objects[k].next) {
        if (c.actions.objects.objects[k].kind == 26u) {
          anotherKind26 = true;
          break;
        }
      }
      if (clearFlag20 && !anotherKind26 && idx < c.native.cells.size()) {
        c.native.cells[idx].flags &= static_cast<std::uint16_t>(~0x20u);
        ++c.native.cellEpoch;
        cs::NativeCreatureGeometry geom(c, profile.native);
        geom.syncEditedCell(idx);
      }
      return;
    }
    prev = cur;
    cur = node.next;
  }
  // Exact 0x004955f2 cleanup: if ET 25 (GOOEY_BLOBSTART) marked 0x20 before
  // kind-26 linking occurred, still clear 0x20 on expiration.
  if (clearFlag20 && idx < c.native.cells.size() &&
      (c.native.cells[idx].flags & 0x20u) != 0u) {
    c.native.cells[idx].flags &= static_cast<std::uint16_t>(~0x20u);
    ++c.native.cellEpoch;
    cs::NativeCreatureGeometry geom(c, profile.native);
    geom.syncEditedCell(idx);
  }
}

unsigned registerPe32BlastPoolLease(cs::Continuation &c, const Profile &profile,
                                    cs::NativeWizardState &s,
                                    const game::Pe32BlastWaveGrid &wave,
                                    unsigned et45LifeTicks) {
  if (!s.economy.originalRules)
    return UINT32_MAX;
  constexpr unsigned kPe32DynamicPoolCap = 1875u;
  const auto dims = c.world.dimensions;
  const unsigned used = pe32DynamicEffectPoolUsed(s, c.native.tick, &c);
  const unsigned avail = used < kPe32DynamicPoolCap ? (kPe32DynamicPoolCap - used) : 0u;
  cs::NativeWizardState::Pe32BlastPoolLease lease{};
  lease.startTick = c.native.tick;
  for (unsigned j = 0u; j < 32u && j < s.effects.size(); ++j) {
    if (s.effects[j].active || isPe32EffectSlotBusy(c, j))
      lease.occupiedMaskLow32 |= (1u << j);
  }
  unsigned admitted = 0u;
  // Exact Chaos.exe 0x004a0346..0x004a0468: iterate 0x00605908 MSVC6 qsort-ordered
  // blast offsets so dynamic pool exhaustion drops the exact same tail cells.
  // Note: BlastWave calls non-evicting 0x0049d020 (NOT 0x0049cdb0), so saturating
  // the 1875-slot pool inside BlastWave does NOT trigger pool-full eviction.
  for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
    const int gx = game::kPe32BlastGridCenter + off.x;
    const int gy = game::kPe32BlastGridCenter + off.y;
    const int gz = game::kPe32BlastGridCenter + off.z;
    const std::size_t idx = game::Pe32BlastWaveGrid::index(gx, gy, gz);
    if (wave.power[idx] <= 0)
      continue;
    if (admitted >= avail)
      break;
    const int dist = game::pe32CreatureDistance3D(
        {0, 0, 0}, {std::abs(off.x), std::abs(off.y), std::abs(off.z) / 2},
        dims.x, dims.y);
    const unsigned dt = std::min<unsigned>(
        31u, unsigned((dist / 2) + 1) + et45LifeTicks);
    ++lease.expireHistogram[dt];
    ++admitted;
  }
  if (admitted > 0u) {
    lease.admitted = admitted;
    lease.lowSlotCredits = (admitted >= 512u) ? 1u : 0u;
    if (s.blastPoolLeases.size() >= 256u)
      s.blastPoolLeases.erase(s.blastPoolLeases.begin());
    s.blastPoolLeases.push_back(lease);
  }
  (void)profile;
  return admitted;
}

namespace {

unsigned allocateChildEffectSlot(const cs::Continuation &c, cs::NativeWizardState &s,
                                 unsigned /*afterIdx*/, unsigned skipFreeSlots = 0u) {
  // Exact Chaos.exe EffectManager::Alloc: allocate the lowest free slot so children
  // recycling lower slots (< parentSlot) wait until next tick while children allocated
  // above parentSlot (> parentSlot) tick in the same EffectManager sweep.
  unsigned skipped = 0u;
  for (unsigned j = 0u; j < s.effects.size(); ++j) {
    if (!s.effects[j].active &&
        (!s.economy.originalRules || !isPe32EffectSlotBusy(c, j))) {
      if (skipped < skipFreeSlots) {
        ++skipped;
        continue;
      }
      return j;
    }
  }
  const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
  while (s.effects.size() < cap) {
    const unsigned idx = unsigned(s.effects.size());
    s.effects.emplace_back();
    if (skipped < skipFreeSlots) {
      ++skipped;
      continue;
    }
    return idx;
  }
  return UINT32_MAX;
}

} // namespace

void stepTangleVinePillar(cs::Continuation &c, const Profile &profile,
                          cs::NativeWizardState &s, unsigned slotIdx,
                          bool initialRootTick) {
  auto &e = s.effects[slotIdx];
  if (!e.active || !e.extended)
    return;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const bool wrapToroidal = profile.navigationSeal.empty();
  const auto aim = e.extended->aim;
  const auto origin = e.extended->origin;
  const bool isTangleSeed = (e.placement.parameters[54] == 4u);
  const unsigned source = e.extended->source;
  const unsigned owner = e.extended->owner;
  const int heightStep = int(e.extended->appliedCount);
  const int maxHeight = std::max(1, e.extended->strength);
  const int wingDir = e.extended->damage - 1; // 0 => -1 (root), 1..8 => dir 0..7
  const unsigned chainRem = e.extended->hopsRemaining;
  const int z = aim.z + heightStep;

  auto deactivate = [&]() {
    auto &cur = s.effects[slotIdx];
    cur.active = false;
    cur.extended.reset();
  };

  if (z < 0) {
    deactivate();
    return;
  }
  // Exact Chaos.exe 0x0049248e (G01): when z + step >= mapZ, skip tile write and
  // jump to 0x4927f5 so heightStep == 1 wing-split and step increment still run!
  if (z < dims.z) {
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(aim.y)) *
            std::size_t(dims.x) +
        std::size_t(aim.x);
    if (idx >= c.native.cells.size()) {
      deactivate();
      return;
    }
    if (heightStep > 0 && c.native.cells[idx].kind != 0u) {
      deactivate();
      return;
    }
    // Exact Chaos.exe 0x00492450..0x00492630: only empty-occupant cells grow vine
    // blocks and draw from world simulation PRNG (0x006e1ac8 = c.native.random).
    if (c.native.cells[idx].occupant == 0xffffu) {
      std::uint16_t vineTile = 0x89u;
      const unsigned curKind = c.native.cells[idx].kind;
      if (heightStep == 0) {
        const bool lowOrEmpty =
            curKind == 0u ||
            (curKind < profile.native.terrain.size() &&
             profile.native.terrain[curKind].classification_94 < 2);
        if (lowOrEmpty) {
          const std::uint32_t r = m::nextRandom(c.native.random);
          vineTile = static_cast<std::uint16_t>((r & 1u) + 0x81u);
        }
      } else if (heightStep == maxHeight || z >= dims.z - 1) {
        const std::uint32_t r = m::nextRandom(c.native.random);
        vineTile = static_cast<std::uint16_t>(((r & 0x7fffffffu) % 5u) + 0x83u);
      } else {
        const std::uint32_t r = m::nextRandom(c.native.random);
        vineTile = static_cast<std::uint16_t>(((r & 0x7fffffffu) % 12u) + 0x75u);
      }
      if (vineTile < profile.native.terrain.size()) {
        // Exact Chaos.exe 0x004926d8..0x0049271e: compute before/after regional
        // navigation signature (0x540430) and enqueue navigation graph repair (0x540140)
        // when Tangle Vine places solid wall tiles.
        cs::NativeCreatureGeometry geom(c, profile.native);
        const bool repairRegions =
            c.native.present && c.native.regionalMaintenance.has_value() &&
            c.native.route.useRegions && !c.native.regions.empty();
        const m::Cell q{aim.x, aim.y, z};
        std::optional<m::NavigationChangeSignature> beforeSig;
        if (repairRegions) {
          auto services = cs::nativeRegionalGraphServices(c, profile.native, geom);
          beforeSig = m::navigationChangeSignature(q, services);
        }
        c.native.cells[idx].kind = vineTile;
        c.native.cells[idx].links =
            static_cast<std::uint16_t>((c.native.cells[idx].links & 0xff7cu) | 0x0200u);
        ++c.native.cellEpoch;
        geom.syncEditedCell(idx);
        if (repairRegions && beforeSig) {
          auto services = cs::nativeRegionalGraphServices(c, profile.native, geom);
          const auto afterSig = m::navigationChangeSignature(q, services);
          const int mode = m::navigationChangeMode(*beforeSig, afterSig);
          m::enqueueNavigationRepair(c.native.regions, q, mode,
                                     dims, c.native.regionalMaintenance->state);
        }
      }

      // Exact Chaos.exe 0x0049275d..0x004927f3 (G06): only after placing a vine
      // block in an unoccupied cell (occupant == 0xffff), when heightStep == 1 or
      // (heightStep >= 2 and cell below has an occupant), trigger the 0x31 vine
      // entangle/decay timer sub-effect.
      const bool belowOccupied =
          (z > 0) && [&]() {
            const std::size_t bIdx =
                (std::size_t(z - 1) * std::size_t(dims.y) + std::size_t(aim.y)) *
                    std::size_t(dims.x) +
                std::size_t(aim.x);
            return bIdx < c.native.cells.size() &&
                   c.native.cells[bIdx].occupant != 0xffffu;
          }();
      if (heightStep == 1 || (heightStep >= 2 && belowOccupied)) {
        if (s.economy.originalRules) {
          const m::Cell et49Cell{aim.x, aim.y, z};
          if (std::find(s.vineEntangleHeadCells.begin(),
                        s.vineEntangleHeadCells.end(),
                        et49Cell) == s.vineEntangleHeadCells.end()) {
            if (s.vineEntangleHeadCells.size() >= 4096u)
              s.vineEntangleHeadCells.erase(s.vineEntangleHeadCells.begin());
            s.vineEntangleHeadCells.push_back(et49Cell);
          }
          // Exact Chaos.exe 0x0049276e -> EffectManager::Alloc(0x31 / ET 49):
          // allocate the 1200-tick vine-entangle/decay timer slot BEFORE spawning
          // wing children so subsequent EffectManager::Alloc cannot steal this slot.
          if (pe32DynamicEffectPoolUsed(s, c.native.tick, &c) < 1875u) {
            const unsigned et49Slot = allocateChildEffectSlot(c, s, slotIdx, 0u);
            if (et49Slot != UINT32_MAX && et49Slot != slotIdx) {
              auto &he = s.effects[et49Slot];
              const unsigned hgen = he.generation;
              he = {};
              he.generation = hgen;
              increment(he.generation);
              he.active = true;
              he.spell = 38u;
              he.placement.active = true;
              he.placement.type = 49u;
              he.movement.candidate = reconstruction::NoCreature;
              cs::NativeExtendedEffect hex{};
              hex.kind = cs::NativeExtendedEffectKind::terrainEdit;
              hex.resolved = true;
              hex.source = source;
              hex.target = UINT32_MAX;
              hex.owner = owner;
              hex.origin = et49Cell;
              hex.aim = et49Cell;
              hex.hopsRemaining = 49u;
              hex.pulseInterval = 1u;
              hex.remainingTicks = 1200u;
              he.extended = std::move(hex);
              he.placement.parameters[kPe32FireClusterOrdParam] =
                  assignPe32FireClusterLowOrd(s, et49Slot, c.native.tick, 1u,
                                              &c.native.projectiles);
            }
          }
        }
      }
    }
  }

  // Exact Chaos.exe 0x00492800..0x00492840: when heightStep == 1, root splits
  // perpendicularly (0x00492360) and wing children propagate (0x00492890).
  if (heightStep == 1) {
    auto probeWalkableCell = [&](std::int32_t x, std::int32_t y,
                                 std::int32_t zz) -> game::Pe32GooeyBlobSpreadCellInfo {
      game::Pe32GooeyBlobSpreadCellInfo info;
      if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || zz < 0 || zz >= dims.z)
        return info;
      const std::size_t ci =
          (std::size_t(zz) * std::size_t(dims.y) + std::size_t(y)) *
              std::size_t(dims.x) +
          std::size_t(x);
      if (ci >= c.native.cells.size())
        return info;
      const auto &cell = c.native.cells[ci];
      info.tileId = cell.kind;
      if (cell.kind < profile.native.terrain.size()) {
        info.flagsB0 = profile.native.terrain[cell.kind].flags_b0;
        info.classification94 = profile.native.terrain[cell.kind].classification_94;
      }
      return info;
    };
    auto spawnWing = [&](unsigned dir, unsigned childChain) {
      const auto res = game::pe32SpreadTangleVineDir(
          {aim.x, aim.y, aim.z}, dir, {dims.x, dims.y, dims.z},
          probeWalkableCell, wrapToroidal);
      if (!res.spawned)
        return;
      const m::Cell nextCell{res.targetCell.x, res.targetCell.y, res.targetCell.z};
      if (!wrapToroidal &&
          (nextCell.x < 1 || nextCell.x >= dims.x - 1 ||
           nextCell.y < 1 || nextCell.y >= dims.y - 1))
        return;
      // ET 49 (0x31) was already allocated into s.effects above when heightStep == 1.
      const unsigned childSlot = allocateChildEffectSlot(c, s, slotIdx, 0u);
      if (childSlot == UINT32_MAX)
        return;
      auto &ce = s.effects[childSlot];
      const unsigned gen = ce.generation;
      ce = {};
      ce.generation = gen;
      increment(ce.generation);
      ce.active = true;
      ce.spell = 35u;
      cs::NativeExtendedEffect cex;
      cex.kind = cs::NativeExtendedEffectKind::persistentZone;
      cex.source = source;
      cex.target = UINT32_MAX;
      cex.owner = owner;
      cex.origin = origin;
      cex.aim = nextCell;
      cex.radius = 1u;
      cex.damage = int(dir) + 1;
      cex.strength = maxHeight;
      cex.hopsRemaining = childChain;
      cex.appliedCount = 0u;
      cex.pulseInterval = 1u;
      cex.pulseCounter = 0u;
      cex.remainingTicks = 40u;
      cex.trailCells.push_back(nextCell);
      ce.extended = std::move(cex);
      ce.placement.parameters[kPe32FireClusterOrdParam] =
          assignPe32FireClusterLowOrd(s, childSlot, c.native.tick, 1u,
                                      &c.native.projectiles);
    };
    if (wingDir == -1) {
      // Exact Chaos.exe 0x00492360..0x004923be (TangleVine::SplitWings):
      // when effect->flags (+0x5c) != 4 (normal SPELL_35 cast, not Tangle Seed),
      // compute dx/dy from aim to the caster's LIVE Creature[source].ai.position
      // at heightStep == 1 rather than the stale cast-time origin.
      m::Cell refOrigin = origin;
      bool validCaster = true;
      if (s.economy.originalRules && !isTangleSeed) {
        if (source < c.world.creatures.size()) {
          refOrigin = c.world.creatures[source].ai.position;
        } else {
          validCaster = false;
        }
      }
      if (validCaster) {
        // Exact Chaos.exe 0x00492393..0x004923b9 (TangleVine::SplitWings):
        // subtracts raw aim.x - caster.x / aim.y - caster.y without toroidal wrap.
        const bool useToroidalDelta = wrapToroidal && !s.economy.originalRules;
        const int dx = useToroidalDelta
                           ? game::pe32TorusSignedDelta(aim.x, refOrigin.x, dims.x)
                           : (aim.x - refOrigin.x);
        const int dy = useToroidalDelta
                           ? game::pe32TorusSignedDelta(aim.y, refOrigin.y, dims.y)
                           : (aim.y - refOrigin.y);
        const unsigned facing = game::pe32Direction8FromDelta(dx, dy);
        const auto [leftDir, rightDir] = game::pe32TangleVinePerpendicularDirs(facing);
        spawnWing(leftDir, chainRem);
        spawnWing(rightDir, chainRem);
      }
    } else if (chainRem > 0u) {
      spawnWing(unsigned(wingDir), chainRem - 1u);
    }
  }

  auto &cur = s.effects[slotIdx];
  if (!cur.active || !cur.extended)
    return;
  cur.extended->appliedCount = unsigned(heightStep + 1);
  if (heightStep >= maxHeight) {
    deactivate();
    return;
  }
  cur.extended->pulseCounter = initialRootTick ? 0u : 1u;
}

namespace {

void tickTangleVineZone(cs::Continuation &c, const Profile &profile, cs::NativeWizardState &s,
                        unsigned slotIdx) {
  auto &ex = *s.effects[slotIdx].extended;
  if (ex.appliedCount == 0u && ex.pulseCounter > 0u) {
    // Exact Chaos.exe 0x00498f30 (ET 0x38 Tangle Seed germination fuse):
    // pre-decrement remainingTicks (+0x1d2) and sprout immediately on the
    // tick it reaches 0 (100 ticks: spawn tick t -> sprout tick t+99).
    --ex.pulseCounter;
    if (ex.pulseCounter == 0u)
      stepTangleVinePillar(c, profile, s, slotIdx, false);
  } else if (ex.pulseCounter == 0u) {
    stepTangleVinePillar(c, profile, s, slotIdx, false);
  } else {
    --ex.pulseCounter;
  }
  auto &curE = s.effects[slotIdx];
  if (!curE.active || !curE.extended)
    return;
  if (curE.extended->remainingTicks <= 1u) {
    curE.active = false;
    curE.extended.reset();
  } else {
    --curE.extended->remainingTicks;
  }
}

void tickGooeyBlobZone(cs::Continuation &c, const Profile &profile, ZoneTickContext &zctx,
                       cs::NativeWizardEffect &e) {
  auto &ex = zctx.ex;
  // Exact Chaos.exe ET 27 (0x1b GOOEY_BLOBSHRINK): plays 12-tick shrink animation
  // without immobilizing, damaging, or spreading; clears map flag 0x20 on expiry.
  if (ex.hopsRemaining == 27u)
    return;
  // Exact Chaos.exe 0x00497d09..0x00497d79 (ET 26 GOOEY_BLOBHIT recoil completion):
  // 13 ticks after an ET 45 blast drains this blob without killing it, GOOEY_BLOBHIT
  // emits anim event 2, drawing 1 simulation PRNG (% 3 idle variant, 0x00497d32)
  // BEFORE the spread pulse check (0x00497d93).
  if (ex.appliedCount >= 1u && e.placement.parameters[3] > 0u) {
    --e.placement.parameters[3];
    if (e.placement.parameters[3] == 0u)
      (void)(m::nextRandom(c.native.random) % 3u);
  }
  // Exact Chaos.exe GOOEY_BLOBSTART -> GOOEY_BLOBNORM (0x004956b1) -> 0x0048d941:
  // 1. During GOOEY_BLOBSTART warmup (appliedCount==0, pulseCounter>0): no stun, no PRNG.
  // 2. On warmup completion (appliedCount==0, pulseCounter==0): draw 1 PRNG (% 3 idle
  //    variant, 0x004956b1), link kind-26 object in c.actions.objects so action 13 holds,
  //    arm Data1=18 pulse timer, activate GOOEY_BLOBNORM next tick.
  // 3. During GOOEY_BLOBNORM (appliedCount>=1, pulseCounter>0): immobilize (beh=6, no dmg).
  // 4. On pulseCounter==0 (every 18 ticks): deal Damage=4 + 1 PRNG spread (0x0048ac08).
  if (ex.appliedCount == 0u) {
    if (ex.pulseCounter == 0u) {
      (void)(m::nextRandom(c.native.random) % 3u);
      for (const auto &tc : ex.trailCells)
        linkGooeyActionObject(c, profile, tc);
      ex.appliedCount = 1u;
      ex.pulseCounter = ex.pulseInterval;
    } else {
      --ex.pulseCounter;
    }
  } else if (ex.pulseCounter == 0u) {
    if (const auto pulseFn = persistentZonePulseTable()[kindIdx(zctx.desc.kind)])
      pulseFn(zctx);
    for (const auto &tc : ex.trailCells)
      linkGooeyActionObject(c, profile, tc);
    ++ex.appliedCount;
    ex.pulseCounter = ex.pulseInterval;
  } else {
    immobilizeStickyHazardTargets(zctx, false);
    --ex.pulseCounter;
  }
}

void tickPestilenceZone(cs::Continuation &c, const Profile &profile, ZoneTickContext &zctx,
                        cs::NativeWizardEffect &e) {
  if (stepTotemWarmup(c, profile, zctx.s, zctx.desc, e))
    return;
  auto &ex = zctx.ex;
  // Exact Chaos.exe 0x0048d85b -> EffectType 0x20 -> 0x0048fdd0 (height=7 for Pestilence 65) -> 0x004908a0:
  // Pestilence totem warmup already writes slices 0..6 (advancing parameters[0] > 0); do not
  // re-stamp the column post-warmup (which would overwrite Tangle Vine 0x89 on a slice).
  if (e.placement.parameters[0] == 0u && ex.appliedCount == 0u && ex.pulseCounter == 0u)
    setTotemColumnBlocked(c, profile, ex.aim, true, e.spell);
  if (ex.pulseCounter == 0u) {
    if (const auto pulseFn = persistentZonePulseTable()[kindIdx(zctx.desc.kind)])
      pulseFn(zctx);
    ++ex.appliedCount;
    // Exact Chaos.exe 0x004908a0 (1-2KB #21 G01): Pestilence (65) steps
    // rolling creature batches every tick under originalRules.
    ex.pulseCounter = zctx.s.economy.originalRules ? 0u : ex.pulseInterval;
  } else {
    --ex.pulseCounter;
  }
  // Exact Chaos.exe 0x004908a0: active Pestilence totems (ET 0x21) never expire
  // on a duration timer; they persist until collapsed by blast/terrain/Disenchant
  // or owner death (EffectManager::TeardownOwnerTotems, 0x0049e170).
  if (zctx.s.economy.originalRules) {
    if (ex.remainingTicks < 2u)
      ex.remainingTicks = 2u;
  } else if (ex.remainingTicks <= 1u) {
    setTotemColumnBlocked(c, profile, ex.aim, false, e.spell);
  }
}

} // namespace

void prepareSuperFireballDetonation(cs::Continuation &c, const Profile &profile,
                                    m::OwnedCreatureCommands &commands,
                                    const cs::NativeConsequences &fx,
                                    cs::NativeWizardState &s, unsigned slotIdx,
                                    cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  const std::uint64_t waveKey =
      (std::uint64_t(slotIdx) << 32u) | std::uint64_t(e.generation);
  // Snapshot detonation-tick blast wave before delayed ET 0x2d rings
  // destroy terrain (matching Chaos.exe 0x0049f6e0 at detonation).
  auto detWave = propagateNativeBlastWave(
      c, profile, ex.aim, std::max(1, ex.damage),
      std::max(1, ex.strength), false);
  if (s.economy.originalRules) {
    // Exact Chaos.exe 0x004a03c7..0x004a03d2 -> 0x004a0594:
    // BlastWave::Create runs while the parent ET 2/5/6 projectile slot is still
    // allocated, admitting (1875 - used) cells before the parent frees itself
    // (kPe32BlastLeaseParentFreedParam = 1u after registerPe32BlastPoolLease).
    // Overflow cells past pool saturation execute MapCell::ApplyBlastDamage (0x004eb040)
    // immediately on the detonation tick (in MSVC6 qsort blast order).
    constexpr unsigned kPe32DynamicPoolCap = 1875u;
    const unsigned used = pe32DynamicEffectPoolUsed(s, c.native.tick, &c);
    const unsigned avail = used < kPe32DynamicPoolCap ? (kPe32DynamicPoolCap - used) : 0u;
    game::Pe32BlastWaveGrid overflowWave{};
    overflowWave.center = detWave.center;
    unsigned admitted = 0u;
    bool anyOverflow = false;
    for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
      const int gx = off.x + game::kPe32BlastGridCenter;
      const int gy = off.y + game::kPe32BlastGridCenter;
      const int gz = off.z + game::kPe32BlastGridCenter;
      const std::size_t idx = game::Pe32BlastWaveGrid::index(gx, gy, gz);
      const int pwr = detWave.power[idx];
      if (pwr <= 0)
        continue;
      if (admitted < avail) {
        ++admitted;
      } else {
        overflowWave.power[idx] = pwr;
        detWave.power[idx] = 0;
        anyOverflow = true;
      }
    }
    if (anyOverflow) {
      (void)applyNativeBlastWaveGridTerrainDamage(c, profile, overflowWave, &commands);
      // Exact Chaos.exe 0x004a05a6..0x004a0669 (BlastWave pool-full fallback):
      // In addition to MapCell::ApplyBlastDamage, overflow cells immediately damage
      // creatures whose midpoint Z matches the cell via TakeDamage(pwr, -1, 0) and
      // drain overlapping active ET 0x1a Gooey Blobs.
      const auto dims = c.world.dimensions;
      for (auto &a : c.world.creatures) {
        if (!living(a))
          continue;
        const int rx = game::pe32TorusSignedDelta(a.ai.position.x, ex.aim.x, dims.x);
        const int ry = game::pe32TorusSignedDelta(a.ai.position.y, ex.aim.y, dims.y);
        const int hitZ = a.ai.position.z + int(a.height >> 1);
        const int rz = hitZ - ex.aim.z;
        if (std::abs(rx) > game::kPe32BlastGridCenter ||
            std::abs(ry) > game::kPe32BlastGridCenter ||
            std::abs(rz) > game::kPe32BlastGridCenter ||
            hitZ < 0 || hitZ >= dims.z)
          continue;
        if (!c.native.cells.empty()) {
          const std::size_t cIdx =
              (std::size_t(hitZ) * std::size_t(dims.y) + std::size_t(a.ai.position.y)) *
                  std::size_t(dims.x) +
              std::size_t(a.ai.position.x);
          if (cIdx < c.native.cells.size() &&
              c.native.cells[cIdx].occupant != std::uint16_t(a.ai.slot + 1u))
            continue;
        }
        const int pwr = overflowWave.atOffset(rx, ry, rz);
        if (pwr > 0) {
          fx.damage(a, pwr, -1, UINT32_MAX);
          increment(s.impacts);
        }
      }
      for (std::size_t oi = 0u; oi < s.effects.size(); ++oi) {
        auto &other = s.effects[oi];
        if (&other == &e || !other.active || !other.extended || other.spell != 33u)
          continue;
        auto &oex = *other.extended;
        if (oex.kind != cs::NativeExtendedEffectKind::persistentZone ||
            oex.appliedCount == 0u || oex.hopsRemaining == 27u)
          continue;
        if (!c.native.cells.empty() &&
            oex.aim.x >= 0 && oex.aim.x < dims.x && oex.aim.y >= 0 &&
            oex.aim.y < dims.y && oex.aim.z >= 0 && oex.aim.z < dims.z) {
          const std::size_t bIdx =
              (std::size_t(oex.aim.z) * std::size_t(dims.y) + std::size_t(oex.aim.y)) *
                  std::size_t(dims.x) +
              std::size_t(oex.aim.x);
          if (bIdx < c.native.cells.size() && (c.native.cells[bIdx].flags & 0x10u) != 0u)
            continue;
        }
        const int rx = game::pe32TorusSignedDelta(oex.aim.x, ex.aim.x, dims.x);
        const int ry = game::pe32TorusSignedDelta(oex.aim.y, ex.aim.y, dims.y);
        const int rz = oex.aim.z - ex.aim.z;
        if (std::abs(rx) > game::kPe32BlastGridCenter ||
            std::abs(ry) > game::kPe32BlastGridCenter ||
            std::abs(rz) > game::kPe32BlastGridCenter)
          continue;
        const int pwr = overflowWave.atOffset(rx, ry, rz);
        if (pwr <= 0)
          continue;
        const int rem = int(oex.remainingTicks) - pwr;
        if (rem <= 10) {
          for (const auto &tc : oex.trailCells)
            unlinkGooeyActionObject(c, profile, tc);
          increment(s.expirations);
          other.active = false;
          other.extended.reset();
        } else {
          oex.remainingTicks = unsigned(rem);
          other.placement.parameters[3] = (oi < slotIdx) ? 13u : 14u;
        }
      }
    }
    // Exact Chaos.exe 0x0049cdb0: if ET 2/6 was cast while the dynamic pool was
    // heavily occupied (e.g. during an earlier Super Fireball cloud) and that
    // cloud expired before detonation, newly spawned ET 44 cells recycle lower
    // slots (< ET 2/6's slot) and do not tick on the detonation tick (+1 delay).
    const unsigned castPoolUsed = e.placement.parameters[kPe32CastPoolUsedParam];
    const unsigned freedBelow = castPoolUsed > used ? (castPoolUsed - used) : 0u;
    const unsigned castFireOrd = e.placement.parameters[kPe32FireClusterOrdParam];
    const unsigned freeOrdsBelow =
        (castFireOrd > 0u && castFireOrd < 1023u)
            ? countFreePe32FireClusterOrdsBelow(s, castFireOrd)
            : 0u;
    unsigned freeEffectSlotsBelow = 0u;
    if (slotIdx < 24u) {
      for (unsigned j = 0u; j < slotIdx && j < s.effects.size(); ++j) {
        if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j))
          ++freeEffectSlotsBelow;
      }
    }
    const unsigned partialSlotsBelow = std::max(freeOrdsBelow, freeEffectSlotsBelow);
    if (admitted > 0u && freedBelow >= admitted) {
      ex.pulseCounter = 1u;
      ++ex.remainingTicks;
    } else if (admitted > 0u && partialSlotsBelow > 0u) {
      // Exact Chaos.exe 0x004a0455 + 0x0049cdb0: the first partialSlotsBelow ET 44
      // cells (in MSVC6 qsort blast order) recycle slots below ET 2/6's slot
      // and therefore skip their spawn-tick decrement (+1 tick delay).
      ex.hopsRemaining = std::min(admitted, partialSlotsBelow);
      ++ex.remainingTicks;
    }
  }
  s.cachedSuperFireballWaves[waveKey].assign(
      detWave.power.begin(), detWave.power.end());
  if (s.economy.originalRules) {
    unsigned maxRingElapsed = 0u;
    const auto dims = c.world.dimensions;
    for (int gx = 0; gx < game::kPe32BlastGridDim; ++gx) {
      const int rx = gx - game::kPe32BlastGridCenter;
      for (int gy = 0; gy < game::kPe32BlastGridDim; ++gy) {
        const int ry = gy - game::kPe32BlastGridCenter;
        for (int gz = 0; gz < game::kPe32BlastGridDim; ++gz) {
          if (detWave.power[game::Pe32BlastWaveGrid::index(gx, gy, gz)] <= 0)
            continue;
          const int rz = gz - game::kPe32BlastGridCenter;
          const int dist = game::pe32CreatureDistance3D(
              {0, 0, 0}, {std::abs(rx), std::abs(ry), std::abs(rz) / 2},
              dims.x, dims.y);
          maxRingElapsed = std::max(
              maxRingElapsed, unsigned((dist / 2) + 1) + 9u);
        }
      }
    }
    const unsigned extraDelay =
        ex.pulseCounter + (ex.hopsRemaining > 0u ? 1u : 0u);
    const unsigned neededTicks =
        maxRingElapsed > 0u ? (maxRingElapsed + extraDelay + 1u) : 1u;
    ex.remainingTicks = std::min(ex.remainingTicks, neededTicks);
  }
  registerPe32BlastPoolLease(c, profile, s, detWave,
                             s.economy.originalRules ? 10u : 9u);
  if (s.economy.originalRules)
    e.placement.parameters[spell_detail::kPe32BlastLeaseParentFreedParam] = 1u;
  m::Cell impFine{ex.aim.x * 32 + 16, ex.aim.y * 32 + 16, ex.aim.z * 16 + 16};
  m::Cell impCell = ex.aim;
  if (ex.target < c.world.creatures.size() && living(c.world.creatures[ex.target])) {
    const auto &tgt = c.world.creatures[ex.target];
    impFine = {tgt.finePosition.x + int(tgt.aimXY), tgt.finePosition.y + int(tgt.aimXY),
               tgt.finePosition.z + tgt.aimZ};
    impCell = tgt.ai.position;
  }
  recordEffectImpact(
      c, {0u, c.native.tick, e.spell, slotIdx, e.generation, impFine, impCell, true});
  // Exact Chaos.exe 0x0049f66e..0x0049f68a: Super Fireball / Fireball BlastWave
  // detonation plays 0x3f5 (1013) at blastCenter (ex.aim).
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::effectCue,
          game::kPe32SoundBlastExplode, ex.source, e.spell,
          s.economy.originalRules ? ex.aim : impCell});
  // Exact Chaos.exe 0x0049f68f: after Super Fireball spawns its ET 44 BlastWave
  // children, the parent ET 2/5/6 slot frees immediately (matching Magic Mist
  // relocation at spell_catalog_delivery_tick.cpp:1129). Relocate our internal
  // ring-tracker to a high slot (>= 24) so subsequent spawns (e.g. Meteor ET 35
  // or Scythian Bow 82) recycle the freed low slot in exact EffectManager order.
  if (s.economy.originalRules && slotIdx < 24u) {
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
      auto waveIt = s.cachedSuperFireballWaves.find(waveKey);
      std::vector<int> movedWave;
      if (waveIt != s.cachedSuperFireballWaves.end()) {
        movedWave = std::move(waveIt->second);
        s.cachedSuperFireballWaves.erase(waveIt);
      }
      s.effects[slotIdx].active = false;
      s.effects[slotIdx].extended.reset();
      auto &dst = s.effects[hiSlot];
      const unsigned prevGen = dst.generation;
      dst = {};
      dst.generation = prevGen + 1u;
      if (dst.generation == 0u)
        dst.generation = 1u;
      dst.active = true;
      dst.spell = movedSpell;
      dst.placement = movedPlacement;
      dst.extended = std::move(movedEx);
      if (hiSlot > slotIdx && dst.extended) {
        ++dst.extended->pulseCounter;
        ++dst.extended->remainingTicks;
      }
      if (!movedWave.empty()) {
        const std::uint64_t newWaveKey =
            (std::uint64_t(hiSlot) << 32u) | std::uint64_t(dst.generation);
        s.cachedSuperFireballWaves[newWaveKey] = std::move(movedWave);
      }
    }
  }
}

namespace {

void tickSuperFireballZone(cs::Continuation &c, const Profile &profile,
                           m::OwnedCreatureCommands &commands,
                           const cs::NativeConsequences &fx, cs::NativeWizardState &s,
                           unsigned slotIdx, cs::NativeWizardEffect &e,
                           const std::vector<bool> *alreadyTicked) {
  // Exact Chaos.exe 0x0049f6e0 -> 0x004a02e0 -> 0x00498897..0x00498a97 (EffectType 0x2c -> 0x2d):
  // Each cell at offset (rx, ry, rz) inside [-9, 9]^3 receives its delayed blast wave
  // at elapsed = (pe32CreatureDistance3D(0, {|rx|, |ry|, |rz|/2}) / 2 + 1) + 9 ticks
  // after detonation, evaluated via pe32EvaluateExplosion45Tick (mode 0: exact midpoint
  // height match, retaliation timer, and active Gooey Blob lifetime drain).
  auto &ex = *e.extended;
  if (ex.pulseCounter > 0u) {
    --ex.pulseCounter;
    return;
  }
  const unsigned elapsed = ex.appliedCount + 1u;
  const std::uint64_t waveKey =
      (std::uint64_t(slotIdx) << 32u) | std::uint64_t(e.generation);
  if (elapsed == 1u &&
      s.cachedSuperFireballWaves.find(waveKey) == s.cachedSuperFireballWaves.end()) {
    prepareSuperFireballDetonation(c, profile, commands, fx, s, slotIdx, e);
  }
  if (elapsed >= 10u) {
    const auto dims = c.world.dimensions;
    const game::Pe32TileCoord3 mapDims{dims.x, dims.y, dims.z};
    const bool wrapToroidal = profile.navigationSeal.empty();
    const std::int32_t casterId =
        ex.source < c.world.creatures.size() ? static_cast<std::int32_t>(ex.source) : -1;
    std::optional<game::Pe32BlastWaveGrid> wave;
    auto ensureWave = [&]() -> const game::Pe32BlastWaveGrid & {
      if (!wave) {
        auto it = s.cachedSuperFireballWaves.find(waveKey);
        if (it != s.cachedSuperFireballWaves.end() &&
            it->second.size() == game::kPe32BlastGridCells) {
          game::Pe32BlastWaveGrid cached{};
          cached.center = {ex.aim.x, ex.aim.y, ex.aim.z};
          std::copy(it->second.begin(), it->second.end(), cached.power.begin());
          wave = cached;
        } else {
          wave = propagateNativeBlastWave(c, profile, ex.aim, std::max(1, ex.damage),
                                          std::max(1, ex.strength), false);
        }
      }
      return *wave;
    };
    // Exact Chaos.exe 0x00498897..0x004988a5 (EffectType 0x2d mode 0):
    // apply MapCell::ApplyBlastDamage (0x004eb040) to every terrain cell in
    // this tick's blast ring (hitElapsed == elapsed), morphing destructible
    // tiles, extinguishing attached ET 14 Fire on cleared air cells, and
    // enqueuing unsupported tree/structure collapses.
    {
      const auto &fullWave = ensureWave();
      game::Pe32BlastWaveGrid ringWave{};
      ringWave.center = fullWave.center;
      bool anyRingCell = false;
      const unsigned delayedPrefix = ex.hopsRemaining;
      unsigned blastSlot = 0u;
      for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
        const std::size_t idx = game::Pe32BlastWaveGrid::index(
            off.x + game::kPe32BlastGridCenter,
            off.y + game::kPe32BlastGridCenter,
            off.z + game::kPe32BlastGridCenter);
        const int pwr = fullWave.power[idx];
        if (pwr <= 0)
          continue;
        ++blastSlot;
        const int dist = game::pe32CreatureDistance3D(
            {0, 0, 0}, {std::abs(off.x), std::abs(off.y), std::abs(off.z) / 2},
            dims.x, dims.y);
        const unsigned slotDelay = (blastSlot <= delayedPrefix) ? 1u : 0u;
        if (unsigned((dist / 2) + 1) + 9u + slotDelay == elapsed) {
          ringWave.power[idx] = pwr;
          anyRingCell = true;
        }
      }
      if (anyRingCell) {
        (void)applyNativeBlastWaveGridTerrainDamage(
            c, profile, ringWave, &commands);
      }
    }
    auto blastSlotDelayForOffset = [&](int rx, int ry, int rz) -> unsigned {
      if (ex.hopsRemaining == 0u)
        return 0u;
      const auto &fullWave = ensureWave();
      unsigned blastSlot = 0u;
      for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
        const std::size_t idx = game::Pe32BlastWaveGrid::index(
            off.x + game::kPe32BlastGridCenter,
            off.y + game::kPe32BlastGridCenter,
            off.z + game::kPe32BlastGridCenter);
        if (fullWave.power[idx] <= 0)
          continue;
        ++blastSlot;
        if (off.x == rx && off.y == ry && off.z == rz)
          return blastSlot <= ex.hopsRemaining ? 1u : 0u;
        if (blastSlot >= ex.hopsRemaining)
          return 0u;
      }
      return 0u;
    };
    auto tileIdAt = [&](int x, int y, int z) -> std::uint16_t {
      if (c.native.cells.empty() || x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 ||
          z >= dims.z)
        return 0u;
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
          std::size_t(x);
      return idx < c.native.cells.size() ? std::uint16_t(c.native.cells[idx].kind) : 0u;
    };

    std::vector<bool> damagedSlots(c.world.creatures.size(), false);
    for (std::size_t ci = 0; ci < c.world.creatures.size(); ++ci) {
      auto &a = c.world.creatures[ci];
      if (!living(a) || damagedSlots[ci])
        continue;
      const int rx = game::pe32TorusSignedDelta(a.ai.position.x, ex.aim.x, dims.x);
      const int ry = game::pe32TorusSignedDelta(a.ai.position.y, ex.aim.y, dims.y);
      const int hitZ = a.ai.position.z + int(a.height >> 1);
      const int rz = hitZ - ex.aim.z;
      if (std::abs(rx) > game::kPe32BlastGridCenter || std::abs(ry) > game::kPe32BlastGridCenter ||
          std::abs(rz) > game::kPe32BlastGridCenter)
        continue;
      const int dist = game::pe32CreatureDistance3D(
          {0, 0, 0}, {std::abs(rx), std::abs(ry), std::abs(rz) / 2}, dims.x, dims.y);
      if (elapsed != unsigned((dist / 2) + 1) + 9u + blastSlotDelayForOffset(rx, ry, rz))
        continue;
      const int pwr = ensureWave().atOffset(rx, ry, rz);
      if (pwr <= 0)
        continue;
      const game::Pe32TileCoord3 blastOrigin{a.ai.position.x, a.ai.position.y, hitZ};
      const auto probeCell = [&](game::Pe32TileCoord3 cell) -> game::Pe32Explosion45CellOccupant {
        game::Pe32Explosion45CellOccupant occ;
        if (cell.x == a.ai.position.x && cell.y == a.ai.position.y && cell.z == hitZ) {
          occ.hasCreature = true;
          occ.creatureSlot = a.ai.slot;
          occ.creaturePos = {a.ai.position.x, a.ai.position.y, a.ai.position.z};
          occ.creatureDefHeight = a.height;
        }
        return occ;
      };
      const auto exp45 = game::pe32EvaluateExplosion45Tick(
          game::Pe32Explosion45Mode::blastDamageAndBurn, blastOrigin, mapDims,
          tileIdAt(blastOrigin.x, blastOrigin.y, blastOrigin.z), 0u, 0u, 0, pwr, casterId,
          probeCell, wrapToroidal);
      if (exp45.damagedCreatureSlot && *exp45.damagedCreatureSlot == a.ai.slot &&
          !isTargetMagicImmune(c, a.ai.slot, &profile) && a.protection8c9 == 0u) {
        damagedSlots[ci] = true;
        fx.damage(a, pwr, int(ex.owner), ex.source);
        if (exp45.retaliationTimer > 0)
          notifySpellAttackRetaliation(c, a, ex.source);
        increment(s.impacts);
      }
    }

    // Exact Chaos.exe 0x004989e2..0x00498a8b: blast cells drain overlapping active Gooey Blobs
    // (ET 0x1a / SPELL_33) via pe32EvaluateExplosion45Tick.
    // Under originalRules, Chaos.exe's 27-neighbor loop leaves local_15c pointing at
    // (blastCell.x - 1, blastCell.y - 1, blastCell.z - 1) (kPe32NeighborOffsets27[26]),
    // skips cells with fire flag 0x10 (0x004989f2), and switches surviving blobs to
    // GOOEY_BLOBHIT (0x2e0, 13-tick recoil ending with 0x00497d32 rand() % 3).
    for (std::size_t oi = 0u; oi < s.effects.size(); ++oi) {
      auto &other = s.effects[oi];
      if (&other == &e || !other.active || !other.extended || other.spell != 33u)
        continue;
      auto &oex = *other.extended;
      if (oex.kind != cs::NativeExtendedEffectKind::persistentZone ||
          oex.appliedCount == 0u || oex.hopsRemaining == 27u)
        continue;
      if (s.economy.originalRules && !c.native.cells.empty() &&
          oex.aim.x >= 0 && oex.aim.x < dims.x && oex.aim.y >= 0 && oex.aim.y < dims.y &&
          oex.aim.z >= 0 && oex.aim.z < dims.z) {
        const std::size_t bIdx =
            (std::size_t(oex.aim.z) * std::size_t(dims.y) + std::size_t(oex.aim.y)) *
                std::size_t(dims.x) +
            std::size_t(oex.aim.x);
        if (bIdx < c.native.cells.size() && (c.native.cells[bIdx].flags & 0x10u) != 0u)
          continue;
      }
      const int bx = s.economy.originalRules
                         ? (wrapToroidal ? wrapCoord(oex.aim.x + 1, dims.x) : (oex.aim.x + 1))
                         : oex.aim.x;
      const int by = s.economy.originalRules
                         ? (wrapToroidal ? wrapCoord(oex.aim.y + 1, dims.y) : (oex.aim.y + 1))
                         : oex.aim.y;
      const int bz = s.economy.originalRules ? (oex.aim.z + 1) : oex.aim.z;
      const int rx = game::pe32TorusSignedDelta(bx, ex.aim.x, dims.x);
      const int ry = game::pe32TorusSignedDelta(by, ex.aim.y, dims.y);
      const int rz = bz - ex.aim.z;
      if (std::abs(rx) > game::kPe32BlastGridCenter || std::abs(ry) > game::kPe32BlastGridCenter ||
          std::abs(rz) > game::kPe32BlastGridCenter)
        continue;
      const int dist = game::pe32CreatureDistance3D(
          {0, 0, 0}, {std::abs(rx), std::abs(ry), std::abs(rz) / 2}, dims.x, dims.y);
      if (elapsed != unsigned((dist / 2) + 1) + 9u + blastSlotDelayForOffset(rx, ry, rz))
        continue;
      const int pwr = ensureWave().atOffset(rx, ry, rz);
      if (pwr <= 0)
        continue;
      const game::Pe32TileCoord3 blobOrigin{oex.aim.x, oex.aim.y, oex.aim.z};
      const auto exp45 = game::pe32EvaluateExplosion45Tick(
          game::Pe32Explosion45Mode::blastDamageAndBurn, blobOrigin, mapDims,
          tileIdAt(blobOrigin.x, blobOrigin.y, blobOrigin.z), 0x20u, 0x1au,
          static_cast<std::int32_t>(oex.remainingTicks), pwr, casterId, nullptr, wrapToroidal);
      if (exp45.blobDrain.hitBlob) {
        if (exp45.blobDrain.newRemainingLifetime <= 0) {
          for (const auto &tc : oex.trailCells)
            unlinkGooeyActionObject(c, profile, tc);
          increment(s.expirations);
          other.active = false;
          other.extended.reset();
        } else {
          oex.remainingTicks = static_cast<unsigned>(exp45.blobDrain.newRemainingLifetime);
          if (s.economy.originalRules && exp45.blobDrain.newRemainingLifetime > 10) {
            // Exact Chaos.exe 0x00498a7e -> 0x00497d32: 13 ticks after ET 45 hits,
            // GOOEY_BLOBHIT completes and draws 1 simulation PRNG (% 3).
            const bool blobAlreadyTicked =
                (oi < slotIdx) ||
                (alreadyTicked && oi < alreadyTicked->size() && (*alreadyTicked)[oi]);
            other.placement.parameters[3] = blobAlreadyTicked ? 13u : 14u;
          }
        }
      }
    }
  }
  if (ex.remainingTicks <= 1u)
    s.cachedSuperFireballWaves.erase(waveKey);
  ++ex.appliedCount;
}

} // namespace

void tickPersistentZoneEffect(cs::Continuation &c, const Profile &profile,
                              m::OwnedCreatureCommands &commands,
                              const cs::NativeConsequences &fx,
                              cs::NativeWizardState &s,
                              const Pe32SpellDescriptor &desc, unsigned slotIdx,
                              cs::NativeWizardEffect &e,
                              std::vector<bool> *alreadyTicked,
                              const std::function<void(unsigned)> *stepProjectilesAtSlot,
                              const std::function<void(unsigned)> *stepSummonThrowAtSlot) {
  auto &ex = *e.extended;
  ZoneTickContext zctx{c, profile, commands, fx, s, desc, ex, slotIdx, e.generation};
  if (desc.kind == Pe32SpellHandlerKind::tangleVine && s.economy.originalRules) {
    tickTangleVineZone(c, profile, s, slotIdx);
    return;
  }
  if (desc.kind == Pe32SpellHandlerKind::gooeyBlob) {
    const bool wasEt27 = (ex.hopsRemaining == 27u);
    const bool wasEt25Warmup = s.economy.originalRules && ex.appliedCount == 0u && !wasEt27;
    tickGooeyBlobZone(c, profile, zctx, e);
    // Exact Chaos.exe 0x00497cbd..0x00497cde: ET 25 (GOOEY_BLOBSTART) never
    // decrements remainingTicks (+0x1d2) during warmup or on its bloom tick.
    if (wasEt25Warmup)
      return;
    // Exact Chaos.exe 0x0049ce4e -> 0x00494ab0(0x1b): if this ET 26 blob triggered
    // pool-full eviction during its own spread pulse, it has already finished its
    // tick and must not advance its newly started ET 27 shrink animation until the
    // following tick (slots > currentSlot still advance ET 27 on the morph tick).
    if (!wasEt27 && ex.hopsRemaining == 27u)
      return;
  } else if (desc.kind == Pe32SpellHandlerKind::fireTile) {
    if (tickFireTileZone(c, profile, commands, fx, s, desc, slotIdx, e, alreadyTicked,
                         stepProjectilesAtSlot, stepSummonThrowAtSlot))
      return;
  } else if (desc.kind == Pe32SpellHandlerKind::pestilence) {
    tickPestilenceZone(c, profile, zctx, e);
  } else if (desc.kind == Pe32SpellHandlerKind::superFireball) {
    tickSuperFireballZone(c, profile, commands, fx, s, slotIdx, e, alreadyTicked);
  } else if (desc.kind == Pe32SpellHandlerKind::tornado) {
    // Exact Chaos.exe 0x0048e900: Tornado ticks every world frame (0x00492b40 spin-up
    // spawning 4 sub-vortices/tick up to 36 / ceiling, then 0x00492de0 full vortex).
    if (ex.pulseCounter > 0u) {
      --ex.pulseCounter;
      return;
    }
    if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
      pulseFn(zctx);
    ++ex.appliedCount;
  } else if (desc.kind == Pe32SpellHandlerKind::sloth && s.economy.originalRules) {
    // Exact Chaos.exe 0x00496e5e / 0x004930c0 / 0x00499ae0..0x00499b20:
    // After warmup (ET 84 -> ET 75 -> ET 81), ET 79 triggers ApplySlothCone once,
    // then flies straight at Speed=25 fine/tick (up to Range*32 fine units),
    // spawning an ET 19 (ANI_89) trail slot each flying tick until hitting terrain/range.
    if (ex.pulseCounter > 0u) {
      // Exact Chaos.exe 0x00499b8e..0x00499bb6: 2 ticks after ET 6->ET 75 arrival
      // (ET 84 event 2 at warmup-2), ET 84 destroys ET 75 and allocates ET 81 via
      // EffectManager::Alloc into the current lowest free slot.
      if (ex.appliedCount == 0u && ex.pulseCounter == 20u) {
        const unsigned prevOrd = e.placement.parameters[kPe32FireClusterOrdParam];
        if (prevOrd != 1023u) {
          e.placement.parameters[kPe32FireClusterOrdParam] = 0u;
          unsigned et81Ord = assignPe32FireClusterLowOrd(
              s, slotIdx, c.native.tick, 1u, &c.native.projectiles);
          if (et81Ord == 0u) {
            et81Ord = allocatePe32FireClusterOrd(
                s, c.native.tick, 1u, &c.native.projectiles,
                prevOrd > 0u ? prevOrd : UINT32_MAX);
          }
          e.placement.parameters[kPe32FireClusterOrdParam] =
              et81Ord > 0u ? et81Ord : prevOrd;
        }
      }
      --ex.pulseCounter;
    } else {
      const auto dims = c.world.dimensions;
      const bool wrapToroidal = profile.navigationSeal.empty();
      if (ex.appliedCount == 0u) {
        if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
          pulseFn(zctx);
        const unsigned et81Ord = e.placement.parameters[kPe32FireClusterOrdParam];
        const unsigned et79Ord = allocatePe32FireClusterOrd(
            s, c.native.tick, 1u, &c.native.projectiles);
        const int dx = wrapToroidal
                           ? game::pe32TorusSignedDelta(ex.aim.x, ex.origin.x, dims.x)
                           : (ex.aim.x - ex.origin.x);
        const int dy = wrapToroidal
                           ? game::pe32TorusSignedDelta(ex.aim.y, ex.origin.y, dims.y)
                           : (ex.aim.y - ex.origin.y);
        // Exact Chaos.exe 0x00499c07..0x00499d44: ET 79 Ray3D flies along quantized
        // 8-way facing direction (+0x1a6) with step=25 (0x19) along each active axis.
        const unsigned dir8 = game::pe32Direction8FromDelta(dx, dy);
        static constexpr int kDir8Vx[8]{0, 25, 25, 25, 0, -25, -25, -25};
        static constexpr int kDir8Vy[8]{-25, -25, 0, 25, 25, 25, 0, -25};
        const int vx = kDir8Vx[dir8 & 7u];
        const int vy = kDir8Vy[dir8 & 7u];
        const unsigned startUx =
            (e.placement.units[0] == 0u && e.placement.units[1] == 0u)
                ? unsigned(std::max(0, ex.aim.x * 32 + 16))
                : e.placement.units[0];
        const unsigned startUy =
            (e.placement.units[0] == 0u && e.placement.units[1] == 0u)
                ? unsigned(std::max(0, ex.aim.y * 32 + 16))
                : e.placement.units[1];
        const unsigned startUz = unsigned(std::max(0, (ex.aim.z + 1) * 16));
        // Exact Chaos.exe 0x004df500 (Ray3D::Step: +2 cardinal, +3 diagonal) +
        // 0x00488b19..0x00488b3f: terminates with status 4 when (accDist >> 1) >
        // SPELL[spell].PixelRange + 32 (Range * 32 + 32), releasing ET 79 before
        // spawning ET 19 on the out-of-range tick.
        const unsigned maxDistFine =
            ((e.spell < s.spells.size() && s.spells[e.spell].range > 0)
                 ? unsigned(s.spells[e.spell].range)
                 : 15u) * 32u +
            32u;
        const unsigned stepCost = ((dir8 & 1u) != 0u) ? 3u : 2u;
        const unsigned stopStep =
            (maxDistFine * 2u + 2u + stepCost - 1u) / stepCost;
        const unsigned et79Life = std::max(1u, (stopStep + 24u) / 25u);

        // Exact Chaos.exe 0x00499be9 + Effects9.ani seq 1..8 (op=1 delay=1 -> 2t/frame;
        // EVENT 2 at tick 20, END at tick 32 -> 12 remaining ticks): ET 81 stays in its
        // original slot (slotIdx) for 12 more ticks while allocating a brand-new
        // EffectManager slot (et79Slot) for ET 79.
        if (pe32DynamicEffectPoolUsed(s, c.native.tick, &c) < 1875u) {
          const unsigned et79Slot = allocateChildEffectSlot(c, s, slotIdx, 0u);
          if (et79Slot != UINT32_MAX && et79Slot != slotIdx) {
            auto &re = s.effects[et79Slot];
            const unsigned rgen = re.generation;
            re = {};
            re.generation = rgen;
            increment(re.generation);
            re.active = true;
            re.spell = 68u;
            re.placement.active = true;
            re.placement.type = 79u;
            re.placement.units = {startUx, startUy, startUz};
            re.placement.position = {startUx >> 5, startUy >> 5, startUz >> 4};
            re.placement.parameters[0] = unsigned(vx);
            re.placement.parameters[1] = unsigned(vy);
            if (et79Ord > 0u)
              re.placement.parameters[kPe32FireClusterOrdParam] = et79Ord;
            cs::NativeExtendedEffect rex = ex;
            rex.appliedCount = 1u;
            rex.pulseCounter = 0u;
            rex.remainingTicks = et79Life;
            re.extended = std::move(rex);

            // Convert slotIdx itself into the 12-tick ET 81 tail holding its slot.
            e.placement.type = 81u;
            e.placement.parameters[kPe32FireClusterOrdParam] = et81Ord;
            ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
            ex.resolved = true;
            ex.target = UINT32_MAX;
            ex.owner = 0u;
            ex.origin = ex.aim;
            ex.pulseInterval = 1u;
            ex.hopsRemaining = 8u;
            ex.remainingTicks = 12u;
            return;
          }
        }
        if (et79Ord > 0u)
          e.placement.parameters[kPe32FireClusterOrdParam] = et79Ord;
        e.placement.units = {startUx, startUy, startUz};
        e.placement.parameters[0] = unsigned(vx);
        e.placement.parameters[1] = unsigned(vy);
        ex.remainingTicks = et79Life;
      }
      const int vx = static_cast<int>(e.placement.parameters[0]);
      const int vy = static_cast<int>(e.placement.parameters[1]);
      int nx = static_cast<int>(e.placement.units[0]) + vx;
      int ny = static_cast<int>(e.placement.units[1]) + vy;
      const int nz = static_cast<int>(e.placement.units[2]);
      bool hitObstacle = false;
      if (dims.x > 0 && dims.y > 0 && dims.z > 0 && !c.native.cells.empty()) {
        if (wrapToroidal) {
          nx = wrapCoord(nx, dims.x * 32);
          ny = wrapCoord(ny, dims.y * 32);
        } else if (nx < 0 || nx >= dims.x * 32 || ny < 0 || ny >= dims.y * 32) {
          hitObstacle = true;
        }
        if (!hitObstacle) {
          const int tx = nx >> 5;
          const int ty = ny >> 5;
          const int tz = nz >> 4;
          if (tx < 0 || tx >= dims.x || ty < 0 || ty >= dims.y || tz < 0 || tz >= dims.z) {
            hitObstacle = true;
          } else {
            const std::size_t idx =
                (std::size_t(tz) * std::size_t(dims.y) + std::size_t(ty)) *
                    std::size_t(dims.x) +
                std::size_t(tx);
            if (idx < c.native.cells.size() && c.native.cells[idx].kind != 0u)
              hitObstacle = true;
          }
        }
      }
      e.placement.units[0] = unsigned(std::max(0, nx));
      e.placement.units[1] = unsigned(std::max(0, ny));
      ++ex.appliedCount;
      if (hitObstacle || ex.remainingTicks <= 1u) {
        ex.remainingTicks = 1u;
      } else if (pe32DynamicEffectPoolUsed(s, c.native.tick, &c) < 1875u) {
        const unsigned trailSlot = allocateChildEffectSlot(c, s, slotIdx, 0u);
        if (trailSlot != UINT32_MAX && trailSlot != slotIdx) {
          auto &te = s.effects[trailSlot];
          const unsigned tgen = te.generation;
          te = {};
          te.generation = tgen;
          increment(te.generation);
          te.active = true;
          te.spell = 68u;
          te.placement.type = 19u;
          cs::NativeExtendedEffect tex{};
          tex.kind = cs::NativeExtendedEffectKind::terrainEdit;
          tex.resolved = true;
          tex.source = ex.source;
          tex.target = UINT32_MAX;
          tex.owner = 0u;
          tex.origin = {0, 0, 0};
          tex.aim = {0, 0, 0};
          tex.pulseInterval = 1u;
          tex.hopsRemaining = 19u;
          // Exact Chaos.exe 0x004953cd (ANI_89 = Effects9.ani seq 11): 6 records
          // (5 frames + END) -> frees on t+5. When trailSlot < slotIdx, Native
          // already skips the spawn-tick advance (5 ticks: t+1..t+5 -> free on t+5).
          // When trailSlot > slotIdx, Native advances on spawn tick too, so add +1
          // only when PE32 slot order recycled below ET 79.
          const unsigned callerOrd = e.placement.parameters[kPe32FireClusterOrdParam];
          const unsigned trailOrd = assignPe32FireClusterLowOrd(
              s, trailSlot, c.native.tick, 1u, &c.native.projectiles,
              (callerOrd > 0u && callerOrd < 1023u) ? callerOrd : UINT32_MAX);
          // Exact Chaos.exe 0x004953cd (ANI_89 = Effects9.ani seq 11): 6 records
          // (5 frames + END). With remainingTicks = 6u, slots > slotIdx tick on
          // spawn tick (t+0..t+4) and free on t+5, while slots < slotIdx naturally
          // skip spawn tick (t+1..t+5) and free on t+6.
          tex.remainingTicks = 6u;
          te.extended = std::move(tex);
          te.placement.parameters[kPe32FireClusterOrdParam] = trailOrd;
        }
      }
    }
  } else if (desc.kind == Pe32SpellHandlerKind::magicMist && s.economy.originalRules) {
    // Exact Chaos.exe 0x0048d679 -> ET 44 -> ET 45 (17 ticks) -> 0x005340b0:
    // BlastWave rings enter MagicMist::Add progressively by (dist / 2) ticks after
    // the initial 18-tick warmup so outer cells become visible to CheckMagicMist
    // on their exact ET 45 arrival tick rather than all at once.
    if (ex.pulseCounter > 0u) {
      --ex.pulseCounter;
    } else {
      if (ex.appliedCount <= 10u) {
        if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
          pulseFn(zctx);
      }
      ++ex.appliedCount;
    }
  } else if (ex.pulseCounter == 0) {
    if (!(s.economy.originalRules && desc.kind == Pe32SpellHandlerKind::judgement &&
          ex.appliedCount > 0u)) {
      if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
        pulseFn(zctx);
    }
    ++ex.appliedCount;
    ex.pulseCounter = (s.economy.originalRules && desc.kind == Pe32SpellHandlerKind::judgement)
                          ? ex.remainingTicks
                          : ex.pulseInterval;
  } else {
    if (desc.isStickyHazard)
      immobilizeStickyHazardTargets(zctx, false);
    --ex.pulseCounter;
  }

  if (ex.remainingTicks <= 1) {
    if (desc.kind == Pe32SpellHandlerKind::gooeyBlob) {
      // Exact Chaos.exe 0x00497e4a..0x00497e7f: when a 2x2 root Gooey Blob
      // completes ET 27 (GOOEY_BLOBSHRINK), clear flag 0x20 on its covered cells
      // and re-morph each live 2x2 sibling slot into a fresh ET 27 shrink (13 ticks)
      // so the sibling slots remain occupied in EffectManager until t+12/t+13.
      if (s.economy.originalRules && ex.hopsRemaining == 27u && ex.trailCells.size() > 1u) {
        for (std::size_t ti = 1u; ti < ex.trailCells.size(); ++ti) {
          const m::Cell sibCell = ex.trailCells[ti];
          for (unsigned si = 0u; si < s.effects.size(); ++si) {
            if (si == slotIdx)
              continue;
            auto &sib = s.effects[si];
            if (!sib.active || !sib.extended || sib.spell != 33u ||
                sib.extended->kind != cs::NativeExtendedEffectKind::persistentZone ||
                sib.extended->trailCells.size() != 1u ||
                !(sib.extended->aim == sibCell)) {
              continue;
            }
            sib.extended->hopsRemaining = 27u;
            sib.extended->remainingTicks = 13u;
            break;
          }
        }
      }
      for (const auto &tc : ex.trailCells)
        unlinkGooeyActionObject(c, profile, tc);
    } else if (e.spell == 58u) {
      clearFireHazardFlags(c, profile, e);
    } else if (e.spell == 77u) {
      s.magicMistColumns.erase(
          (std::uint64_t(slotIdx) << 32u) | std::uint64_t(e.generation));
    }
    increment(s.expirations);
    e.active = false;
    e.extended.reset();
  } else {
    --ex.remainingTicks;
  }
}

} // namespace mnm::encounter::spell_detail

namespace mnm::encounter {

unsigned pe32DynamicEffectPoolUsed(cs::NativeWizardState &s, unsigned tick,
                                   const cs::Continuation *c) {
  unsigned used = 0u;
  for (const auto &ef : s.effects) {
    if (!ef.active)
      continue;
    if ((ef.spell == 33u || ef.spell == 58u) && ef.extended && !ef.extended->trailCells.empty())
      used += unsigned(ef.extended->trailCells.size());
    else if (ef.placement.parameters[spell_detail::kPe32BlastLeaseParentFreedParam] != 0u)
      continue;
    else
      ++used;
  }
  if (c) {
    for (const auto &pr : c->native.projectiles) {
      if (pr.active)
        ++used;
    }
  }
  std::size_t write = 0u;
  for (std::size_t i = 0u; i < s.blastPoolLeases.size(); ++i) {
    const auto &lease = s.blastPoolLeases[i];
    unsigned leaseLive = 0u;
    for (unsigned dt = 0u; dt < lease.expireHistogram.size(); ++dt) {
      if (lease.expireHistogram[dt] > 0u && lease.startTick + dt > tick)
        leaseLive += lease.expireHistogram[dt];
    }
    if (leaseLive > 0u) {
      used += leaseLive;
      if (write != i)
        s.blastPoolLeases[write] = lease;
      ++write;
    }
  }
  s.blastPoolLeases.resize(write);
  return used;
}

unsigned pe32DynamicEffectPoolContiguousPrefix(const cs::NativeWizardState &s,
                                               unsigned tick) {
  unsigned used = 0u;
  for (const auto &ef : s.effects) {
    if (!ef.active)
      continue;
    if ((ef.spell == 33u || ef.spell == 58u) && ef.extended &&
        !ef.extended->trailCells.empty()) {
      used += unsigned(ef.extended->trailCells.size());
    } else if (ef.placement.parameters[spell_detail::kPe32BlastLeaseParentFreedParam] != 0u) {
      continue;
    } else {
      ++used;
    }
  }
  for (const auto &lease : s.blastPoolLeases) {
    bool anyExpired = false;
    unsigned leaseLive = 0u;
    for (unsigned dt = 0u; dt < lease.expireHistogram.size(); ++dt) {
      if (lease.expireHistogram[dt] == 0u)
        continue;
      if (lease.startTick + dt <= tick)
        anyExpired = true;
      else
        leaseLive += lease.expireHistogram[dt];
    }
    // Once a BlastWave lease begins freeing its lowest-slot ring from the front,
    // new casts recycle those freed low slots rather than allocating above the tail.
    if (!anyExpired)
      used += leaseLive;
  }
  return used;
}

void evictPe32EffectsOnPoolFull(cs::Continuation &c, const Profile &profile,
                                cs::NativeWizardState &s) {
  if (!s.economy.originalRules)
    return;
  // Exact Chaos.exe 0x0049cdf3..0x0049ce52 (EffectManager::Alloc pool-full scan):
  // morph every active ET 26 (0x1a) Gooey Blob to ET 27 (0x1b, 12-tick shrink),
  // unlinking kind-26 so trapped creatures leave behavior 6 next tick while
  // keeping map flag 0x20 until ET 27 completes (0x00497e79).
  for (auto &ef : s.effects) {
    if (!ef.active || !ef.extended || ef.spell != 33u)
      continue;
    auto &ex = *ef.extended;
    if (ex.kind != cs::NativeExtendedEffectKind::persistentZone ||
        ex.appliedCount == 0u || ex.hopsRemaining == 27u) {
      continue;
    }
    ex.hopsRemaining = 27u;
    ex.remainingTicks = 13u;
    for (const auto &tc : ex.trailCells)
      spell_detail::unlinkGooeyActionObject(c, profile, tc, false);
  }
  // Exact Chaos.exe 0x0049ce08..0x0049ce39: set anim.breakFlag (+0x180) = 1 on every
  // active ET 14 (SPELL_58) Fire tile so it exits its 21-tick flame loop cleanly
  // after its current loop cycle + outro without destroying tiles with burnTimer > 0.
  for (unsigned si = 0u; si < s.effects.size(); ++si) {
    const auto &ef = s.effects[si];
    if (!ef.active || !ef.extended || ef.spell != 58u)
      continue;
    const auto &ex = *ef.extended;
    if (ex.kind != cs::NativeExtendedEffectKind::persistentZone ||
        ex.hopsRemaining != 64u) {
      continue;
    }
    for (const auto &fc : ex.trailCells) {
      const std::uint64_t fk =
          (std::uint64_t(si & 0xffu) << 40u) |
          (std::uint64_t(ef.generation & 0xffffu) << 24u) |
          (std::uint64_t(fc.x & 0xff) << 16u) |
          (std::uint64_t(fc.y & 0xff) << 8u) |
          std::uint64_t(fc.z & 0xff);
      if (s.fireTileCullTicks.find(fk) == s.fireTileCullTicks.end() &&
          s.fireTileCullTicks.size() < 4096u) {
        s.fireTileCullTicks[fk] = c.native.tick;
      }
    }
  }
}

} // namespace mnm::encounter
