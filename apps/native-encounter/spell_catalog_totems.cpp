#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_spatial_types.hpp"
#include "../../game/simulation/pe32_spell_cast_rules.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_regional_graph.hpp"
#include "../../reconstruction/creature-ai/regional_maintenance.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::spell_detail {

void applyTotemOfLifeBoltImpact(cs::Continuation &c, const Profile &profile,
                                const cs::NativeConsequences &fx,
                                cs::NativeWizardState &s, unsigned owner,
                                int healAmount, unsigned targetSlot) {
  if (targetSlot >= c.world.creatures.size())
    return;
  auto &a = c.world.creatures[targetSlot];
  if (!living(a))
    return;
  const unsigned before = a.ai.health;
  fx.maintenance.health(a, std::max(1, healAmount), int(owner), true);
  if (a.ai.health > before)
    increment(s.heals);
  auto &maint = c.maintenance.at(a.ai.slot);
  if (s.economy.originalRules) {
    // Exact Chaos.exe 0x00498b73..0x00498be7 (ET 42 / 0x2a):
    // Only when poisoned (+0x114 != 0), draw SIM PRNG 0x006e1ac8 and cure via
    // 0x00516150 strictly when rollPct > floor(100 * SPELL[65].Strength / (Strength + MR)).
    const auto &pestMeta = spellMetaFor(s, 65u);
    const int pestStr =
        pestMeta.strength > 0 ? pestMeta.strength : game::kPe32PestilenceDefaultStrength;
    if (maint.status114 > 0u) {
      const auto cure = game::pe32EvaluateTotemOfLifePoisonCure(
          true, m::nextRandom(c.native.random),
          targetMagicResist(c, profile, a), pestStr);
      if (cure.cured)
        maint.status114 = 0u;
    }
  } else {
    maint.status8d5 = 0;
    maint.status114 = 0;
  }
}

void applyGuardianTotemBoltImpact(cs::Continuation &c, const Profile &profile,
                                  const cs::NativeConsequences &fx,
                                  cs::NativeWizardState &s, unsigned owner,
                                  unsigned sourceSlot, int damage,
                                  unsigned targetSlot) {
  if (targetSlot >= c.world.creatures.size())
    return;
  auto &target = c.world.creatures[targetSlot];
  if (!living(target))
    return;
  if (!isTargetMagicImmune(c, targetSlot, &profile)) {
    fx.damage(target, std::max(1, damage), int(owner), sourceSlot);
    // Exact Chaos.exe 0x004970e0 (EffectType 0x2e Guardian bolt impact): sets +0x815 = 1
    // so autonomous AI priority response (0x005195da) triggers Guardian avoidance retreat.
    target.ai.flag815 = 1u;
    increment(s.impacts);
  }
}

namespace {

bool spawnTotemBoltEffect(ZoneTickContext &ctx, unsigned effectType,
                          unsigned spellId, int muzzleZ,
                          const m::AutonomousCreature &target,
                          int payloadAmount) {
  // Scan existing inactive slots ONLY (no reallocation of ctx.s.effects while
  // tickTotemEffect holds a reference to the parent totem).
  // Exact Chaos.exe 0x0049cdb0 (EffectManager::Alloc): allocate lowest free slot 0..N-1
  // so slots < effectSlot execute on the next tick and slots > effectSlot on the same tick.
  unsigned freeSlot = UINT32_MAX;
  if (ctx.s.economy.originalRules) {
    for (unsigned j = 0u; j < ctx.s.effects.size(); ++j) {
      if (!ctx.s.effects[j].active) {
        freeSlot = j;
        break;
      }
    }
  } else {
    for (unsigned j = ctx.effectSlot + 1u; j < ctx.s.effects.size(); ++j) {
      if (!ctx.s.effects[j].active) {
        freeSlot = j;
        break;
      }
    }
    if (freeSlot == UINT32_MAX) {
      for (unsigned j = 0u; j < ctx.effectSlot && j < ctx.s.effects.size(); ++j) {
        if (!ctx.s.effects[j].active) {
          freeSlot = j;
          break;
        }
      }
    }
  }
  const auto dims = ctx.c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const std::array<int, 3> startFine{
      wrapCoord(ctx.ex.aim.x * 32 + 16, spanFx),
      wrapCoord(ctx.ex.aim.y * 32 + 16, spanFy),
      std::clamp(muzzleZ * 16, 0, maxFz)};
  const std::array<int, 3> endFine{
      wrapCoord(target.finePosition.x + 16, spanFx),
      wrapCoord(target.finePosition.y + 16, spanFy),
      std::clamp(target.finePosition.z + 12, 0, maxFz)};
  const int dx = game::pe32TorusSignedDelta(endFine[0], startFine[0], spanFx);
  const int dy = game::pe32TorusSignedDelta(endFine[1], startFine[1], spanFy);
  const double distXY = std::hypot(double(dx), double(dy));
  // Exact Chaos.exe 0x00498a9e..0x00498af9 (ET 0x2e Guardian) and 0x00498b03 (ET 0x2a
  // Totem of Life): totem lightning bolts strike on their very first update tick (1 tick)
  // and immediately destroy themselves (no multi-tick flight). If an earlier BlastWave
  // parent slot (< ctx.effectSlot) already freed its PE32 EffectManager slot
  // (kPe32BlastLeaseParentFreedParam), the bolt would recycle that lower slot and
  // execute on the next tick instead of the current tick.
  bool lowerSlotFreedByBlastLease = false;
  if (ctx.s.economy.originalRules && freeSlot > ctx.effectSlot) {
    if (hasActivePe32BlastCloud(ctx.s)) {
      for (unsigned j = 0u; j < ctx.effectSlot && j < ctx.s.effects.size(); ++j) {
        if (ctx.s.effects[j].active &&
            ctx.s.effects[j].placement.parameters[kPe32BlastLeaseParentFreedParam] != 0u) {
          lowerSlotFreedByBlastLease = true;
          break;
        }
      }
    }
    // Exact Chaos.exe 0x0050a3af -> CColorEffect 9: Teleport (SPELL_55) runs on the
    // wizard's ColorEffect stack and occupies zero EffectManager slots, so any lower
    // wiz.effects slot held by SPELL_55 leaves a real PE32 EffectManager slot free
    // below this totem, causing the spawned totem bolt to execute on the next tick.
    if (!lowerSlotFreedByBlastLease) {
      for (unsigned j = 0u; j < ctx.effectSlot && j < ctx.s.effects.size(); ++j) {
        const auto &ef = ctx.s.effects[j];
        if (ef.active && ef.spell == 55u && ef.extended &&
            ef.extended->kind == cs::NativeExtendedEffectKind::targetedBuff) {
          lowerSlotFreedByBlastLease = true;
          break;
        }
      }
    }
  }
  constexpr double kTotemBoltSpeedFine = 96.0;
  const unsigned flightTicks =
      ctx.s.economy.originalRules
          ? (lowerSlotFreedByBlastLease ? 2u : 1u)
          : std::max(1u, unsigned(std::ceil(distXY / kTotemBoltSpeedFine)));
  if (freeSlot == UINT32_MAX ||
      (!ctx.s.economy.originalRules && flightTicks == 1u && freeSlot < ctx.effectSlot))
    return false;

  auto &bolt = ctx.s.effects[freeSlot];
  const unsigned nextGen = bolt.generation + 1u;
  bolt = {};
  bolt.active = true;
  bolt.generation = nextGen ? nextGen : 1u;
  bolt.spell = spellId;
  cs::NativeExtendedEffect bex{};
  bex.kind = cs::NativeExtendedEffectKind::castDelivery;
  bex.owner = ctx.ex.owner;
  bex.source = ctx.ex.source;
  bex.target = target.ai.slot;
  bex.origin = {ctx.ex.aim.x, ctx.ex.aim.y, muzzleZ};
  bex.aim = target.ai.position;
  bex.damage = payloadAmount;
  bex.pulseInterval = flightTicks;
  bex.pulseCounter = 0u;
  bex.remainingTicks = flightTicks + 4u;
  bex.resolved = false;
  bolt.extended = std::move(bex);
  setCastDeliveryPlacement(ctx.c, bolt, startFine[0], startFine[1], startFine[2],
                           startFine, endFine, 0);
  bolt.placement.type = effectType;
  if (ctx.s.economy.originalRules) {
    bolt.placement.parameters[kPe32FireClusterOrdParam] =
        allocatePe32FireClusterOrd(ctx.s, ctx.c.native.tick, 1u,
                                   &ctx.c.native.projectiles);
  }
  // Exact Chaos.exe 0x00495e6d (Totem of Life ET 0x2a -> 754 at effect.z = baseZ+5) and
  // 0x00495e18 (Guardian ET 0x2e -> 910) + 0x0052280e (target Shocker -> 743).
  if (effectType == 0x2au) {
    const int cueZ = std::max(ctx.ex.aim.z, muzzleZ - 2);
    recordSimulationCue(
        ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 754u,
                ctx.ex.source, spellId, m::Cell{ctx.ex.aim.x, ctx.ex.aim.y, cueZ}});
  } else if (effectType == 0x2eu) {
    const int cueZ = std::max(ctx.ex.aim.z, muzzleZ - 1);
    recordSimulationCue(
        ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 910u,
                ctx.ex.source, spellId, m::Cell{ctx.ex.aim.x, ctx.ex.aim.y, cueZ}});
    triggerPe32ElectricShock(ctx.c, ctx.profile, target.ai.slot, spellId);
  }
  return true;
}

