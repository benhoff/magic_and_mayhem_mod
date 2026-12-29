#include "combat_internal.hpp"
#include "encounter_projectiles.hpp"
#include "spell_catalog.hpp"
#include "../../game/simulation/pe32_ai_session_rules.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_kinematics_pushback.hpp"
#include "../../game/simulation/pe32_los_raycast.hpp"
#include "../../game/simulation/pe32_spell_effects.hpp"
#include "../../game/simulation/pe32_spell_mechanics.hpp"
#include "../command-session/native_geometry.hpp"
#include "../../reconstruction/rendering/effect_creature_collision.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::combat_detail {

namespace {

// Exact Chaos.exe EffectManager slot interleaving inside an active SPELL_58
// Fire BlastWave cluster: returns 1-based (ord + 1) of the lowest free slot
// ord when a Fire cluster is active at a slot < allocSlot, or 0 if none.
unsigned allocatePe32FireClusterOrdForSlot(const cs::Continuation &c,
                                           unsigned allocSlot,
                                           const cs::NativeCreatureProjectile *skipProj,
                                           unsigned skipEffSlot = UINT32_MAX,
                                           bool ignoreSlotOrder = false,
                                           unsigned callerOrd = UINT32_MAX) {
  if (!c.native.wizards || !c.native.wizards->economy.originalRules ||
      hasActivePe32BlastCloud(*c.native.wizards)) {
    return 0u;
  }
  const auto &ws = *c.native.wizards;
  unsigned fireSlot = UINT32_MAX;
  for (unsigned fi = 0u; fi < ws.effects.size() && (ignoreSlotOrder || fi < allocSlot); ++fi) {
    const auto &fe = ws.effects[fi];
    if (fe.active && fe.extended && fe.spell == 58u &&
        fe.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
        fe.extended->hopsRemaining == 64u && fe.extended->damage > 0 &&
        !fe.extended->trailCells.empty()) {
      fireSlot = fi;
      break;
    }
  }
  if (fireSlot == UINT32_MAX)
    return 0u;
  const auto &fire = ws.effects[fireSlot];
  const auto &fex = *fire.extended;
  unsigned unassignedOtherActive = 0u;
  for (unsigned oi = 0u; oi < ws.effects.size(); ++oi) {
    if (oi == fireSlot || oi == skipEffSlot || !ws.effects[oi].active)
      continue;
    if (ws.effects[oi].placement.parameters[58] == 0u)
      ++unassignedOtherActive;
  }
  unsigned skipFree = unassignedOtherActive;
  for (unsigned ord = 0u; ord < 1023u; ++ord) {
    bool used = false;
    for (std::size_t k = 0u; k < fex.trailCells.size(); ++k) {
      const unsigned meta =
          (k < 63u) ? fire.placement.parameters[k]
                    : ((k - 63u) < fex.fireTileMeta.size() ? fex.fireTileMeta[k - 63u] : 0u);
      if (((meta >> 22u) & 0x3ffu) == ord) {
        used = true;
        break;
      }
    }
    if (!used) {
      for (unsigned oi = 0u; oi < ws.effects.size(); ++oi) {
        const auto &ef = ws.effects[oi];
        if (!ef.active || oi == fireSlot || oi == skipEffSlot)
          continue;
        if (ef.spell == 75u && ef.extended &&
            ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone) {
          for (unsigned sv = 0u; sv < 36u; ++sv) {
            if (ef.placement.parameters[sv] == ord && ord > 0u) {
              used = true;
              break;
            }
          }
          if (used)
            break;
        }
        if ((ord == 0u && ef.placement.parameters[58] == 1023u) ||
            (ef.placement.parameters[58] > 0u &&
             ef.placement.parameters[58] == ord)) {
          if (ef.placement.type == 19u && ef.extended &&
              ef.extended->remainingTicks <= 1u && ord < callerOrd) {
            continue;
          }
          used = true;
          break;
        }
      }
    }
    if (!used) {
      for (const auto &other : c.native.projectiles) {
        if (&other != skipProj && other.active &&
            other.placement.parameters[kPe32ProjectileFireClusterOrdParam] == ord + 1u) {
          used = true;
          break;
        }
      }
    }
    if (used)
      continue;
    if (skipFree > 0u) {
      --skipFree;
      continue;
    }
    return ord + 1u;
  }
  return 0u;
}

} // namespace

