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

void igniteActorFromFireTile(cs::Continuation &c, const Profile &profile,
                             m::AutonomousCreature &victim, unsigned ownerId) {
  if (!living(victim) || isTargetMagicImmune(c, victim.ai.slot) || victim.protection8c9 > 0u)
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
            profile.navigationSeal.empty() ||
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

void clearSingleClusterFireCellFlags(cs::Continuation &c, const Profile &profile,
                                     const cs::NativeExtendedEffect &ex, const m::Cell &fc,
                                     std::size_t selfIdx) {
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
  const std::uint16_t baseKind = c.native.cells[idx].kind;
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
      c.native.cells[aboveIdx].flags &= ~0x10u;
      ++c.native.cellEpoch;
      geom.syncEditedCell(aboveIdx);
    }
  }
}

struct PendingFireTile {
  m::Cell cell;
  unsigned slotOrd = 0u;
  bool alreadyValidated = false;
  bool ticksSameTick = false;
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
    const cs::NativeWizardEffect &e) {
  std::vector<std::pair<unsigned, unsigned>> deferredEarlyFires;
  if (!s.economy.originalRules || !e.extended || e.extended->trailCells.empty() ||
      isDeferredEarlyLightningFire(e))
    return deferredEarlyFires;
  for (unsigned j = 0u; j < slotIdx && j < s.effects.size(); ++j) {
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
                              const cs::NativeExtendedEffect &ex, m::Cell fc,
                              unsigned packedMeta,
                              std::vector<PendingFireTile> &pendingNewTiles) {
  const auto dims = c.world.dimensions;
  auto nextFirePrng = [&]() -> std::uint32_t { return m::nextRandom(c.native.random); };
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
  const m::Cell nextCell{spread.targetCell.x, spread.targetCell.y, spread.targetCell.z};
  const bool insideBorder =
      profile.navigationSeal.empty() ||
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
  const unsigned parentOrd = (packedMeta >> 22u) & 0x3ffu;
  const bool ticksSameTick = (parentOrd == 0u && ex.trailCells.size() == 1u);
  if (ticksSameTick)
    (void)(1u + ((m::nextRandom(c.native.random) & 0x7fffffffu) % 99u));
  pendingNewTiles.push_back({landed, ticksSameTick ? 1u : 0u, true, ticksSameTick});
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
  const std::size_t fIdx =
      (std::size_t(fc.z) * std::size_t(dims.y) + std::size_t(fc.y)) *
          std::size_t(dims.x) +
      std::size_t(fc.x);
  if (fIdx >= c.native.cells.size() || c.native.cells[fIdx].kind != 0u)
    return true;

  const std::uint64_t fKey =
      (std::uint64_t(slotIdx & 0xffu) << 40u) |
      (std::uint64_t(e.generation & 0xffffu) << 24u) |
      (std::uint64_t(fc.x & 0xff) << 16u) |
      (std::uint64_t(fc.y & 0xff) << 8u) |
      std::uint64_t(fc.z & 0xff);
  auto it = s.fallingFireTiles.find(fKey);
  if (it == s.fallingFireTiles.end())
    it = s.fallingFireTiles.emplace(fKey, std::make_pair(fc.z * 16, 0u)).first;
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
    const unsigned lBurn =
        lIdx < c.native.cells.size()
            ? std::max(1u, terrainBurnTimeC4(profile, c.native.cells[lIdx].kind))
            : 1u;
    const unsigned prevSlotOrd = (packedMeta >> 22u) & 0x3ffu;
    if (k < e.placement.parameters.size()) {
      e.placement.parameters[k] =
          (c.native.tick & 0x7ffu) |
          ((std::min(lBurn, 0x7ffu) & 0x7ffu) << 11u) |
          ((prevSlotOrd & 0x3ffu) << 22u);
    }
  }
  return true;
}

void advanceFireBlastWaveRingSchedule(cs::Continuation &c, const Profile &profile,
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
  const auto wave = propagateNativeBlastWave(
      c, profile, ex.aim, std::max(1, ex.damage), std::max(1, ex.strength), true);
  const auto &msvcTable = game::pe32BlastOrderMsvcOffsets();
  unsigned blastSlot = 0u;
  for (const auto &off : msvcTable) {
    if (wave.atOffset(off.x, off.y, off.z) <= 0)
      continue;
    ++blastSlot;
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
    // Exact 0x00498779..0x0049885e: ignite any creature standing at (cx, cy, cz).
    for (auto &a : c.world.creatures) {
      if (living(a) && a.ai.position.x == cx && a.ai.position.y == cy && a.ai.position.z == cz)
        igniteActorFromFireTile(c, profile, a, ex.owner);
    }
    pendingNewTiles.push_back({m::Cell{cx, cy, cz}, blastSlot, false, false});
  }
}