void pulseTotemOfLife(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x004912d0 (Effect::TickTotemOfLife):
  //   - G02 (0x00491322): abort if muzzleZ >= mapDepth (in PE32 effect.z is top slice baseZ+5,
  //     muzzle is effect.z+2 = baseZ+7, falling back to baseZ+2 if unbuilt).
  //   - G04 (0x004913e2): allied living creatures only.
  //   - G05 (0x004913ef): strictly wounded-only (health < maximumHealth); full-HP allies are
  //     skipped completely without healing or rolling Pestilence/poison cure.
  //   - G06 (0x00491432): exact 0x004e14a0 3D quarter-sub LOS + Magic Mist within Duration<<5,
  //     breaking on the FIRST wounded ally found and advancing the round-robin cursor.
  const auto dims = ctx.c.world.dimensions;
  const int baseMuzzleZ = ctx.ex.aim.z + 2;
  if (baseMuzzleZ >= dims.z)
    return;
  int muzzleZ = baseMuzzleZ;
  if (ctx.ex.aim.z + 7 < dims.z && !ctx.c.native.cells.empty()) {
    const std::size_t topIdx =
        (std::size_t(ctx.ex.aim.z + 5) * std::size_t(dims.y) +
         std::size_t(ctx.ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ctx.ex.aim.x);
    if (topIdx < ctx.c.native.cells.size() &&
        ((ctx.c.native.cells[topIdx].flags & 0x4000u) != 0u ||
         game::pe32IsTotemTile(std::uint16_t(ctx.c.native.cells[topIdx].kind)))) {
      muzzleZ = ctx.ex.aim.z + 7;
    }
  }
  const game::Pe32IntVec3 losStart{
      ctx.ex.aim.x * 32 + 16, ctx.ex.aim.y * 32 + 16, muzzleZ * 16};
  const int spellDurRange =
      (ctx.desc.spellId < ctx.s.spells.size() && ctx.s.spells[ctx.desc.spellId].duration > 0)
          ? ctx.s.spells[ctx.desc.spellId].duration
          : int(ctx.desc.defaultDuration);
  const std::int32_t maxSubRange =
      static_cast<std::int32_t>(std::max<int>(int(ctx.ex.radius), std::max(1, spellDurRange))) << 5;
  const std::size_t count = ctx.c.world.creatures.size();
  if (count == 0u)
    return;
  // Exact Chaos.exe 0x00491367..0x0049138c (G03): incremental cursor batching
  // cursor + floor(Data1 * 125 / 100), clamped at 125 (0x7d) with cursor wrap to 0.
  const int lifeData1 = spellData1(ctx.profile, ctx.desc.spellId, ctx.desc.defaultData1);
  const auto scanBatch =
      game::pe32ComputeGuardianScanBatch(ctx.ex.hopsRemaining, lifeData1);
  ctx.ex.hopsRemaining = scanBatch.nextCursor;
  std::vector<std::pair<std::size_t, std::size_t>> scanPairs;
  if (ctx.s.economy.originalRules && !ctx.c.native.pe32PhaseSlots.empty()) {
    std::array<std::size_t, game::kPe32GuardianScanPoolCap> pe32ToNative;
    pe32ToNative.fill(std::size_t(-1));
    const std::size_t n = std::min(count, ctx.c.native.pe32PhaseSlots.size());
    for (std::size_t raw = 0u; raw < n; ++raw) {
      const unsigned pSlot = ctx.c.native.pe32PhaseSlots[raw];
      if (ctx.c.world.creatures[raw].ai.active &&
          pSlot < game::kPe32GuardianScanPoolCap) {
        pe32ToNative[pSlot] = raw;
      }
    }
    const std::size_t endIdx =
        std::min<std::size_t>(scanBatch.endSlot, pe32ToNative.size());
    for (std::size_t k = scanBatch.startSlot; k < endIdx; ++k) {
      if (pe32ToNative[k] != std::size_t(-1))
        scanPairs.emplace_back(k, pe32ToNative[k]);
    }
  } else {
    std::vector<std::size_t> packed;
    if (ctx.s.economy.originalRules) {
      // Compact out dormant pre-allocated wizard placeholder slots (slots 1..W-1)
      // so rolling scan batches match Chaos.exe's densely packed CreatureManager.
      packed.reserve(count);
      for (std::size_t raw = 0u; raw < count; ++raw) {
        const auto &cr = ctx.c.world.creatures[raw];
        if (raw > 0u && !cr.ai.active && m::isWizardKind(cr.ai.kind) &&
            cr.ai.health == 0u && cr.ai.corpseA == 0u && cr.ai.corpseB == 0u) {
          continue;
        }
        packed.push_back(raw);
      }
    }
    const std::size_t logicalCount = ctx.s.economy.originalRules ? packed.size() : count;
    const std::size_t scanEnd = std::min<std::size_t>(scanBatch.endSlot, logicalCount);
    for (std::size_t bi = scanBatch.startSlot; bi < scanEnd; ++bi) {
      scanPairs.emplace_back(bi, ctx.s.economy.originalRules ? packed[bi] : bi);
    }
  }
  for (const auto &[bi, idx] : scanPairs) {
    auto &a = ctx.c.world.creatures[idx];
    if (!living(a) || !isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner))
      continue;
    if (a.ai.health >= a.ai.maximumHealth)
      continue;
    const std::int32_t halfW = static_cast<std::int32_t>(std::max(1u, a.width)) * 16;
    const game::Pe32IntVec3 losEnd{
        a.finePosition.x + halfW,
        a.finePosition.y + halfW,
        (a.ai.position.z + static_cast<std::int32_t>(std::max(1u, a.height)) - 1) * 16};
    if (!hasQuarterSubLos3D(ctx.c, ctx.profile, ctx.s, losStart, losEnd,
                            maxSubRange, false))
      continue;
    // Exact Chaos.exe 0x00491481 (512B-1K #54 G07): spawn traveling EffectType 0x2a
    // heal bolt (falling back to immediate delivery if effect pool is exhausted or
    // 1-tick bolt wraps below current slot), advance cursor, and record discovery.
    if (!spawnTotemBoltEffect(ctx, 0x2au, ctx.desc.spellId, muzzleZ, a, ctx.ex.damage)) {
      applyTotemOfLifeBoltImpact(ctx.c, ctx.profile, ctx.fx, ctx.s, ctx.ex.owner,
                                 ctx.ex.damage, a.ai.slot);
    }
    ctx.ex.target = static_cast<unsigned>((idx + 1u) % count);
    // Exact Chaos.exe 0x0049145b..0x00491474: on heal, store (hitLogicalSlot + 1)
    // (wrapping >= 125 -> 0) into Effect+0x60 so the next pulse resumes right after
    // the healed ally instead of jumping by the full scan batch size.
    ctx.ex.hopsRemaining =
        (bi + 1u < 125u) ? static_cast<unsigned>(bi + 1u) : 0u;
    ++ctx.ex.appliedCount;
    // Exact Chaos.exe 0x00491481 (512B-1K #54 G07): record local-player spell-journal
    // discovery when Totem of Life (69) activates on a wounded ally.
    (void)recordAuraSpellJournalDiscovery(
        ctx.c, ctx.desc.spellId, a.ai.owner == ctx.c.world.localOwner,
        a.ai.slot, a.ai.position);
    break; // Single wounded ally per pulse (0x00491432 -> 0x00491451)
  }
}