void Combat::fireCreatureProjectile(m::AutonomousCreature &a,
                            std::optional<unsigned> overrideTarget) {
  const auto &nt = p->native.types.at(a.ai.type);
  const unsigned spell = effectiveRangedSpell(a);
  if (spell < 93u || spell > 102u)
    return;
  const bool scythianBowShot = (nt.rangedSpell == 0u && spell == 98u);
  const bool originalRules = c.native.wizards && c.native.wizards->economy.originalRules;
  // Exact Chaos.exe 0x0057bd00 -> EffectManager::Alloc (0x0049cdb0): when the
  // 1875-slot dynamic EffectManager pool is exhausted (e.g. concurrent Super
  // Fireball + Fire BlastWaves), creature ranged spell allocation fails cleanly
  // before emitting PlaySpellCastSound (0x0057bdd2).
  if (originalRules && !scythianBowShot &&
      pe32DynamicEffectPoolUsed(*c.native.wizards, c.native.tick, &c) >= 1875u) {
    return;
  }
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
  // Exact Chaos.exe 0x0050e6a6 -> 0x0057b710(&creature+0x61c): action 8 ranged release
  // reads castTarget (+0x63c, updated only by AttackTarget 0x0050ae8c, AttackCoord
  // 0x0050cbf9, and FindRangedOpponent 0x005167e0), which can retain a prior Lured
  // target even after ai.target (+0x64c) was overwritten by flee/retaliation.
  const int chosenTarget =
      overrideTarget
          ? int(*overrideTarget)
          : ((originalRules && a.ai.action == 8 && a.castTarget >= 0)
                 ? a.castTarget
                 : a.ai.target);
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
  } else if (a.ai.action == 9 ||
             (originalRules && a.ai.action == 8 &&
              (c.execution.at(a.ai.slot).castAim.x != 0 ||
               c.execution.at(a.ai.slot).castAim.y != 0 ||
               c.execution.at(a.ai.slot).castAim.z != 0))) {
    const auto &aim = c.execution.at(a.ai.slot).castAim;
    tx = wrapFine(aim.x, dims.x * 32);
    ty = wrapFine(aim.y, dims.y * 32);
    tz = clampFine(aim.z, dims.z * 16);
    if (a.ai.action == 8)
      c.execution.at(a.ai.slot).castAim = {};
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
  // Exact Chaos.exe 0x0057b710 -> EffectManager::Alloc (1875 dynamic slots):
  // when Blast Wave / dense effects saturate the dynamic pool, creature ranged
  // casts fail before playing cast audio or spawning the projectile.
  if (originalRules && c.native.wizards &&
      pe32DynamicEffectPoolUsed(*c.native.wizards, c.native.tick, &c) >= 1875u) {
    evictPe32EffectsOnPoolFull(c, *p, *c.native.wizards);
    return;
  }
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
  if (originalRules && c.native.wizards && spell < c.native.wizards->spells.size() &&
      c.native.wizards->spells[spell].range > 0) {
    // Exact Chaos.exe 0x00488b19..0x00488b3d: in-flight projectile range cutoff
    // uses SPELL[spellId].Range * 32 + 32 (not the shooter's FireRange).
    rangeTiles = unsigned(c.native.wizards->spells[spell].range);
  } else if (a.rangedDistance > 0 && spell != 73u) {
    rangeTiles = unsigned(a.rangedDistance);
  } else if (c.native.wizards && spell < c.native.wizards->spells.size() &&
             c.native.wizards->spells[spell].range > 0) {
    rangeTiles = unsigned(c.native.wizards->spells[spell].range);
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
  const bool launched = initializeCreatureProjectile(
      c, *p, spell, rangeTiles, input, slotPtr->placement,
      slotPtr->movement.movement);
  slotPtr->placement.parameters[58] = c.native.tick;
  slotPtr->placement.parameters[kPe32ProjectileFireClusterOrdParam] = 0u;
  slotPtr->placement.parameters[kPe32ProjectileSteppedTickParam] = 0u;
  if (originalRules && c.native.wizards) {
    // Exact Chaos.exe EffectManager::Alloc: assign the lowest free slot shared
    // with s.effects and active projectiles so projectile impact PRNG draws
    // interleave with wizard effects in exact EffectManager slot order.
    // While an active BlastWave cloud occupies lower pool slots, allocate above
    // existing post-blast effects (e.g. slot >= 16) just like Chaos.exe.
    const bool blastCloudActive = hasActivePe32BlastCloud(*c.native.wizards);
    const unsigned maxEff = unsigned(std::max<std::size_t>(
        c.native.wizards->effects.size(), c.native.wizards->effectCapacity));
    const bool fireClusterOwnsOrdZero = [&]() {
      for (const auto &fe : c.native.wizards->effects) {
        if (fe.active && fe.extended && fe.spell == 58u &&
            fe.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
            fe.extended->hopsRemaining == 64u && fe.extended->damage > 0 &&
            !fe.extended->trailCells.empty() &&
            ((fe.placement.parameters[0] >> 22u) & 0x3ffu) == 0u) {
          return true;
        }
      }
      return false;
    }();
    unsigned effSlot = blastCloudActive
                           ? std::min<unsigned>(maxEff > 1u ? maxEff - 1u : 0u, 40u)
                           : 0u;
    while (effSlot < maxEff) {
      bool busy = (effSlot == 0u && fireClusterOwnsOrdZero) ||
                  (effSlot < c.native.wizards->effects.size() &&
                   c.native.wizards->effects[effSlot].active);
      if (!busy) {
        for (const auto &other : c.native.projectiles) {
          if (&other != slotPtr && other.active &&
              other.placement.parameters[kPe32ProjectileEffSlotParam] == effSlot + 1u) {
            busy = true;
            break;
          }
        }
      }
      if (!busy)
        break;
      ++effSlot;
    }
    slotPtr->placement.parameters[kPe32ProjectileEffSlotParam] = effSlot + 1u;
    slotPtr->placement.parameters[kPe32ProjectileFireClusterOrdParam] =
        allocatePe32FireClusterOrdForSlot(c, effSlot, slotPtr);
  } else {
    slotPtr->placement.parameters[kPe32ProjectileEffSlotParam] = 0u;
  }
  // Exact Chaos.exe 0x0057bdd2 -> PlaySpellCastSound(93..102, x, y, z):
  // emit creature ranged cast cue at muzzle cell on the firing tick.
  const m::Cell muzzleCell{int(sx >> 5), int(sy >> 5), int(sz >> 4)};
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::cast, spell, a.ai.slot, 0u,
          muzzleCell});
  if (spell == 101u) {
    // Exact Chaos.exe 0x0057c167: Champion of Law Paralysis Gaze (SPELL_101) has no
    // PlaySpellCastSound switch entry and directly calls PlaySound3D(0x180 = 384).
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue, 384u, a.ai.slot,
            spell, muzzleCell});
  }
  // Exact Chaos.exe 0x0057bf90..0x0057bf97 (ET 4/5 ballistic launch):
  // if 0x004e1db0 finds no unobstructed arc, cast sound already played but
  // Effect::SetType is skipped rather than spawning an obstructed projectile.
  if (originalRules && !launched) {
    slotPtr->active = false;
    return;
  }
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
      // Exact Chaos.exe 0x00491eee..0x00491efa: TileDist3D (0x004f4b30) measures
      // from the hovering bow cell [ebp+0x8, +0xc, +0x10] = {sx>>5, sy>>5, sz>>4},
      // not the wizard's ground cell a.ai.position.
      const m::Cell bowTile{int(sx >> 5), int(sy >> 5), int(sz >> 4)};
      cand.tileDist = m::creatureDistance(origRules ? bowTile : a.ai.position,
                                          b.ai.position, dims);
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

    // Exact Chaos.exe 0x00491bb1..0x00491be3: ET 52 remembers its previous locked
    // target (Effect+0x48) across shots and re-checks it with 0 PRNG draws before
    // scanning; wizard behavior==3 or block784 overrides it with preferForced=true.
    cs::NativeWizardEffect *bowEffect = nullptr;
    if (origRules && c.native.wizards) {
      for (auto &ef : c.native.wizards->effects) {
        if (ef.active && ef.spell == 78u && ef.extended &&
            ef.extended->target == a.ai.slot) {
          bowEffect = &ef;
          break;
        }
      }
    }
    bool preferForced = false;
    std::optional<std::uint32_t> forcedTarget;
    if (bowEffect && bowEffect->placement.parameters[0] > 0u)
      forcedTarget = bowEffect->placement.parameters[0] - 1u;
    if (a.ai.target >= 0 && a.ai.behavior == 3u) {
      forcedTarget = static_cast<std::uint32_t>(a.ai.target);
      preferForced = true;
    }
    if (a.block784 != 0u) {
      forcedTarget = a.ai.target >= 0
                         ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(a.ai.target))
                         : std::nullopt;
      preferForced = true;
    }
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
    if (bowEffect)
      bowEffect->placement.parameters[0] = sel.found ? (sel.targetSlot + 1u) : 0u;
    if (!sel.found || sel.targetSlot >= c.world.creatures.size())
      continue;

    // Exact 0x004919d0 (FireScythianBowArrow): launch SPELL_98 Magic Arrow at SPELL[98].Speed (28)
    // from hovering turret position (wiz.fine.x + 16, wiz.fine.y + 16, wiz.fine.z + 64).
    // In originalRules, EffectType 0x33 plays a 31-tick draw animation (0x00498cb3) before releasing,
    // and Effect::SetType(0x33) (0x004960be..0x00496106) calls Creature::MarkVisibleToOwner(1, targetOwner)
    // revealing even an invisible turret owner to the target's owner for 30 ticks.
    const auto &b = c.world.creatures[sel.targetSlot];
    if (origRules && b.ai.owner >= 0 && b.ai.owner < 8 &&
        b.ai.owner != a.ai.owner) {
      const unsigned tOwn = unsigned(b.ai.owner);
      a.ai.visible.at(tOwn) = 30u;
      if (a.ai.slot < c.maintenance.size())
        c.maintenance[a.ai.slot].visibilityAge[tOwn] = 0u;
      if (c.native.ownerVisibility) {
        auto &v = *c.native.ownerVisibility;
        if (a.ai.slot < v.observers.size())
          v.observers[a.ai.slot][tOwn] = int(b.ai.slot);
        for (unsigned sharedOwn = 0u; sharedOwn < 8u; ++sharedOwn) {
          if (sharedOwn != tOwn && c.world.relation[tOwn][sharedOwn] &&
              v.sharing[tOwn][sharedOwn]) {
            a.ai.visible.at(sharedOwn) = 30u;
            if (a.ai.slot < c.maintenance.size())
              c.maintenance[a.ai.slot].visibilityAge[sharedOwn] = 0u;
          }
        }
      }
    }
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
      // Hold in EffectType 0x33 draw state for 31 ticks (0x00498cb3) before releasing arrow;
      // recycled-low-slot padding is evaluated on the actual t+31 release tick inside
      // tickScythianBowDraw (matching Chaos.exe 0x004919d0 -> EffectManager::Alloc).
      // Exact Chaos.exe 0x00492045..0x0049206f: snapshot draw-start target aim (tx, ty, tz)
      // so 0x004919d0 fires toward the draw-start aim on release instead of re-tracking.
      slotPtr->placement.parameters[59] = tx;
      slotPtr->placement.parameters[60] = ty;
      slotPtr->placement.parameters[61] = tz;
      slotPtr->placement.parameters[57] = 0u;
      slotPtr->placement.parameters[62] = 32u;
      // Exact Chaos.exe 0x00498cb3..0x00498cd0: ET 51 releases arrow at t+31,
      // completes 7-tick follow-through at t+38 -> morphs to ET 52 (timer=0),
      // and ET 52 scans immediately on t+39 (not t+31+30).
      exec.rangedDeadline = c.native.tick + 39u;
    } else {
      // Exact Chaos.exe 0x00491b19: FireScythianBowArrow plays 0x407 (1031).
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue,
              game::kPe32SoundScythianBowFire, a.ai.slot, 78u,
              m::Cell{int(sx >> 5), int(sy >> 5), int(sz >> 4)}});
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
  const int dx = game::pe32TorusSignedDelta(
      attacker.ai.position.x, target.ai.position.x, c.world.dimensions.x);
  const int dy = game::pe32TorusSignedDelta(
      attacker.ai.position.y, target.ai.position.y, c.world.dimensions.y);
  const int dz = attacker.ai.position.z - target.ai.position.z;
  // Exact Chaos.exe 0x00515a52..0x00515ab5 -> 0x004eaca0 -> 0x004eac10(dx*2, dy*2, dz).
  const int dist = game::pe32CreatureDistance3D(
      {0, 0, 0}, {std::abs(dx) * 2, std::abs(dy) * 2, std::abs(dz)},
      c.world.dimensions.x, c.world.dimensions.y);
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

