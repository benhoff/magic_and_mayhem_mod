#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_los_projectile.hpp"
#include "../command-session/native_owner_sources.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::spell_detail {
namespace {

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
  const auto &pestMeta = spellMetaFor(ctx.s, 65u);
  const int pestStr =
      pestMeta.strength > 0 ? pestMeta.strength : game::kPe32PestilenceDefaultStrength;
  const std::size_t count = ctx.c.world.creatures.size();
  if (count == 0u)
    return;
  // Exact Chaos.exe 0x00491367..0x0049138c (G03): incremental cursor batching
  // cursor + floor(Data1 * 125 / 100), clamped at 125 (0x7d) with cursor wrap to 0.
  const int lifeData1 = spellData1(ctx.profile, ctx.desc.spellId, ctx.desc.defaultData1);
  const auto scanBatch =
      game::pe32ComputeGuardianScanBatch(ctx.ex.hopsRemaining, lifeData1);
  ctx.ex.hopsRemaining = scanBatch.nextCursor;
  const std::size_t scanEnd = std::min<std::size_t>(scanBatch.endSlot, count);
  for (std::size_t idx = scanBatch.startSlot; idx < scanEnd; ++idx) {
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
    const unsigned before = a.ai.health;
    ctx.fx.maintenance.health(a, std::max(1, ctx.ex.damage), int(ctx.ex.owner), true);
    if (a.ai.health > before)
      increment(ctx.s.heals);
    auto &maint = ctx.c.maintenance.at(a.ai.slot);
    if (ctx.s.economy.originalRules) {
      // Exact Chaos.exe 0x00498b73..0x00498be7 (ET 42 / 0x2a):
      // Only when poisoned (+0x114 != 0), draw SIM PRNG 0x006e1ac8 and cure via
      // 0x00516150 strictly when rollPct > floor(100 * SPELL[65].Strength / (Strength + MR)).
      if (maint.status114 > 0u) {
        const auto cure = game::pe32EvaluateTotemOfLifePoisonCure(
            true, m::nextRandom(ctx.c.native.random),
            targetMagicResist(ctx.c, ctx.profile, a), pestStr);
        if (cure.cured)
          maint.status114 = 0u;
      }
    } else {
      maint.status8d5 = 0;
      maint.status114 = 0;
    }
    ctx.ex.target = static_cast<unsigned>((idx + 1u) % count);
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
  const std::size_t scanEnd =
      std::min<std::size_t>(scanBatch.endSlot, ctx.c.world.creatures.size());
  m::AutonomousCreature *bestTarget = nullptr;
  int bestDist = 2000; // Exact 0x00490f20 (0x7d0)
  for (std::size_t idx = scanBatch.startSlot; idx < scanEnd; ++idx) {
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
  if (!isTargetMagicImmune(ctx.c, bestTarget->ai.slot, &ctx.profile)) {
    ctx.fx.damage(*bestTarget, std::max(1, ctx.ex.damage), int(ctx.ex.owner), ctx.ex.source);
    // Exact Chaos.exe 0x004970e0 (EffectType 0x2e Guardian bolt impact): sets +0x815 = 1
    // so autonomous AI priority response (0x005195da) triggers Guardian avoidance retreat.
    bestTarget->ai.flag815 = 1u;
    increment(ctx.s.impacts);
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
  const int fearData1 =
      (ctx.desc.spellId < ctx.profile.spellCfg.size() &&
       ctx.profile.spellCfg[ctx.desc.spellId].loaded &&
       ctx.profile.spellCfg[ctx.desc.spellId].data1 > 0)
          ? ctx.profile.spellCfg[ctx.desc.spellId].data1
          : ctx.desc.defaultData1;
  const int fearDurationTicks = std::max(1, fearData1 >> 1);
  const int rangeTiles = int(std::max(1u, ctx.ex.radius));
  std::size_t scanStart = 0u;
  std::size_t scanEnd = ctx.c.world.creatures.size();
  if (ctx.s.economy.originalRules) {
    const int batchPct =
        (ctx.desc.spellId < ctx.profile.spellCfg.size() &&
         ctx.profile.spellCfg[ctx.desc.spellId].loaded &&
         ctx.profile.spellCfg[ctx.desc.spellId].data3 > 0)
            ? ctx.profile.spellCfg[ctx.desc.spellId].data3
            : 4;
    const auto batch =
        game::pe32ComputeGuardianScanBatch(ctx.ex.hopsRemaining, batchPct);
    ctx.ex.hopsRemaining = batch.nextCursor;
    scanStart = batch.startSlot;
    scanEnd = std::min<std::size_t>(batch.endSlot, ctx.c.world.creatures.size());
  }
  for (std::size_t idx = scanStart; idx < scanEnd; ++idx) {
    auto &a = ctx.c.world.creatures[idx];
    const bool inRange = ctx.s.economy.originalRules
        ? game::pe32CheckTileRange3D(
              {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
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
                                 static_cast<std::int32_t>(exec.block963), a.ai.readiness};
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
      a.ai.readiness = fm.readiness6ac;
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
  const unsigned loreleiRadius =
      ctx.s.economy.originalRules ? ctx.ex.radius : (ctx.ex.radius + 3u);
  const int rangeTiles = int(std::max(1u, loreleiRadius));
  std::size_t scanStart = 0u;
  std::size_t scanEnd = ctx.c.world.creatures.size();
  if (ctx.s.economy.originalRules) {
    const int batchPct =
        (ctx.desc.spellId < ctx.profile.spellCfg.size() &&
         ctx.profile.spellCfg[ctx.desc.spellId].loaded &&
         ctx.profile.spellCfg[ctx.desc.spellId].data3 > 0)
            ? ctx.profile.spellCfg[ctx.desc.spellId].data3
            : 4;
    const auto batch =
        game::pe32ComputeGuardianScanBatch(ctx.ex.hopsRemaining, batchPct);
    ctx.ex.hopsRemaining = batch.nextCursor;
    scanStart = batch.startSlot;
    scanEnd = std::min<std::size_t>(batch.endSlot, ctx.c.world.creatures.size());
  }
  for (std::size_t idx = scanStart; idx < scanEnd; ++idx) {
    auto &a = ctx.c.world.creatures[idx];
    const bool inRange = ctx.s.economy.originalRules
        ? game::pe32CheckTileRange3D(
              {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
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
                                     static_cast<std::int32_t>(exec.block963), a.ai.readiness};
        if (game::pe32ApplyFlaggedForcedMove(fm)) {
          exec.block962 = fm.block962;
          ctx.commands.move(a, ctx.ex.aim);
          a.blockDE3 = fm.blockDE3;
          a.ai.readiness = fm.readiness6ac;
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
                                   static_cast<std::int32_t>(exec.block963), a.ai.readiness};
      if (!game::pe32ApplyFlaggedForcedMove(fm))
        continue;
      if (auto stand = findLegalStandNear(geometry, a, ctx.ex.aim, dims, 3,
                                          ctx.profile.navigationSeal.empty())) {
        // Exact 0x00490a82 -> 0x005229d0 order: set +0x962 = 1, issue move, then set +0xde3/+0x6ac.
        exec.block962 = fm.block962;
        ctx.commands.move(a, *stand);
        a.blockDE3 = fm.blockDE3;
        a.ai.readiness = fm.readiness6ac;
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

void setTotemColumnBlocked(cs::Continuation &c, const Profile &profile,
                           m::Cell base, bool blocked, unsigned spellId) {
  const auto d = c.world.dimensions;
  if (base.x < 0 || base.x >= d.x || base.y < 0 || base.y >= d.y)
    return;
  // Exact Chaos.exe 0x0048fdd0 pillar heights: 6 for {69 Totem of Life, 91 Totem of Fear},
  // 7 for {65 Pestilence, 70 Guardian, 92 Lorelei}; fallback 8 if spellId == 0.
  const auto spec = game::pe32TotemPillarSpec(spellId);
  const int height = spec.valid ? spec.pillarHeight : 8;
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
        cell.flags |= 0x4000u;
        cell.links = static_cast<std::uint16_t>((cell.links & 0xfffcu) | 0x0200u);
        if (spec.valid) {
          const std::uint16_t sliceTile =
              static_cast<std::uint16_t>(spec.baseTileId + static_cast<std::uint16_t>(dz));
          if (sliceTile < profile.native.terrain.size())
            cell.kind = sliceTile;
        }
      } else {
        cell.flags &= std::uint16_t(~0x4000u);
        if (spec.valid &&
            cell.kind >= spec.baseTileId &&
            cell.kind < static_cast<std::uint16_t>(spec.baseTileId + spec.pillarHeight)) {
          cell.kind = 0u;
        }
      }
      ++c.native.cellEpoch;
      geom.syncEditedCell(idx);
    }
  }
}

} // namespace mnm::encounter::spell_detail