void pulseGuardianTotem(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x00490ed0 (Effect::TickGuardianTotem):
  //   - G02 (0x00490f28): abort if muzzleZ >= mapDepth (effect.z+1 = baseZ+7 when built).
  //   - G04 (0x00490fe9): non-allied living creatures (does NOT filter magic immunity during scan).
  //   - G05 (0x00491030): exact 0x004e14a0 3D quarter-sub LOS + Magic Mist within Duration<<5.
  //   - G06 (0x004910ba): pick NEAREST enemy by exact PE32 wrapped metric
  //     max(|dx|, |dy|) + ||dx| - |dy|| / 2 (init bestDist = 2000, strict <).
  const auto dims = ctx.c.world.dimensions;
  const int baseMuzzleZ = ctx.ex.aim.z + 1;
  if (baseMuzzleZ >= dims.z)
    return;
  int muzzleZ = baseMuzzleZ;
  if (ctx.ex.aim.z + 7 < dims.z && !ctx.c.native.cells.empty()) {
    const std::size_t topIdx =
        (std::size_t(ctx.ex.aim.z + 6) * std::size_t(dims.y) +
         std::size_t(ctx.ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ctx.ex.aim.x);
    if (topIdx < ctx.c.native.cells.size() &&
        ((ctx.c.native.cells[topIdx].flags & 0x4000u) != 0u ||
         game::pe32IsTotemTile(std::uint16_t(ctx.c.native.cells[topIdx].kind)))) {
      muzzleZ = ctx.ex.aim.z + 7;
    }
  }
  const game::Pe32IntVec3 losStart{
      ctx.ex.aim.x * 32 + 16, ctx.ex.aim.y * 32 + 16, muzzleZ * 16};
  const int spellDurRange =
      (ctx.desc.spellId < ctx.s.spells.size() && ctx.s.spells[ctx.desc.spellId].duration > 0)
          ? ctx.s.spells[ctx.desc.spellId].duration
          : int(ctx.desc.defaultDuration);
  const std::int32_t maxSubRange =
      static_cast<std::int32_t>(std::max<int>(int(ctx.ex.radius), std::max(1, spellDurRange))) << 5;
  // Exact Chaos.exe 0x00490f68..0x00490f91 (G03): incremental cursor batching
  // cursor + floor(Data1 * 125 / 100), clamped at 125 (0x7d) with cursor wrap to 0.
  const int guardianData1 = spellData1(ctx.profile, ctx.desc.spellId, ctx.desc.defaultData1);
  const auto scanBatch =
      game::pe32ComputeGuardianScanBatch(ctx.ex.hopsRemaining, guardianData1);
  ctx.ex.hopsRemaining = scanBatch.nextCursor;
  std::vector<std::size_t> scanSlots;
  if (ctx.s.economy.originalRules && !ctx.c.native.pe32PhaseSlots.empty()) {
    std::array<std::size_t, game::kPe32GuardianScanPoolCap> pe32ToNative;
    pe32ToNative.fill(std::size_t(-1));
    const std::size_t n = std::min(ctx.c.world.creatures.size(),
                                   ctx.c.native.pe32PhaseSlots.size());
    for (std::size_t raw = 0u; raw < n; ++raw) {
      const unsigned pSlot = ctx.c.native.pe32PhaseSlots[raw];
      if (ctx.c.world.creatures[raw].ai.active &&
          pSlot < game::kPe32GuardianScanPoolCap) {
        pe32ToNative[pSlot] = raw;
      }
    }
    const std::size_t endIdx =
        std::min<std::size_t>(scanBatch.endSlot, pe32ToNative.size());
    for (std::size_t k = scanBatch.startSlot; k < endIdx; ++k) {
      if (pe32ToNative[k] != std::size_t(-1))
        scanSlots.push_back(pe32ToNative[k]);
    }
  } else {
    std::vector<std::size_t> packed;
    if (ctx.s.economy.originalRules) {
      // Compact out dormant pre-allocated wizard placeholder slots (slots 1..W-1)
      // so rolling scan batches match Chaos.exe's densely packed CreatureManager.
      packed.reserve(ctx.c.world.creatures.size());
      for (std::size_t raw = 0u; raw < ctx.c.world.creatures.size(); ++raw) {
        const auto &cr = ctx.c.world.creatures[raw];
        if (raw > 0u && !cr.ai.active && m::isWizardKind(cr.ai.kind) &&
            cr.ai.health == 0u && cr.ai.corpseA == 0u && cr.ai.corpseB == 0u) {
          continue;
        }
        packed.push_back(raw);
      }
    }
    const std::size_t logicalCount =
        ctx.s.economy.originalRules ? packed.size() : ctx.c.world.creatures.size();
    const std::size_t scanEnd = std::min<std::size_t>(scanBatch.endSlot, logicalCount);
    for (std::size_t bi = scanBatch.startSlot; bi < scanEnd; ++bi)
      scanSlots.push_back(ctx.s.economy.originalRules ? packed[bi] : bi);
  }
  m::AutonomousCreature *bestTarget = nullptr;
  int bestDist = 2000; // Exact 0x00490f20 (0x7d0)
  for (const std::size_t idx : scanSlots) {
    auto &a = ctx.c.world.creatures[idx];
    if (!living(a) || isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner))
      continue;
    const std::int32_t halfW = static_cast<std::int32_t>(std::max(1u, a.width)) * 16;
    const game::Pe32IntVec3 losEnd{
        a.finePosition.x + halfW,
        a.finePosition.y + halfW,
        (a.ai.position.z + static_cast<std::int32_t>(std::max(1u, a.height)) - 1) * 16};
    if (!hasQuarterSubLos3D(ctx.c, ctx.profile, ctx.s, losStart, losEnd,
                            maxSubRange, false))
      continue;
    const int adx = std::abs(game::pe32TorusSignedDelta(a.ai.position.x, ctx.ex.aim.x, dims.x));
    const int ady = std::abs(game::pe32TorusSignedDelta(a.ai.position.y, ctx.ex.aim.y, dims.y));
    const int distMetric = std::max(adx, ady) + (std::abs(adx - ady) / 2);
    if (distMetric < bestDist) {
      bestDist = distMetric;
      bestTarget = &a;
    }
  }
  if (!bestTarget)
    return;
  // Exact Chaos.exe 0x00491100..0x0049128d (512B-1K #20 G07): spawn traveling
  // EffectType 0x2e Guardian bolt delivering damage + flag815=1 on arrival.
  if (!spawnTotemBoltEffect(ctx, 0x2eu, ctx.desc.spellId, muzzleZ, *bestTarget,
                            ctx.ex.damage)) {
    applyGuardianTotemBoltImpact(ctx.c, ctx.profile, ctx.fx, ctx.s, ctx.ex.owner,
                                 ctx.ex.source, ctx.ex.damage, bestTarget->ai.slot);
  }
  ++ctx.ex.appliedCount;
  // Exact Chaos.exe 0x0049128d (512B-1K #20 G07): record local-player spell-journal
  // discovery when Guardian Totem fires on a target.
  (void)recordAuraSpellJournalDiscovery(
      ctx.c, ctx.desc.spellId, bestTarget->ai.owner == ctx.c.world.localOwner,
      bestTarget->ai.slot, bestTarget->ai.position);
}