unsigned Combat::computeRangedAttackerRank(unsigned attackerSlot) const {
  if (attackerSlot >= c.world.creatures.size() || !isVeterancyBackend(c))
    return 0u;
  const auto &atk = c.world.creatures[attackerSlot];
  if (!isCombatCreature(atk.ai.type))
    return 0u;
  const game::Handle h{atk.ai.slot, c.generations.at(atk.ai.slot)};
  unsigned rank =
      (p->strictPe32KingDeathSuccession && attackerSlot < c.execution.size())
          ? c.execution[attackerSlot].bonusMode124
          : pe32CreatureRank(c, *p, h);
  if (rank == 0u &&
      (atk.ai.type >= p->pe32SpeciesRankThresholds.size() ||
       p->pe32SpeciesRankThresholds[atk.ai.type].lordXp == 0)) {
    if (const auto vet = veterancy(c, h))
      rank = std::min(vet->rank, 2u);
  }
  return std::min(rank, 2u);
}

void Combat::resolveInstantBeamProjectile(cs::NativeCreatureProjectile &pr) {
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
        rIn.attackerRank = computeRangedAttackerRank(pr.attacker);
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
}

bool Combat::tickScythianBowDraw(cs::NativeCreatureProjectile &pr) {
  --pr.placement.parameters[62];
  // Recycled-low-slot release already validated & initialized on t+31 (parameters[57] == 2u);
  // on t+32 (parameters[62] == 0u) start flight step 1 without re-checking target or re-playing SFX.
  if (pr.placement.parameters[57] == 2u) {
    if (pr.placement.parameters[62] > 0u)
      return true;
    pr.placement.parameters[57] = 0u;
    return false;
  }
  const bool paddedReleaseNow =
      (pr.placement.parameters[57] == 1u && pr.placement.parameters[62] == 1u);
  if (!paddedReleaseNow && pr.placement.parameters[62] > 0u)
    return true;
  // Exact Chaos.exe 0x004919d0 -> CastSpell(98) -> 0x0049cdb0:
  // On the exact t+31 release tick (for both unpadded and recycled-low-slot padded arrows),
  // validate pool capacity and attacker/target liveness BEFORE initializing the arrow and
  // playing 0x407 (1031) so cancelled shots never emit phantom bow-fire audio.
  if (c.native.wizards && c.native.wizards->economy.originalRules &&
      pe32DynamicEffectPoolUsed(*c.native.wizards, c.native.tick, &c) >= 1875u) {
    pr.active = false;
    return true;
  }
  const bool hasSavedAim =
      pr.placement.parameters[59] != 0u || pr.placement.parameters[60] != 0u ||
      pr.placement.parameters[61] != 0u;
  const bool origRules = c.native.wizards && c.native.wizards->economy.originalRules;
  if (pr.attacker >= c.world.creatures.size() ||
      !c.world.creatures[pr.attacker].ai.active || !c.world.creatures[pr.attacker].ai.health ||
      (!(origRules && hasSavedAim) &&
       (pr.target >= c.world.creatures.size() ||
        !c.world.creatures[pr.target].ai.active || !c.world.creatures[pr.target].ai.health))) {
    pr.active = false;
    return true;
  }
  const auto dims = c.world.dimensions;
  auto wrapFine = [](int v, int span) -> unsigned {
    if (span <= 0)
      return 0u;
    int m = v % span;
    return unsigned(m < 0 ? m + span : m);
  };
  auto clampFine = [](int v, int limit) -> unsigned {
    return unsigned(std::clamp(v, 0, std::max(0, limit - 1)));
  };
  const auto &atk = c.world.creatures[pr.attacker];
  std::array<std::uint32_t, 63> input{};
  input[0] = wrapFine(atk.finePosition.x + atk.aimXY, dims.x * 32);
  input[1] = wrapFine(atk.finePosition.y + atk.aimXY, dims.y * 32);
  input[2] = clampFine(atk.finePosition.z + 64, dims.z * 16);
  if (hasSavedAim) {
    input[3] = pr.placement.parameters[59];
    input[4] = pr.placement.parameters[60];
    input[5] = pr.placement.parameters[61];
  } else {
    const auto &tgt = c.world.creatures[pr.target];
    input[3] = wrapFine(tgt.finePosition.x + tgt.aimXY, dims.x * 32);
    input[4] = wrapFine(tgt.finePosition.y + tgt.aimXY, dims.y * 32);
    input[5] = clampFine(tgt.finePosition.z + tgt.aimZ, dims.z * 16);
  }
  input[6] = pr.attacker;
  input[7] = pr.target;
  input[8] = 73u;
  input[9] = pr.placement.parameters[9] > 0u ? pr.placement.parameters[9] : 28u;
  // Exact Chaos.exe 0x00488b28..0x00488b3f: SPELL_98 (Magic Arrow) has Range=0,
  // PixelRange=0, giving per-tick ray-distance cutoff (dist / 2) > (0 + 32) = 32.
  const unsigned rangeTiles =
      (c.native.wizards && c.native.wizards->economy.originalRules)
          ? 0u
          : std::max(1u, pr.placement.parameters[20] / 32u);
  initializeCreatureProjectile(c, *p, 98u, rangeTiles, input,
                               pr.placement, pr.movement.movement);
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::effectCue,
          game::kPe32SoundScythianBowFire, pr.attacker, 78u,
          m::Cell{int(input[0] >> 5), int(input[1] >> 5), int(input[2] >> 4)}});
  // Exact Chaos.exe 0x004919d0 -> CastSpell(98) -> EffectManager::Alloc:
  // check on the actual release tick (t+31) whether a free EffectManager slot
  // exists below the hovering Scythian Bow turret (ET 51/52); if so, ET 4 recycles
  // that lower slot and skips same-tick step 1 (takes step 1 on t+32).
  bool recycledLowSlotNow = paddedReleaseNow;
  unsigned arrowEffSlot = UINT32_MAX;
  if (c.native.wizards && c.native.wizards->economy.originalRules) {
    const auto &effs = c.native.wizards->effects;
    std::size_t bowIdx = effs.size();
    for (std::size_t j = 0u; j < effs.size(); ++j) {
      if (effs[j].active && effs[j].spell == 78u && effs[j].extended &&
          effs[j].extended->target == pr.attacker) {
        bowIdx = j;
        break;
      }
    }
    for (std::size_t j = 0u; j < effs.size(); ++j) {
      if (!effs[j].active && !isPe32EffectSlotBusy(c, unsigned(j))) {
        arrowEffSlot = unsigned(j);
        if (!recycledLowSlotNow && bowIdx < effs.size() && j < bowIdx)
          recycledLowSlotNow = true;
        break;
      }
    }
    if (arrowEffSlot != UINT32_MAX)
      pr.placement.parameters[kPe32ProjectileEffSlotParam] = arrowEffSlot + 1u;
  }
  if (recycledLowSlotNow) {
    // Recycled lower EffectManager slot skips same-tick step 1 (takes step 1 on t+32).
    pr.placement.parameters[57] = 2u;
    pr.placement.parameters[62] = 1u;
    return true;
  }
  return false;
}

