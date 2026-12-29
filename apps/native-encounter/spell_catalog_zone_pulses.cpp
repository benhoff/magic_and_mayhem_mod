#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_kinematics_pushback.hpp"
#include "../../game/simulation/pe32_spell_cast_rules.hpp"
#include "../../game/simulation/pe32_spell_mechanics.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../../reconstruction/creature-ai/ownership_helpers.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::spell_detail {
namespace {

void pulseFireZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x0048db4c (SPELL_58 Fire):
  // Only creatures occupying an active burning cell (fc.x, fc.y, fc.z or fc.z+1) take
  // species-specific CreatureDef.FireDamage and ignite (not adjacent tiles in ex.radius,
  // and not skipping allies — walking into any ground fire burns non-fire-immune actors).
  const auto dims = ctx.c.world.dimensions;
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  const int fallbackDmg = std::max(1, ctx.ex.damage > 0 ? ctx.ex.damage : ctx.desc.defaultDamage);
  auto overlapsFireCell = [&](const m::AutonomousCreature &a, const m::Cell &fc) -> bool {
    if (a.ai.position.z != fc.z && a.ai.position.z != fc.z + 1)
      return false;
    const int w = std::max(1, int(a.width));
    for (int oy = 0; oy < w; ++oy) {
      for (int ox = 0; ox < w; ++ox) {
        const int fx = wrapToroidal && dims.x > 0
                           ? wrapCoord(a.ai.position.x + ox, dims.x)
                           : (a.ai.position.x + ox);
        const int fy = wrapToroidal && dims.y > 0
                           ? wrapCoord(a.ai.position.y + oy, dims.y)
                           : (a.ai.position.y + oy);
        if (fx == fc.x && fy == fc.y)
          return true;
      }
    }
    return false;
  };
  for (auto &a : ctx.c.world.creatures) {
    if (!living(a) ||
        (!ctx.s.economy.originalRules && isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner)) ||
        isTargetMagicImmune(ctx.c, a.ai.slot))
      continue;
    bool inFire = false;
    if (ctx.s.economy.originalRules) {
      if (!ctx.ex.trailCells.empty()) {
        for (const auto &fc : ctx.ex.trailCells) {
          if (overlapsFireCell(a, fc)) {
            inFire = true;
            break;
          }
        }
      } else {
        inFire = overlapsFireCell(a, ctx.ex.aim);
      }
    } else {
      inFire = withinRadius(a.ai.position, ctx.ex.aim, ctx.ex.radius, dims) ||
               std::any_of(ctx.ex.trailCells.begin(), ctx.ex.trailCells.end(),
                           [&](m::Cell fc) { return overlapsFireCell(a, fc); });
    }
    if (!inFire)
      continue;
    if (ctx.ex.damage > 0) {
      const int fireDmg = game::pe32ResolveFireTileDamage(
          targetFireDamage(ctx.profile, a), a.protection8c9 > 0, fallbackDmg);
      if (fireDmg > 0) {
        ctx.fx.damage(a, fireDmg, int(ctx.ex.owner), ctx.ex.source);
        increment(ctx.s.impacts);
      }
    }
    if (living(a) && a.protection8c9 == 0) {
      const unsigned burnTime =
          a.ai.type < ctx.profile.native.types.size()
              ? ctx.profile.native.types[a.ai.type].burnTime
              : 0u;
      if (burnTime > 0u) {
        auto &maint = ctx.c.maintenance.at(a.ai.slot);
        // Exact Chaos.exe Effect 14 (TickFire): only ignite creatures that are not
        // already burning (status744 == 0); do not reset an active burn countdown.
        if (maint.status744 == 0u) {
          maint.status748 = unsigned(std::max<std::int32_t>(
              1, ctx.profile.pe32StatusTick.spell58FireData1));
          maint.status744 = burnTime;
          maint.status74c = ctx.ex.owner;
        }
      }
    }
  }

  // Exact Chaos.exe 0x0048a540 (Effect::TickFireSpread):
  // Under originalRules, Fire spread runs on exact spreadTimer cadence from
  // stepPersistentZone (0x00497ef1 -> 0x0048a540 on c.native.random).
  if (!ctx.s.economy.originalRules && !ctx.ex.trailCells.empty() &&
      ctx.ex.trailCells.size() < 24u && dims.x > 0 && dims.y > 0 && dims.z > 1) {
    const m::Cell seed = ctx.ex.trailCells.back();
    auto nextFireSpreadPrng = [&]() -> std::uint32_t {
      // Draw from ctx.s.random (effect stream) so c.native.random lockstep tick cadence
      // is preserved on synthetic pulseInterval ticks (0x00497e89 draws per-tick roll on c.native.random).
      return m::nextRandom(ctx.s.random);
    };
    auto probeCell = [&](std::int32_t x, std::int32_t y,
                         std::int32_t z) -> game::Pe32FireSpreadCellInfo {
      game::Pe32FireSpreadCellInfo info;
      if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
        return info;
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
              std::size_t(dims.x) +
          std::size_t(x);
      if (idx >= ctx.c.native.cells.size())
        return info;
      const auto &cell = ctx.c.native.cells[idx];
      info.tileId = cell.kind;
      info.flags = cell.flags;
      // Treat already-burning trail cells as blocked (0x10) so spread steps to an unburned cell
      // while still permitting upward spread into an unburned (seed.x, seed.y, seed.z + 1).
      for (const auto &tc : ctx.ex.trailCells) {
        if (tc.x == x && tc.y == y && tc.z == z) {
          info.flags |= game::kPe32FireBlockedCellFlag;
          break;
        }
      }
      info.flammability = terrainFlammabilityA0(ctx.profile, cell.kind);
      return info;
    };
    const auto spread = game::pe32EvaluateFireSpreadLazy(
        {seed.x, seed.y, seed.z}, {dims.x, dims.y, dims.z}, nextFireSpreadPrng, probeCell);
    if (spread.spread) {
      // Exact Chaos.exe 0x0048a628 -> EffectManager::Alloc (0x0049cdb0):
      // when all 1875 dynamic slots [125..1999] are full, Alloc runs 0x0049cdf3
      // pool-full eviction and returns NULL, aborting this spread.
      if (ctx.s.economy.originalRules &&
          pe32DynamicEffectPoolUsed(ctx.s, ctx.c.native.tick, &ctx.c) >= 1875u) {
        evictPe32EffectsOnPoolFull(ctx.c, ctx.profile, ctx.s);
        return;
      }
      const m::Cell nextCell{spread.targetCell.x, spread.targetCell.y, spread.targetCell.z};
      const bool insideBorder =
          ctx.profile.navigationSeal.empty() ||
          (nextCell.x >= 1 && nextCell.x < dims.x - 1 &&
           nextCell.y >= 1 && nextCell.y < dims.y - 1);
      bool alreadyBurning =
          std::find(ctx.ex.trailCells.begin(), ctx.ex.trailCells.end(), nextCell) !=
          ctx.ex.trailCells.end();
      unsigned freeSlot = UINT32_MAX;
      for (unsigned si = 0u; si < ctx.s.effects.size(); ++si) {
        const auto &ef = ctx.s.effects[si];
        if (!ef.active) {
          if (freeSlot == UINT32_MAX)
            freeSlot = si;
        } else if (ef.spell == 58u && ef.extended && ef.extended->aim == nextCell) {
          alreadyBurning = true;
        }
      }
      // Exact Chaos.exe 0x0048a62f (G07): abort Fire 0x0e spawn if effect pool is exhausted;
      // otherwise initialize an independent Fire EffectType 0x0e at nextCell.
      if (insideBorder && !alreadyBurning && freeSlot != UINT32_MAX) {
        auto &child = ctx.s.effects[freeSlot];
        const unsigned gen = child.generation;
        child = {};
        child.generation = gen;
        increment(child.generation);
        child.active = true;
        child.spell = 58u;
        cs::NativeExtendedEffect cex = ctx.ex;
        cex.aim = nextCell;
        cex.trailCells.clear();
        cex.trailCells.push_back(nextCell);
        child.extended = std::move(cex);
        if (ctx.s.economy.originalRules)
          child.placement.parameters[kPe32FireClusterOrdParam] =
              allocatePe32FireClusterOrd(ctx.s, ctx.c.native.tick, 2u,
                                         &ctx.c.native.projectiles);
        ctx.ex.trailCells.push_back(nextCell);
        markFireCellHazardFlags(ctx.c, ctx.profile, nextCell);
      }
    }
  }
}

} // namespace