void pulseTotemOfFear(ZoneTickContext &ctx) {
  const auto dims = ctx.c.world.dimensions;
  const auto &fMeta = spellMetaFor(ctx.s, ctx.desc.spellId);
  const int fStr = fMeta.strength > 0 ? fMeta.strength : ctx.desc.defaultStrength;
  // Exact Chaos.exe 0x0049094e + 0x00490cfc: Totem of Fear reads SpellDef.Duration
  // (+0x6b13c9) both as its aura tile radius and as (Duration >> 1) forced-move step
  // count passed to Creature::TimedForcedMove (0x00522970).
  const int fearSpellDur =
      (ctx.desc.spellId < ctx.s.spells.size() && ctx.s.spells[ctx.desc.spellId].duration > 0)
          ? ctx.s.spells[ctx.desc.spellId].duration
          : int(ctx.desc.defaultDuration);
  const int fearDurationTicks = std::max(1, fearSpellDur >> 1);
  const int rangeTiles =
      ctx.s.economy.originalRules
          ? std::max(1, fearSpellDur)
          : int(std::max(1u, ctx.ex.radius));
  std::vector<std::size_t> scanSlots;
  if (ctx.s.economy.originalRules) {
    // Exact Chaos.exe 0x004908e7 & 0x00490e78 (Effect::TickTotemAura):
    //   endSlot    = min(125, cursor + (125 * SpellDef.Data1) / 100)
    //   nextCursor = (cursor + SpellDef.Data1 < 125) ? (cursor + SpellDef.Data1) : 0
    // Map through c.native.pe32PhaseSlots when populated so rolling slots match
    // Chaos.exe's densely packed CreatureManager (excluding dormant wizards & guards).
    const int batchPct = spellData1(ctx.profile, ctx.desc.spellId, ctx.desc.defaultData1);
    const auto batch =
        game::pe32ComputeGuardianScanBatch(ctx.ex.hopsRemaining, batchPct);
    const unsigned advance = unsigned(std::max(1, batchPct));
    const unsigned nextCursor = batch.startSlot + advance;
    ctx.ex.hopsRemaining =
        nextCursor < game::kPe32GuardianScanPoolCap ? nextCursor : 0u;
    if (!ctx.c.native.pe32PhaseSlots.empty()) {
      std::array<std::size_t, game::kPe32GuardianScanPoolCap> pe32ToNative;
      pe32ToNative.fill(std::size_t(-1));
      const std::size_t n = std::min(ctx.c.world.creatures.size(),
                                     ctx.c.native.pe32PhaseSlots.size());
      for (std::size_t raw = 0u; raw < n; ++raw) {
        const unsigned pSlot = ctx.c.native.pe32PhaseSlots[raw];
        if (ctx.c.world.creatures[raw].ai.active &&
            pSlot < game::kPe32GuardianScanPoolCap) {
          pe32ToNative[pSlot] = raw;
        }
      }
      const std::size_t endIdx =
          std::min<std::size_t>(batch.endSlot, pe32ToNative.size());
      for (std::size_t k = batch.startSlot; k < endIdx; ++k) {
        if (pe32ToNative[k] != std::size_t(-1))
          scanSlots.push_back(pe32ToNative[k]);
      }
    } else {
      const std::size_t endIdx =
          std::min<std::size_t>(batch.endSlot, ctx.c.world.creatures.size());
      for (std::size_t k = batch.startSlot; k < endIdx; ++k)
        scanSlots.push_back(k);
    }
  } else {
    scanSlots.resize(ctx.c.world.creatures.size());
    for (std::size_t k = 0u; k < scanSlots.size(); ++k)
      scanSlots[k] = k;
  }
  // Exact Chaos.exe 0x00490110..0x0049013e (Effect::TickTotemWarmup): ET 0x20
  // increments totem cellZ on slices 0..pillarHeight-2, so ET 0x21 rests at
  // baseZ + (pillarHeight - 1) (e.g. +5 for Totem of Fear).
  const auto pillarSpec = game::pe32TotemPillarSpec(ctx.desc.spellId);
  const int totemTopZ =
      ctx.ex.aim.z + (pillarSpec.valid && pillarSpec.pillarHeight > 1
                          ? (pillarSpec.pillarHeight - 1)
                          : 0);
  for (std::size_t idx : scanSlots) {
    auto &a = ctx.c.world.creatures[idx];
    const bool inRange = ctx.s.economy.originalRules
        ? game::pe32CheckTileRange3D(
              {ctx.ex.aim.x, ctx.ex.aim.y, totemTopZ},
              {a.ai.position.x, a.ai.position.y, a.ai.position.z},
              rangeTiles, dims.x, dims.y)
              .withinRange
        : withinRadius(a.ai.position, ctx.ex.aim, ctx.ex.radius, dims);
    if (!living(a) || (!ctx.s.economy.originalRules && m::isWizardKind(a.ai.kind)) ||
        isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner) || !inRange ||
        isTargetMagicImmune(ctx.c, a.ai.slot))
      continue;
    // Exact Chaos.exe 0x00490aa2 (case 0x5b): skip creatures currently Levitating (+0x798 = status819),
    // and 0x00522970 rejects Spying Eye (species 22) and already forced-moving (+0xde3).
    if (ctx.s.economy.originalRules && ctx.c.maintenance.at(a.ai.slot).status819 != 0u)
      continue;
    auto &exec = ctx.c.execution.at(a.ai.slot);
    game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                 static_cast<std::int32_t>(exec.block963), exec.routeRenewal};
    if (!game::pe32ApplyTimedForcedMove(fm, a.ai.type, fearDurationTicks))
      continue;
    const auto fear = game::pe32EvaluateTerrorResist(
        m::nextRandom(ctx.c.native.random), fStr, a.ai.bravery, fMeta.checkBR);
    if (fear.feared) {
      if (!ctx.s.economy.originalRules)
        ctx.c.maintenance.at(a.ai.slot).status780 = 40u;
      exec.block963 = static_cast<unsigned>(std::max(0, fm.block963));
      pushFleeMove(ctx.c, ctx.profile, ctx.commands, a, ctx.ex.aim);
      a.blockDE3 = fm.blockDE3;
      exec.routeRenewal = fm.readiness6ac;
      // Exact Chaos.exe 0x00490e1f (1-2KB #21 G08): record player spell-journal discovery.
      (void)recordAuraSpellJournalDiscovery(
          ctx.c, ctx.desc.spellId, a.ai.owner == ctx.c.world.localOwner,
          a.ai.slot, a.ai.position);
    }
  }
}

