#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_kinematics_pushback.hpp"
#include "../../game/simulation/pe32_spell_cast_rules.hpp"
#include "../../game/simulation/pe32_spell_mechanics.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../command-session/native_owner_sources.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::spell_detail {
namespace {

constexpr unsigned kFireBlastWaveSentinel = 64u;

game::Pe32FireSpreadCellInfo probeFireSpreadCell(const cs::Continuation &c, const Profile &profile,
                                                 std::int32_t x, std::int32_t y, std::int32_t z) {
  game::Pe32FireSpreadCellInfo info;
  const auto dims = c.world.dimensions;
  if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
    return info;
  const std::size_t idx =
      (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
      std::size_t(x);
  if (idx >= c.native.cells.size())
    return info;
  const auto &cell = c.native.cells[idx];
  info.tileId = cell.kind;
  info.flags = cell.flags;
  info.flammability = terrainFlammabilityA0(profile, cell.kind);
  return info;
}

game::Pe32FirePlacementCellInfo probeFirePlacementCell(const cs::Continuation &c,
                                                       const Profile &profile, std::int32_t x,
                                                       std::int32_t y, std::int32_t z) {
  game::Pe32FirePlacementCellInfo info;
  const auto dims = c.world.dimensions;
  if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
    return info;
  const std::size_t idx =
      (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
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
}

} // namespace

void igniteActorFromFireTile(cs::Continuation &c, const Profile &profile,
                             m::AutonomousCreature &victim, unsigned ownerId) {
  if (!victim.ai.active || isTargetMagicImmune(c, victim.ai.slot) || victim.protection8c9 > 0u)
    return;
  const unsigned burnTime = victim.ai.type < profile.native.types.size()
                                ? profile.native.types[victim.ai.type].burnTime
                                : 0u;
  if (burnTime == 0u)
    return;
  auto &maint = c.maintenance.at(victim.ai.slot);
  // Exact Chaos.exe 0x0050d9f0 (Creature::SetOnFire): unconditionally reloads
  // status744 = burnTime and status748 = SPELL_58.Data1 (10).
  maint.status748 = unsigned(std::max<std::int32_t>(
      1, profile.pe32StatusTick.spell58FireData1));
  maint.status744 = std::max(maint.status744, burnTime);
  maint.status74c = ownerId;
}

namespace {

void tickSingleFireTileEffect(cs::Continuation &c, const Profile &profile,
                              m::OwnedCreatureCommands &commands, const cs::NativeConsequences &fx,
                              cs::NativeWizardState &s, const Pe32SpellDescriptor &desc,
                              cs::NativeWizardEffect &fe, bool decrementLifetime) {
  if (!fe.active || !fe.extended)
    return;
  auto &fex = *fe.extended;
  ZoneTickContext fzctx{c, profile, commands, fx, s, desc, fex};
  const auto dims = c.world.dimensions;
  // Single ground Fire tile (e.g. Lightning-morphed SPELL_58):
  // Exact Chaos.exe 0x00499d75..0x00499e23 (shared gravity-armed waterline check for ET 14).
  if (!c.native.cells.empty() && dims.x > 0 && dims.y > 0 && dims.z > 1 && fex.aim.x >= 0 &&
      fex.aim.x < dims.x && fex.aim.y >= 0 && fex.aim.y < dims.y && fex.aim.z > 0 &&
      fex.aim.z < dims.z) {
    const std::size_t curIdx =
        (std::size_t(fex.aim.z) * std::size_t(dims.y) + std::size_t(fex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(fex.aim.x);
    const std::size_t belowIdx =
        (std::size_t(fex.aim.z - 1) * std::size_t(dims.y) + std::size_t(fex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(fex.aim.x);
    if (curIdx < c.native.cells.size() && c.native.cells[curIdx].kind == 0u &&
        belowIdx < c.native.cells.size() && c.native.cells[belowIdx].kind == 0u) {
      const std::uint32_t prevFineZ = static_cast<std::uint32_t>(fex.aim.z << 4);
      --fex.aim.z;
      const bool hitGround =
          fex.aim.z <= 0 ||
          c.native
                  .cells[(std::size_t(fex.aim.z - 1) * std::size_t(dims.y) +
                          std::size_t(fex.aim.y)) *
                             std::size_t(dims.x) +
                         std::size_t(fex.aim.x)]
                  .kind != 0u;
      const auto fallOut = game::pe32EvaluateFallingEffectWaterlineAndLanding(
          true, fe.active, game::kPe32EffectTypeFireActive, fex.aim.z, prevFineZ,
          static_cast<std::int32_t>(profile.waterLevel), hitGround ? 0u : 3u);
      if (fallOut.extinguishedFire ||
          fallOut.landingDispatch == game::Pe32FallingLandingDispatch::cleanup4995ae) {
        clearFireHazardFlags(c, profile, fe);
        increment(s.expirations);
        fe.active = false;
        fe.extended.reset();
        return;
      }
      if (!fex.trailCells.empty())
        fex.trailCells[0] = fex.aim;
    }
  }
  // Exact Chaos.exe 0x00497e89..0x00497f17 (EffectType 0x0e SPELL_58 Fire tile):
  (void)(1u + ((m::nextRandom(c.native.random) & 0x7fffffffu) % 99u));
  if (s.economy.originalRules && dims.x > 0 && dims.y > 0 && dims.z > 1) {
    if (fex.hopsRemaining == 0u) {
      const int fireSpreadStr = spellMetaFor(s, 58u).strength;
      fex.hopsRemaining = unsigned(fireSpreadStr > 0 ? fireSpreadStr : 25);
      auto nextFirePrng = [&]() -> std::uint32_t { return m::nextRandom(c.native.random); };
      auto probeCell = [&](std::int32_t x, std::int32_t y, std::int32_t z) {
        return probeFireSpreadCell(c, profile, x, y, z);
      };
      const auto spread = game::pe32EvaluateFireSpreadLazy(
          {fex.aim.x, fex.aim.y, fex.aim.z}, {dims.x, dims.y, dims.z}, nextFirePrng, probeCell);
      if (spread.spread && fex.trailCells.size() < 24u) {
        const m::Cell nextCell{spread.targetCell.x, spread.targetCell.y, spread.targetCell.z};
        const bool insideBorder =
            s.economy.originalRules || profile.navigationSeal.empty() ||
            (nextCell.x >= 1 && nextCell.x < dims.x - 1 && nextCell.y >= 1 &&
             nextCell.y < dims.y - 1);
        if (insideBorder &&
            std::find(fex.trailCells.begin(), fex.trailCells.end(), nextCell) ==
                fex.trailCells.end()) {
          fex.trailCells.push_back(nextCell);
          markFireCellHazardFlags(c, profile, nextCell);
        }
      }
    } else {
      --fex.hopsRemaining;
    }
  }
  if (fex.pulseCounter == 0u) {
    if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
      pulseFn(fzctx);
    ++fex.appliedCount;
    fex.pulseCounter = fex.pulseInterval;
  } else {
    --fex.pulseCounter;
  }
  if (decrementLifetime) {
    if (fex.remainingTicks <= 1u) {
      clearFireHazardFlags(c, profile, fe);
      increment(s.expirations);
      fe.active = false;
      fe.extended.reset();
    } else {
      --fex.remainingTicks;
    }
  }
}

std::uint64_t makeFireTileKey(unsigned slotIdx, unsigned generation, const m::Cell &fc) {
  return (std::uint64_t(slotIdx & 0xffu) << 40u) |
         (std::uint64_t(generation & 0xffffu) << 24u) |
         (std::uint64_t(fc.x & 0xff) << 16u) |
         (std::uint64_t(fc.y & 0xff) << 8u) |
         std::uint64_t(fc.z & 0xff);
}

unsigned pe32FireAnimVariantForTile(const Profile &profile, std::uint16_t tileKind) {
  // Exact Chaos.exe 0x004952ef..0x0049534a -> 0x004e1110:
  // compute maximum popcount across all 8-byte Z-slices of TileDef voxel mask,
  // selecting Effects3.ani sequence offset +3 (<5), +2 (<20), +1 (<48), or +0 (>=48).
  if (tileKind == 0u || tileKind >= profile.native.terrain.size())
    return 0u;
  const auto &td = profile.native.terrain[tileKind];
  unsigned maxBits = 0u;
  for (unsigned s = 0u; s < 4u; ++s) {
    unsigned bits = 0u;
    for (unsigned bi = 0u; bi < 8u && s * 8u + bi < td.unknown_00.size(); ++bi) {
      std::uint8_t v = std::to_integer<std::uint8_t>(td.unknown_00[s * 8u + bi]);
      while (v != 0u) {
        v &= std::uint8_t(v - 1u);
        ++bits;
      }
    }
    maxBits = std::max(maxBits, bits);
  }
  if (maxBits < 5u)
    return 3u;
  if (maxBits < 20u)
    return 2u;
  if (maxBits < 48u)
    return 1u;
  return 0u;
}

unsigned pe32FireExpiryAge(unsigned animVar, unsigned burnC4) {
  // Exact Chaos.exe 0x00497ec0..0x00498034 + Effects3.ani sequences 0..3:
  // intro + 21-tick loop (seq 2 checks loop break 1 tick earlier on (5,2)) +
  // variant outro (7, 5, 7, 6 frames) + final END tick.
  static constexpr std::array<unsigned, 4> kOutroFrames{7u, 5u, 7u, 6u};
  const unsigned v = animVar < 4u ? animVar : 0u;
  const unsigned firstChk = (v == 2u) ? 27u : 28u;
  const unsigned eff = burnC4 + 1u;
  const unsigned chk =
      (eff <= firstChk) ? firstChk
                        : (firstChk + ((eff - firstChk + 20u) / 21u) * 21u);
  return chk + kOutroFrames[v] + 1u;
}

unsigned pe32FireCulledExpiryAge(unsigned animVar, unsigned cullAge) {
  // Exact Chaos.exe 0x0049ce33 -> 0x00497f31 + Effects3.ani sequences 0..3:
  // seq 0..3 loop-break opcodes sit at record 29, 29, 28, 29 (first check age
  // 28 for seq 0/1/3 and 27 for seq 2, repeating every 21 ticks) with 7, 5, 7, 6
  // remaining ticks (outro frames + END). Because pool exhaustion during a later
  // effect runs AFTER lower-slot ET 14 tiles already ticked on cullTick, the first
  // loop check observing breakFlag=1 is >= cullAge + 1.
  static constexpr std::array<unsigned, 4> kOutroPlusEnd{7u, 5u, 7u, 6u};
  const unsigned v = animVar < 4u ? animVar : 0u;
  const unsigned firstChk = (v == 2u) ? 27u : 28u;
  const unsigned minChkAge = cullAge + 1u;
  const unsigned chk =
      (minChkAge <= firstChk)
          ? firstChk
          : (firstChk + ((minChkAge - firstChk + 20u) / 21u) * 21u);
  return chk + kOutroPlusEnd[v];
}

void clearSingleClusterFireCellFlags(cs::Continuation &c, const Profile &profile,
                                     const cs::NativeExtendedEffect &ex, const m::Cell &fc,
                                     std::size_t selfIdx, std::uint16_t spawnKind) {
  const auto dims = c.world.dimensions;
  if (c.native.cells.empty() || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  if (fc.x < 0 || fc.x >= dims.x || fc.y < 0 || fc.y >= dims.y || fc.z < 0 || fc.z >= dims.z)
    return;
  auto tileStillBurningAt = [&](int tx, int ty, int tz) -> bool {
    for (std::size_t j = 0u; j < ex.trailCells.size(); ++j) {
      if (j == selfIdx)
        continue;
      const auto &oc = ex.trailCells[j];
      if (oc.x == tx && oc.y == ty && oc.z == tz)
        return true;
    }
    return false;
  };
  const std::size_t idx =
      (std::size_t(fc.z) * std::size_t(dims.y) + std::size_t(fc.y)) * std::size_t(dims.x) +
      std::size_t(fc.x);
  if (idx >= c.native.cells.size())
    return;
  // Exact Chaos.exe 0x00497f44..0x00497ff4: test spawn-time TileDef (0x190) for
  // classification_94 == 16 so tiles blasted to air still clear z+1's 0x10 flag.
  const std::uint16_t baseKind = spawnKind != 0u ? spawnKind : c.native.cells[idx].kind;
  const bool baseIsGround16 = baseKind != 0u && baseKind < profile.native.terrain.size() &&
                              profile.native.terrain[baseKind].classification_94 == 16;
  c.native.cells[idx].flags &= ~0x10u;
  ++c.native.cellEpoch;
  cs::NativeCreatureGeometry geom(c, profile.native);
  geom.syncEditedCell(idx);
  if (baseIsGround16 && fc.z + 1 < dims.z && !tileStillBurningAt(fc.x, fc.y, fc.z + 1)) {
    const std::size_t aboveIdx =
        (std::size_t(fc.z + 1) * std::size_t(dims.y) + std::size_t(fc.y)) * std::size_t(dims.x) +
        std::size_t(fc.x);
    if (aboveIdx < c.native.cells.size()) {
      const std::uint16_t aboveKind = c.native.cells[aboveIdx].kind;
      const bool aboveIsGround16 =
          aboveKind != 0u && aboveKind < profile.native.terrain.size() &&
          profile.native.terrain[aboveKind].classification_94 == 16;
      if (!aboveIsGround16) {
        c.native.cells[aboveIdx].flags &= ~0x10u;
        ++c.native.cellEpoch;
        geom.syncEditedCell(aboveIdx);
      }
    }
  }
}

struct PendingFireTile {
  m::Cell cell;
  unsigned slotOrd = 0u;
  bool alreadyValidated = false;
  bool ticksSameTick = false;
  bool sameTickDrawn = false;
  bool lowerSlotAppend = false;
  unsigned appendCeilingOrd = 0u;
};

bool isDeferredEarlyLightningFire(const cs::NativeWizardEffect &other) {
  if (!other.active || !other.extended || other.spell != 58u)
    return false;
  const auto &oex = *other.extended;
  if (oex.kind != cs::NativeExtendedEffectKind::persistentZone)
    return false;
  const unsigned lowerSlots = (other.placement.parameters[0] >> 22u) & 0x3ffu;
  if (lowerSlots == 0u)
    return false;
  // Either a legacy single-tile Fire effect (hopsRemaining != 64) OR a
  // Lightning-morphed Fire cluster (hopsRemaining == 64, damage == 0, appliedCount >= 17).
  return oex.hopsRemaining != kFireBlastWaveSentinel ||
         (oex.damage == 0 && oex.appliedCount >= 17u && !oex.trailCells.empty());
}

std::vector<std::pair<unsigned, unsigned>> collectDeferredEarlyFires(
    const cs::NativeWizardState &s, unsigned slotIdx,
    const cs::NativeWizardEffect &e,
    const std::vector<bool> *alreadyTicked = nullptr) {
  std::vector<std::pair<unsigned, unsigned>> deferredEarlyFires;
  if (!s.economy.originalRules || !e.extended || e.extended->trailCells.empty() ||
      isDeferredEarlyLightningFire(e))
    return deferredEarlyFires;
  for (unsigned j = 0u; j < s.effects.size(); ++j) {
    if (j == slotIdx)
      continue;
    if (j > slotIdx && !alreadyTicked)
      continue;
    if (alreadyTicked && j < alreadyTicked->size() && (*alreadyTicked)[j])
      continue;
    const auto &other = s.effects[j];
    if (!isDeferredEarlyLightningFire(other))
      continue;
    const unsigned lowerSlots = (other.placement.parameters[0] >> 22u) & 0x3ffu;
    if (lowerSlots > 0u)
      deferredEarlyFires.emplace_back(j, lowerSlots);
  }
  return deferredEarlyFires;
}

unsigned resolveClusterFireBurnTimeC4(const cs::Continuation &c,
                                      const Profile &profile,
                                      m::Cell fc, unsigned packedMeta) {
  // Exact 0x004951fe..0x00495207: burnTimer (0x1d2) is captured from
  // terrain[cellKind].burnTime_c4 at ET 14 spawn (bits 11..21) so a later
  // floating-collapse reset of cell.kind to 0 does not shrink burnC4 to 1.
  const unsigned savedBurnC4 = (packedMeta >> 11u) & 0x7ffu;
  if (savedBurnC4 != 0u)
    return savedBurnC4;
  const auto dims = c.world.dimensions;
  std::uint16_t cellKind = 0u;
  if (fc.x >= 0 && fc.x < dims.x && fc.y >= 0 && fc.y < dims.y && fc.z >= 0 && fc.z < dims.z) {
    const std::size_t idx =
        (std::size_t(fc.z) * std::size_t(dims.y) + std::size_t(fc.y)) * std::size_t(dims.x) +
        std::size_t(fc.x);
    if (idx < c.native.cells.size())
      cellKind = c.native.cells[idx].kind;
  }
  return std::max(1u, terrainBurnTimeC4(profile, cellKind));
}

void trySpreadClusterFireTile(cs::Continuation &c, const Profile &profile,
                              cs::NativeWizardState &s,
                              const cs::NativeWizardEffect &e,
                              const cs::NativeExtendedEffect &ex, m::Cell fc,
                              unsigned packedMeta,
                              std::vector<PendingFireTile> &pendingNewTiles) {
  const auto dims = c.world.dimensions;
  auto nextFirePrng = [&]() -> std::uint32_t {
    return m::nextRandom(c.native.random);
  };
  auto probeSpread = [&](std::int32_t x, std::int32_t y, std::int32_t z) {
    return probeFireSpreadCell(c, profile, x, y, z);
  };
  auto probePlace = [&](std::int32_t x, std::int32_t y, std::int32_t z) {
    return probeFirePlacementCell(c, profile, x, y, z);
  };
  const auto spread = game::pe32EvaluateFireSpreadLazy(
      {fc.x, fc.y, fc.z}, {dims.x, dims.y, dims.z}, nextFirePrng, probeSpread);
  if (!spread.spread)
    return;
  // Exact Chaos.exe 0x0048a623..0x0048a62f (EffectManager::Alloc returns NULL
  // when all 1875 dynamic slots [125..1999] are occupied by active BlastWave clouds
  // and runs 0x0049cdf3..0x0049ce6e pool-full eviction).
  if (s.economy.originalRules && pe32DynamicEffectPoolUsed(s, c.native.tick, &c) >= 1875u) {
    evictPe32EffectsOnPoolFull(c, profile, s);
    return;
  }
  const m::Cell nextCell{spread.targetCell.x, spread.targetCell.y, spread.targetCell.z};
  const bool insideBorder =
      s.economy.originalRules || profile.navigationSeal.empty() ||
      (nextCell.x >= 1 && nextCell.x < dims.x - 1 && nextCell.y >= 1 &&
       nextCell.y < dims.y - 1);
  if (!insideBorder)
    return;
  // Exact Chaos.exe 0x0048a665 -> 0x00495135: validate & mark 0x10 IMMEDIATELY
  // so later tiles in the SAME tick see the newly ignited neighbor and do not
  // re-roll flammability (0x0048a5d9) against it!
  const auto res = game::pe32ValidateAndDropFirePlacement(
      {nextCell.x, nextCell.y, nextCell.z}, {dims.x, dims.y, dims.z},
      static_cast<std::int32_t>(profile.waterLevel), probePlace);
  if (!res.valid)
    return;
  const m::Cell landed{res.landedCell.x, res.landedCell.y, res.landedCell.z};
  markFireCellHazardFlags(c, profile, landed);
  // When a spread tile spawns into an EffectManager slot > its parent
  // (e.g. single-tile Lightning-morphed Fire at slot 0 spawning slot 1),
  // Chaos.exe 0x0049cdb0 ticks the new ET 14 on the SAME tick (drawing 0x00497e93).
  // For multi-tile Fire clusters, EffectManager::Alloc recycles the first failed
  // BlastWave slot right after the root tile (slotOrd = 1), keeping tile 0 first.
  const unsigned parentOrd = (packedMeta >> 22u) & 0x3ffu;
  // For Lightning-morphed Fire (ex.damage == 0 && ex.appliedCount >= 17), tile 0
  // starts at ord 2 (or 0 before any BlastWave frees lower slots). When a prior
  // BlastWave/Disenchant (s.blastPoolLeases) has freed lower slots below tile 0,
  // a spread from parentOrd >= 2 recycles ord 0 (before tile 0, no same-tick);
  // a spread from parentOrd == 0 allocates ord 1 (> 0, < 2, ticks same-tick).
  const bool isLightningFire = (ex.damage == 0 && ex.appliedCount >= 17u);
  if (isLightningFire && s.economy.originalRules &&
      &e >= s.effects.data() && &e < s.effects.data() + s.effects.size()) {
    // Exact Chaos.exe 0x0048a628 -> EffectManager::Alloc(0x0e): spawn a
    // Lightning-morphed Fire spread into the lowest free EffectManager slot
    // (avoiding reallocating s.effects while iterating) so it interleaves with
    // other effects and projectiles in exact slot order and naturally skips
    // same-tick stepping when recycling a lower slot (< parentSlot).
    const unsigned mySlot = unsigned(&e - s.effects.data());
    bool blastLeasePlugged = hasActivePe32BlastCloud(s);
    std::uint32_t pluggingOccupiedMask = 0u;
    {
      unsigned prevPlugEndTick = 0u;
      for (const auto &lease : s.blastPoolLeases) {
        if (lease.admitted < 64u)
          continue;
        unsigned firstExpireDt = 32u;
        for (unsigned dt = 0u; dt < lease.expireHistogram.size(); ++dt) {
          if (lease.expireHistogram[dt] > 0u) {
            firstExpireDt = dt;
            break;
          }
        }
        if (lease.startTick < prevPlugEndTick)
          continue; // Stacked above an earlier active cloud; does not plug low slots.
        prevPlugEndTick = lease.startTick + firstExpireDt;
        if (c.native.tick >= lease.startTick && c.native.tick < prevPlugEndTick) {
          blastLeasePlugged = true;
          pluggingOccupiedMask = lease.occupiedMaskLow32;
          break;
        }
      }
    }
    const unsigned minNewSlot =
        blastLeasePlugged
            ? std::min<unsigned>(
                  s.effects.size() > 8u ? unsigned(s.effects.size() - 8u) : 0u,
                  std::max<unsigned>(mySlot + 8u, 32u))
            : 0u;
    unsigned newSlot = UINT32_MAX;
    if (blastLeasePlugged) {
      // If a low slot strictly below mySlot OR a slot that was already occupied
      // when the plugging blast cloud started (so the cloud never plugged it,
      // e.g. an expiring ET 19 trail) has since freed, recycle it first.
      const unsigned scanLim =
          std::min<unsigned>(unsigned(s.effects.size()), std::max<unsigned>(mySlot, 32u));
      for (unsigned j = 0u; j < scanLim; ++j) {
        const bool eligible =
            (j < mySlot) || (j < 32u && ((pluggingOccupiedMask & (1u << j)) != 0u));
        if (eligible && !s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
          newSlot = j;
          break;
        }
      }
    }
    if (newSlot == UINT32_MAX) {
      for (unsigned j = minNewSlot; j < s.effects.size(); ++j) {
        if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
          newSlot = j;
          break;
        }
      }
    }
    if (newSlot == UINT32_MAX && minNewSlot > 0u) {
      for (unsigned j = 0u; j < minNewSlot && j < s.effects.size(); ++j) {
        if (!s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
          newSlot = j;
          break;
        }
      }
    }
    if (newSlot != UINT32_MAX) {
      auto &ne = s.effects[newSlot];
      const unsigned ngen = ne.generation;
      ne = {};
      ne.generation = ngen;
      increment(ne.generation);
      ne.active = true;
      ne.spell = 58u;
      cs::NativeExtendedEffect nex{};
      nex.kind = cs::NativeExtendedEffectKind::persistentZone;
      nex.source = ex.source;
      nex.target = UINT32_MAX;
      nex.owner = ex.owner;
      nex.origin = ex.origin;
      nex.aim = landed;
      nex.radius = 1u;
      nex.damage = 0;
      nex.remainingTicks = 600u;
      nex.pulseInterval = 1u;
      nex.pulseCounter = 0u;
      nex.appliedCount = 17u;
      nex.hopsRemaining = kFireBlastWaveSentinel;
      nex.resolved = false;
      nex.trailCells.push_back(landed);
      ne.extended = std::move(nex);
      unsigned landedBurnC4 = 1u;
      std::uint16_t landedKind = 0u;
      if (landed.x >= 0 && landed.x < dims.x && landed.y >= 0 &&
          landed.y < dims.y && landed.z >= 0 && landed.z < dims.z) {
        const std::size_t lIdx =
            (std::size_t(landed.z) * std::size_t(dims.y) + std::size_t(landed.y)) *
                std::size_t(dims.x) +
            std::size_t(landed.x);
        if (lIdx < c.native.cells.size()) {
          landedKind = c.native.cells[lIdx].kind;
          landedBurnC4 = std::max(1u, terrainBurnTimeC4(profile, landedKind));
        }
      }
      if (landedKind != 0u) {
        const auto fk = makeFireTileKey(newSlot, ne.generation, landed);
        if (s.fireTileSpawnKinds.size() < 4096u ||
            s.fireTileSpawnKinds.find(fk) != s.fireTileSpawnKinds.end()) {
          s.fireTileSpawnKinds[fk] = landedKind;
        }
      }
      const bool ticksSameTick = newSlot > mySlot;
      const unsigned tileBirth =
          (ticksSameTick && c.native.tick > 0u) ? (c.native.tick - 1u) : c.native.tick;
      ne.placement.parameters[0] =
          (tileBirth & 0x7ffu) |
          ((std::min(landedBurnC4, 0x7ffu) & 0x7ffu) << 11u);
      setFireTileBirthTickAt(ne, 0u, tileBirth);
      if (s.economy.originalRules) {
        const unsigned fireOrd =
            allocatePe32FireClusterOrd(s, c.native.tick, 2u, &c.native.projectiles);
        if (fireOrd > 0u)
          ne.placement.parameters[kPe32FireClusterOrdParam] = fireOrd;
      }
      if (landed.z + 1 < dims.z) {
        const std::size_t aboveIdx =
            (std::size_t(landed.z + 1) * std::size_t(dims.y) + std::size_t(landed.y)) *
                std::size_t(dims.x) +
            std::size_t(landed.x);
        if (aboveIdx < c.native.cells.size() && c.native.cells[aboveIdx].occupant != 0xffffu) {
          const unsigned occSlot = unsigned(c.native.cells[aboveIdx].occupant - 1u);
          if (occSlot < c.world.creatures.size())
            igniteActorFromFireTile(c, profile, c.world.creatures[occSlot], ex.owner);
        }
      }
      return;
    }
  }
  const bool recycleLowerSlot =
      isLightningFire && !s.blastPoolLeases.empty() && parentOrd != 0u;
  bool blastWavePluggedLowSlots = false;
  bool recycledPreClusterLowSlot = false;
  unsigned recycledPostLeaseOrd = 0u;
  unsigned pluggedMinOrd = (ex.appliedCount >= 16u) ? 1u : 2u;
  if (!isLightningFire && ex.trailCells.size() > 1u && s.preClusterLowSlotCredits > 0u) {
    --s.preClusterLowSlotCredits;
    recycledPreClusterLowSlot = true;
  } else if (!isLightningFire && ex.trailCells.size() > 1u) {
    // Exact Chaos.exe EffectManager::Alloc: when an active BlastWave detonated
    // before any of its ET 45 slots begin expiring, its ET 44/45 cloud fills all
    // lower free slots. Any Fire tile freed AFTER lease.startTick leaves a fresh
    // hole below the blast tail that EffectManager::Alloc recycles first (lowest ord).
    for (auto &lease : s.blastPoolLeases) {
      if (lease.admitted < 64u || lease.startTick >= c.native.tick)
        continue;
      unsigned firstExpireDt = 32u;
      for (unsigned dt = 0u; dt < lease.expireHistogram.size(); ++dt) {
        if (lease.expireHistogram[dt] > 0u) {
          firstExpireDt = dt;
          break;
        }
      }
      if (c.native.tick < lease.startTick + firstExpireDt) {
        if (!lease.freedFireOrds.empty()) {
          auto minIt = std::min_element(lease.freedFireOrds.begin(),
                                        lease.freedFireOrds.end());
          recycledPostLeaseOrd = *minIt;
          lease.freedFireOrds.erase(minIt);
          break;
        }
        if (lease.admitted >= 512u) {
          if (lease.lowSlotCredits > 0u) {
            --lease.lowSlotCredits;
            recycledPreClusterLowSlot = true;
          } else {
            blastWavePluggedLowSlots = true;
          }
          break;
        }
        pluggedMinOrd = std::max(
            pluggedMinOrd,
            std::min(1000u, unsigned(ex.trailCells.size()) + lease.admitted));
      }
    }
  }
  bool ticksSameTick =
      (!recycleLowerSlot &&
       ((parentOrd == 0u && (ex.trailCells.size() == 1u || isLightningFire)) ||
        isLightningFire)) ||
      blastWavePluggedLowSlots;
  bool lowerSlotAppend = false;
  unsigned appendCeilingOrd = 0u;
  unsigned spreadSlotOrd = 0u;
  if (isLightningFire) {
    if (recycleLowerSlot)
      spreadSlotOrd = 0u;
    else
      spreadSlotOrd = unsigned(ex.trailCells.size() + pendingNewTiles.size()) + 2u;
  } else if (recycledPostLeaseOrd > 0u) {
    spreadSlotOrd = recycledPostLeaseOrd;
  } else if (recycledPreClusterLowSlot) {
    spreadSlotOrd = 0u;
  } else if (blastWavePluggedLowSlots) {
    unsigned maxOrd = 500u;
    for (std::size_t ei = 0u; ei < ex.trailCells.size(); ++ei)
      maxOrd = std::max(maxOrd, (fireTileMetaAt(e, ei) >> 22u) & 0x3ffu);
    for (const auto &pt : pendingNewTiles)
      maxOrd = std::max(maxOrd, pt.slotOrd);
    spreadSlotOrd = std::min(1022u, maxOrd + 1u);
  } else {
    spreadSlotOrd = ticksSameTick ? 1u : 0u;
    if (!ticksSameTick && ex.trailCells.size() > 1u) {
      // Exact Chaos.exe 0x0048dc0f -> 0x0049f5c0: when ET 6 detonated with no
      // free slots below it (ex.radius == 0), ET 44 allocated into ord 1+ and
      // ET 6 freed ord 0 (slot 125). When ex.radius > 0 and the Fire BlastWave
      // finishes (ex.appliedCount >= 16), those ex.radius + 1 lower slots below
      // ord 1 are also free again for EffectManager::Alloc to recycle first.
      const unsigned lowerOrdCeiling = std::max(1u, ex.pulseInterval);
      bool ordZeroFree = false;
      bool foundLowerHole = false;
      unsigned freeLowerOrd = 0u;
      const unsigned slotCap =
          (ex.appliedCount >= 16u && &e >= s.effects.data() &&
           &e < s.effects.data() + s.effects.size())
              ? unsigned(&e - s.effects.data())
              : 0u;
      const unsigned priorBlastLowSlots =
          (!hasActivePe32BlastCloud(s) && ex.appliedCount >= 16u) ? e.placement.units[1] : 0u;
      const unsigned lowerSlotCapacity =
          ((ex.radius == 0u) ? std::max(1u, slotCap)
                             : (ex.appliedCount >= 16u ? std::max(ex.radius, slotCap) : 0u)) +
          priorBlastLowSlots;
      if (s.economy.originalRules && lowerSlotCapacity > 0u && pluggedMinOrd <= 2u) {
        unsigned usedLower = 0u;
        for (std::size_t ei = 0u; ei < ex.trailCells.size(); ++ei) {
          if (((fireTileMetaAt(e, ei) >> 22u) & 0x3ffu) < lowerOrdCeiling)
            ++usedLower;
        }
        usedLower = std::max(usedLower, e.placement.units[0]);
        for (const auto &pt : pendingNewTiles) {
          if (pt.slotOrd < lowerOrdCeiling)
            ++usedLower;
        }
        for (const auto &ef : s.effects) {
          if (ef.active && &ef != &e &&
              (ef.placement.parameters[kPe32FireClusterOrdParam] == 1023u ||
               (ef.placement.parameters[kPe32FireClusterOrdParam] > 0u &&
                ef.placement.parameters[kPe32FireClusterOrdParam] < lowerOrdCeiling) ||
               ((ex.radius > 0u || slotCap > 0u) && &ef < &e))) {
            ++usedLower;
          }
        }
        for (const auto &pr : c.native.projectiles) {
          if (pr.active &&
              pr.placement.parameters[kPe32ProjectileFireClusterOrdParam] > 0u &&
              pr.placement.parameters[kPe32ProjectileFireClusterOrdParam] <= lowerOrdCeiling) {
            ++usedLower;
          }
        }
        for (unsigned popAlloc : s.popEffectAllocTick) {
          if (popAlloc != 0u)
            ++usedLower;
        }
        ordZeroFree = usedLower < lowerSlotCapacity;
        if (ordZeroFree && lowerOrdCeiling > 1u) {
          for (unsigned lo = 0u; lo < lowerOrdCeiling; ++lo) {
            bool taken = false;
            for (std::size_t ei = 0u; ei < ex.trailCells.size(); ++ei) {
              if (((fireTileMetaAt(e, ei) >> 22u) & 0x3ffu) == lo) {
                taken = true;
                break;
              }
            }
            if (!taken) {
              for (const auto &pt : pendingNewTiles) {
                if (pt.slotOrd == lo) {
                  taken = true;
                  break;
                }
              }
            }
            if (!taken) {
              freeLowerOrd = lo;
              foundLowerHole = true;
              break;
            }
          }
        }
      }
      if (ordZeroFree) {
        if (!foundLowerHole && parentOrd < lowerOrdCeiling) {
          // Exact Chaos.exe EffectManager::Alloc: all lower slots 0..lowerOrdCeiling-1
          // are occupied, so the new spread appends at lowerOrdCeiling (> parentOrd,
          // < BlastWave root) and ticks on this SAME tick right before BlastWave root.
          lowerSlotAppend = true;
          appendCeilingOrd = lowerOrdCeiling;
          ticksSameTick = true;
        }
        // Exact Chaos.exe EffectManager::Alloc: when this Fire cluster detonated
        // above a prior BlastWave cloud (priorBlastLowSlots > 0) and later
        // bombardments (fireOrd == 1023u) occupy freed low slots in s.effects,
        // a Fire spread recycling a free s.effects slot strictly BEFORE a higher
        // 1023u bombardment interleaves between those bombardments in exact
        // EffectManager slot order (e.g. slot 126 Meteor1 < slot 128 Fire < slot 129 Meteor2).
        if (s.economy.originalRules && priorBlastLowSlots > 0u &&
            &e >= s.effects.data() && &e < s.effects.data() + s.effects.size()) {
          const unsigned mySlot = unsigned(&e - s.effects.data());
          unsigned maxLowBombardSlot = 0u;
          bool hasLowBombard = false;
          for (unsigned j = 0u; j < s.effects.size(); ++j) {
            const auto &ef = s.effects[j];
            if (ef.active && ef.extended &&
                ef.extended->kind == cs::NativeExtendedEffectKind::bombardment &&
                ef.placement.parameters[kPe32FireClusterOrdParam] == 1023u) {
              hasLowBombard = true;
              maxLowBombardSlot = std::max(maxLowBombardSlot, j);
            }
          }
          if (hasLowBombard) {
            unsigned freeSlot = UINT32_MAX;
            for (unsigned j = 0u; j < maxLowBombardSlot; ++j) {
              if (j != mySlot && !s.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
                freeSlot = j;
                break;
              }
            }
            if (freeSlot != UINT32_MAX) {
              auto &ne = s.effects[freeSlot];
              const unsigned ngen = ne.generation;
              ne = {};
              ne.generation = ngen;
              increment(ne.generation);
              ne.active = true;
              ne.spell = 58u;
              cs::NativeExtendedEffect nex{};
              nex.kind = cs::NativeExtendedEffectKind::persistentZone;
              nex.source = ex.source;
              nex.target = UINT32_MAX;
              nex.owner = ex.owner;
              nex.origin = ex.origin;
              nex.aim = landed;
              nex.radius = 1u;
              nex.damage = 0;
              nex.remainingTicks = 600u;
              nex.pulseInterval = 1u;
              nex.pulseCounter = 0u;
              nex.appliedCount = 17u;
              nex.hopsRemaining = kFireBlastWaveSentinel;
              nex.resolved = false;
              nex.trailCells.push_back(landed);
              ne.extended = std::move(nex);
              unsigned landedBurnC4 = 1u;
              std::uint16_t landedKind = 0u;
              if (landed.x >= 0 && landed.x < dims.x && landed.y >= 0 &&
                  landed.y < dims.y && landed.z >= 0 && landed.z < dims.z) {
                const std::size_t lIdx =
                    (std::size_t(landed.z) * std::size_t(dims.y) + std::size_t(landed.y)) *
                        std::size_t(dims.x) +
                    std::size_t(landed.x);
                if (lIdx < c.native.cells.size()) {
                  landedKind = c.native.cells[lIdx].kind;
                  landedBurnC4 = std::max(1u, terrainBurnTimeC4(profile, landedKind));
                }
              }
              if (landedKind != 0u) {
                const auto fk = makeFireTileKey(freeSlot, ne.generation, landed);
                if (s.fireTileSpawnKinds.size() < 4096u ||
                    s.fireTileSpawnKinds.find(fk) != s.fireTileSpawnKinds.end()) {
                  s.fireTileSpawnKinds[fk] = landedKind;
                }
              }
              ne.placement.parameters[0] =
                  (c.native.tick & 0x7ffu) |
                  ((std::min(landedBurnC4, 0x7ffu) & 0x7ffu) << 11u);
              setFireTileBirthTickAt(ne, 0u, c.native.tick);
              ne.placement.parameters[kPe32FireClusterOrdParam] = 1023u;
              if (landed.z + 1 < dims.z) {
                const std::size_t aboveIdx =
                    (std::size_t(landed.z + 1) * std::size_t(dims.y) + std::size_t(landed.y)) *
                        std::size_t(dims.x) +
                    std::size_t(landed.x);
                if (aboveIdx < c.native.cells.size() &&
                    c.native.cells[aboveIdx].occupant != 0xffffu) {
                  const unsigned occSlot = unsigned(c.native.cells[aboveIdx].occupant - 1u);
                  if (occSlot < c.world.creatures.size())
                    igniteActorFromFireTile(c, profile, c.world.creatures[occSlot], ex.owner);
                }
              }
              return;
            }
          }
        }
        spreadSlotOrd = freeLowerOrd;
      } else {
        unsigned searchMin = pluggedMinOrd;
        unsigned holeOrd = 0u;
        for (unsigned attempt = 0u; attempt < 32u; ++attempt) {
          const unsigned cand = allocatePe32FireClusterOrd(
              s, c.native.tick, searchMin, &c.native.projectiles, parentOrd);
          if (cand == 0u)
            break;
          const bool takenPending = std::any_of(
              pendingNewTiles.begin(), pendingNewTiles.end(),
              [cand](const PendingFireTile &pt) { return pt.slotOrd == cand; });
          const bool takenProj = std::any_of(
              c.native.projectiles.begin(), c.native.projectiles.end(),
              [cand](const auto &pr) {
                return pr.active &&
                       pr.placement.parameters[kPe32ProjectileFireClusterOrdParam] == cand + 1u;
              });
          if (!takenPending && !takenProj) {
            holeOrd = cand;
            break;
          }
          searchMin = cand + 1u;
        }
        spreadSlotOrd = holeOrd > 0u ? holeOrd : 1u;
      }
    }
  }
  if (!ticksSameTick && !isLightningFire && !recycledPreClusterLowSlot &&
      spreadSlotOrd > parentOrd) {
    ticksSameTick = true;
  }
  pendingNewTiles.push_back(
      {landed, spreadSlotOrd, true, ticksSameTick, false, lowerSlotAppend, appendCeilingOrd});
}

void applyClusterFireBurnDamage(cs::Continuation &c, const Profile &profile,
                                const cs::NativeConsequences &fx,
                                cs::NativeWizardState &s,
                                const cs::NativeExtendedEffect &ex, m::Cell fc) {
  const auto dims = c.world.dimensions;
  const std::size_t aboveIdx =
      (std::size_t(fc.z + 1) * std::size_t(dims.y) + std::size_t(fc.y)) * std::size_t(dims.x) +
      std::size_t(fc.x);
  if (aboveIdx >= c.native.cells.size() || c.native.cells[aboveIdx].occupant == 0xffffu)
    return;
  const unsigned occSlot = unsigned(c.native.cells[aboveIdx].occupant - 1u);
  if (occSlot >= c.world.creatures.size())
    return;
  auto &victim = c.world.creatures[occSlot];
  if (!living(victim) || isTargetMagicImmune(c, victim.ai.slot))
    return;
  // Exact Chaos.exe 0x0048db4c..0x0048dc05: always use CreatureDef[species].FireDamage
  // directly (0 means fire-immune, e.g. Wraith species 13).
  const int fallbackFireDmg =
      victim.ai.type < profile.native.types.size() ? 0 : 10;
  const int fireDmg = game::pe32ResolveFireTileDamage(
      targetFireDamage(profile, victim), victim.protection8c9 > 0, fallbackFireDmg);
  if (fireDmg > 0) {
    fx.damage(victim, fireDmg, int(ex.owner), ex.source);
    increment(s.impacts);
  }
}

bool advanceFallingClusterFireTile(cs::Continuation &c, const Profile &profile,
                                   cs::NativeWizardState &s, unsigned slotIdx,
                                   cs::NativeWizardEffect &e, std::size_t k,
                                   m::Cell fc, unsigned packedMeta) {
  // Exact 0x004ec8b0 -> 0x00499d75 -> 0x00488bd0 -> 0x0049a16b:
  // If supporting terrain at fc collapsed to air (cell.kind == 0), this
  // ET 14 Fire tile falls under gravity (1 fineZ/tick^2), re-validating
  // via 0x0048a770 on landing (or destroying if waterline / invalid).
  const auto dims = c.world.dimensions;
  if (fc.x < 0 || fc.x >= dims.x || fc.y < 0 || fc.y >= dims.y ||
      fc.z < 0 || fc.z >= dims.z) {
    return true;
  }
  const std::uint64_t fKey =
      (std::uint64_t(slotIdx & 0xffu) << 40u) |
      (std::uint64_t(e.generation & 0xffffu) << 24u) |
      (std::uint64_t(fc.x & 0xff) << 16u) |
      (std::uint64_t(fc.y & 0xff) << 8u) |
      std::uint64_t(fc.z & 0xff);
  auto it = s.fallingFireTiles.find(fKey);
  if (it == s.fallingFireTiles.end()) {
    if (s.economy.originalRules)
      return true;
    const std::size_t fIdx =
        (std::size_t(fc.z) * std::size_t(dims.y) + std::size_t(fc.y)) *
            std::size_t(dims.x) +
        std::size_t(fc.x);
    if (fIdx >= c.native.cells.size() || c.native.cells[fIdx].kind != 0u)
      return true;
    it = s.fallingFireTiles.emplace(fKey, std::make_pair(fc.z * 16, 0u)).first;
  }
  int &fineZ = it->second.first;
  const unsigned steps = it->second.second++;
  int curZ = fineZ >> 4;
  int cachedQz = -1;
  int hitKind = 0; // 0=still falling, 1=landed solid, 2=water/OOB
  for (unsigned st = 0u; st < steps; ++st) {
    --fineZ;
    if (fineZ < 0) {
      hitKind = 2;
      break;
    }
    const int nz = fineZ >> 4;
    if (nz != curZ) {
      curZ = nz;
      if (curZ < static_cast<int>(profile.waterLevel)) {
        hitKind = 2;
        break;
      }
    }
    const int qz = (fineZ >> 2) & 3;
    if (qz != cachedQz) {
      cachedQz = qz;
      if (curZ >= 0 && curZ < dims.z) {
        const std::size_t cIdx =
            (std::size_t(curZ) * std::size_t(dims.y) + std::size_t(fc.y)) *
                std::size_t(dims.x) +
            std::size_t(fc.x);
        if (cIdx < c.native.cells.size() && c.native.cells[cIdx].kind != 0u) {
          const unsigned ck = c.native.cells[cIdx].kind;
          bool solid = true;
          if (ck < profile.native.terrain.size()) {
            const auto *mask = reinterpret_cast<const game::Pe32VoxelMask32 *>(
                profile.native.terrain[ck].unknown_00.data());
            solid = game::pe32IsTerrainVoxelSolid(*mask, 4, 4, qz);
          }
          if (solid || (c.native.cells[cIdx].flags & 0x4000u) != 0u) {
            hitKind = 1;
            break;
          }
        }
      }
    }
  }
  if (hitKind == 2) {
    s.fallingFireTiles.erase(fKey);
    return false;
  }
  if (hitKind == 1) {
    s.fallingFireTiles.erase(fKey);
    auto probePlace = [&](std::int32_t x, std::int32_t y, std::int32_t z) {
      return probeFirePlacementCell(c, profile, x, y, z);
    };
    const auto res = game::pe32ValidateAndDropFirePlacement(
        {fc.x, fc.y, curZ}, {dims.x, dims.y, dims.z},
        static_cast<std::int32_t>(profile.waterLevel), probePlace);
    if (!res.valid)
      return false;
    const m::Cell landed{res.landedCell.x, res.landedCell.y, res.landedCell.z};
    markFireCellHazardFlags(c, profile, landed);
    e.extended->trailCells[k] = landed;
    const std::size_t lIdx =
        (std::size_t(landed.z) * std::size_t(dims.y) + std::size_t(landed.y)) *
            std::size_t(dims.x) +
        std::size_t(landed.x);
    const std::uint16_t landedKind =
        lIdx < c.native.cells.size() ? c.native.cells[lIdx].kind : 0u;
    const unsigned lBurn =
        landedKind != 0u ? std::max(1u, terrainBurnTimeC4(profile, landedKind)) : 1u;
    s.fireTileSpawnKinds.erase(fKey);
    if (landedKind != 0u) {
      const auto nfk = makeFireTileKey(slotIdx, e.generation, landed);
      if (s.fireTileSpawnKinds.size() < 4096u ||
          s.fireTileSpawnKinds.find(nfk) != s.fireTileSpawnKinds.end()) {
        s.fireTileSpawnKinds[nfk] = landedKind;
      }
    }
    const unsigned prevSlotOrd = (packedMeta >> 22u) & 0x3ffu;
    setFireTileMetaAt(
        e, k,
        (c.native.tick & 0x7ffu) |
            ((std::min(lBurn, 0x7ffu) & 0x7ffu) << 11u) |
            ((prevSlotOrd & 0x3ffu) << 22u));
    setFireTileBirthTickAt(e, k, c.native.tick);
  }
  return true;
}

void advanceFireBlastWaveRingSchedule(cs::Continuation &c, const Profile &profile,
                                      cs::NativeWizardState &s, unsigned slotIdx,
                                      const cs::NativeWizardEffect &e,
                                      const cs::NativeExtendedEffect &ex,
                                      bool wrapToroidal,
                                      std::vector<PendingFireTile> &pendingNewTiles) {
  // Advance the delayed BlastWave ring schedule (elapsed = 10..16) in exact
  // Chaos.exe 0x00605908 (MSVC6 qsort) slot order so in-place ET 44 -> ET 45 -> ET 14
  // tiles retain their exact EffectManager iteration order.
  const auto dims = c.world.dimensions;
  const unsigned elapsed = ex.appliedCount + 1u;
  if (elapsed < 10u || elapsed > 16u)
    return;
  const std::uint64_t cKey =
      (std::uint64_t(slotIdx) << 32u) | std::uint64_t(e.generation);
  const auto occIt = s.fireClusterOccupiedOrds.find(cKey);
  const std::vector<unsigned> *occOrds =
      (occIt != s.fireClusterOccupiedOrds.end()) ? &occIt->second : nullptr;
  const unsigned admittedCap = e.placement.units[2];
  const auto wave = propagateNativeBlastWave(
      c, profile, ex.aim, std::max(1, ex.damage), std::max(1, ex.strength), true);
  const auto &msvcTable = game::pe32BlastOrderMsvcOffsets();
  unsigned blastSlot = 0u;
  for (const auto &off : msvcTable) {
    if (wave.atOffset(off.x, off.y, off.z) <= 0)
      continue;
    ++blastSlot;
    if (admittedCap > 0u && blastSlot > admittedCap)
      break;
    const int cz = ex.aim.z + off.z;
    if (cz < 0 || cz >= dims.z)
      continue;
    const int delayDist = game::pe32CreatureDistance3D(
        {0, 0, 0}, {std::abs(off.x), std::abs(off.y), std::abs(off.z) / 2}, dims.x, dims.y);
    // Exact 0x004a0455 + 0x0049cdb0: BlastWave slots allocated into free
    // EffectManager slots (< ET=6's slot) do not tick on the spawn tick,
    // delaying their ET 44 -> ET 45 -> ET 14 by +1.
    const unsigned slotDelay = (blastSlot <= ex.radius) ? 1u : 0u;
    const unsigned hitElapsed = unsigned((delayDist / 2) + 1) + 9u + slotDelay;
    if (hitElapsed != elapsed)
      continue;
    const int cx = wrapToroidal ? wrapCoord(ex.aim.x + off.x, dims.x) : (ex.aim.x + off.x);
    const int cy = wrapToroidal ? wrapCoord(ex.aim.y + off.y, dims.y) : (ex.aim.y + off.y);
    if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
      continue;
    // Exact Chaos.exe 0x0049880e..0x0049885e: ET 45 Fire BlastWave looks up
    // MapCell[cx, cy, cz].occupant (which Creature::Die clears to 0xffff on death,
    // so corpses are never ignited) and checks creature.pos == (cx, cy, cz).
    for (auto &a : c.world.creatures) {
      if (a.ai.active && a.ai.health > 0 && a.ai.position.x == cx && a.ai.position.y == cy &&
          a.ai.position.z == cz)
        igniteActorFromFireTile(c, profile, a, ex.owner);
    }
    unsigned mappedSlot = blastSlot;
    if (occOrds) {
      if (blastSlot <= ex.radius) {
        mappedSlot = 0u;
      } else {
        mappedSlot = blastSlot - ex.radius;
        for (unsigned o : *occOrds) {
          if (o <= mappedSlot)
            ++mappedSlot;
          else
            break;
        }
      }
    }
    pendingNewTiles.push_back(
        {m::Cell{cx, cy, cz}, std::min(mappedSlot, 0x3ffu), false, false});
  }
}

void compactAndCommitFireClusterTiles(cs::Continuation &c, const Profile &profile,
                                      unsigned slotIdx,
                                      cs::NativeWizardEffect &e,
                                      const std::vector<bool> &keepTile,
                                      const std::vector<PendingFireTile> &pendingNewTiles) {
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  auto probePlace = [&](std::int32_t x, std::int32_t y, std::int32_t z) {
    return probeFirePlacementCell(c, profile, x, y, z);
  };

  // Compact expired tiles before committing newly ignited tiles.
  std::size_t writeIdx = 0u;
  for (std::size_t k = 0u; k < ex.trailCells.size(); ++k) {
    const unsigned metaK = fireTileMetaAt(e, k);
    const bool cancelled = isFireTileCancelledAt(e, k);
    if (!keepTile[k] || cancelled) {
      if (c.native.wizards) {
        const auto fk = makeFireTileKey(slotIdx, e.generation, ex.trailCells[k]);
        c.native.wizards->fireTileSpawnKinds.erase(fk);
        c.native.wizards->fallingFireTiles.erase(fk);
      }
      if (c.native.wizards && c.native.wizards->economy.originalRules) {
        const unsigned freedOrd = (metaK >> 22u) & 0x3ffu;
        if (freedOrd > 0u) {
          for (auto &lease : c.native.wizards->blastPoolLeases) {
            if (lease.admitted >= 64u && c.native.tick > lease.startTick &&
                lease.freedFireOrds.size() < 1024u)
              lease.freedFireOrds.push_back(freedOrd);
          }
        }
      }
      continue;
    }
    if (writeIdx != k) {
      ex.trailCells[writeIdx] = ex.trailCells[k];
      setFireTileMetaAt(e, writeIdx, metaK);
      setFireTileBirthTickAt(e, writeIdx, fireTileBirthTickAt(e, k));
    }
    ++writeIdx;
  }
  ex.trailCells.resize(writeIdx);
  resizeFireTileMeta(e, writeIdx);

  // Commit newly ignited tiles via exact 0x0048a770 (pe32ValidateAndDropFirePlacement)
  // + 0x00495236..0x004952b0 (ignite creature occupying z+1).
  bool addedAnyTile = false;
  for (const auto &pt : pendingNewTiles) {
    if (ex.trailCells.size() >= 1024u)
      break;
    m::Cell landed = pt.cell;
    const unsigned slotOrd = pt.slotOrd;
    if (!pt.alreadyValidated) {
      const auto res = game::pe32ValidateAndDropFirePlacement(
          {pt.cell.x, pt.cell.y, pt.cell.z}, {dims.x, dims.y, dims.z},
          static_cast<std::int32_t>(profile.waterLevel), probePlace);
      if (!res.valid)
        continue;
      landed = {res.landedCell.x, res.landedCell.y, res.landedCell.z};
      markFireCellHazardFlags(c, profile, landed);
    }
    unsigned landedBurnC4 = 1u;
    std::uint16_t landedKind = 0u;
    if (landed.x >= 0 && landed.x < dims.x && landed.y >= 0 && landed.y < dims.y &&
        landed.z >= 0 && landed.z < dims.z) {
      const std::size_t lIdx =
          (std::size_t(landed.z) * std::size_t(dims.y) + std::size_t(landed.y)) *
              std::size_t(dims.x) +
          std::size_t(landed.x);
      if (lIdx < c.native.cells.size()) {
        landedKind = c.native.cells[lIdx].kind;
        landedBurnC4 = std::max(1u, terrainBurnTimeC4(profile, landedKind));
      }
    }
    if (c.native.wizards && landedKind != 0u) {
      const auto fk = makeFireTileKey(slotIdx, e.generation, landed);
      if (c.native.wizards->fireTileSpawnKinds.size() < 4096u ||
          c.native.wizards->fireTileSpawnKinds.find(fk) !=
              c.native.wizards->fireTileSpawnKinds.end()) {
        c.native.wizards->fireTileSpawnKinds[fk] = landedKind;
      }
    }
    if (pt.ticksSameTick && !pt.sameTickDrawn)
      (void)(1u + ((m::nextRandom(c.native.random) & 0x7fffffffu) % 99u));
    const std::size_t newIdx = ex.trailCells.size();
    unsigned effectiveSlotOrd = slotOrd;
    if (slotOrd == 0u && (!pt.ticksSameTick || pt.lowerSlotAppend) && pt.alreadyValidated) {
      // Recycled lower EffectManager slot ahead of existing Fire tiles:
      // EffectManager::Alloc fills free lower slots in ascending order (0, 1, ...),
      // so when ord 0 is already occupied by an earlier recycled tile, place the
      // new tile AFTER existing recycled tiles (preserving FIFO slot order) and
      // shift only BlastWave tiles above it when needed.
      const bool isLightning = (ex.damage == 0 && ex.appliedCount >= 17u);
      if (isLightning) {
        ex.pulseInterval = std::min(std::max(1u, ex.pulseInterval) + 2u, 0x3ffu);
        for (std::size_t ei = 0u; ei < ex.trailCells.size(); ++ei) {
          const unsigned meta = fireTileMetaAt(e, ei);
          const unsigned curOrd = (meta >> 22u) & 0x3ffu;
          const unsigned nextOrd = std::min(curOrd + 2u, 0x3ffu);
          setFireTileMetaAt(e, ei, (meta & 0x3fffffu) | (nextOrd << 22u));
        }
        if (c.native.wizards) {
          for (auto &other : c.native.wizards->effects) {
            if (!other.active || &other == &e)
              continue;
            const unsigned curOtherOrd = other.placement.parameters[kPe32FireClusterOrdParam];
            if (curOtherOrd > 0u) {
              other.placement.parameters[kPe32FireClusterOrdParam] =
                  std::min(curOtherOrd + 2u, 0x3ffu);
            }
          }
        }
      } else {
        // Place at exact lower-slot rank when tracking a bitmask of recycled
        // slots < mySlot (e.cure.attribution), else FIFO order (0, 1, 2, ...).
        if (e.placement.units[0] == 0u)
          e.cure.attribution = 0u;
        unsigned insertOrd = e.placement.units[0];
        if (c.native.wizards && &e >= c.native.wizards->effects.data() &&
            &e < c.native.wizards->effects.data() + c.native.wizards->effects.size()) {
          const unsigned mySlot = unsigned(&e - c.native.wizards->effects.data());
          if (mySlot > 0u && mySlot <= 32u) {
            unsigned chosenK = UINT32_MAX;
            for (unsigned k = 0u; k < mySlot; ++k) {
              if ((e.cure.attribution & (1u << k)) != 0u)
                continue;
              if (c.native.wizards->effects[k].active)
                continue;
              bool projBusy = false;
              for (const auto &pr : c.native.projectiles) {
                if (pr.active &&
                    pr.placement.parameters[kPe32ProjectileEffSlotParam] == k + 1u) {
                  projBusy = true;
                  break;
                }
              }
              if (!projBusy) {
                chosenK = k;
                break;
              }
            }
            if (chosenK < mySlot) {
              e.cure.attribution |= (1u << chosenK);
              unsigned rank = 0u;
              for (unsigned k = 0u; k < chosenK; ++k) {
                if ((e.cure.attribution & (1u << k)) != 0u)
                  ++rank;
              }
              insertOrd = rank;
            }
          }
        }
        bool insertOrdOccupied = false;
        for (std::size_t ei = 0u; ei < ex.trailCells.size(); ++ei) {
          if (((fireTileMetaAt(e, ei) >> 22u) & 0x3ffu) == insertOrd) {
            insertOrdOccupied = true;
            break;
          }
        }
        if (insertOrdOccupied) {
          ex.pulseInterval = std::min(std::max(1u, ex.pulseInterval) + 1u, 0x3ffu);
          for (std::size_t ei = 0u; ei < ex.trailCells.size(); ++ei) {
            const unsigned meta = fireTileMetaAt(e, ei);
            const unsigned curOrd = (meta >> 22u) & 0x3ffu;
            if (curOrd >= insertOrd) {
              const unsigned nextOrd = std::min(curOrd + 1u, 0x3ffu);
              setFireTileMetaAt(e, ei, (meta & 0x3fffffu) | (nextOrd << 22u));
            }
          }
          if (c.native.wizards) {
            for (auto &other : c.native.wizards->effects) {
              if (!other.active || &other == &e)
                continue;
              const unsigned curOtherOrd =
                  other.placement.parameters[kPe32FireClusterOrdParam];
              if (curOtherOrd > 0u && curOtherOrd >= insertOrd) {
                other.placement.parameters[kPe32FireClusterOrdParam] =
                    std::min(curOtherOrd + 1u, 0x3ffu);
              }
            }
          }
        }
        effectiveSlotOrd = insertOrd;
        ++e.placement.units[0];
      }
    }
    ex.trailCells.push_back(landed);
    // Pack birthTick [0..10], spawn-time burnC4 [11..21], blastSlot [22..31].
    // When a spread tile already ticked on c.native.tick (higher EffectManager slot),
    // record birthTick = c.native.tick - 1 so its spread/damage age matches Chaos.exe.
    const unsigned tileBirth =
        (pt.ticksSameTick && c.native.tick > 0u) ? (c.native.tick - 1u) : c.native.tick;
    setFireTileMetaAt(
        e, newIdx,
        (tileBirth & 0x7ffu) |
            ((std::min(landedBurnC4, 0x7ffu) & 0x7ffu) << 11u) |
            ((std::min(effectiveSlotOrd, 0x3ffu) & 0x3ffu) << 22u));
    setFireTileBirthTickAt(e, newIdx, tileBirth);
    addedAnyTile = true;
    if (landed.z + 1 < dims.z) {
      const std::size_t aboveIdx =
          (std::size_t(landed.z + 1) * std::size_t(dims.y) + std::size_t(landed.y)) *
              std::size_t(dims.x) +
          std::size_t(landed.x);
      if (aboveIdx < c.native.cells.size() && c.native.cells[aboveIdx].occupant != 0xffffu) {
        const unsigned occSlot = unsigned(c.native.cells[aboveIdx].occupant - 1u);
        if (occSlot < c.world.creatures.size())
          igniteActorFromFireTile(c, profile, c.world.creatures[occSlot], ex.owner);
      }
    }
  }
  if (addedAnyTile && ex.trailCells.size() > 1u) {
    // Keep active tiles sorted by EffectManager slot order (upper 10 bits of parameters[k]).
    struct OrderedFireTile {
      m::Cell cell;
      unsigned meta;
      unsigned birthTick;
    };
    std::vector<OrderedFireTile> ordered;
    ordered.reserve(ex.trailCells.size());
    for (std::size_t k = 0u; k < ex.trailCells.size(); ++k)
      ordered.push_back({ex.trailCells[k], fireTileMetaAt(e, k), fireTileBirthTickAt(e, k)});
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const auto &a, const auto &b) {
                       return (a.meta >> 22u) < (b.meta >> 22u);
                     });
    for (std::size_t k = 0u; k < ordered.size(); ++k) {
      ex.trailCells[k] = ordered[k].cell;
      setFireTileMetaAt(e, k, ordered[k].meta);
      setFireTileBirthTickAt(e, k, ordered[k].birthTick);
    }
  }
}

void tickFireBlastWaveCluster(cs::Continuation &c, const Profile &profile,
                              m::OwnedCreatureCommands &commands, const cs::NativeConsequences &fx,
                              cs::NativeWizardState &s, const Pe32SpellDescriptor &desc,
                              unsigned slotIdx, cs::NativeWizardEffect &e,
                              std::vector<bool> *alreadyTicked = nullptr,
                              const std::function<void(unsigned)> *stepProjectilesAtSlot = nullptr,
                              const std::function<void(unsigned)> *stepSummonThrowAtSlot = nullptr) {
  // Exact Chaos.exe 0x0048dc0f -> 0x0049f5c0 -> 0x004a02e0 -> 0x00498779..0x00498892
  // + 0x00497e89..0x00497f30:
  // Multi-tile SPELL_58 Fire BlastWave cluster housed in a single effect slot
  // (ex.trailCells[k] = active ground Fire tile, e.placement.parameters[k] = birthTick).
  auto &ex = *e.extended;
  if (ex.pulseCounter > 0u) {
    --ex.pulseCounter;
    return;
  }
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty();
  const int spreadStr = spellMetaFor(s, 58u).strength;
  const unsigned spreadPeriod = unsigned(spreadStr > 0 ? spreadStr : 25);
  const unsigned data1 = unsigned(std::max<std::int32_t>(1, profile.pe32StatusTick.spell58FireData1));
  std::vector<PendingFireTile> pendingNewTiles;
  std::vector<unsigned> pendingSpreadOrds;
  struct PendingSpreadOrdsGuard {
    const std::vector<unsigned> *prev;
    const cs::NativeWizardEffect *prevCluster;
    PendingSpreadOrdsGuard(const std::vector<unsigned> *cur,
                           const cs::NativeWizardEffect *cluster)
        : prev(gActivePendingFireSpreadOrds),
          prevCluster(gActiveTickingFireCluster) {
      gActivePendingFireSpreadOrds = cur;
      gActiveTickingFireCluster = cluster;
    }
    ~PendingSpreadOrdsGuard() {
      gActivePendingFireSpreadOrds = prev;
      gActiveTickingFireCluster = prevCluster;
    }
  } pendingOrdsGuard(&pendingSpreadOrds, &e);

  // 1. Tick all currently live ground Fire tiles (born before c.native.tick),
  //    interleaving any deferred earlier Fire effects (e.g. early-cast
  //    Lightning Fire at EffectManager slot 2) at their exact reused-slot rank,
  //    and any pre-existing higher-slot Gooey Blobs that sit between Fire's
  //    recycled lower-slot tile(s) and its higher-slot BlastWave tiles.
  const auto deferredEarlyFires =
      collectDeferredEarlyFires(s, slotIdx, e, alreadyTicked);
  unsigned floorSortOrd = 0u;
  unsigned floorSlot = 0u;
  auto tickInterleavedBlobsBeforeOrd = [&](auto getCurFireOrd) {
    if (!alreadyTicked || !s.economy.originalRules ||
        isDeferredEarlyLightningFire(e) || ex.damage <= 0 || ex.trailCells.empty())
      return;
    for (std::size_t guard = 0u; guard < s.effects.size(); ++guard) {
      const unsigned curFireOrd = getCurFireOrd();
      unsigned bestSlot = UINT32_MAX;
      unsigned bestSortOrd = curFireOrd;
      for (unsigned j = 0u; j < s.effects.size() && j < alreadyTicked->size(); ++j) {
        if (j == slotIdx || (*alreadyTicked)[j])
          continue;
        const auto &other = s.effects[j];
        if (!other.active || !other.extended)
          continue;
        const bool isGooey =
            j > slotIdx && other.spell == 33u &&
            other.extended->kind == cs::NativeExtendedEffectKind::persistentZone;
        const bool isBombard =
            other.extended->kind == cs::NativeExtendedEffectKind::bombardment &&
            other.placement.parameters[kPe32FireClusterOrdParam] > 0u;
        const bool isTotem =
            other.extended->kind == cs::NativeExtendedEffectKind::totem &&
            other.placement.parameters[kPe32FireClusterOrdParam] > 0u;
        const bool isTornado =
            other.spell == 75u &&
            (other.extended->kind == cs::NativeExtendedEffectKind::persistentZone ||
             other.extended->kind == cs::NativeExtendedEffectKind::castDelivery) &&
            other.placement.parameters[kPe32FireClusterOrdParam] > 0u;
        const bool isTangleVine =
            (other.spell == 35u || other.spell == 65u || other.spell == 68u) &&
            (other.extended->kind == cs::NativeExtendedEffectKind::persistentZone ||
             other.extended->kind == cs::NativeExtendedEffectKind::castDelivery) &&
            other.placement.parameters[kPe32FireClusterOrdParam] > 0u;
        const bool isSummonThrow =
            stepSummonThrowAtSlot && *stepSummonThrowAtSlot &&
            other.extended->kind == cs::NativeExtendedEffectKind::summonThrow &&
            other.placement.parameters[kPe32FireClusterOrdParam] > 0u;
        const bool isInterleavedSingleFire =
            other.spell == 58u && other.extended->damage == 0 &&
            other.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
            other.placement.parameters[kPe32FireClusterOrdParam] > 0u;
        const bool isChainLightning =
            other.spell == 87u &&
            other.extended->kind == cs::NativeExtendedEffectKind::lightning &&
            other.placement.parameters[kPe32FireClusterOrdParam] > 0u;
        if (!(isGooey || isBombard || isTotem || isTornado || isTangleVine ||
              isSummonThrow || isInterleavedSingleFire || isChainLightning))
          continue;
        const unsigned ord = other.placement.parameters[kPe32FireClusterOrdParam];
        const unsigned sortOrd =
            (ord == 1023u) ? 0u : (ord > 0u ? ord : (ex.radius + 1u));
        if (sortOrd < floorSortOrd ||
            (sortOrd == floorSortOrd && j < floorSlot))
          continue;
        if (sortOrd < bestSortOrd ||
            (sortOrd == bestSortOrd && j < bestSlot)) {
          bestSortOrd = sortOrd;
          bestSlot = j;
        }
      }
      if (bestSlot == UINT32_MAX)
        break;
      floorSortOrd = bestSortOrd;
      floorSlot = bestSlot + 1u;
      (*alreadyTicked)[bestSlot] = true;
      if (bestSlot < s.effects.size() && s.effects[bestSlot].active &&
          s.effects[bestSlot].extended) {
        const auto &bDesc = pe32SpellDescriptor(s.effects[bestSlot].spell);
        if (s.effects[bestSlot].extended->kind == cs::NativeExtendedEffectKind::summonThrow &&
            stepSummonThrowAtSlot && *stepSummonThrowAtSlot)
          (*stepSummonThrowAtSlot)(bestSlot);
        else if (s.effects[bestSlot].extended->kind == cs::NativeExtendedEffectKind::castDelivery)
          tickCastDeliveryEffect(c, profile, commands, fx, s, bDesc, bestSlot,
                                 s.effects[bestSlot]);
        else if (s.effects[bestSlot].extended->kind == cs::NativeExtendedEffectKind::bombardment)
          tickBombardmentEffect(c, profile, fx, s, bDesc, bestSlot, s.effects[bestSlot]);
        else if (s.effects[bestSlot].extended->kind == cs::NativeExtendedEffectKind::lightning) {
          const bool wasChain87 = (s.effects[bestSlot].spell == 87u);
          tickLightningEffect(c, profile, fx, s, bDesc, s.effects[bestSlot]);
          if (wasChain87 && !s.effects[bestSlot].active) {
            // If Chain Lightning hopped into a recycled slot < bestSlot (but > slotIdx),
            // mark it alreadyTicked so the outer EffectManager loop does not double-tick it.
            for (unsigned h = 0u; h < bestSlot && h < s.effects.size() && h < alreadyTicked->size(); ++h) {
              if (s.effects[h].active && s.effects[h].spell == 87u && s.effects[h].extended &&
                  s.effects[h].extended->kind == cs::NativeExtendedEffectKind::lightning &&
                  s.effects[h].placement.parameters[59] == c.native.tick) {
                (*alreadyTicked)[h] = true;
              }
            }
          }
        }
        else if (s.effects[bestSlot].extended->kind == cs::NativeExtendedEffectKind::totem) {
          tickTotemEffect(c, profile, commands, fx, s, bDesc, bestSlot, s.effects[bestSlot]);
          // If this deferred totem (e.g. Totem of Life / Guardian deferred to the
          // Fire cluster slot) spawned a same-tick ET 42/46 bolt into a slot < slotIdx
          // that the outer EffectManager loop already passed, tick it now so it hits
          // on the spawn tick just as Chaos.exe's higher-slot totem bolt does.
          for (unsigned h = 0u; h < slotIdx && h < s.effects.size(); ++h) {
            auto &be = s.effects[h];
            if (be.active && be.extended &&
                be.extended->kind == cs::NativeExtendedEffectKind::castDelivery &&
                be.placement.active &&
                (be.placement.type == 0x2au || be.placement.type == 0x2eu) &&
                be.extended->pulseInterval == 1u && be.extended->pulseCounter == 0u) {
              tickCastDeliveryEffect(c, profile, commands, fx, s,
                                     pe32SpellDescriptor(be.spell), h, be);
              if (alreadyTicked && h < alreadyTicked->size())
                (*alreadyTicked)[h] = true;
            }
          }
        }
        else
          tickPersistentZoneEffect(c, profile, commands, fx, s, bDesc, bestSlot,
                                   s.effects[bestSlot], nullptr);
        if (!s.effects[bestSlot].active)
          (*alreadyTicked)[bestSlot] = false;
      }
    }
  };
  auto tickDeferredFire = [&](unsigned defSlot) {
    if (alreadyTicked && defSlot < alreadyTicked->size())
      (*alreadyTicked)[defSlot] = true;
    auto &fe = s.effects[defSlot];
    if (!fe.active || !fe.extended)
      return;
    if (fe.extended->hopsRemaining == kFireBlastWaveSentinel)
      tickFireBlastWaveCluster(c, profile, commands, fx, s, desc, defSlot, fe);
    else
      tickSingleFireTileEffect(c, profile, commands, fx, s, desc, fe, true);
  };
  std::vector<bool> deferredTicked(deferredEarlyFires.size(), false);

  // Collect any concurrent non-deferred Fire BlastWave clusters whose tiles
  // recycled EffectManager slots overlapping this cluster, so all live ET 14
  // tiles tick in exact ascending Chaos.exe EffectManager slot order.
  std::vector<unsigned> mergedSlots{slotIdx};
  if (alreadyTicked && s.economy.originalRules && !isDeferredEarlyLightningFire(e) &&
      ex.damage > 0 && !ex.trailCells.empty()) {
    unsigned maxPrimaryOrd = 0u;
    for (std::size_t k = 0u; k < ex.trailCells.size(); ++k) {
      const unsigned ord = (fireTileMetaAt(e, k) >> 22u) & 0x3ffu;
      if (ord > maxPrimaryOrd)
        maxPrimaryOrd = ord;
    }
    for (unsigned j = slotIdx + 1u; j < s.effects.size() && j < alreadyTicked->size(); ++j) {
      if ((*alreadyTicked)[j])
        continue;
      const auto &other = s.effects[j];
      if (!other.active || !other.extended || other.spell != 58u)
        continue;
      const auto &oex = *other.extended;
      if (oex.kind != cs::NativeExtendedEffectKind::persistentZone ||
          oex.hopsRemaining != kFireBlastWaveSentinel ||
          oex.pulseCounter > 0u || oex.damage <= 0 ||
          isDeferredEarlyLightningFire(other) || oex.trailCells.empty()) {
        continue;
      }
      unsigned minOtherOrd = UINT32_MAX;
      for (std::size_t k = 0u; k < oex.trailCells.size(); ++k) {
        const unsigned ord = (fireTileMetaAt(other, k) >> 22u) & 0x3ffu;
        if (ord > 0u && ord < minOtherOrd)
          minOtherOrd = ord;
      }
      if (minOtherOrd < maxPrimaryOrd) {
        (*alreadyTicked)[j] = true;
        mergedSlots.push_back(j);
      }
    }
  }
  struct MergedClusterState {
    unsigned slot = 0u;
    std::size_t cursor = 0u;
    std::vector<bool> keepTile;
    std::vector<PendingFireTile> pendingNewTiles;
  };
  std::vector<MergedClusterState> clusters;
  clusters.reserve(mergedSlots.size());
  for (unsigned ms : mergedSlots) {
    MergedClusterState st;
    st.slot = ms;
    st.keepTile.assign(s.effects[ms].extended->trailCells.size(), true);
    clusters.push_back(std::move(st));
  }

  // Exact Chaos.exe EffectManager slot interleaving: if a later Super Fireball /
  // Fireball (SPELL_62/89) recycled freed Fire BlastWave slots below a live ET 14
  // tile's blastSlot (msvcRank < freedSlotsBefore), that ET 45 blasts the tile to
  // air and destroys its ET 14 BEFORE the Fire tile ticks on this tick.
  auto isPreBlastedByRecycledSuperFireball = [&](m::Cell fc, unsigned fireSlotOrd,
                                                 std::size_t tileIndex) -> bool {
    if (!s.economy.originalRules || fireSlotOrd <= 1u || c.native.cells.empty() ||
        fc.x < 0 || fc.x >= dims.x || fc.y < 0 || fc.y >= dims.y ||
        fc.z < 0 || fc.z >= dims.z)
      return false;
    if (std::find(s.vineEntangleHeadCells.begin(), s.vineEntangleHeadCells.end(), fc) !=
        s.vineEntangleHeadCells.end())
      return false;
    const std::size_t cIdx =
        (std::size_t(fc.z) * std::size_t(dims.y) + std::size_t(fc.y)) *
            std::size_t(dims.x) +
        std::size_t(fc.x);
    if (cIdx >= c.native.cells.size())
      return false;
    const unsigned kind = c.native.cells[cIdx].kind;
    if (kind == 0u || kind >= profile.native.terrain.size())
      return false;
    const auto rec = game::pe32DecodeBlastTerrainRecord(&profile.native.terrain[kind]);
    if (rec.destroyedMorphKind != 0u)
      return false;
    const unsigned freedBefore =
        (fireSlotOrd > 1u + unsigned(tileIndex))
            ? (fireSlotOrd - 1u - unsigned(tileIndex))
            : 0u;
    if (freedBefore == 0u)
      return false;
    for (unsigned si = slotIdx + 1u; si < s.effects.size(); ++si) {
      const auto &sf = s.effects[si];
      if (!sf.active || !sf.extended || (sf.spell != 62u && sf.spell != 89u))
        continue;
      const auto &sfex = *sf.extended;
      if (sfex.kind != cs::NativeExtendedEffectKind::persistentZone)
        continue;
      const unsigned sfElapsed = sfex.appliedCount + 1u;
      if (sfElapsed < 10u)
        continue;
      const int rx = game::pe32TorusSignedDelta(fc.x, sfex.aim.x, dims.x);
      const int ry = game::pe32TorusSignedDelta(fc.y, sfex.aim.y, dims.y);
      const int rz = fc.z - sfex.aim.z;
      if (std::abs(rx) > game::kPe32BlastGridCenter ||
          std::abs(ry) > game::kPe32BlastGridCenter ||
          std::abs(rz) > game::kPe32BlastGridCenter)
        continue;
      const int dist = game::pe32CreatureDistance3D(
          {0, 0, 0}, {std::abs(rx), std::abs(ry), std::abs(rz) / 2}, dims.x, dims.y);
      if (sfElapsed != unsigned((dist / 2) + 1) + 9u)
        continue;
      const std::uint64_t waveKey =
          (std::uint64_t(si) << 32u) | std::uint64_t(sf.generation);
      const auto wit = s.cachedSuperFireballWaves.find(waveKey);
      if (wit == s.cachedSuperFireballWaves.end() ||
          wit->second.size() != game::kPe32BlastGridCells)
        continue;
      const std::size_t cellOffIdx = game::Pe32BlastWaveGrid::index(
          rx + game::kPe32BlastGridCenter, ry + game::kPe32BlastGridCenter,
          rz + game::kPe32BlastGridCenter);
      const int pwr = wit->second[cellOffIdx];
      if (pwr <= 0 || unsigned(pwr) < rec.blastResistance)
        continue;
      unsigned msvcRank = 0u;
      for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
        const std::size_t idx = game::Pe32BlastWaveGrid::index(
            off.x + game::kPe32BlastGridCenter, off.y + game::kPe32BlastGridCenter,
            off.z + game::kPe32BlastGridCenter);
        if (wit->second[idx] <= 0)
          continue;
        if (off.x == rx && off.y == ry && off.z == rz)
          return msvcRank < freedBefore;
        ++msvcRank;
      }
    }
    return false;
  };

  auto tickSameTickPendingBeforeOrd = [&](unsigned curFireOrd) {
    for (;;) {
      std::size_t bestCi = clusters.size();
      std::size_t bestIdx = 0u;
      unsigned bestOrd = curFireOrd;
      for (std::size_t ci = 0u; ci < clusters.size(); ++ci) {
        const auto &pList = (ci == 0u) ? pendingNewTiles : clusters[ci].pendingNewTiles;
        for (std::size_t pi = 0u; pi < pList.size(); ++pi) {
          const auto &pt = pList[pi];
          if (!pt.ticksSameTick || pt.sameTickDrawn)
            continue;
          const unsigned effPtOrd = pt.lowerSlotAppend ? pt.appendCeilingOrd : pt.slotOrd;
          const bool beforeCur =
              pt.lowerSlotAppend ? (effPtOrd <= curFireOrd) : (effPtOrd < curFireOrd);
          if (beforeCur && effPtOrd <= bestOrd) {
            if (effPtOrd < bestOrd || bestCi >= clusters.size()) {
              bestOrd = effPtOrd;
              bestCi = ci;
              bestIdx = pi;
            }
          }
        }
      }
      if (bestCi >= clusters.size())
        break;
      auto &pList = (bestCi == 0u) ? pendingNewTiles : clusters[bestCi].pendingNewTiles;
      pList[bestIdx].sameTickDrawn = true;
      (void)(1u + ((m::nextRandom(c.native.random) & 0x7fffffffu) % 99u));
    }
  };
  std::size_t liveTileIdx = 0u;
  for (;;) {
    std::size_t bestCi = clusters.size();
    unsigned bestOrd = UINT32_MAX;
    for (std::size_t ci = 0u; ci < clusters.size(); ++ci) {
      auto &ce = s.effects[clusters[ci].slot];
      auto &cex = *ce.extended;
      while (clusters[ci].cursor < cex.trailCells.size()) {
        const std::size_t kk = clusters[ci].cursor;
        const unsigned bt = fireTileBirthTickAt(ce, kk);
        if (bt == UINT32_MAX) {
          clusters[ci].keepTile[kk] = false;
          ++clusters[ci].cursor;
          continue;
        }
        if (c.native.tick <= bt) {
          ++clusters[ci].cursor;
          continue;
        }
        break;
      }
      if (clusters[ci].cursor < cex.trailCells.size()) {
        const unsigned ord = (fireTileMetaAt(ce, clusters[ci].cursor) >> 22u) & 0x3ffu;
        if (ord < bestOrd) {
          bestOrd = ord;
          bestCi = ci;
        }
      }
    }
    if (bestCi >= clusters.size())
      break;
    const unsigned curSlot = clusters[bestCi].slot;
    auto &ce = s.effects[curSlot];
    auto &cex = *ce.extended;
    auto &cKeep = clusters[bestCi].keepTile;
    auto &cPending = (bestCi == 0u) ? pendingNewTiles : clusters[bestCi].pendingNewTiles;
    const std::size_t k = clusters[bestCi].cursor++;
    const m::Cell fc = cex.trailCells[k];
    const unsigned packedMeta = fireTileMetaAt(ce, k);
    const unsigned birthTick = fireTileBirthTickAt(ce, k);
    if (isPreBlastedByRecycledSuperFireball(fc, (packedMeta >> 22u) & 0x3ffu, k)) {
      cKeep[k] = false;
      continue;
    }
    for (std::size_t di = 0u; di < deferredEarlyFires.size(); ++di) {
      if (!deferredTicked[di] && liveTileIdx >= deferredEarlyFires[di].second) {
        deferredTicked[di] = true;
        tickDeferredFire(deferredEarlyFires[di].first);
      }
    }
    const unsigned curFireOrd = (packedMeta >> 22u) & 0x3ffu;
    if (stepProjectilesAtSlot && *stepProjectilesAtSlot && s.economy.originalRules &&
        !isDeferredEarlyLightningFire(ce)) {
      const unsigned limitOrd = curFireOrd > 0u ? curFireOrd : 1u;
      std::vector<unsigned> triedSlots;
      for (std::size_t guard = 0u; guard < c.native.projectiles.size(); ++guard) {
        unsigned bestPOrd = limitOrd;
        unsigned bestEffSlot = UINT32_MAX;
        for (const auto &pr : c.native.projectiles) {
          if (!pr.active)
            continue;
          if (pr.spell == 98u && pr.placement.parameters[62] > 0u &&
              pr.placement.parameters[57] != 2u)
            continue;
          const unsigned pOrd1 = pr.placement.parameters[kPe32ProjectileFireClusterOrdParam];
          const unsigned pEff1 = pr.placement.parameters[kPe32ProjectileEffSlotParam];
          if (pOrd1 == 0u || pEff1 == 0u)
            continue;
          if (pr.placement.parameters[kPe32ProjectileSteppedTickParam] == c.native.tick + 1u)
            continue;
          const unsigned pSlot = pEff1 - 1u;
          if (std::find(triedSlots.begin(), triedSlots.end(), pSlot) != triedSlots.end())
            continue;
          const unsigned pOrd = pOrd1 - 1u;
          if (pOrd < bestPOrd) {
            bestPOrd = pOrd;
            bestEffSlot = pSlot;
          }
        }
        if (bestEffSlot == UINT32_MAX)
          break;
        triedSlots.push_back(bestEffSlot);
        (*stepProjectilesAtSlot)(bestEffSlot);
      }
    }
    tickInterleavedBlobsBeforeOrd([&]() -> unsigned {
      return (fireTileMetaAt(ce, k) >> 22u) & 0x3ffu;
    });
    const unsigned liveOrdAfter = (fireTileMetaAt(ce, k) >> 22u) & 0x3ffu;
    const unsigned effOrd = liveOrdAfter > 0u ? liveOrdAfter : 1u;
    if (liveTileIdx > 0u)
      tickSameTickPendingBeforeOrd(effOrd);
    // An interleaved effect (e.g. a rising totem slice at a lower EffectManager slot)
    // may have extinguished this Fire tile right before its turn; re-check sentinel.
    if (isFireTileCancelledAt(ce, k)) {
      cKeep[k] = false;
      continue;
    }
    ++liveTileIdx;
    const unsigned age = c.native.tick - birthTick;
    // Exact 0x00497e89: draw 1 simulation PRNG (1 + (rand() & 0x7fffffff) % 99).
    (void)m::nextRandom(c.native.random);
    const unsigned burnC4 = resolveClusterFireBurnTimeC4(c, profile, fc, packedMeta);
    // Exact 0x00497ec0..0x00497ed1 -> 0x00498034 -> 0x00499d75:
    // When pre-decrement 0x1d2 == 0 (age == burnC4 + 1), set animation stop-loop
    // flag (0x180 = 1) and jump to 0x00499d75 (skipping spread/damage/anim step
    // on THIS tick, while STILL stepping armed gravity 0x488bd0!). On subsequent
    // ticks, 0x1d2 is negative (!= 0), so spread and animation still tick until
    // the fire animation loop + outro finishes.
    if (age == burnC4 + 1u) {
      if (!advanceFallingClusterFireTile(c, profile, s, curSlot, ce, k, fc, packedMeta))
        cKeep[k] = false;
      continue;
    }
    const unsigned effectiveAge = (age > burnC4 + 1u) ? (age - 1u) : age;
    m::Cell liveFc = fc;
    if (!s.fallingFireTiles.empty()) {
      const std::uint64_t fKey =
          (std::uint64_t(curSlot & 0xffu) << 40u) |
          (std::uint64_t(ce.generation & 0xffffu) << 24u) |
          (std::uint64_t(fc.x & 0xff) << 16u) |
          (std::uint64_t(fc.y & 0xff) << 8u) |
          std::uint64_t(fc.z & 0xff);
      if (const auto fit = s.fallingFireTiles.find(fKey);
          fit != s.fallingFireTiles.end()) {
        liveFc.z = std::clamp(fit->second.first >> 4, 0, std::max(0, dims.z - 1));
      }
    }
    // Exact 0x00497ef1..0x00497f12 -> 0x0048a540: Fire spread every (spreadPeriod + 1) ticks.
    if (effectiveAge % (spreadPeriod + 1u) == 0u && dims.x > 0 && dims.y > 0 && dims.z > 1) {
      const std::size_t prevPending = cPending.size();
      trySpreadClusterFireTile(c, profile, s, ce, cex, liveFc, packedMeta, cPending);
      for (std::size_t pi = prevPending; pi < cPending.size(); ++pi) {
        if (cPending[pi].slotOrd > 0u)
          pendingSpreadOrds.push_back(cPending[pi].slotOrd);
      }
    }
    // Exact 0x00497f17..0x00497f2c -> 0x0048db4c: periodic burn damage on cell(x, y, z+1).
    if (effectiveAge % (data1 + 1u) == 0u && liveFc.z + 1 < dims.z)
      applyClusterFireBurnDamage(c, profile, fx, s, cex, liveFc);
    // Exact 0x00497f31..0x0049802a + Effects3.ani sequences 0..3: after stop-loop
    // (age > burnC4 + 1), destroy when the tile's fire animation loop + outro finishes.
    const auto fk = makeFireTileKey(curSlot, ce.generation, fc);
    const auto skIt = s.fireTileSpawnKinds.find(fk);
    std::uint16_t spawnKind = (skIt != s.fireTileSpawnKinds.end()) ? skIt->second : 0u;
    if (spawnKind == 0u && fc.x >= 0 && fc.x < dims.x && fc.y >= 0 && fc.y < dims.y &&
        fc.z >= 0 && fc.z < dims.z) {
      const std::size_t cIdx =
          (std::size_t(fc.z) * std::size_t(dims.y) + std::size_t(fc.y)) *
              std::size_t(dims.x) +
          std::size_t(fc.x);
      if (cIdx < c.native.cells.size())
        spawnKind = c.native.cells[cIdx].kind;
    }
    const unsigned animVar = pe32FireAnimVariantForTile(profile, spawnKind);
    const bool burnFinished =
        s.economy.originalRules
            ? (age >= pe32FireExpiryAge(animVar, burnC4))
            : (age > burnC4 + 1u && (effectiveAge % 12u) == 11u);
    bool cullFinished = false;
    if (s.economy.originalRules && !burnFinished) {
      if (const auto ctIt = s.fireTileCullTicks.find(fk); ctIt != s.fireTileCullTicks.end()) {
        const unsigned cullAge = (ctIt->second > birthTick) ? (ctIt->second - birthTick) : 0u;
        unsigned cullExp = pe32FireCulledExpiryAge(animVar, cullAge);
        // Exact Chaos.exe 0x00497ed1: if age == burnC4 + 1 falls before cullExp,
        // 0x497ed1 jumps to 0x498034 and skips 1 AnimPlayer::Advance tick.
        if (burnC4 + 1u <= cullExp)
          ++cullExp;
        cullFinished = (age >= cullExp);
      }
    }
    if (burnFinished || cullFinished) {
      clearSingleClusterFireCellFlags(c, profile, cex, fc, k, spawnKind);
      s.fireTileCullTicks.erase(fk);
      // Exact Chaos.exe 0x00497ffa..0x00498018: only apply MapCell::ApplyBlastDamage(0xff)
      // when burnTimer (+0x1d2) <= 0 (age > burnC4); early pool-full extinguish leaves
      // burnTimer > 0 and preserves the unburned terrain tile.
      if (s.economy.originalRules && age > burnC4 && spawnKind != 0u &&
          spawnKind < profile.native.terrain.size() &&
          (profile.native.terrain[spawnKind].flags_b0 & 0x20u) == 0u) {
        game::Pe32BlastWaveGrid singleCell{};
        singleCell.center = {fc.x, fc.y, fc.z};
        singleCell.power[game::Pe32BlastWaveGrid::index(
            game::kPe32BlastGridCenter, game::kPe32BlastGridCenter,
            game::kPe32BlastGridCenter)] = 0xff;
        (void)applyNativeBlastWaveGridTerrainDamage(c, profile, singleCell, &commands);
      }
      cKeep[k] = false;
      continue;
    }
    if (!advanceFallingClusterFireTile(c, profile, s, curSlot, ce, k, fc, packedMeta))
      cKeep[k] = false;
  }
  tickInterleavedBlobsBeforeOrd([]() -> unsigned { return UINT32_MAX; });
  tickSameTickPendingBeforeOrd(UINT32_MAX);
  for (std::size_t di = 0u; di < deferredEarlyFires.size(); ++di) {
    if (!deferredTicked[di]) {
      deferredTicked[di] = true;
      tickDeferredFire(deferredEarlyFires[di].first);
    }
  }

  // 2, 3, 4. Advance delayed BlastWave ring schedule, compact expired tiles,
  // and commit newly ignited tiles for each merged Fire cluster.
  for (std::size_t ci = 0u; ci < clusters.size(); ++ci) {
    const unsigned curSlot = clusters[ci].slot;
    auto &ce = s.effects[curSlot];
    if (!ce.active || !ce.extended)
      continue;
    auto &cex = *ce.extended;
    auto &cPending = (ci == 0u) ? pendingNewTiles : clusters[ci].pendingNewTiles;
    advanceFireBlastWaveRingSchedule(c, profile, s, curSlot, ce, cex, wrapToroidal, cPending);
    ++cex.appliedCount;
    if (cex.appliedCount >= 16u) {
      s.fireClusterOccupiedOrds.erase(
          (std::uint64_t(curSlot) << 32u) | std::uint64_t(ce.generation));
    }
    compactAndCommitFireClusterTiles(c, profile, curSlot, ce, clusters[ci].keepTile, cPending);
    if (cex.appliedCount >= 16u && cex.trailCells.empty()) {
      s.fireClusterOccupiedOrds.erase(
          (std::uint64_t(curSlot) << 32u) | std::uint64_t(ce.generation));
      increment(s.expirations);
      ce.active = false;
      ce.extended.reset();
      ce.placement.parameters[62] = c.native.tick + 1u;
    }
  }
}

} // namespace

// Returns true if the fire effect's lifetime was already handled (or deferred) and the
// caller should return immediately without running the default lifetime decrement.
bool tickFireTileZone(cs::Continuation &c, const Profile &profile,
                      m::OwnedCreatureCommands &commands, const cs::NativeConsequences &fx,
                      cs::NativeWizardState &s, const Pe32SpellDescriptor &desc, unsigned slotIdx,
                      cs::NativeWizardEffect &e, std::vector<bool> *alreadyTicked,
                      const std::function<void(unsigned)> *stepProjectilesAtSlot,
                      const std::function<void(unsigned)> *stepSummonThrowAtSlot) {
  auto &ex = *e.extended;
  // Early-cast Lightning-morphed Fire (at EffectManager slot 2): if an active Fire
  // BlastWave cluster in a later slot has live tiles that reused EffectManager slots
  // below this early-cast Fire tile, defer to the cluster loop so tiles update in
  // exact ascending Chaos.exe EffectManager slot order.
  if (s.economy.originalRules && isDeferredEarlyLightningFire(e)) {
    for (unsigned j = slotIdx + 1u; j < s.effects.size(); ++j) {
      const auto &other = s.effects[j];
      if (other.active && other.extended && other.spell == 58u &&
          other.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
          other.extended->hopsRemaining == kFireBlastWaveSentinel &&
          !isDeferredEarlyLightningFire(other) &&
          !other.extended->trailCells.empty()) {
        return true;
      }
    }
  }
  if (ex.hopsRemaining == kFireBlastWaveSentinel) {
    tickFireBlastWaveCluster(c, profile, commands, fx, s, desc, slotIdx, e, alreadyTicked,
                             stepProjectilesAtSlot, stepSummonThrowAtSlot);
    return true;
  }
  tickSingleFireTileEffect(c, profile, commands, fx, s, desc, e, false);
  return !e.active || !e.extended;
}

} // namespace mnm::encounter::spell_detail