bool enterEntangledBehavior6(cs::Continuation &c, const Profile &profile,
                             m::OwnedCreatureCommands &commands,
                             m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0050cf30 (Creature::EnterEntangledBehavior6):
  //   - Species 27 (Hermes) resets via 0x0050ab30 and returns.
  //   - Rejects prevBehavior==8, mode!=0, species==22, and unwinged levitating non-Ornithopter.
  //   - Does NOT exclude wizards (0, 24, 25, 26).
  //   - Clears marker/blockDE3/block962/block963/readiness, decrements melee opponent incoming,
  //     and enters behavior 6 when alive.
  const unsigned slot = a.ai.slot;
  const auto &maint = c.maintenance.at(slot);
  auto &exec = c.execution.at(slot);
  std::uint32_t equipMode = 0u;
  if (maint.flight809 > 0u) {
    equipMode = 3u;
  } else if (maint.status8c5 > 0u && a.rangedDistance > 0 &&
             !hasActiveArtifactEffect(c, slot, 21u)) {
    equipMode = 2u;
  } else if (maint.status821 > 0u) {
    const unsigned baseCombat =
        m::isWizardKind(a.ai.kind) ? profile.wizardBaseCombatRating(slot) : 0u;
    if (exec.valueScale8ed > baseCombat)
      equipMode = 1u;
  }

  game::Pe32EntangleCreatureState st;
  st.speciesId = static_cast<std::int32_t>(a.ai.type);
  st.prevBehavior = a.ai.pending;
  st.behavior = a.ai.behavior;
  st.mode = a.mode;
  st.health = a.ai.health;
  st.hasLevitateVisual = maint.status819 > 0u;
  st.speciesCanFly = targetCanFly(profile, a);
  st.wizardEquipMode = equipMode;
  st.hasMeleeSlot = a.ai.engaged != 0u;
  st.action = a.ai.action;
  st.meleeTargetSlot = a.ai.target;
  st.alternateTargetSlot = a.alternateTarget;

  const auto outcome = game::pe32EvaluateEnterEntangledBehavior6(st);
  if (outcome.resetHermes) {
    commands.reset(a);
    return false;
  }
  if (!outcome.applied)
    return false;

  if (outcome.clearCombatRouteFlags) {
    game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                 static_cast<std::int32_t>(exec.block963), a.ai.readiness};
    game::pe32SetForcedMoveFlag(fm, 0u);
    a.ai.marker = 0u;
    a.blockDE3 = fm.blockDE3;
    exec.block962 = fm.block962;
    exec.block963 = static_cast<unsigned>(fm.block963);
    a.ai.readiness = 0u;
  }
  if (outcome.clearMeleeSlot) {
    a.ai.engaged = 0u;
    if (outcome.decrementIncomingTargetSlot &&
        *outcome.decrementIncomingTargetSlot < c.world.creatures.size()) {
      auto &peer = c.world.creatures[*outcome.decrementIncomingTargetSlot];
      if (peer.ai.incoming > 0u)
        --peer.ai.incoming;
    }
  }
  if (outcome.transitionToBehavior6) {
    // Exact Chaos.exe 0x0050cf30: EnterEntangledBehavior6 preserves +0x64c (a.ai.target).
    commands.transition(a, game::kPe32EntangledBehavior);
  }
  return true;
}

void immobilizeStickyHazardTargets(ZoneTickContext &ctx, bool applyContactDamage) {
  const auto dims = ctx.c.world.dimensions;
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  // Exact Chaos.exe 0x00497d93..0x00497dca & 0x0048d941..0x0048d99b:
  // Gooey Blob (ET 26) entangles/damages ONLY the living creature occupying
  // MapCell(ex.aim).occupant (exact Z — never flying creatures 1 layer above),
  // without an alliance check (friendly fire applies).
  if (ctx.desc.kind == Pe32SpellHandlerKind::gooeyBlob &&
      ctx.s.economy.originalRules && !ctx.c.native.cells.empty() &&
      dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      ctx.ex.aim.x >= 0 && ctx.ex.aim.x < dims.x &&
      ctx.ex.aim.y >= 0 && ctx.ex.aim.y < dims.y &&
      ctx.ex.aim.z >= 0 && ctx.ex.aim.z < dims.z) {
    const std::size_t aimIdx =
        (std::size_t(ctx.ex.aim.z) * std::size_t(dims.y) + std::size_t(ctx.ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ctx.ex.aim.x);
    if (aimIdx >= ctx.c.native.cells.size() ||
        ctx.c.native.cells[aimIdx].occupant == 0xffffu ||
        ctx.c.native.cells[aimIdx].occupant == 0u) {
      return;
    }
    const unsigned occSlot = unsigned(ctx.c.native.cells[aimIdx].occupant - 1u);
    if (occSlot >= ctx.c.world.creatures.size())
      return;
    auto &a = ctx.c.world.creatures[occSlot];
    if (!living(a) || isTargetMagicImmune(ctx.c, a.ai.slot, &ctx.profile))
      return;
    (void)enterEntangledBehavior6(ctx.c, ctx.profile, ctx.commands, a);
    if (applyContactDamage && ctx.ex.damage > 0) {
      ctx.fx.damage(a, ctx.ex.damage, int(ctx.ex.owner), ctx.ex.source);
      increment(ctx.s.impacts);
    }
    return;
  }
  const bool entangleAllies =
      ctx.desc.kind == Pe32SpellHandlerKind::gooeyBlob &&
      ctx.s.economy.originalRules;
  for (auto &a : ctx.c.world.creatures) {
    if (!living(a) ||
        (!entangleAllies && isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner)) ||
        isTargetMagicImmune(ctx.c, a.ai.slot, &ctx.profile))
      continue;
    const int w = std::max(1, int(a.width));
    bool inZone = false;
    for (int dy = 0; dy < w && !inZone; ++dy) {
      for (int dx = 0; dx < w && !inZone; ++dx) {
        const int fx = wrapToroidal ? wrapCoord(a.ai.position.x + dx, dims.x)
                                    : std::clamp(a.ai.position.x + dx, 0, dims.x - 1);
        const int fy = wrapToroidal ? wrapCoord(a.ai.position.y + dy, dims.y)
                                    : std::clamp(a.ai.position.y + dy, 0, dims.y - 1);
        for (const auto &tc : ctx.ex.trailCells) {
          if (tc.x == fx && tc.y == fy && std::abs(tc.z - a.ai.position.z) <= 1) {
            inZone = true;
            break;
          }
        }
      }
    }
    if (!inZone)
      continue;
    // Exact Chaos.exe 0x0048ad20: Gooey Blob expands across all 4 tiles of a 2x2 creature.
    if (ctx.desc.kind == Pe32SpellHandlerKind::gooeyBlob && a.width == 2u)
      expandGooeyBlob2x2Footprint(ctx.c, ctx.profile, ctx.ex);
    // Exact Chaos.exe 0x0050cf30: EnterEntangledBehavior6 (includes wizards, applies
    // species/mode/levitate guards) does NOT set block723 (+0x723), allowing
    // idle_gesture (0x00516862) to keep rolling on entangled actors.
    if (enterEntangledBehavior6(ctx.c, ctx.profile, ctx.commands, a) &&
        !(ctx.c.native.wizards && ctx.c.native.wizards->economy.originalRules)) {
      a.block723 = 1;
    }
    if (applyContactDamage && (ctx.ex.appliedCount > 0u || ctx.desc.damagesOnFirstPulse)) {
      ctx.fx.damage(a, std::max(1, ctx.ex.damage), int(ctx.ex.owner), ctx.ex.source);
      increment(ctx.s.impacts);
    }
  }
}