void pulseLoreleiTotem(ZoneTickContext &ctx) {
  const auto dims = ctx.c.world.dimensions;
  cs::NativeCreatureGeometry geometry(ctx.c, ctx.profile.native);
  const int loreleiSpellDur =
      (ctx.desc.spellId < ctx.s.spells.size() && ctx.s.spells[ctx.desc.spellId].duration > 0)
          ? ctx.s.spells[ctx.desc.spellId].duration
          : int(ctx.desc.defaultDuration);
  const unsigned loreleiRadius =
      ctx.s.economy.originalRules
          ? unsigned(std::max(1, loreleiSpellDur))
          : (ctx.ex.radius + 3u);
  const int rangeTiles = int(std::max(1u, loreleiRadius));
  std::vector<std::size_t> scanSlots;
  if (ctx.s.economy.originalRules) {
    // Exact Chaos.exe 0x004908e7 & 0x00490e78 (Effect::TickTotemAura):
    //   endSlot    = min(125, cursor + (125 * SpellDef.Data1) / 100)
    //   nextCursor = (cursor + SpellDef.Data1 < 125) ? (cursor + SpellDef.Data1) : 0
    // Map through c.native.pe32PhaseSlots when populated so rolling slots match
    // Chaos.exe's densely packed CreatureManager (excluding dormant wizards & guards).
    const int batchPct = spellData1(ctx.profile, ctx.desc.spellId, ctx.desc.defaultData1);
    const auto batch =
        game::pe32ComputeGuardianScanBatch(ctx.ex.hopsRemaining, batchPct);
    const unsigned advance = unsigned(std::max(1, batchPct));
    const unsigned nextCursor = batch.startSlot + advance;
    ctx.ex.hopsRemaining =
        nextCursor < game::kPe32GuardianScanPoolCap ? nextCursor : 0u;
    if (!ctx.c.native.pe32PhaseSlots.empty()) {
      std::array<std::size_t, game::kPe32GuardianScanPoolCap> pe32ToNative;
      pe32ToNative.fill(std::size_t(-1));
      const std::size_t n = std::min(ctx.c.world.creatures.size(),
                                     ctx.c.native.pe32PhaseSlots.size());
      for (std::size_t raw = 0u; raw < n; ++raw) {
        const unsigned pSlot = ctx.c.native.pe32PhaseSlots[raw];
        if (ctx.c.world.creatures[raw].ai.active &&
            pSlot < game::kPe32GuardianScanPoolCap) {
          pe32ToNative[pSlot] = raw;
        }
      }
      const std::size_t endIdx =
          std::min<std::size_t>(batch.endSlot, pe32ToNative.size());
      for (std::size_t k = batch.startSlot; k < endIdx; ++k) {
        if (pe32ToNative[k] != std::size_t(-1))
          scanSlots.push_back(pe32ToNative[k]);
      }
    } else {
      const std::size_t endIdx =
          std::min<std::size_t>(batch.endSlot, ctx.c.world.creatures.size());
      for (std::size_t k = batch.startSlot; k < endIdx; ++k)
        scanSlots.push_back(k);
    }
  } else {
    scanSlots.resize(ctx.c.world.creatures.size());
    for (std::size_t k = 0u; k < scanSlots.size(); ++k)
      scanSlots[k] = k;
  }
  // Exact Chaos.exe 0x00490110..0x0049013e (Effect::TickTotemWarmup): ET 0x20
  // increments totem cellZ on slices 0..pillarHeight-2, so ET 0x21 rests at
  // baseZ + (pillarHeight - 1) (+6 for Lorelei).
  const auto pillarSpec = game::pe32TotemPillarSpec(ctx.desc.spellId);
  const int totemTopZ =
      ctx.ex.aim.z + (pillarSpec.valid && pillarSpec.pillarHeight > 1
                          ? (pillarSpec.pillarHeight - 1)
                          : 0);
  for (std::size_t idx : scanSlots) {
    auto &a = ctx.c.world.creatures[idx];
    const bool inRange = ctx.s.economy.originalRules
        ? game::pe32CheckTileRange3D(
              {ctx.ex.aim.x, ctx.ex.aim.y, totemTopZ},
              {a.ai.position.x, a.ai.position.y, a.ai.position.z},
              rangeTiles, dims.x, dims.y)
              .withinRange
        : withinRadius(a.ai.position, ctx.ex.aim, loreleiRadius, dims);
    if (!living(a) || (!ctx.s.economy.originalRules && m::isWizardKind(a.ai.kind)) ||
        isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner) || !inRange ||
        isTargetMagicImmune(ctx.c, a.ai.slot))
      continue;
    if (ctx.s.economy.originalRules) {
      unsigned targetIt = 50u;
      if (const auto it = ctx.profile.dynamicSpecies.find(a.ai.type);
          it != ctx.profile.dynamicSpecies.end())
        targetIt = it->second.intelligence;
      const unsigned str =
          unsigned(std::max(1, ctx.ex.strength > 0 ? ctx.ex.strength : ctx.desc.defaultStrength));
      const unsigned roll = (m::nextRandom(ctx.c.native.random) & 0x7fffffffu) % 100u;
      const unsigned threshold = (str * 100u) / std::max(1u, str + targetIt);
      if (roll >= threshold)
        continue;
      // Exact Chaos.exe 0x00490a82 -> 0x005229d0 (Creature::StartLureMove):
      // Reject if already lured/fleeing (blockDE3 != 0); otherwise set +0x962 = 1,
      // call MoveTo(totem.x, totem.y, totem.z) directly on the totem cell, then set +0xde3/+0x6ac.
      if (!a.block723 && !a.block71c) {
        auto &exec = ctx.c.execution.at(a.ai.slot);
        game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                     static_cast<std::int32_t>(exec.block963), exec.routeRenewal};
        if (game::pe32ApplyFlaggedForcedMove(fm)) {
          exec.block962 = fm.block962;
          ctx.commands.move(a, ctx.ex.aim);
          a.blockDE3 = fm.blockDE3;
          exec.routeRenewal = fm.readiness6ac;
          // Exact Chaos.exe 0x00490e1f (1-2KB #21 G08): record player spell-journal discovery.
          (void)recordAuraSpellJournalDiscovery(
              ctx.c, ctx.desc.spellId, a.ai.owner == ctx.c.world.localOwner,
              a.ai.slot, a.ai.position);
        }
      }
      continue;
    } else {
      ctx.c.maintenance.at(a.ai.slot).status780 = 40u;
    }
    if (!a.ai.motion && !a.block723 && !a.block71c) {
      auto &exec = ctx.c.execution.at(a.ai.slot);
      game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                   static_cast<std::int32_t>(exec.block963), exec.routeRenewal};
      if (!game::pe32ApplyFlaggedForcedMove(fm))
        continue;
      if (auto stand = findLegalStandNear(geometry, a, ctx.ex.aim, dims, 3,
                                          ctx.profile.navigationSeal.empty())) {
        // Exact 0x00490a82 -> 0x005229d0 order: set +0x962 = 1, issue move, then set +0xde3/+0x6ac.
        exec.block962 = fm.block962;
        ctx.commands.move(a, *stand);
        a.blockDE3 = fm.blockDE3;
        exec.routeRenewal = fm.readiness6ac;
      }
    }
  }
}

} // namespace