bool Combat::tryHitDestructibleObject(cs::NativeCreatureProjectile &pr) {
  if (c.native.worldObjects.empty())
    return false;
  const m::Cell pCell{int(pr.placement.position[0]),
                      int(pr.placement.position[1]),
                      int(pr.placement.position[2])};
  for (const auto &obj : c.native.worldObjects) {
    if (obj.active && obj.category == cs::NativeWorldObjectKind::destructible &&
        obj.position == pCell) {
      damageWorldObject(c, obj.id, unsigned(std::max(1, pr.damage)));
      pr.active = false;
      return true;
    }
  }
  return false;
}

void Combat::awardRangedVeterancyXp(unsigned attackerSlot,
                                    const m::AutonomousCreature &target,
                                    int dealtDamage) {
  // Exact 0x00515ee8..0x00515ef6 (1-2KB #31 G08): AddCreatureExperience(attacker, hit)
  // on ranged damage to non-allies, excluding species 8 (Black Dog) & 20 (Champion of Law).
  if (dealtDamage <= 0 || !isVeterancyBattle(p->bytes) ||
      attackerSlot >= c.world.creatures.size() ||
      c.backend.size() < xpOffset(c, unsigned(c.world.creatures.size()))) {
    return;
  }
  const auto &atk = c.world.creatures[attackerSlot];
  if (!atk.ai.active || !atk.ai.health || !isCombatCreature(atk.ai.type) ||
      atk.ai.type == 8u || atk.ai.type == 20u ||
      atk.ai.owner == target.ai.owner ||
      c.world.relation.at(unsigned(atk.ai.owner)).at(unsigned(target.ai.owner)) != 0) {
    return;
  }
  const game::Handle atkHandle{atk.ai.slot, c.generations.at(atk.ai.slot)};
  const unsigned oldRank =
      (p->strictPe32KingDeathSuccession && atk.ai.slot < c.execution.size())
          ? c.execution[atk.ai.slot].bonusMode124
          : pe32CreatureRank(c, *p, atkHandle);
  const auto at = xpOffset(c, atk.ai.slot) + 4;
  const auto xp = get(c.backend, at);
  if (unsigned(dealtDamage) <= UINT32_MAX - xp)
    put(c.backend, at, xp + unsigned(dealtDamage));
  const unsigned newRank = pe32CreatureRank(c, *p, atkHandle);
  if (newRank > oldRank)
    applyPe32CreatureRankPromotion(c, *p, atk.ai.slot, oldRank, newRank);
}