namespace {

void pulseStickyHazardZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x0048d941..0x0048d99d (ET 25 Gooey Blob periodic pulse):
  // ET 25 ONLY damages the single occupant of its own tile (ctx.ex.aim) via
  // Creature::TakeDamage (0x00514860) and spreads via 0x0048aa50; it never calls
  // EnterEntangledBehavior6 (0x0050cf30), which only runs on ET 26 spawn/landing
  // (0x004954ce..0x00495503).
  if (ctx.desc.kind == Pe32SpellHandlerKind::gooeyBlob && ctx.s.economy.originalRules) {
    const auto dims = ctx.c.world.dimensions;
    const bool wrapToroidal = ctx.profile.navigationSeal.empty();
    const int bx = wrapToroidal ? wrapCoord(ctx.ex.aim.x, dims.x)
                                : std::clamp(ctx.ex.aim.x, 0, dims.x - 1);
    const int by = wrapToroidal ? wrapCoord(ctx.ex.aim.y, dims.y)
                                : std::clamp(ctx.ex.aim.y, 0, dims.y - 1);
    const int bz = ctx.ex.aim.z;
    if (bz >= 0 && bz < dims.z && dims.x > 0 && dims.y > 0) {
      const std::size_t idx =
          (std::size_t(bz) * std::size_t(dims.y) + std::size_t(by)) *
              std::size_t(dims.x) +
          std::size_t(bx);
      if (idx < ctx.c.native.cells.size()) {
        const std::uint16_t occ = ctx.c.native.cells[idx].occupant;
        if (occ != 0xffffu && occ > 0u &&
            unsigned(occ - 1u) < ctx.c.world.creatures.size()) {
          auto &a = ctx.c.world.creatures[unsigned(occ - 1u)];
          if (living(a) && !isTargetMagicImmune(ctx.c, a.ai.slot, &ctx.profile)) {
            ctx.fx.damage(a, std::max(1, ctx.ex.damage), int(ctx.ex.owner), ctx.ex.source);
            increment(ctx.s.impacts);
          }
        }
      }
    }
  } else {
    // Non-originalRules Gooey Blob / Tangle Vine: cell occupancy entangle & damage.
    immobilizeStickyHazardTargets(ctx, true);
  }
  if (!ctx.desc.spreadsTrail || ctx.ex.trailCells.empty() || ctx.ex.trailCells.size() >= 12u)
    return;
  const auto dims = ctx.c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;

  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  auto probeWalkableCell = [&](std::int32_t x, std::int32_t y,
                               std::int32_t z) -> game::Pe32GooeyBlobSpreadCellInfo {
    game::Pe32GooeyBlobSpreadCellInfo info;
    if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
      return info;
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
            std::size_t(dims.x) +
        std::size_t(x);
    if (idx >= ctx.c.native.cells.size())
      return info;
    const auto &cell = ctx.c.native.cells[idx];
    info.tileId = cell.kind;
    if (cell.kind < ctx.profile.native.terrain.size()) {
      info.flagsB0 = ctx.profile.native.terrain[cell.kind].flags_b0;
      info.classification94 = ctx.profile.native.terrain[cell.kind].classification_94;
    }
    return info;
  };

  if (ctx.desc.kind == Pe32SpellHandlerKind::gooeyBlob && dims.z > 1) {
    // Exact Chaos.exe 0x0048aa50 (Effect::SpreadGooeyBlob, called at 0x0048d99d):
    // gates on remainingTicks >= SPELL[33].SpellStrength, scans 8 clockwise neighbors
    // (0x005dda28) around this blob's own cell (ctx.ex.aim) at z+1, z, z-1 for walkable
    // terrain, and selects via R250 % count.
    const m::Cell base = ctx.ex.aim;
    const unsigned spellStrength =
        unsigned(std::max(1, ctx.ex.strength > 0 ? ctx.ex.strength : ctx.desc.defaultStrength));
    const unsigned parentInitialDuration =
        (ctx.effectSlot < ctx.s.effects.size() &&
         ctx.s.effects[ctx.effectSlot].placement.parameters[4] > 0u)
            ? ctx.s.effects[ctx.effectSlot].placement.parameters[4]
            : ctx.ex.remainingTicks;
    // Exact Chaos.exe 0x0048aa91 (G01) & 0x0048abf8 (G06): gate on remainingTicks (+0x1d2) >= spellStrength
    // and non-empty candidates BEFORE drawing PRNG (lazy callback), then compute child duration
    // from parent initial duration (+0x50 - SpellStrength, 0x0048acbc..0x0048acfa).
    const auto spread = game::pe32EvaluateGooeyBlobSpreadLazy(
        {base.x, base.y, base.z}, {dims.x, dims.y, dims.z}, ctx.ex.remainingTicks,
        static_cast<std::int32_t>(parentInitialDuration), spellStrength,
        [&]() {
          return m::nextRandom(ctx.s.economy.originalRules ? ctx.c.native.random : ctx.s.random);
        },
        probeWalkableCell, wrapToroidal);
    if (spread.spread) {
      // Exact Chaos.exe 0x0048ac37 -> EffectManager::Alloc (0x0049cdb0):
      // when all 1875 dynamic slots [125..1999] are full, Alloc runs 0x0049cdf3
      // pool-full eviction (converting all active ET 26 Gooey Blobs to ET 27)
      // and returns NULL, aborting this spread after drawing 0x0048ac08 PRNG.
      if (ctx.s.economy.originalRules &&
          pe32DynamicEffectPoolUsed(ctx.s, ctx.c.native.tick, &ctx.c) >= 1875u) {
        evictPe32EffectsOnPoolFull(ctx.c, ctx.profile, ctx.s);
        return;
      }
      const m::Cell nextCell{spread.targetCell.x, spread.targetCell.y, spread.targetCell.z};
      const bool insideBorder =
          wrapToroidal || (nextCell.x >= 1 && nextCell.x < dims.x - 1 &&
                           nextCell.y >= 1 && nextCell.y < dims.y - 1);
      bool alreadyHasBlob =
          std::find(ctx.ex.trailCells.begin(), ctx.ex.trailCells.end(), nextCell) !=
          ctx.ex.trailCells.end();
      unsigned freeSlot = UINT32_MAX;
      for (unsigned si = 0u; si < ctx.s.effects.size(); ++si) {
        const auto &ef = ctx.s.effects[si];
        if (!ef.active) {
          if (freeSlot == UINT32_MAX &&
              (!ctx.s.economy.originalRules || !isPe32EffectSlotBusy(ctx.c, si)))
            freeSlot = si;
        } else if (ef.spell == 33u && ef.extended && ef.extended->aim == nextCell) {
          alreadyHasBlob = true;
        }
      }
      // Exact Chaos.exe 0x0048ac3e (G07): abort spread after PRNG draw if effect pool is
      // full; otherwise spawn independent child EffectType 0x19 with decayed duration
      // (parentInitialDuration - SpellStrength) and immediately set map flag 0x20 (0x004954b0).
      if (insideBorder && !alreadyHasBlob && freeSlot != UINT32_MAX) {
        auto &child = ctx.s.effects[freeSlot];
        const unsigned gen = child.generation;
        child = {};
        child.generation = gen;
        increment(child.generation);
        child.active = true;
        child.spell = 33u;
        cs::NativeExtendedEffect cex = ctx.ex;
        cex.aim = nextCell;
        cex.remainingTicks = unsigned(std::max<int>(1, spread.childDuration));
        cex.appliedCount = 0u;
        cex.hopsRemaining = 0u;
        // Exact Chaos.exe ET 25 (14-tick warmup): initialize pulseCounter = 13u
        // regardless of slot order. When freeSlot > ctx.effectSlot, the outer
        // effects loop ticks freeSlot on the spawn tick (13 -> 12), blooming at
        // spawnTick + 13; when freeSlot < ctx.effectSlot, it skips the spawn tick
        // and blooms at spawnTick + 14.
        cex.pulseCounter = 13u;
        cex.trailCells.clear();
        cex.trailCells.push_back(nextCell);
        child.extended = std::move(cex);
        child.placement.parameters[4] = child.extended->remainingTicks;
        if (ctx.s.economy.originalRules) {
          child.placement.parameters[kPe32FireClusterOrdParam] =
              allocatePe32FireClusterOrd(ctx.s, ctx.c.native.tick, 2u,
                                         &ctx.c.native.projectiles);
          // Exact Chaos.exe 0x00495514..0x00495527 (InitEffect 0x19 GOOEY_BLOBSTART):
          // spreading onto a 2x2 creature expands into 2x2 sibling blobs via 0x0048ad20.
          expandGooeyBlob2x2Footprint(ctx.c, ctx.profile, *ctx.s.effects[freeSlot].extended);
        }
        auto &spawnedEx = *ctx.s.effects[freeSlot].extended;
        for (const auto &tc : spawnedEx.trailCells) {
          if (tc.x < 0 || tc.x >= dims.x || tc.y < 0 || tc.y >= dims.y ||
              tc.z < 0 || tc.z >= dims.z)
            continue;
          const std::size_t nIdx =
              (std::size_t(tc.z) * std::size_t(dims.y) + std::size_t(tc.y)) *
                  std::size_t(dims.x) +
              std::size_t(tc.x);
          if (nIdx < ctx.c.native.cells.size()) {
            ctx.c.native.cells[nIdx].flags |= 0x20u;
            ++ctx.c.native.cellEpoch;
            cs::NativeCreatureGeometry(ctx.c, ctx.profile.native).syncEditedCell(nIdx);
            // Exact Chaos.exe 0x004954ce..0x00495503 (InitEffect 0x19 GOOEY_BLOBSTART):
            // immediately call EnterEntangledBehavior6 (0x0050cf30) on any living occupant
            // of the newly sprouted blob tile (including wizards and caster-owned units).
            if (ctx.s.economy.originalRules &&
                ctx.c.native.cells[nIdx].occupant != 0xffffu) {
              const unsigned occSlot = unsigned(ctx.c.native.cells[nIdx].occupant - 1u);
              if (occSlot < ctx.c.world.creatures.size()) {
                auto &occ = ctx.c.world.creatures[occSlot];
                if (living(occ))
                  (void)enterEntangledBehavior6(ctx.c, ctx.profile, ctx.commands, occ);
              }
            }
          }
        }
      }
    }
    return;
  }