const std::array<ZonePulseFn, kHandlerKindCount> &totemPulseTable() {
  static const auto table = [] {
    std::array<ZonePulseFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::totemOfLife)] = &pulseTotemOfLife;
    t[kindIdx(Pe32SpellHandlerKind::guardian)] = &pulseGuardianTotem;
    t[kindIdx(Pe32SpellHandlerKind::totemOfFear)] = &pulseTotemOfFear;
    t[kindIdx(Pe32SpellHandlerKind::lorelei)] = &pulseLoreleiTotem;
    return t;
  }();
  return table;
}

namespace {

m::Cell cellFromIdx(const m::Extent &d, std::size_t idx) {
  const std::size_t plane = std::size_t(d.x) * std::size_t(d.y);
  const int z = int(idx / plane);
  const std::size_t rem = idx % plane;
  return {int(rem % std::size_t(d.x)), int(rem / std::size_t(d.x)), z};
}

} // namespace

void clearTotemPillarCell(cs::Continuation &c, const Profile &profile,
                          std::size_t idx) {
  if (idx >= c.native.cells.size())
    return;
  const auto d = c.world.dimensions;
  const bool trackRegional =
      c.native.present && c.native.regionalMaintenance && c.native.route.useRegions &&
      d.x > 0 && d.y > 0 && d.z > 0;
  const m::Cell pos = trackRegional ? cellFromIdx(d, idx) : m::Cell{};
  cs::NativeCreatureGeometry geom(c, profile.native);
  m::NavigationChangeSignature before{};
  if (trackRegional) {
    auto services = cs::nativeRegionalGraphServices(c, profile.native, geom);
    before = m::navigationChangeSignature(pos, services);
  }
  auto &cell = c.native.cells[idx];
  cell.kind = 0u;
  cell.flags &= std::uint16_t(~0x4000u);
  cell.links &= std::uint16_t(~0x0200u);
  if (cell.occupant == 0xffffu && (cell.flags & 0x2000u) == 0u)
    cell.links |= 0x0080u;
  ++c.native.cellEpoch;
  geom.syncEditedCell(idx);
  if (trackRegional) {
    auto services = cs::nativeRegionalGraphServices(c, profile.native, geom);
    const auto after = m::navigationChangeSignature(pos, services);
    m::enqueueNavigationRepair(c.native.regions, pos,
                               m::navigationChangeMode(before, after), d,
                               c.native.regionalMaintenance->state);
  }
}

void setTotemColumnBlocked(cs::Continuation &c, const Profile &profile,
                           m::Cell base, bool blocked, unsigned spellId) {
  const auto d = c.world.dimensions;
  if (base.x < 0 || base.x >= d.x || base.y < 0 || base.y >= d.y)
    return;
  // Exact Chaos.exe 0x0048fdd0 pillar heights: 6 for {69 Totem of Life, 91 Totem of Fear},
  // 7 for {65 Pestilence, 70 Guardian, 92 Lorelei}; fallback 8 if spellId == 0.
  const auto spec = game::pe32TotemPillarSpec(spellId);
  const int height = spec.valid ? spec.pillarHeight : 8;
  const bool trackRegional =
      c.native.present && c.native.regionalMaintenance && c.native.route.useRegions &&
      d.x > 0 && d.y > 0 && d.z > 0;
  cs::NativeCreatureGeometry geom(c, profile.native);
  for (int dz = 0; dz < height; ++dz) {
    const int z = base.z + dz;
    if (z < 0 || z >= d.z)
      continue;
    const std::size_t idx =
        (std::size_t(z) * std::size_t(d.y) + std::size_t(base.y)) *
            std::size_t(d.x) +
        std::size_t(base.x);
    if (idx < c.native.cells.size()) {
      auto &cell = c.native.cells[idx];
      if (blocked) {
        const m::Cell pos{base.x, base.y, z};
        m::NavigationChangeSignature before{};
        if (trackRegional) {
          auto services = cs::nativeRegionalGraphServices(c, profile.native, geom);
          before = m::navigationChangeSignature(pos, services);
        }
        // Exact Chaos.exe 0x0048fdd0: totem pillar cells write tile kind & links bit 0x200
        // and clear the empty-cell skip bit (0x0080) so terrain traversal renders the 3D
        // statue slices [0x14d..0x16d] without setting cell.flags |= 0x4000.
        cell.links = static_cast<std::uint16_t>((cell.links & 0xff7cu) | 0x0200u);
        if (spec.valid) {
          const std::uint16_t sliceTile =
              static_cast<std::uint16_t>(spec.baseTileId + static_cast<std::uint16_t>(dz));
          if (sliceTile < profile.native.terrain.size())
            cell.kind = sliceTile;
        }
        ++c.native.cellEpoch;
        geom.syncEditedCell(idx);
        if (trackRegional) {
          auto services = cs::nativeRegionalGraphServices(c, profile.native, geom);
          const auto after = m::navigationChangeSignature(pos, services);
          m::enqueueNavigationRepair(c.native.regions, pos,
                                     m::navigationChangeMode(before, after), d,
                                     c.native.regionalMaintenance->state);
        }
      } else {
        const bool isTotemTile =
            !spec.valid ||
            (cell.kind >= spec.baseTileId &&
             cell.kind < static_cast<std::uint16_t>(spec.baseTileId + spec.pillarHeight));
        if (isTotemTile && cell.kind != 0u) {
          clearTotemPillarCell(c, profile, idx);
        } else {
          cell.flags &= std::uint16_t(~0x4000u);
          cell.links &= std::uint16_t(~0x0200u);
          ++c.native.cellEpoch;
          geom.syncEditedCell(idx);
        }
      }
    }
  }
}