void Combat::triggerRangedLrcResponse(m::AutonomousCreature &target,
                                      unsigned attackerSlot) {
  // Exact 0x005194e6 ResponsetoLRC_Matrix reaction for idle non-wizard targets.
  if (!c.native.wizards || !c.native.wizards->economy.originalRules ||
      commands == nullptr || m::isWizardKind(target.ai.kind) ||
      target.ai.motion || target.ai.engaged || target.ai.behavior != 0 ||
      target.block7c || target.block723 || target.block71c ||
      attackerSlot >= c.world.creatures.size()) {
    return;
  }
  const auto &atk = c.world.creatures[attackerSlot];
  const auto spIt = p->dynamicSpecies.find(target.ai.type);
  if (spIt == p->dynamicSpecies.end() || !atk.ai.active || !atk.ai.health ||
      atk.ai.type >= spIt->second.lrcResponse.size()) {
    return;
  }
  const int respVal = spIt->second.lrcResponse[atk.ai.type];
  const bool canEngage = !atk.ai.flying || target.flag104 != 0 || target.ai.ranged != 0;
  const auto mode = game::pe32AiLrcResponseMode(
      respVal, target.ai.health, target.ai.maximumHealth, canEngage);
  if (mode == game::Pe32LrcResponseMode::engage) {
    commands->target(target, int(attackerSlot));
  } else if (mode == game::Pe32LrcResponseMode::flee &&
             tryKiteStep(target, atk.ai.position)) {
    commands->move(target, target.chosenDestination);
  }
}

void Combat::recordDragonFireImpact(unsigned slotIdx,
                                    const cs::NativeCreatureProjectile &pr,
                                    m::Cell fine, m::Cell cell) {
  if (pr.spell != 99u)
    return;
  // Exact Chaos.exe 0x0048b2bb: Dragon Fire Attack (SPELL_99) impact plays 0x3f5 (1013).
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::effectCue,
          game::kPe32SoundBlastExplode, pr.attacker, pr.spell, cell});
  recordEffectImpact(
      c, {0u, c.native.tick, pr.spell, 0x80000000u | slotIdx, pr.generation,
          fine, cell, false});
}

void Combat::resolveCreatureProjectileHit(unsigned slotIdx,
                                          cs::NativeCreatureProjectile &pr) {
  const unsigned hitSlot = pr.placement.parameters[7];
  if (hitSlot >= c.world.creatures.size() || hitSlot == pr.attacker) {
    pr.active = false;
    return;
  }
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
        // Exact Chaos.exe 0x00516134: Pestilence infection plays 713 at victim.
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::effectCue,
                713u, hitSlot, 102u, target.ai.position});
      }
    }
    pr.active = false;
    return;
  }
  // Exact Chaos.exe 0x00515a0b / 0x00515b64: ranged illusion disbelief checks
  // (only invoked when attacker or target is an illusion, zero PRNG impact otherwise).
  if (origRules && pr.spell != 98u && pr.attacker < c.world.creatures.size() &&
      tryRangedIllusionDispel(c.world.creatures[pr.attacker], target)) {
    pr.active = false;
    return;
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
    // look up attacker->speciesDef->lrc[actualTarget.species] at impact time
    // (0x00515d1f / 0x00515d3e) so stray projectiles hitting another species use
    // that struck creature's LRC row, then roll R250 variance, undead /3, and rank.
    int impactBaseLrc = dealtDamage;
    if (pr.attacker < c.world.creatures.size()) {
      const unsigned attType = c.world.creatures[pr.attacker].ai.type;
      if (attType < p->native.types.size() &&
          target.ai.type < p->native.types[attType].lrc.size()) {
        const int liveLrc = p->native.types[attType].lrc[target.ai.type];
        if (liveLrc > 0)
          impactBaseLrc = liveLrc;
      }
    }
    game::Pe32RangedDamageInput rIn;
    rIn.baseLrc = impactBaseLrc;
    rIn.attackerUndead =
        pr.attacker < c.world.creatures.size() &&
        c.world.creatures[pr.attacker].ai.physical != 0;
    rIn.defenderUndead = target.ai.physical != 0;
    rIn.attackerRank = computeRangedAttackerRank(pr.attacker);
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

  awardRangedVeterancyXp(pr.attacker, target, dealtDamage);
  if (target.ai.active && target.ai.health) {
    target.ai.recent = pr.attacker + 1u;
    target.ai.age = 100;
    triggerRangedLrcResponse(target, pr.attacker);
  }
  const m::Cell impFine{target.finePosition.x + int(target.aimXY),
                        target.finePosition.y + int(target.aimXY),
                        target.finePosition.z + target.aimZ};
  recordDragonFireImpact(slotIdx, pr, impFine, target.ai.position);
  pr.active = false;
}