void compactAndCommitFireClusterTiles(cs::Continuation &c, const Profile &profile,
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
    if (!keepTile[k])
      continue;
    if (writeIdx != k) {
      ex.trailCells[writeIdx] = ex.trailCells[k];
      if (writeIdx < e.placement.parameters.size() && k < e.placement.parameters.size())
        e.placement.parameters[writeIdx] = e.placement.parameters[k];
    }
    ++writeIdx;
  }
  ex.trailCells.resize(writeIdx);

  // Commit newly ignited tiles via exact 0x0048a770 (pe32ValidateAndDropFirePlacement)
  // + 0x00495236..0x004952b0 (ignite creature occupying z+1).
  bool addedAnyTile = false;
  for (const auto &pt : pendingNewTiles) {
    if (ex.trailCells.size() >= e.placement.parameters.size())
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
    if (landed.x >= 0 && landed.x < dims.x && landed.y >= 0 && landed.y < dims.y &&
        landed.z >= 0 && landed.z < dims.z) {
      const std::size_t lIdx =
          (std::size_t(landed.z) * std::size_t(dims.y) + std::size_t(landed.y)) *
              std::size_t(dims.x) +
          std::size_t(landed.x);
      if (lIdx < c.native.cells.size())
        landedBurnC4 = std::max(1u, terrainBurnTimeC4(profile, c.native.cells[lIdx].kind));
    }
    const std::size_t newIdx = ex.trailCells.size();
    ex.trailCells.push_back(landed);
    // Pack birthTick [0..10], spawn-time burnC4 [11..21], blastSlot [22..31].
    // When a spread tile already ticked on c.native.tick (higher EffectManager slot),
    // record birthTick = c.native.tick - 1 so its spread/damage age matches Chaos.exe.
    const unsigned tileBirth =
        (pt.ticksSameTick && c.native.tick > 0u) ? (c.native.tick - 1u) : c.native.tick;
    e.placement.parameters[newIdx] =
        (tileBirth & 0x7ffu) |
        ((std::min(landedBurnC4, 0x7ffu) & 0x7ffu) << 11u) |
        ((std::min(slotOrd, 0x3ffu) & 0x3ffu) << 22u);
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
    std::vector<std::pair<m::Cell, unsigned>> ordered;
    ordered.reserve(ex.trailCells.size());
    for (std::size_t k = 0u; k < ex.trailCells.size(); ++k)
      ordered.emplace_back(ex.trailCells[k], e.placement.parameters[k]);
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const auto &a, const auto &b) {
                       return (a.second >> 22u) < (b.second >> 22u);
                     });
    for (std::size_t k = 0u; k < ordered.size(); ++k) {
      ex.trailCells[k] = ordered[k].first;
      e.placement.parameters[k] = ordered[k].second;
    }
  }
}