namespace {

bool hasOverlappingFireOrBlobAt(const cs::NativeWizardState &s,
                                const cs::NativeWizardEffect &self, m::Cell aim, int sliceZ) {
  for (const auto &other : s.effects) {
    if (&other == &self || !other.active || !other.extended)
      continue;
    if (other.spell == 58u && other.extended->hopsRemaining == 64u) {
      for (std::size_t k = 0u; k < other.extended->trailCells.size(); ++k) {
        if (isFireTileCancelledAt(other, k))
          continue;
        const auto &tc = other.extended->trailCells[k];
        if (tc.x == aim.x && tc.y == aim.y && tc.z == sliceZ)
          return true;
      }
    } else if ((other.spell == 58u || other.spell == 33u) &&
               other.extended->aim.x == aim.x && other.extended->aim.y == aim.y &&
               other.extended->aim.z == sliceZ) {
      return true;
    }
  }
  return false;
}

void cancelOverlappingFireAndBlobAt(cs::Continuation &c, const Profile &profile,
                                    cs::NativeWizardState &s,
                                    const cs::NativeWizardEffect &self, m::Cell aim, int sliceZ) {
  const auto dims = c.world.dimensions;
  for (auto &other : s.effects) {
    if (&other == &self || !other.active || !other.extended)
      continue;
    if (other.spell == 58u && other.extended->hopsRemaining == 64u) {
      auto &oex = *other.extended;
      for (std::size_t k = 0u; k < oex.trailCells.size(); ++k) {
        if (isFireTileCancelledAt(other, k))
          continue;
        const auto &tc = oex.trailCells[k];
        if (tc.x == aim.x && tc.y == aim.y && tc.z == sliceZ) {
          // Exact Chaos.exe 0x0048fdd0: replacing the burning base cell with a totem
          // slice removes the ET 14 Fire effect without clearing 0x10 on the base cell
          // itself (only clearing any fire bit above at z+1). Mark with cancelled
          // birthTick sentinel 0x7ffu so mid-tick interleaved Fire cluster iteration
          // never shifts indices and skips a live Fire tile; compaction removes it.
          const int tz = tc.z + 1;
          if (tc.x >= 0 && tc.x < dims.x && tc.y >= 0 && tc.y < dims.y && tz >= 0 &&
              tz < dims.z) {
            const std::size_t idx =
                (std::size_t(tz) * std::size_t(dims.y) + std::size_t(tc.y)) *
                    std::size_t(dims.x) +
                std::size_t(tc.x);
            if (idx < c.native.cells.size() && (c.native.cells[idx].flags & 0x10u) != 0u) {
              c.native.cells[idx].flags &= ~0x10u;
              ++c.native.cellEpoch;
              cs::NativeCreatureGeometry(c, profile.native).syncEditedCell(idx);
            }
          }
          cancelFireTileAt(other, k);
        }
      }
    } else if ((other.spell == 58u || other.spell == 33u) &&
               other.extended->aim.x == aim.x && other.extended->aim.y == aim.y &&
               other.extended->aim.z == sliceZ) {
      other.active = false;
      other.extended.reset();
    }
  }
}

void applyTotemWarmupTileWrite(cs::Continuation &c, const Profile &profile, m::Cell aim,
                               int sliceZ, std::uint16_t writtenTileId) {
  const auto dims = c.world.dimensions;
  if (sliceZ < 0 || sliceZ >= dims.z || aim.x < 0 || aim.x >= dims.x || aim.y < 0 ||
      aim.y >= dims.y || c.native.cells.empty()) {
    return;
  }
  const std::size_t sIdx =
      (std::size_t(sliceZ) * std::size_t(dims.y) + std::size_t(aim.y)) * std::size_t(dims.x) +
      std::size_t(aim.x);
  if (sIdx >= c.native.cells.size())
    return;
  const bool trackRegional =
      c.native.present && c.native.regionalMaintenance && c.native.route.useRegions;
  const m::Cell pos{aim.x, aim.y, sliceZ};
  cs::NativeCreatureGeometry geom(c, profile.native);
  m::NavigationChangeSignature before{};
  if (trackRegional) {
    auto services = cs::nativeRegionalGraphServices(c, profile.native, geom);
    before = m::navigationChangeSignature(pos, services);
  }
  // Exact Chaos.exe 0x0048fdd0 (Effect::TickTotemWarmup): write totem tile ID
  // and update cell.links (+8: clear bits 0..1 and empty-cell skip bit 0x0080,
  // set bit 0x200), NEVER cell.flags |= 0x4000.
  c.native.cells[sIdx].links =
      static_cast<std::uint16_t>((c.native.cells[sIdx].links & 0xff7cu) | 0x0200u);
  if (writtenTileId < profile.native.terrain.size())
    c.native.cells[sIdx].kind = writtenTileId;
  ++c.native.cellEpoch;
  geom.syncEditedCell(sIdx);
  // Exact Chaos.exe 0x0049005a..0x0049010b: classify cell edit and enqueue regional repair.
  if (trackRegional) {
    auto services = cs::nativeRegionalGraphServices(c, profile.native, geom);
    const auto after = m::navigationChangeSignature(pos, services);
    m::enqueueNavigationRepair(c.native.regions, pos,
                               m::navigationChangeMode(before, after), dims,
                               c.native.regionalMaintenance->state);
  }
}

} // namespace