void Combat::advanceCreatureProjectilesAtEffectSlot(unsigned effSlot) {
  const bool origRules = c.native.wizards && c.native.wizards->economy.originalRules;
  if (!origRules)
    return;
  const unsigned cap = unsigned(c.native.projectiles.size());
  // Exact Chaos.exe EffectManager slot order: advance Scythian Bow draw (ET 51) at
  // the hovering bow turret's own EffectManager slot (spell 78) so arrow release
  // allocates its ET 4 slot BEFORE higher-slot effects (e.g. Meteor Shower) on the
  // same tick, and step recycled-low-slot arrows (parameters[57] == 2) at their
  // allocated ET 4 slot on t+32.
  if (effSlot < c.native.wizards->effects.size()) {
    const auto &bowEff = c.native.wizards->effects[effSlot];
    if (bowEff.active && bowEff.spell == 78u && bowEff.extended) {
      const unsigned bowOwner = bowEff.extended->target;
      for (unsigned i = 0; i < cap; ++i) {
        auto &pr = c.native.projectiles[i];
        if (!pr.active || pr.spell != 98u || pr.attacker != bowOwner ||
            pr.placement.parameters[62] == 0u || pr.placement.parameters[57] == 2u ||
            pr.placement.parameters[kPe32ProjectileSteppedTickParam] == c.native.tick + 1u) {
          continue;
        }
        if (tickScythianBowDraw(pr))
          pr.placement.parameters[kPe32ProjectileSteppedTickParam] = c.native.tick + 1u;
      }
    }
  }
  for (unsigned i = 0; i < cap; ++i) {
    auto &pr = c.native.projectiles[i];
    if (pr.active && pr.spell == 98u && pr.placement.parameters[57] == 2u &&
        pr.placement.parameters[62] > 0u &&
        pr.placement.parameters[kPe32ProjectileEffSlotParam] == effSlot + 1u &&
        pr.placement.parameters[kPe32ProjectileSteppedTickParam] != c.native.tick + 1u) {
      if (tickScythianBowDraw(pr))
        pr.placement.parameters[kPe32ProjectileSteppedTickParam] = c.native.tick + 1u;
    }
  }
  if (c.native.wizards && c.native.wizards->economy.originalRules) {
    // Exact Chaos.exe 0x0048e5ca (EffectType 0x22): Black Dog (97) / Champion of Law (101)
    // instant beams resolve in EffectManager::Update slot order, interleaved with
    // other effects (e.g. ET 14 Fire tiles in higher slots).
    for (unsigned i = 0; i < cap; ++i) {
      auto &pr = c.native.projectiles[i];
      if (pr.active && (pr.spell == 97u || pr.spell == 101u) && pr.placement.type == 34u &&
          pr.placement.parameters[kPe32ProjectileEffSlotParam] == effSlot + 1u &&
          pr.placement.parameters[kPe32ProjectileSteppedTickParam] != c.native.tick + 1u) {
        pr.placement.parameters[kPe32ProjectileSteppedTickParam] = c.native.tick + 1u;
        resolveInstantBeamProjectile(pr);
      }
    }
  }
  bool anyMatching = false;
  for (unsigned i = 0; i < cap; ++i) {
    const auto &pr = c.native.projectiles[i];
    if (pr.active &&
        pr.placement.parameters[kPe32ProjectileEffSlotParam] == effSlot + 1u &&
        pr.placement.parameters[kPe32ProjectileSteppedTickParam] != c.native.tick + 1u &&
        !((pr.spell == 97u || pr.spell == 101u) && pr.placement.type == 34u) &&
        !(pr.spell == 98u && pr.placement.parameters[62] > 0u)) {
      anyMatching = true;
      break;
    }
  }
  if (!anyMatching)
    return;
  SparseType3ProjectilePool pool(c, cap);
  for (unsigned i = 0; i < cap; ++i) {
    auto &pr = c.native.projectiles[i];
    if (!pr.active ||
        pr.placement.parameters[kPe32ProjectileEffSlotParam] != effSlot + 1u ||
        pr.placement.parameters[kPe32ProjectileSteppedTickParam] == c.native.tick + 1u ||
        ((pr.spell == 97u || pr.spell == 101u) && pr.placement.type == 34u) ||
        (pr.spell == 98u && pr.placement.parameters[62] > 0u)) {
      continue;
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
    if (!pr.active ||
        pr.placement.parameters[kPe32ProjectileEffSlotParam] != effSlot + 1u ||
        pr.placement.parameters[kPe32ProjectileSteppedTickParam] == c.native.tick + 1u ||
        ((pr.spell == 97u || pr.spell == 101u) && pr.placement.type == 34u) ||
        (pr.spell == 98u && pr.placement.parameters[62] > 0u)) {
      continue;
    }
    const auto code = pool.step(i, pr.movement, c, *p);
    pr.placement = pool.records()[i];
    pr.placement.parameters[kPe32ProjectileSteppedTickParam] = c.native.tick + 1u;
    if (pr.remaining)
      --pr.remaining;
    const bool hitObj = tryHitDestructibleObject(pr);
    if (!hitObj) {
      if (code == 0) {
        resolveCreatureProjectileHit(i, pr);
      } else if (code == 1 || code == 2 || code == 4 || pr.remaining == 0) {
        const m::Cell impFine{int(pr.placement.units[0]), int(pr.placement.units[1]),
                              int(pr.placement.units[2])};
        const m::Cell impCell{int(pr.placement.position[0]), int(pr.placement.position[1]),
                              int(pr.placement.position[2])};
        recordDragonFireImpact(i, pr, impFine, impCell);
        pr.active = false;
        if (code == 1 && origRules && pr.spell == 99u && c.native.wizards) {
          const int dmg99 =
              (c.native.wizards->spellMeta.size() > 99u &&
               c.native.wizards->spellMeta[99u].damage > 0)
                  ? c.native.wizards->spellMeta[99u].damage
                  : 20;
          resolvePe32DragonFireTerrainImpact(
              c, *p, *c.native.wizards, pr.attacker,
              unsigned(std::max(0, pr.owner)), impCell, dmg99, effSlot);
        } else if (code == 1 && origRules && c.native.wizards &&
                   (pr.spell == 93u || pr.spell == 94u || pr.spell == 95u ||
                    pr.spell == 96u || pr.spell == 98u || pr.spell == 102u) &&
                   effSlot < c.native.wizards->effects.size() &&
                   !c.native.wizards->effects[effSlot].active) {
          // Exact Chaos.exe 0x0048b38d / 0x0048b449 / 0x0048b3ee -> 0x0048b45e:
          // terrain impact (target == -1) morphs the projectile in-place via
          // Effect::ChangeType(12) into ET 12 dust (ANI_12 = EFFECTS2 seq 28,
          // 5 frames + terminal stop), holding effSlot until t+5.
          auto &de = c.native.wizards->effects[effSlot];
          const unsigned gen = de.generation;
          de = {};
          de.generation = (gen + 1u == 0u) ? 1u : (gen + 1u);
          de.active = true;
          de.spell = 50u;
          de.placement.type = 12u;
          const unsigned projOrd1 =
              pr.placement.parameters[kPe32ProjectileFireClusterOrdParam];
          if (projOrd1 > 1u)
            de.placement.parameters[58] = projOrd1 - 1u;
          cs::NativeExtendedEffect dex;
          dex.kind = cs::NativeExtendedEffectKind::terrainEdit;
          dex.resolved = true;
          dex.source = pr.attacker < c.world.creatures.size() ? pr.attacker : UINT32_MAX;
          dex.target = UINT32_MAX;
          dex.owner = 0u;
          dex.origin = {0, 0, 0};
          dex.aim = {0, 0, 0};
          dex.pulseInterval = 1u;
          dex.hopsRemaining = 12u;
          dex.remainingTicks = 5u;
          de.extended = std::move(dex);
        }
      }
    }
    // Exact Chaos.exe 0x00497655..0x0049769c (ET 4/5 Update, ebx == 4 at 0x00497101):
    // When code != 2 and code != 4 (i.e. still flying, creature impact, OR terrain impact
    // right after 0x48b0f0), spells 93, 94, 96, 98, 102 allocate a short-lived ET 19 trail
    // particle in the lowest free EffectManager slot.
    if (!hitObj && (code == 3 || code == 0 || code == 1) &&
        (pr.spell == 93u || pr.spell == 94u || pr.spell == 96u ||
         pr.spell == 98u || pr.spell == 99u || pr.spell == 102u) &&
        c.native.wizards && c.native.wizards->economy.originalRules) {
      if (pe32DynamicEffectPoolUsed(*c.native.wizards, c.native.tick, &c) >= 1875u) {
        // Exact Chaos.exe 0x00497666 -> 0x0049cdb0 -> 0x0049ce4e:
        // ET 19 trail allocation failing on a saturated 1875-slot dynamic pool
        // triggers pool-full eviction (morphing active ET 26 Gooey Blobs to ET 27).
        evictPe32EffectsOnPoolFull(c, *p, *c.native.wizards);
      } else {
        auto &ws = *c.native.wizards;
        unsigned trailSlot = UINT32_MAX;
        for (unsigned j = 0u; j < ws.effects.size(); ++j) {
          if (!ws.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
            trailSlot = j;
            break;
          }
        }
        if (trailSlot != UINT32_MAX) {
          auto &te = ws.effects[trailSlot];
          const unsigned gen = te.generation;
          te = {};
          te.generation = gen + 1u;
          if (te.generation == 0u)
            te.generation = 1u;
          te.active = true;
          te.spell = 50u;
          te.placement.type = 19u;
          const unsigned projOrd1 =
              pr.placement.parameters[kPe32ProjectileFireClusterOrdParam];
          const unsigned callerOrd = (projOrd1 > 1u) ? (projOrd1 - 1u) : UINT32_MAX;
          const unsigned trailFireOrd1 =
              allocatePe32FireClusterOrdForSlot(c, trailSlot, nullptr, trailSlot, true, callerOrd);
          if (trailFireOrd1 > 1u)
            te.placement.parameters[58] = trailFireOrd1 - 1u;
          cs::NativeExtendedEffect tex;
          tex.kind = cs::NativeExtendedEffectKind::terrainEdit;
          tex.resolved = true;
          tex.source = pr.attacker < c.world.creatures.size() ? pr.attacker : UINT32_MAX;
          tex.target = UINT32_MAX;
          tex.owner = 0u;
          tex.origin = {0, 0, 0};
          tex.aim = {0, 0, 0};
          tex.pulseInterval = 1u;
          tex.hopsRemaining = 19u;
          // Exact Chaos.exe 0x0049534f -> 0x004983de -> 0x00464ec0 (ET 19 trail):
          // ANI_40 / ANI_76 / ANI_77 (Effects2.ani seq 27 / Effects1.ani seq 15) have 7
          // frames + terminal stop -> destroyed on 7th Anim::Update (7u when ticked on
          // creation tick, 7u when deferred to next tick, +1u when recycled below caller).
          unsigned activeFireSlot = UINT32_MAX;
          for (unsigned fi = 0u; fi < ws.effects.size(); ++fi) {
            const auto &fe = ws.effects[fi];
            if (fe.active && fe.extended && fe.spell == 58u &&
                fe.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
                fe.extended->hopsRemaining == 64u && fe.extended->damage > 0 &&
                !fe.extended->trailCells.empty()) {
              activeFireSlot = fi;
              break;
            }
          }
          const bool willTickSameTick =
              (activeFireSlot != UINT32_MAX) ? (trailSlot > activeFireSlot)
                                             : (trailSlot != effSlot);
          const bool pe32RecycledBeforeCaller =
              (activeFireSlot != UINT32_MAX && trailFireOrd1 > 1u &&
               callerOrd != UINT32_MAX && (trailFireOrd1 - 1u) < callerOrd);
          tex.remainingTicks = (willTickSameTick ? 8u : 7u) +
                               (pe32RecycledBeforeCaller ? 1u : 0u);
          te.extended = std::move(tex);
        }
      }
    }
  }
}

void Combat::advanceCreatureProjectiles() {
  if (std::none_of(c.native.projectiles.begin(), c.native.projectiles.end(),
                   [](const auto &pr) { return pr.active; }))
    return;
  const bool origRules = c.native.wizards && c.native.wizards->economy.originalRules;
  const unsigned cap = unsigned(c.native.projectiles.size());
  SparseType3ProjectilePool pool(c, cap);
  std::vector<unsigned> order;
  order.reserve(cap);
  for (unsigned i = 0; i < cap; ++i)
    order.push_back(i);
  if (origRules && order.size() > 1u) {
    // Exact Chaos.exe EffectManager::Update slot order: step creature projectiles
    // in ascending EffectManager pool slot order (kPe32ProjectileEffSlotParam) so
    // same-tick projectile impacts draw R250 damage in exact PE32 order.
    std::stable_sort(order.begin(), order.end(), [&](unsigned lhs, unsigned rhs) {
      const unsigned ls =
          c.native.projectiles[lhs].placement.parameters[kPe32ProjectileEffSlotParam];
      const unsigned rs =
          c.native.projectiles[rhs].placement.parameters[kPe32ProjectileEffSlotParam];
      const unsigned lk = ls > 0u ? ls : (1000000u + lhs);
      const unsigned rk = rs > 0u ? rs : (1000000u + rhs);
      return lk < rk;
    });
  }
  for (const unsigned i : order) {
    auto &pr = c.native.projectiles[i];
    if (!pr.active)
      continue;
    if (origRules &&
        pr.placement.parameters[kPe32ProjectileSteppedTickParam] == c.native.tick + 1u) {
      continue;
    }
    // Exact Chaos.exe 0x0048e5ca (EffectType 0x22): resolve Black Dog (97) / Champion of Law (101)
    // instant beam in EffectManager::Update() on the launch tick AFTER all creatures complete Creature::Update().
    if (origRules && (pr.spell == 97u || pr.spell == 101u) && pr.placement.type == 34u) {
      resolveInstantBeamProjectile(pr);
      continue;
    }
    // Exact Chaos.exe 0x00498cb3 (EffectType 0x33 Scythian Bow draw countdown):
    if (origRules && pr.spell == 98u && pr.placement.parameters[62] > 0u) {
      if (tickScythianBowDraw(pr))
        continue;
    }
    const auto &saved = pr.placement;
    if (saved.cell >= c.native.cells.size() ||
        (c.native.cells[saved.cell].flags & 0x4000u)) {
      pr.active = false;
      continue;
    }
    pool.addSlot(i, saved, c);
  }
  for (const unsigned i : order) {
    auto &pr = c.native.projectiles[i];
    if (!pr.active)
      continue;
    if (origRules &&
        pr.placement.parameters[kPe32ProjectileSteppedTickParam] == c.native.tick + 1u) {
      continue;
    }
    if (origRules && pr.spell == 98u && pr.placement.parameters[62] > 0u)
      continue;
    const auto code = pool.step(i, pr.movement, c, *p);
    pr.placement = pool.records()[i];
    if (origRules)
      pr.placement.parameters[kPe32ProjectileSteppedTickParam] = c.native.tick + 1u;
    if (pr.remaining)
      --pr.remaining;
    const bool hitObj = tryHitDestructibleObject(pr);
    if (!hitObj) {
      if (code == 0) {
        resolveCreatureProjectileHit(i, pr);
      } else if (code == 1 || code == 2 || code == 4 || pr.remaining == 0) {
        const m::Cell impFine{int(pr.placement.units[0]), int(pr.placement.units[1]),
                              int(pr.placement.units[2])};
        const m::Cell impCell{int(pr.placement.position[0]), int(pr.placement.position[1]),
                              int(pr.placement.position[2])};
        recordDragonFireImpact(i, pr, impFine, impCell);
        pr.active = false;
      }
    }
    if (!hitObj && (code == 3 || code == 0) &&
        (pr.spell == 93u || pr.spell == 94u || pr.spell == 96u ||
         pr.spell == 98u || pr.spell == 102u) &&
        origRules) {
      auto &ws = *c.native.wizards;
      unsigned trailSlot = UINT32_MAX;
      for (unsigned j = 0u; j < ws.effects.size(); ++j) {
        if (!ws.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
          trailSlot = j;
          break;
        }
      }
      if (trailSlot != UINT32_MAX) {
        auto &te = ws.effects[trailSlot];
        const unsigned gen = te.generation;
        te = {};
        te.generation = gen + 1u;
        if (te.generation == 0u)
          te.generation = 1u;
        te.active = true;
        te.spell = 50u;
        te.placement.type = 19u;
        const unsigned trailFireOrd1 =
            allocatePe32FireClusterOrdForSlot(c, trailSlot, nullptr, trailSlot, true);
        if (trailFireOrd1 > 1u)
          te.placement.parameters[58] = trailFireOrd1 - 1u;
        cs::NativeExtendedEffect tex;
        tex.kind = cs::NativeExtendedEffectKind::terrainEdit;
        tex.resolved = true;
        tex.source = pr.attacker < c.world.creatures.size() ? pr.attacker : UINT32_MAX;
        tex.target = UINT32_MAX;
        tex.owner = 0u;
        tex.origin = {0, 0, 0};
        tex.aim = {0, 0, 0};
        tex.pulseInterval = 1u;
        tex.hopsRemaining = 19u;
        // Post-effect-sweep fallback: not ticked on creation tick, so 6u frees on t+6.
        tex.remainingTicks = 6u;
        te.extended = std::move(tex);
      }
    }
  }
}

} // namespace mnm::encounter::combat_detail