  if (ctx.desc.kind == Pe32SpellHandlerKind::tangleVine && dims.z > 1) {
    // Exact Chaos.exe 0x00492360 (perpendicular wall split) + 0x00492890 (SpreadTangleVineDir):
    // computes 8-way facing from caster origin -> aim, splits along (facing +- 2) mod 8,
    // and extends both wings across 3 vertical layers (z+1, z, z-1) using 0x005dfdf8 offsets
    // and TileDef.flags_b0 & 8 + classification_94 ground/slope validation up to SPELL[35].Data1 (5).
    const int dx = wrapToroidal
                       ? game::pe32TorusSignedDelta(ctx.ex.aim.x, ctx.ex.origin.x, dims.x)
                       : (ctx.ex.aim.x - ctx.ex.origin.x);
    const int dy = wrapToroidal
                       ? game::pe32TorusSignedDelta(ctx.ex.aim.y, ctx.ex.origin.y, dims.y)
                       : (ctx.ex.aim.y - ctx.ex.origin.y);
    const unsigned facing = game::pe32Direction8FromDelta(dx, dy);
    const auto [leftDir, rightDir] = game::pe32TangleVinePerpendicularDirs(facing);
    const std::size_t maxPerBranch = std::size_t(std::max(
        1, spellData1(ctx.profile, 35u, game::kPe32TangleVineDefaultChainLength)));

    // Use hopsRemaining bits to track per-branch step counts without touching CMD1 wire format:
    // low 4 bits = left wing steps, next 4 bits = right wing steps.
    std::size_t leftSteps = ctx.ex.hopsRemaining & 0x0fu;
    std::size_t rightSteps = (ctx.ex.hopsRemaining >> 4u) & 0x0fu;

    auto findBranchTip = [&](unsigned branchDir, std::size_t steps) -> m::Cell {
      if (steps == 0u)
        return ctx.ex.aim;
      m::Cell cur = ctx.ex.aim;
      for (std::size_t s = 0u; s < steps; ++s) {
        const auto stepRes = game::pe32SpreadTangleVineDir(
            {cur.x, cur.y, cur.z}, branchDir, {dims.x, dims.y, dims.z},
            probeWalkableCell, wrapToroidal);
        if (!stepRes.spawned)
          return cur;
        cur = {stepRes.targetCell.x, stepRes.targetCell.y, stepRes.targetCell.z};
      }
      return cur;
    };

    auto growBranch = [&](unsigned branchDir, std::size_t &steps) {
      if (steps >= maxPerBranch)
        return;
      const m::Cell tip = findBranchTip(branchDir, steps);
      const auto res = game::pe32SpreadTangleVineDir(
          {tip.x, tip.y, tip.z}, branchDir, {dims.x, dims.y, dims.z},
          probeWalkableCell, wrapToroidal);
      if (!res.spawned) {
        steps = maxPerBranch; // Blocked by cliff/unwalkable terrain.
        return;
      }
      const m::Cell nextCell{res.targetCell.x, res.targetCell.y, res.targetCell.z};
      const bool insideBorder =
          wrapToroidal || (nextCell.x >= 1 && nextCell.x < dims.x - 1 &&
                           nextCell.y >= 1 && nextCell.y < dims.y - 1);
      if (!insideBorder) {
        steps = maxPerBranch;
        return;
      }
      ++steps;
      if (std::find(ctx.ex.trailCells.begin(), ctx.ex.trailCells.end(), nextCell) ==
          ctx.ex.trailCells.end()) {
        ctx.ex.trailCells.push_back(nextCell);
      }
    };

    growBranch(leftDir, leftSteps);
    growBranch(rightDir, rightSteps);
    ctx.ex.hopsRemaining = unsigned((leftSteps & 0x0fu) | ((rightSteps & 0x0fu) << 4u));
    return;
  }

  const m::Cell base = ctx.ex.trailCells.back();
  const int dir = int(m::nextRandom(ctx.s.random) % 4u);
  static constexpr int kDx[4] = {1, -1, 0, 0};
  static constexpr int kDy[4] = {0, 0, 1, -1};
  const m::Cell spread =
      wrapToroidal
          ? m::Cell{wrapCoord(base.x + kDx[dir], dims.x),
                    wrapCoord(base.y + kDy[dir], dims.y),
                    base.z}
          : m::Cell{std::clamp(base.x + kDx[dir], 1, std::max(1, dims.x - 2)),
                    std::clamp(base.y + kDy[dir], 1, std::max(1, dims.y - 2)),
                    base.z};
  if (ctx.ex.trailCells.size() < 128u &&
      std::find(ctx.ex.trailCells.begin(), ctx.ex.trailCells.end(), spread) ==
          ctx.ex.trailCells.end())
    ctx.ex.trailCells.push_back(spread);
}

void pulsePestilenceZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x0048d85b -> 0x004908a0 -> 0x00490d16..0x00490da6:
  // Pestilence totem steps rolling creature batches (`cursor + Data3*125/100`,
  // clamped/wrapped at 125) checking 0x4e1380 3D range against SPELL[65].Data1,
  // testing ALL living creatures (allies and enemies alike) vs Intelligence (+0x88)
  // using world simulation PRNG (0x006e1ac8).
  const auto dims = ctx.c.world.dimensions;
  const unsigned strength =
      unsigned(std::max(1, ctx.ex.strength > 0 ? ctx.ex.strength : ctx.desc.defaultStrength));
  const int rangeTiles = std::max(
      1, (ctx.s.economy.originalRules && 65u < ctx.s.spells.size() &&
          ctx.s.spells[65u].duration > 0)
             ? ctx.s.spells[65u].duration
             : int(ctx.ex.radius));
  std::vector<std::size_t> scanSlots;
  if (ctx.s.economy.originalRules) {
    // Exact Chaos.exe 0x004908e7 & 0x00490e78 (Effect::TickTotemAura):
    //   endSlot    = min(125, cursor + (125 * SpellDef.Data1) / 100)
    //   nextCursor = (cursor + SpellDef.Data1 < 125) ? (cursor + SpellDef.Data1) : 0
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
  // baseZ + (pillarHeight - 1) (+6 for Pestilence).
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
    if (!living(a) || !inRange || isTargetMagicImmune(ctx.c, a.ai.slot))
      continue;
    unsigned targetIt = 50u;
    if (!m::isWizardKind(a.ai.kind)) {
      if (a.intelligence > 0)
        targetIt = unsigned(a.intelligence);
      else if (const auto it = ctx.profile.dynamicSpecies.find(a.ai.type);
               it != ctx.profile.dynamicSpecies.end())
        targetIt = it->second.intelligence;
    } else if (ctx.c.native.wizards) {
      // Wizard creature+0x88 uses CREATURE_0 Intelligence (50) in Chaos.exe.
      targetIt = 50u;
    }
    const unsigned roll = (m::nextRandom(ctx.c.native.random) & 0x7fffffffu) % 100u;
    const unsigned threshold = (strength * 100u) / std::max(1u, strength + targetIt);
    if (roll >= threshold)
      continue;
    auto &maint = ctx.c.maintenance.at(a.ai.slot);
    if (maint.status114 == 0u) {
      maint.status114 = 2u;
      maint.status118 = ctx.c.native.tick + game::simulation::kPe32PestilenceTickInterval;
      maint.status74c = ctx.ex.owner;
      // Exact Chaos.exe 0x00516104..0x00516134: Pestilence infection plays 713
      // only when creature+0x120 (Pestilence audio handle) is 0. Keep Lure's
      // statusEffect==50u tag intact if Lure is simultaneously active.
      if (maint.statusEffect != 0x2c9u) {
        if (!maint.statusEffect.has_value())
          maint.statusEffect = 0x2c9u;
        recordSimulationCue(
            ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue,
                    713u, a.ai.slot, ctx.desc.spellId, a.ai.position});
      }
      // Exact Chaos.exe 0x00490e1f (1-2KB #21 G08): record player spell-journal discovery.
      (void)recordAuraSpellJournalDiscovery(
          ctx.c, ctx.desc.spellId, a.ai.owner == ctx.c.world.localOwner,
          a.ai.slot, a.ai.position);
    }
  }
}

void pulseSlothZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x00496e5e / 0x004930c0 / 0x00499ae0: Sloth cone activation plays 729 and
  // sweeps ApplySlothCone (0x0052b230 -> 0x0052a150) ONCE on activation (ET 84 -> 81 -> 79);
  // ET 79 then flies at Speed=25 (0x19) via 0x004883f0 (12 ticks after spawn -> freed at t+12)
  // rather than occupying its EffectManager slot for the 500-tick creature debuff duration.
  if (ctx.s.economy.originalRules) {
    if (ctx.ex.appliedCount > 0u)
      return;
    ctx.ex.remainingTicks = std::min(ctx.ex.remainingTicks, 13u);
  }
  if (ctx.ex.appliedCount == 0u) {
    recordSimulationCue(
        ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 729u,
                ctx.ex.source, ctx.desc.spellId, ctx.ex.aim});
  }
  // Exact Chaos.exe 0x004930c0..0x00493233 -> 0x0052b230 -> 0x0052a150 (ApplySlothCone):
  //   - 60-degree half-angle 3D forward cone (4 * dot^2 >= |v|^2 * |d|^2) in fine units
  //   - Range = SPELL[68].SpellStrength (300 fine units) via 0x004e1400
  //   - Hits ALL living creatures regardless of team or MR
  //   - Writes status77c (Sloth) = SPELL[68].Duration (500), clears status778 (Haste) = 0.
  const auto dims = ctx.c.world.dimensions;
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  const auto cone = game::pe32ComputeSlothConeSetup(
      {ctx.ex.origin.x, ctx.ex.origin.y, ctx.ex.origin.z},
      {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
      {dims.x, dims.y, dims.z}, wrapToroidal);
  const std::int32_t slothDur =
      (ctx.desc.spellId < ctx.s.spells.size() && ctx.s.spells[ctx.desc.spellId].duration > 0)
          ? ctx.s.spells[ctx.desc.spellId].duration
          : game::kPe32SlothDefaultDuration;
  // Exact Chaos.exe 0x004931fc -> 0x0052b24a -> 0x0052a177 -> 0x004e1400:
  // 0x0052b230 reads arg 8 ([esp+0x30] = SPELL[68].Duration at 0x6b13c9 = 500)
  // as the fine-unit range passed to 0x0052a150, ignoring arg 7 (SpellStrength = 300).
  const std::int32_t rangeFine =
      ctx.s.economy.originalRules
          ? slothDur
          : (ctx.ex.strength > 0 ? ctx.ex.strength : game::kPe32SlothDefaultRangeFine);
  for (auto &a : ctx.c.world.creatures) {
    if (!living(a))
      continue;
    const auto res = game::pe32EvaluateSlothConeTarget(
        cone.origin, cone.forwardDir,
        {a.ai.position.x, a.ai.position.y, a.ai.position.z},
        {dims.x, dims.y, dims.z}, rangeFine, slothDur, wrapToroidal);
    if (!res.affected)
      continue;
    auto &maint = ctx.c.maintenance.at(a.ai.slot);
    maint.status77c = res.newStatus77c;
    if (res.clearStatus778)
      maint.status778 = 0u;
    if (res.dirtyValue)
      ctx.c.execution.at(a.ai.slot).dirtyValue = 1;
  }
}

bool enterTornadoAirborneState(cs::Continuation &c,
                               m::OwnedCreatureCommands &commands,
                               m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x00521580 (Creature::EnterTornadoAirborneState):
  //   - Species 27 (Hermes) resets via 0x0050ab30.
  //   - Skips dead/dying (prevBehavior +0x5f0 == 8).
  //   - Clears +0xb8b (marker), +0xde3 (blockDE3), +0x962/+0x963, +0x723/+0x722, +0x164.
  //   - Decrements melee (0x0a) / ranged (0x14) target incoming (+0x668) clamped >= 0.
  //   - Transitions to behavior 0x0f (15) via 0x0050aa30(0xf).
  const unsigned slot = a.ai.slot;
  auto &exec = c.execution.at(slot);
  game::Pe32TornadoAirborneCreatureState st;
  st.speciesId = static_cast<std::int32_t>(a.ai.type);
  st.prevBehavior = a.ai.pending;
  st.hasMeleeSlot = a.ai.engaged != 0u;
  st.action = a.ai.action;
  st.meleeTargetSlot = a.ai.target;
  st.alternateTargetSlot = a.alternateTarget;

  const auto outcome = game::pe32EvaluateEnterTornadoAirborneState(st);
  if (outcome.resetHermes) {
    commands.reset(a);
    return false;
  }
  if (!outcome.applied)
    return false;

  if (outcome.clearMovementCombatFlags) {
    game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                 static_cast<std::int32_t>(exec.block963), a.ai.readiness};
    game::pe32SetForcedMoveFlag(fm, 0u);
    a.ai.marker = 0u;
    a.blockDE3 = fm.blockDE3;
    exec.block962 = fm.block962;
    exec.block963 = static_cast<unsigned>(fm.block963);
    a.block723 = 0u;
    exec.block722 = 0u;
    a.ai.readiness = 0u;
  }
  if (outcome.clearMeleeSlot) {
    a.ai.engaged = 0u;
    if (outcome.decrementIncomingTargetSlot &&
        *outcome.decrementIncomingTargetSlot < c.world.creatures.size()) {
      auto &peer = c.world.creatures[*outcome.decrementIncomingTargetSlot];
      if (peer.ai.incoming > 0u)
        --peer.ai.incoming;
    }
  }
  if (outcome.transitionToBehavior15) {
    commands.transition(a, game::kPe32TornadoAirborneBehavior);
  }
  return true;
}

void pulseTornadoZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x0048e900 -> 0x00492b40 (spin-up: 4 sub-vortices/tick up to 36
  // or map ceiling, zero creature effects and zero PRNG draws) -> 0x00492de0 (full
  // vortex every tick: 0x00493010 vertical sway, all living mode==0 creatures incl.
  // wizards: octDist < 2 -> 0x00521580 airborne beh 15; else if beh!=15 && block723==0
  // && octDist <= SPELL[75].Data1 -> 0x0051f270 Creature::Push (speed=300, maxRange=3)
  // + 0x00522a20(1) forced-move flag, falling back to 0x0050fae0 move to vortex).
  const auto dims = ctx.c.world.dimensions;
  const int layersAvailable = std::max(0, dims.z - 1 - ctx.ex.aim.z);
  const unsigned spinupTicks =
      layersAvailable <= 0 ? 1u : unsigned(std::min(9, layersAvailable));
  if (ctx.ex.appliedCount < spinupTicks) {
    // Exact Chaos.exe 0x00492b40: each spin-up tick allocates 4 ET 20 sub-vortex
    // EffectManager slots (up to 36 total), plugging free holes inside any active
    // Fire BlastWave cluster until Tornado expires.
    if (ctx.s.economy.originalRules && ctx.effectSlot < ctx.s.effects.size() &&
        ctx.ex.appliedCount < 9u) {
      for (unsigned k = 0u; k < 4u; ++k) {
        const unsigned subOrd =
            allocatePe32FireClusterOrd(ctx.s, ctx.c.native.tick, 2u,
                                       &ctx.c.native.projectiles);
        if (subOrd > 0u)
          ctx.s.effects[ctx.effectSlot].placement.parameters[ctx.ex.appliedCount * 4u + k] = subOrd;
      }
    }
    return;
  }

  // Exact 0x00492de9 -> 0x00493010: advance 8-phase vertical multi-tile vortex sway.
  ctx.ex.hopsRemaining = static_cast<unsigned>(
      game::pe32AdvanceVerticalSwayPhase(static_cast<std::int32_t>(ctx.ex.hopsRemaining)));

  cs::NativeCreatureGeometry geom(ctx.c, ctx.profile.native);
  const auto terrainCount = ctx.profile.native.terrain.size();
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  // Exact Chaos.exe 0x00492ee8: pull radius is SPELL[75].SpellStrength (0x6b1274 = 5), not Data1 (10).
  const auto &torMeta = spellMetaFor(ctx.s, 75u);
  const int pullRange =
      torMeta.strength > 0 ? torMeta.strength : (ctx.desc.defaultStrength > 0 ? ctx.desc.defaultStrength : 5);

  auto isWallTile = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz) -> bool {
    if (tz < 0 || tz >= dims.z || tx < 0 || tx >= dims.x || ty < 0 || ty >= dims.y)
      return true;
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(dims.y) + std::size_t(ty)) * std::size_t(dims.x) +
        std::size_t(tx);
    const auto &cell = ctx.c.native.cells[idx];
    return cell.kind != 0u && (cell.flags & 0x80u) == 0u &&
           cell.kind < terrainCount &&
           ctx.profile.native.terrain[cell.kind].classification_94 == 0x10u;
  };

  auto dir8FromStepDelta = [](int dx, int dy) -> unsigned {
    // Exact 0x004eade0 lookup table for (dx, dy) in {-1, 0, 1}^2.
    if (dx == 0 && dy < 0)
      return 0u;
    if (dx > 0 && dy < 0)
      return 1u;
    if (dx > 0 && dy == 0)
      return 2u;
    if (dx > 0 && dy > 0)
      return 3u;
    if (dx == 0 && dy > 0)
      return 4u;
    if (dx < 0 && dy > 0)
      return 5u;
    if (dx < 0 && dy == 0)
      return 6u;
    if (dx < 0 && dy < 0)
      return 7u;
    return 0u;
  };

  for (auto &a : ctx.c.world.creatures) {
    // Exact 0x00492e13..0x00492e34: active != 0, health != 0, mode == 0 (includes wizards!).
    if (!living(a) || a.mode != 0u)
      continue;
    const std::int32_t octDist = game::pe32TornadoVortexOctagonalDistance(
        {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
        {a.ai.position.x, a.ai.position.y, a.ai.position.z},
        {dims.x, dims.y, dims.z}, wrapToroidal);
    if (octDist < 2) {
      if (enterTornadoAirborneState(ctx.c, ctx.commands, a))
        increment(ctx.s.impacts);
      continue;
    }
    if (a.ai.behavior == game::kPe32TornadoAirborneBehavior || a.block723 != 0u ||
        octDist > pullRange) {
      continue;
    }
    if (a.block784 != 0u)
      a.block784 = 0u;

    const unsigned slot = a.ai.slot;
    auto &exec = ctx.c.execution.at(slot);
    auto pushInput = game::pe32MakeTornadoPushbackInput(
        {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
        {a.ai.position.x, a.ai.position.y, a.ai.position.z},
        int(a.width), int(a.height), dims.x, dims.y, dims.z, 0);
    constexpr unsigned kTornadoPushSpeed = 300u; // 0x12c at 0x00492f8b
    if (slot < ctx.c.native.initialization.size())
      ctx.c.native.initialization[slot].specialRate73c = kTornadoPushSpeed;
    if (slot < ctx.c.movement.size()) {
      ctx.c.movement[slot].renewedOrder = {
          static_cast<unsigned>(pushInput.srcTile.x),
          static_cast<unsigned>(pushInput.srcTile.y),
          static_cast<unsigned>(pushInput.srcTile.z),
          static_cast<unsigned>(pushInput.dirTiles.x),
          static_cast<unsigned>(pushInput.dirTiles.y),
          static_cast<unsigned>(pushInput.dirTiles.z),
          kTornadoPushSpeed,
          static_cast<unsigned>(pushInput.maxRangeTiles),
      };
    }

    // Exact 0x0051f270 (Creature::Push) & 0x0051f485 (512B-1K #40 G6):
    // propagate special_state = (block723 != 0 || behavior == 14) into chained probes.
    if (a.ai.motion) {
      exec.routeChanged = 1u;
      a.block723 = 1u;
      a.ai.pending = 2u;
      pushInput.specialState = game::pe32ConePushbackSpecialState(a.block723, a.ai.behavior);
    } else {
      a.block723 = 1u;
      pushInput.specialState = game::pe32ConePushbackSpecialState(a.block723, a.ai.behavior);
      m::Cell cur = a.ai.position;
      unsigned prevDir =
          slot < ctx.c.actions.motion.size() ? ctx.c.actions.motion[slot].direction : 0u;
      auto &seg = ctx.c.actions.segments.at(slot);
      auto built = seg.route;
      unsigned builtCount = 0u;
      while (builtCount < built.size()) {
        pushInput.targetTile = {cur.x, cur.y, cur.z};
        unsigned stepCat = 0u;
        auto canMoveTo = [&](game::Pe32IntVec3 cand) -> bool {
          unsigned cat = 0u;
          // Exact Chaos.exe 0x004f6390 -> 0x004f3990: pushback route planning validates
          // terrain movement (test_movement), not transient creature occupancy.
          if (!geom.terrainMove(a, cur, {cand.x, cand.y, cand.z}, cat))
            return false;
          stepCat = cat;
          return true;
        };
        const auto pushRes = game::pe32FindConePushbackTile(pushInput, isWallTile, canMoveTo);
        if (!pushRes.found)
          break;
        const m::Cell next{pushRes.destination.x, pushRes.destination.y, pushRes.destination.z};
        unsigned dir8 = prevDir;
        int vertDelta = 0;
        if (next.x == cur.x && next.y == cur.y) {
          vertDelta = next.z - cur.z;
        } else {
          const int sdx = game::pe32TorusSignedDelta(next.x, cur.x, dims.x);
          const int sdy = game::pe32TorusSignedDelta(next.y, cur.y, dims.y);
          dir8 = dir8FromStepDelta(sdx, sdy);
          vertDelta = 0;
        }
        const int flyingFlag = (stepCat == 1u || stepCat == 2u || stepCat == 3u) ? 1 : 0;
        built[builtCount].position = next;
        built[builtCount].remainder = {int(dir8), vertDelta, flyingFlag, int(stepCat)};
        ++builtCount;
        cur = next;
        prevDir = dir8;
      }
      if (builtCount == 0u) {
        a.block723 = 0u;
      } else {
        seg.count = builtCount;
        seg.cursor = 0u;
        for (unsigned k = 0u; k < builtCount; ++k)
          seg.route[k] = built[k];
        a.block723 = 0u;
        ctx.commands.move(a, cur);
        a.routePhase = 0u; // Exact 0x0051f56a: clear +0x688 routePhase since seg.route is built.
        a.ai.marker = 1u;  // Exact 0x0051f570: set +0xb8b route_present = 1.
        a.block723 = 1u;
        exec.block722 = 1u;
      }
    }

    // Exact 0x00492fb6..0x00492fd9: if Push cleared block723, fall back to MoveTo(vortex);
    // otherwise call 0x00522a20(1) SetForcedMoveFlag(1) which sets +0xde3 = 1 and +0x6ac = 1
    // (NOT +0x164 a.ai.readiness, which controls ranged-cast visibility lock at 0x0052b755).
    if (a.block723 == 0u) {
      ctx.commands.move(a, ctx.ex.aim);
    } else {
      a.blockDE3 = 1u;
      increment(ctx.s.impacts);
    }
  }
}

void pulseTerrorZone(ZoneTickContext &ctx) {
  // 0x0048e5ff: Spell::CheckResist(SPELL_76.SpellStrength, CreatureDef.Bravery),
  // followed by Creature::ApplyTimedForcedMove (0x00522970) which rejects
  // Spying Eye (species == 22 / 0x16) and already forced-moving (+0xde3 != 0)
  // creatures, stores durationTicks at +0x963, issues move, then sets +0xde3/+0x6ac.
  if (ctx.ex.resolved)
    return;
  const auto &tMeta = spellMetaFor(ctx.s, ctx.desc.spellId);
  const int tStr = tMeta.strength > 0 ? tMeta.strength : ctx.desc.defaultStrength;
  const int terrorDurationTicks =
      (ctx.desc.spellId < ctx.s.spells.size() && ctx.s.spells[ctx.desc.spellId].duration > 0)
          ? ctx.s.spells[ctx.desc.spellId].duration
          : int(ctx.desc.defaultDuration);
  const int fleeDist = spellData1(ctx.profile, 76u, ctx.desc.defaultData1 > 0 ? ctx.desc.defaultData1 : 10);
  const auto dims = ctx.c.world.dimensions;
  for (auto &a : ctx.c.world.creatures) {
    if (ctx.s.economy.originalRules) {
      // Exact Chaos.exe 0x0048e634..0x0048e8b7 (SPELL_76 Terror):
      // Active living non-wizard, blockDE3 == 0 (0x4938b0), non-allied ->
      // roll CheckResist (0x48ec30 on world PRNG) BEFORE CheckTileRange3D (0x4e1380
      // with SPELL[76].Duration = 12) -> ApplyTimedForcedMove (0x522970) fleeing by Data1 (10).
      if (!living(a) || m::isWizardKind(a.ai.kind) || a.blockDE3 != 0u ||
          isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner))
        continue;
      const auto ter = game::pe32EvaluateTerrorResist(
          m::nextRandom(ctx.c.native.random), tStr, a.ai.bravery, tMeta.checkBR);
      if (!ter.feared)
        continue;
      const auto rangeCheck = game::pe32CheckTileRange3D(
          {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
          {a.ai.position.x, a.ai.position.y, a.ai.position.z},
          std::max(1, terrorDurationTicks), dims.x, dims.y);
      if (!rangeCheck.withinRange)
        continue;
      auto &exec = ctx.c.execution.at(a.ai.slot);
      game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                   static_cast<std::int32_t>(exec.block963), exec.routeRenewal};
      if (!game::pe32ApplyTimedForcedMove(fm, a.ai.type, terrorDurationTicks))
        continue;
      const int dx = game::pe32TorusSignedDelta(a.ai.position.x, ctx.ex.aim.x, dims.x);
      const int dy = game::pe32TorusSignedDelta(a.ai.position.y, ctx.ex.aim.y, dims.y);
      const int tx = dx < 0 ? a.ai.position.x - fleeDist
                            : (dx > 0 ? a.ai.position.x + fleeDist : a.ai.position.x);
      const int ty = dy < 0 ? a.ai.position.y - fleeDist
                            : (dy > 0 ? a.ai.position.y + fleeDist : a.ai.position.y);
      const m::Cell goal =
          ctx.profile.navigationSeal.empty()
              ? m::Cell{wrapCoord(tx, dims.x), wrapCoord(ty, dims.y), a.ai.position.z}
              : m::Cell{std::clamp(tx, 1, std::max(1, dims.x - 2)),
                        std::clamp(ty, 1, std::max(1, dims.y - 2)), a.ai.position.z};
      const int savedTarget = a.ai.target;
      exec.block963 = static_cast<unsigned>(std::max(0, fm.block963));
      ctx.commands.move(a, goal);
      a.ai.target = savedTarget;
      a.blockDE3 = fm.blockDE3;
      exec.routeRenewal = fm.readiness6ac;
      continue;
    }
    if (!living(a) || m::isWizardKind(a.ai.kind) ||
        isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner) ||
        !withinRadius(a.ai.position, ctx.ex.aim, ctx.ex.radius, dims) ||
        isTargetMagicImmune(ctx.c, a.ai.slot))
      continue;
    auto &exec = ctx.c.execution.at(a.ai.slot);
    game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                 static_cast<std::int32_t>(exec.block963), exec.routeRenewal};
    if (!game::pe32ApplyTimedForcedMove(fm, a.ai.type, terrorDurationTicks))
      continue;
    const auto ter = game::pe32EvaluateTerrorResist(
        m::nextRandom(ctx.s.random), tStr, a.ai.bravery, tMeta.checkBR);
    if (ter.feared) {
      ctx.c.maintenance.at(a.ai.slot).status780 = 60u;
      // Exact 0x0052299e..0x005229c3 order: write +0x963, issue move, then set +0xde3/+0x6ac.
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
  // Exact Chaos.exe 0x0049961f: Terror burst plays 724 at aim cell.
  recordSimulationCue(
      ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 724u,
              ctx.ex.source, ctx.desc.spellId, ctx.ex.aim});
  ctx.ex.resolved = true;
}

void pulseMagicMistZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x0048d679 -> 0x0049f5c0(center, SPELL[77].Damage=40, falloff=5,
  // ignoreResistance=true) -> 0x005340b0 (MagicMist::Add):
  // Magic Mist emits tile mist fog across the 3D BlastWave grid storing per-(x,y)
  // column [minZ, maxZ] extents progressively by (dist / 2) ring tick without
  // dealing creature HP damage.
  if (ctx.s.economy.originalRules) {
    const int targetRing = int(ctx.ex.appliedCount);
    if (targetRing <= 10) {
      const int initPwr = ctx.ex.damage > 0 ? ctx.ex.damage : ctx.desc.defaultDamage;
      // Exact Chaos.exe 0x0048d728: push $0x5 (falloffPerTile = 5, NOT SpellStrength).
      constexpr int kMagicMistFalloff = 5;
      const auto dims = ctx.c.world.dimensions;
      const bool wrapToroidal = ctx.profile.navigationSeal.empty();
      const auto wave = propagateNativeBlastWave(
          ctx.c, ctx.profile, ctx.ex.aim, initPwr, kMagicMistFalloff, true);
      const std::uint64_t mistKey =
          (std::uint64_t(ctx.effectSlot) << 32u) | std::uint64_t(ctx.generation);
      if (ctx.s.magicMistColumns.find(mistKey) == ctx.s.magicMistColumns.end() &&
          ctx.s.magicMistColumns.size() >= 64u) {
        for (auto mit = ctx.s.magicMistColumns.begin(); mit != ctx.s.magicMistColumns.end();) {
          const std::size_t mSlot = static_cast<std::size_t>(mit->first >> 32u);
          const unsigned mGen = static_cast<unsigned>(mit->first & 0xffffffffu);
          const bool stillActive =
              mSlot < ctx.s.effects.size() && ctx.s.effects[mSlot].active &&
              ctx.s.effects[mSlot].extended && ctx.s.effects[mSlot].spell == 77u &&
              ctx.s.effects[mSlot].generation == mGen;
          if (!stillActive)
            mit = ctx.s.magicMistColumns.erase(mit);
          else
            ++mit;
        }
        if (ctx.s.magicMistColumns.size() >= 64u)
          return;
      }
      auto &cols = ctx.s.magicMistColumns[mistKey];
      if (targetRing == 0)
        cols.clear();
      unsigned maxRad = std::max(1u, ctx.ex.radius);
      // Exact Chaos.exe 0x004a03c7..0x004a049c: Magic Mist ET 44/45 children are
      // allocated in MSVC6 qsort blast order up to the admitted 1875-slot pool prefix.
      // Any ET 44 allocated into a recycled slot below the parent ET 6 orb misses the
      // spawn-tick EffectManager::Update pass and arrives 1 tick later (slotDelay = 1).
      const unsigned leaseParam =
          ctx.effectSlot < ctx.s.effects.size()
              ? ctx.s.effects[ctx.effectSlot]
                    .placement.parameters[spell_detail::kPe32BlastLeaseAvailParam]
              : 0u;
      const unsigned freeSlotsBefore =
          ctx.effectSlot < ctx.s.effects.size()
              ? ctx.s.effects[ctx.effectSlot].placement.parameters[54]
              : 0u;
      const unsigned admittedCap = (leaseParam > 0u) ? (leaseParam - 1u) : UINT32_MAX;
      unsigned seenPositive = 0u;
      for (const auto &off : game::pe32BlastOrderMsvcOffsets()) {
        if (wave.atOffset(off.x, off.y, off.z) <= 0)
          continue;
        if (seenPositive >= admittedCap)
          break;
        ++seenPositive;
        const int slotDelay = (seenPositive <= freeSlotsBefore) ? 1 : 0;
        const int wz = ctx.ex.aim.z + off.z;
        if (wz < 0 || wz >= dims.z)
          continue;
        const int wy = wrapToroidal
                           ? ((ctx.ex.aim.y + off.y) % dims.y + dims.y) % dims.y
                           : (ctx.ex.aim.y + off.y);
        if (wy < 0 || wy >= dims.y)
          continue;
        const int dist = game::pe32CreatureDistance3D(
            {0, 0, 0}, {std::abs(off.x), std::abs(off.y), std::abs(off.z) / 2},
            dims.x, dims.y);
        if ((dist / 2) + slotDelay != targetRing)
          continue;
        const int wx = wrapToroidal
                           ? ((ctx.ex.aim.x + off.x) % dims.x + dims.x) % dims.x
                           : (ctx.ex.aim.x + off.x);
        if (wx < 0 || wx >= dims.x)
          continue;
        const std::size_t idx =
            (std::size_t(wz) * std::size_t(dims.y) + std::size_t(wy)) *
                std::size_t(dims.x) +
            std::size_t(wx);
        // Exact Chaos.exe 0x0048d6aa: skip cells with flags & 0x4000 (border/impassable).
        if (idx < ctx.c.native.cells.size() &&
            (ctx.c.native.cells[idx].flags & 0x4000u) != 0u)
          continue;
        const std::uint32_t colKey =
            (std::uint32_t(wy & 0xffff) << 16u) | std::uint32_t(wx & 0xffff);
        auto it = cols.find(colKey);
        if (it == cols.end()) {
          if (cols.size() < 1024u)
            cols.emplace(colKey, std::make_pair(wz, wz));
        } else {
          it->second.first = std::min(it->second.first, wz);
          it->second.second = std::max(it->second.second, wz);
        }
        const unsigned r = unsigned(std::ceil(std::hypot(double(off.x), double(off.y))));
        if (r > maxRad)
          maxRad = r;
      }
      ctx.ex.radius = std::min(maxRad, 9u);
    }
    return;
  }
  for (auto &a : ctx.c.world.creatures) {
    if (!living(a) || !withinRadius(a.ai.position, ctx.ex.aim, ctx.ex.radius, ctx.c.world.dimensions))
      continue;
    if (isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner)) {
      a.specialVision = std::max(a.specialVision, 16u);
    } else if (!isTargetMagicImmune(ctx.c, a.ai.slot)) {
      ctx.fx.damage(a, std::max(1, ctx.ex.damage / 4), int(ctx.ex.owner), ctx.ex.source);
      increment(ctx.s.impacts);
    }
  }
}

void pulseJudgementZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x0048d49e + 0x00493a20 (TickEffect case 69 / kPe32StateJudgementArea):
  // Persistent area-zap pulsing on 3-tick cadence (kPe32JudgementZapCooldownTicks = 3),
  // resolving owner == -1 & flag54 == 4 to the Wandering army (0x00493a42),
  // using 0x004e1380 (pe32CheckTileRange3D) with SPELL[81].Duration range (10) and
  // SPELL[81].Damage (75) as the hyperbolic MR banish numerator, drawing from world PRNG 0x006e1ac8,
  // checking effect-pool exhaustion for EffectType 0x22 sky bolts (0x00493b7e) at
  // pe32JudgementBoltOriginSubcell (0x00493bb2).
  const auto dims = ctx.c.world.dimensions;
  const auto &jMeta = spellMetaFor(ctx.s, ctx.desc.spellId);
  const int jStrength = ctx.ex.damage > 0 ? ctx.ex.damage : ctx.desc.defaultDamage;
  const int spellDurRange =
      ctx.desc.spellId < ctx.s.spells.size() && ctx.s.spells[ctx.desc.spellId].duration > 0
          ? ctx.s.spells[ctx.desc.spellId].duration
          : int(ctx.desc.defaultDuration);
  // Exact 0x00493b60: use SPELL[81].Duration directly under originalRules (never widen via ex.radius).
  const int rangeTiles = ctx.s.economy.originalRules
                             ? std::max(1, spellDurRange)
                             : std::max<int>(int(ctx.ex.radius), std::max(1, spellDurRange));
  // Exact 0x00493a42 (G01): resolve owner == -1 (encoded as source==UINT32_MAX &&
  // hopsRemaining==4 to satisfy CMD1 ex.owner < 8 invariant) & flag54 == 4 to Wandering army.
  const bool unassignedFlag54 = (ctx.ex.source == UINT32_MAX && ctx.ex.hopsRemaining == 4u);
  const std::int32_t rawOwner =
      unassignedFlag54 ? -1 : static_cast<std::int32_t>(ctx.ex.owner);
  const std::uint32_t flag54 = unassignedFlag54 ? 4u : 0u;
  std::int32_t wanderingArmyId = -1;
  if (rawOwner < 0) {
    // Identify first controller-less owner (Wandering / neutral map army, defaulting to 2).
    std::array<bool, 8> hasWizard{};
    for (const auto &ctrl : ctx.s.controllers) {
      if (ctrl.actor < ctx.c.world.creatures.size()) {
        const int co = ctx.c.world.creatures[ctrl.actor].ai.owner;
        if (co >= 0 && co < 8)
          hasWizard[static_cast<std::size_t>(co)] = true;
      }
    }
    for (std::int32_t oid = 2; oid < 8; ++oid) {
      if (!hasWizard[static_cast<std::size_t>(oid)]) {
        wanderingArmyId = oid;
        break;
      }
    }
    if (wanderingArmyId < 0)
      wanderingArmyId = 2;
  }
  const std::int32_t effOwner =
      game::pe32ResolveJudgementOwnerArmy(rawOwner, flag54, wanderingArmyId);
  if (rawOwner < 0 && effOwner >= 0 && effOwner < 8) {
    ctx.ex.owner = static_cast<unsigned>(effOwner);
    ctx.ex.hopsRemaining = 0u;
  }

  auto allocateSkyBoltSlot = [&]() -> cs::NativeWizardEffect * {
    // Search existing inactive slots without reallocating ctx.s.effects (which would
    // invalidate caller references e / ctx.ex during the effect-tick loop).
    // Exact Chaos.exe 0x0049cdb0: also skip slots occupied by active creature projectiles
    // (ET 4/5/34) in the shared EffectManager pool.
    for (unsigned j = 0u; j < ctx.s.effects.size(); ++j) {
      if (!ctx.s.effects[j].active && !isPe32EffectSlotBusy(ctx.c, j))
        return &ctx.s.effects[j];
    }
    return nullptr;
  };

  for (auto &a : ctx.c.world.creatures) {
    if (!ctx.s.economy.originalRules && isTargetMagicImmune(ctx.c, a.ai.slot))
      continue;
    const auto rangeCheck = game::pe32CheckTileRange3D(
        {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
        {a.ai.position.x, a.ai.position.y, a.ai.position.z},
        rangeTiles, dims.x, dims.y);
    if (!game::pe32IsJudgementAreaTargetEligible(
            living(a),
            effOwner >= 0 && isAllied(ctx.c, effOwner, a.ai.owner),
            int(a.ai.type), rangeCheck.withinRange)) {
      continue;
    }
    // Exact 0x00493b7e (G07): EffectType 0x22 sky-bolt allocation; abort remaining scan if pool full.
    // Under originalRules, defer 0x0048d52e MR banish roll to ET 0x22's own update tick so
    // lowest-free-slot allocation order (slot < parent -> t+1, slot > parent -> same tick) matches Chaos.exe.
    if (ctx.s.economy.originalRules) {
      cs::NativeWizardEffect *bolt = allocateSkyBoltSlot();
      if (!bolt)
        break;
      const auto skySub = game::pe32JudgementBoltOriginSubcell(
          a.ai.position.x, a.ai.position.y, a.ai.position.z, dims.z);
      const unsigned prevGen = bolt->generation;
      *bolt = {};
      bolt->generation = prevGen;
      increment(bolt->generation);
      bolt->active = true;
      bolt->spell = 81u;
      bolt->placement.active = true;
      bolt->placement.initialized = true;
      bolt->placement.type = 0x22u;
      bolt->placement.units = {
          static_cast<std::uint32_t>(std::max<std::int32_t>(0, skySub.x)),
          static_cast<std::uint32_t>(std::max<std::int32_t>(0, skySub.y)),
          static_cast<std::uint32_t>(std::max<std::int32_t>(0, skySub.z)),
      };
      cs::NativeExtendedEffect boltEx;
      boltEx.kind = cs::NativeExtendedEffectKind::terrainEdit;
      boltEx.resolved = false;
      boltEx.source = ctx.ex.source;
      boltEx.target = a.ai.slot;
      boltEx.owner = (effOwner >= 0 && effOwner < 8) ? static_cast<unsigned>(effOwner) : 0u;
      boltEx.damage = jStrength;
      boltEx.origin = {
          std::clamp(skySub.x >> 5, 0, std::max(0, dims.x - 1)),
          std::clamp(skySub.y >> 5, 0, std::max(0, dims.y - 1)),
          std::clamp(skySub.z >> 4, 0, std::max(0, dims.z - 1))};
      boltEx.aim = a.ai.position;
      boltEx.remainingTicks = 1u;
      boltEx.pulseInterval = 1u;
      bolt->extended = std::move(boltEx);
      continue;
    }
    const auto jRes = game::pe32EvaluateJudgementTarget(
        m::nextRandom(ctx.c.native.random), jStrength, int(a.ai.type),
        targetMagicResist(ctx.c, ctx.profile, a), jMeta.checkMR);
    if (jRes.banished) {
      // Exact Chaos.exe 0x00520183: Judgement banish plays 0x3ff (1023) except Phoenix (6).
      if (a.ai.type != 6u) {
        recordSimulationCue(
            ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 1023u,
                    a.ai.slot, 81u, a.ai.position});
      }
      // Exact Chaos.exe 0x00520100(0, 0x14): Judgement banishes without ChangeHealth's
      // killer death-mana refund to effOwner and removes without leaving a corpse.
      const int killOwner = ctx.s.economy.originalRules ? -1 : effOwner;
      ctx.fx.maintenance.health(a, -int(a.ai.health), killOwner, true);
      if (ctx.s.economy.originalRules && !living(a)) {
        a.ai.corpseA = 0u;
        a.ai.corpseB = 0u;
        if (ctx.fx.death.releaseReference)
          ctx.fx.death.releaseReference(a);
        if (ctx.fx.death.remove) {
          ctx.fx.death.remove(a);
        } else {
          unreserveOwnedActorOccupancy(ctx.c, ctx.profile, a);
          a.ai.motion = false;
          a.ai.active = false;
        }
      }
      increment(ctx.s.impacts);
    }
  }
}

} // namespace

const std::array<ZonePulseFn, kHandlerKindCount> &persistentZonePulseTable() {
  static const auto table = [] {
    std::array<ZonePulseFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::fireTile)] = &pulseFireZone;
    t[kindIdx(Pe32SpellHandlerKind::gooeyBlob)] = &pulseStickyHazardZone;
    t[kindIdx(Pe32SpellHandlerKind::tangleVine)] = &pulseStickyHazardZone;
    t[kindIdx(Pe32SpellHandlerKind::pestilence)] = &pulsePestilenceZone;
    t[kindIdx(Pe32SpellHandlerKind::sloth)] = &pulseSlothZone;
    t[kindIdx(Pe32SpellHandlerKind::tornado)] = &pulseTornadoZone;
    t[kindIdx(Pe32SpellHandlerKind::terror)] = &pulseTerrorZone;
    t[kindIdx(Pe32SpellHandlerKind::magicMist)] = &pulseMagicMistZone;
    t[kindIdx(Pe32SpellHandlerKind::judgement)] = &pulseJudgementZone;
    return t;
  }();
  return table;
}

// 4. Totem pulse dispatch (0x0048d85b -> 0x004912d0 / 0x00490ed0 / 0x004908a0)

} // namespace mnm::encounter::spell_detail