// Exact Chaos.exe 0x0048fdd0 Effect::TickTotemWarmup (GAP-1K-11):
// Step rising totem slices 0..pillarHeight-1 via pe32StepTotemWarmupSlice during
// warmup (tracked by e.placement.parameters[0], leaving ex.hopsRemaining at 0 for
// post-warmup rolling cursor scans); abort if a rising slice is obstructed by
// a creature or world object, cancel overlapping Fire/Blob, and emit
// kPe32SoundTotemRise on slice 1. Returns true if the totem was aborted.
bool stepTotemWarmup(cs::Continuation &c, const Profile &profile, cs::NativeWizardState &s,
                     const Pe32SpellDescriptor &, cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  if (ex.appliedCount != 0u || ex.pulseCounter == 0u || !s.economy.originalRules)
    return false;
  const auto spec = game::pe32TotemPillarSpec(e.spell);
  if (!spec.valid)
    return false;
  const int sliceIdx = int(e.placement.parameters[0]);
  if (sliceIdx < 0 || sliceIdx >= spec.pillarHeight)
    return false;

  const int sliceZ = ex.aim.z + sliceIdx;
  bool hasCreature = false;
  for (const auto &a : c.world.creatures) {
    if (living(a) && a.ai.position.x == ex.aim.x && a.ai.position.y == ex.aim.y &&
        a.ai.position.z == sliceZ) {
      hasCreature = true;
      break;
    }
  }
  bool hasItem = false;
  for (const auto &obj : c.native.worldObjects) {
    if (obj.active && obj.position.x == ex.aim.x && obj.position.y == ex.aim.y &&
        obj.position.z == sliceZ) {
      hasItem = true;
      break;
    }
  }
  const bool hasFireOrBlob = hasOverlappingFireOrBlobAt(s, e, ex.aim, sliceZ);
  const auto res =
      game::pe32StepTotemWarmupSlice(e.spell, sliceIdx, hasItem, hasCreature, hasFireOrBlob);
  const m::Cell sliceCell{ex.aim.x, ex.aim.y, sliceZ};
  // Exact Chaos.exe 0x0048fde4..0x0048fe13 -> 0x0048fefb:
  //   1. cell.worldObject (+0x6, hasItem) aborts BEFORE playing 727 (0x48fde4).
  //   2. sliceIdx == 1 plays 727 at (aim.x, aim.y, sliceZ) (0x48fe13).
  //   3. cell.occupant (+0x4, hasCreature) aborts AFTER playing 727 (0x48fefb).
  //   4. On abort (0x48d881 -> 0x49a4a0 + 0x4943f0), emit 1011 at sliceCell,
  //      refund mana, and destroy the ET 32 warmup effect WITHOUT tearing down
  //      already-placed lower pillar slices.
  if (!hasItem && sliceIdx == 1) {
    SimulationAudioCue cue;
    cue.tick = c.native.tick;
    cue.kind = SimulationCueKind::artifactAudio;
    cue.spellOrCueId = game::kPe32SoundTotemRise;
    cue.actorSlot = ex.source;
    cue.position = sliceCell;
    recordSimulationCue(c, cue);
  }
  if (res.aborted) {
    const int refundCost = spellManaCost(s, e.spell);
    const bool casterValid = ex.source < c.world.creatures.size();
    const std::int32_t casterSpecies =
        casterValid ? static_cast<std::int32_t>(c.world.creatures[ex.source].ai.type) : -1;
    const std::uint32_t flag5c = (refundCost <= 0) ? 4u : 0u;
    const auto failOut = game::pe32EvaluateEffect64CastFailure(
        true, false, casterValid, flag5c, casterSpecies, refundCost);
    if (failOut.playFailSound) {
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::artifactAudio, failOut.soundId,
              ex.source, 0u, sliceCell});
    }
    if (failOut.manaRefundFp8 > 0u)
      addWizardMana(s, ex.source, failOut.manaRefundFp8);
    e.active = false;
    e.extended.reset();
    return true;
  }
  if (res.cancelFireAndBlob)
    cancelOverlappingFireAndBlobAt(c, profile, s, e, ex.aim, sliceZ);
  applyTotemWarmupTileWrite(c, profile, ex.aim, sliceZ, res.writtenTileId);
  ++e.placement.parameters[0];
  return false;
}

void tickTotemEffect(cs::Continuation &c, const Profile &profile,
                     m::OwnedCreatureCommands &commands, const cs::NativeConsequences &fx,
                     cs::NativeWizardState &s, const Pe32SpellDescriptor &desc,
                     unsigned slotIdx, cs::NativeWizardEffect &e) {
  if (stepTotemWarmup(c, profile, s, desc, e))
    return;
  auto &ex = *e.extended;
  if (e.placement.parameters[0] == 0u && ex.appliedCount == 0u && ex.pulseCounter == 0u)
    setTotemColumnBlocked(c, profile, ex.aim, true, e.spell);
  if (ex.pulseCounter == 0) {
    const unsigned beforeApplied = ex.appliedCount;
    ZoneTickContext zctx{c, profile, commands, fx, s, desc, ex, slotIdx};
    if (const auto pulseFn = totemPulseTable()[kindIdx(desc.kind)])
      pulseFn(zctx);
    // Exact Chaos.exe 0x00491100 (Guardian) & 0x00491481 (Totem of Life):
    // only reload cooldown when a target was found; Fear/Lorelei always reload.
    const bool targetGatedCooldown = (desc.kind == Pe32SpellHandlerKind::guardian ||
                                      desc.kind == Pe32SpellHandlerKind::totemOfLife);
    if (!targetGatedCooldown) {
      ++ex.appliedCount;
      // Exact Chaos.exe 0x004908a0 (1-2KB #21 G01): Totem of Fear (91) and
      // Lorelei (92) step rolling creature batches every tick under originalRules.
      ex.pulseCounter = s.economy.originalRules ? 0u : ex.pulseInterval;
    } else if (ex.appliedCount > beforeApplied) {
      // Exact Chaos.exe 0x00490edf / 0x004912df: pre-decrements cooldown before
      // checking > 0, so a reload of N waits N ticks (pulseCounter = N - 1).
      ex.pulseCounter = (s.economy.originalRules && ex.pulseInterval > 0u)
                            ? (ex.pulseInterval - 1u)
                            : ex.pulseInterval;
    }
  } else {
    --ex.pulseCounter;
  }
  // Exact Chaos.exe 0x004908a0 / 0x00490ed0 / 0x004912d0: active totems (ET 0x21:
  // 69 Totem of Life, 70 Guardian, 91 Totem of Fear, 92 Lorelei) never expire by
  // duration timer; they persist until collapsed by blast/terrain/Disenchant or
  // owner death (EffectManager::TeardownOwnerTotems, 0x0049e170).
  if (!s.economy.originalRules) {
    if (ex.remainingTicks <= 1) {
      setTotemColumnBlocked(c, profile, ex.aim, false, e.spell);
      increment(s.expirations);
      e.active = false;
      e.extended.reset();
    } else {
      --ex.remainingTicks;
    }
  }
}

} // namespace mnm::encounter::spell_detail

namespace mnm::encounter {
using namespace spell_detail;

unsigned teardownOwnerTotemEffects(cs::Continuation &c, const Profile &profile,
                                   unsigned owner) {
  // Exact Chaos.exe 0x0049e170 -> 0x00490260 (EffectManager::TeardownOwnerTotems):
  // Collapse all active totem pillars (65/69/70/91/92) owned by `owner`, clearing
  // their terrain tiles and deactivating the effects.
  if (!c.native.wizards)
    return 0u;
  unsigned collapsed = 0u;
  for (auto &ef : c.native.wizards->effects) {
    if (!ef.active || !ef.extended)
      continue;
    if (ef.extended->owner != owner)
      continue;
    if (ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery)
      continue;
    const bool isTotemSpell =
        ef.extended->kind == cs::NativeExtendedEffectKind::totem ||
        ef.spell == 65u || ef.spell == 69u || ef.spell == 70u ||
        ef.spell == 91u || ef.spell == 92u;
    if (!isTotemSpell)
      continue;
    setTotemColumnBlocked(c, profile, ef.extended->aim, false, ef.spell);
    ef.active = false;
    ef.extended.reset();
    ++collapsed;
  }
  return collapsed;
}

} // namespace mnm::encounter