void tickFireBlastWaveCluster(cs::Continuation &c, const Profile &profile,
                              m::OwnedCreatureCommands &commands, const cs::NativeConsequences &fx,
                              cs::NativeWizardState &s, const Pe32SpellDescriptor &desc,
                              unsigned slotIdx, cs::NativeWizardEffect &e) {
  // Exact Chaos.exe 0x0048dc0f -> 0x0049f5c0 -> 0x004a02e0 -> 0x00498779..0x00498892
  // + 0x00497e89..0x00497f30:
  // Multi-tile SPELL_58 Fire BlastWave cluster housed in a single effect slot
  // (ex.trailCells[k] = active ground Fire tile, e.placement.parameters[k] = birthTick).
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty();
  const int spreadStr = spellMetaFor(s, 58u).strength;
  const unsigned spreadPeriod = unsigned(spreadStr > 0 ? spreadStr : 25);
  const unsigned data1 = unsigned(std::max<std::int32_t>(1, profile.pe32StatusTick.spell58FireData1));
  std::vector<PendingFireTile> pendingNewTiles;

  // 1. Tick all currently live ground Fire tiles (born before c.native.tick),
  //    interleaving any deferred earlier Fire effects (e.g. early-cast
  //    Lightning Fire at EffectManager slot 2) at their exact reused-slot rank.
  const auto deferredEarlyFires = collectDeferredEarlyFires(s, slotIdx, e);
  auto tickDeferredFire = [&](unsigned defSlot) {
    auto &fe = s.effects[defSlot];
    if (!fe.active || !fe.extended)
      return;
    if (fe.extended->hopsRemaining == kFireBlastWaveSentinel)
      tickFireBlastWaveCluster(c, profile, commands, fx, s, desc, defSlot, fe);
    else
      tickSingleFireTileEffect(c, profile, commands, fx, s, desc, fe, true);
  };
  std::vector<bool> deferredTicked(deferredEarlyFires.size(), false);
  std::vector<bool> keepTile(ex.trailCells.size(), true);
  std::size_t liveTileIdx = 0u;
  for (std::size_t k = 0u; k < ex.trailCells.size(); ++k) {
    const m::Cell fc = ex.trailCells[k];
    const unsigned packedMeta =
        (k < e.placement.parameters.size()) ? e.placement.parameters[k] : 0u;
    const unsigned birthTick = packedMeta & 0x7ffu;
    if (c.native.tick <= birthTick)
      continue;
    for (std::size_t di = 0u; di < deferredEarlyFires.size(); ++di) {
      if (!deferredTicked[di] && liveTileIdx >= deferredEarlyFires[di].second) {
        deferredTicked[di] = true;
        tickDeferredFire(deferredEarlyFires[di].first);
      }
    }
    ++liveTileIdx;
    const unsigned age = c.native.tick - birthTick;
    // Exact 0x00497e89: draw 1 simulation PRNG (1 + (rand() & 0x7fffffff) % 99).
    (void)(1u + ((m::nextRandom(c.native.random) & 0x7fffffffu) % 99u));
    const unsigned burnC4 = resolveClusterFireBurnTimeC4(c, profile, fc, packedMeta);
    // Exact 0x00497ec0..0x00497ed1 -> 0x00498034:
    // When pre-decrement 0x1d2 == 0 (age == burnC4 + 1), set animation stop-loop
    // flag (0x180 = 1) and jump to 0x00499d75 (skipping spread/damage/anim step
    // on THIS tick!). On subsequent ticks, 0x1d2 is negative (!= 0), so spread
    // and animation still tick until the 12-frame loop completes ((age - 1) % 12 == 11).
    if (age == burnC4 + 1u)
      continue;
    const unsigned effectiveAge = (age > burnC4 + 1u) ? (age - 1u) : age;
    // Exact 0x00497ef1..0x00497f12 -> 0x0048a540: Fire spread every (spreadPeriod + 1) ticks.
    if (effectiveAge % (spreadPeriod + 1u) == 0u && dims.x > 0 && dims.y > 0 && dims.z > 1)
      trySpreadClusterFireTile(c, profile, ex, fc, packedMeta, pendingNewTiles);
    // Exact 0x00497f17..0x00497f2c -> 0x0048db4c: periodic burn damage on cell(x, y, z+1).
    if (effectiveAge % (data1 + 1u) == 0u && fc.z + 1 < dims.z)
      applyClusterFireBurnDamage(c, profile, fx, s, ex, fc);
    // Exact 0x00497f31..0x0049802a: after stop-loop (age > burnC4 + 1), destroy
    // when the 12-frame Fire animation loop completes its final frame.
    if (age > burnC4 + 1u && (effectiveAge % 12u) == 11u) {
      clearSingleClusterFireCellFlags(c, profile, ex, fc, k);
      keepTile[k] = false;
      continue;
    }
    if (!advanceFallingClusterFireTile(c, profile, s, slotIdx, e, k, fc, packedMeta))
      keepTile[k] = false;
  }
  for (std::size_t di = 0u; di < deferredEarlyFires.size(); ++di) {
    if (!deferredTicked[di]) {
      deferredTicked[di] = true;
      tickDeferredFire(deferredEarlyFires[di].first);
    }
  }

  // 2. Advance the delayed BlastWave ring schedule (elapsed = 10..16).
  advanceFireBlastWaveRingSchedule(c, profile, ex, wrapToroidal, pendingNewTiles);
  ++ex.appliedCount;

  // 3 & 4. Compact expired tiles and commit newly ignited tiles in slot order.
  compactAndCommitFireClusterTiles(c, profile, e, keepTile, pendingNewTiles);

  if (ex.appliedCount >= 16u && ex.trailCells.empty()) {
    increment(s.expirations);
    e.active = false;
    e.extended.reset();
  }
}

} // namespace

// Returns true if the fire effect's lifetime was already handled (or deferred) and the
// caller should return immediately without running the default lifetime decrement.
bool tickFireTileZone(cs::Continuation &c, const Profile &profile,
                      m::OwnedCreatureCommands &commands, const cs::NativeConsequences &fx,
                      cs::NativeWizardState &s, const Pe32SpellDescriptor &desc, unsigned slotIdx,
                      cs::NativeWizardEffect &e) {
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
    tickFireBlastWaveCluster(c, profile, commands, fx, s, desc, slotIdx, e);
    return true;
  }
  tickSingleFireTileEffect(c, profile, commands, fx, s, desc, e, false);
  return !e.active || !e.extended;
}

} // namespace mnm::encounter::spell_detail
