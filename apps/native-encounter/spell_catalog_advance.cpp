#include "spell_catalog_internal.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::spell_detail {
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

void unlinkGooeyActionObject(cs::Continuation &c, const Profile &profile, m::Cell pos) {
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
      if (!anotherKind26 && idx < c.native.cells.size()) {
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
}

namespace {

unsigned allocateChildEffectSlot(cs::NativeWizardState &s, unsigned afterIdx) {
  for (unsigned j = afterIdx + 1u; j < s.effects.size(); ++j) {
    if (!s.effects[j].active)
      return j;
  }
  const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
  if (s.effects.size() < cap) {
    const unsigned idx = unsigned(s.effects.size());
    s.effects.emplace_back();
    return idx;
  }
  for (unsigned j = 0u; j < afterIdx && j < s.effects.size(); ++j) {
    if (!s.effects[j].active)
      return j;
  }
  return UINT32_MAX;
}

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
        c.native.cells[idx].kind = vineTile;
        c.native.cells[idx].links =
            static_cast<std::uint16_t>((c.native.cells[idx].links & 0xfffcu) | 0x0200u);
        ++c.native.cellEpoch;
        cs::NativeCreatureGeometry geom(c, profile.native);
        geom.syncEditedCell(idx);
      }
    }

    // Exact Chaos.exe 0x0049275d..0x004927f3 (G06): when heightStep == 1 or
    // (heightStep >= 2 and cell below has an occupant), trigger the 0x31 vine
    // entangle sub-effect on the occupant in the cell below.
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
      if (z > 0) {
        const std::size_t bIdx =
            (std::size_t(z - 1) * std::size_t(dims.y) + std::size_t(aim.y)) *
                std::size_t(dims.x) +
            std::size_t(aim.x);
        if (bIdx < c.native.cells.size()) {
          const unsigned occ = c.native.cells[bIdx].occupant;
          if (occ < c.world.creatures.size() && living(c.world.creatures[occ]) &&
              !isAllied(c, int(owner), c.world.creatures[occ].ai.owner) &&
              !isTargetMagicImmune(c, occ, &profile)) {
            c.world.creatures[occ].block723 = 1u;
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
      const unsigned childSlot = allocateChildEffectSlot(s, slotIdx);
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
    };
    if (wingDir == -1) {
      const int dx = wrapToroidal
                         ? game::pe32TorusSignedDelta(aim.x, origin.x, dims.x)
                         : (aim.x - origin.x);
      const int dy = wrapToroidal
                         ? game::pe32TorusSignedDelta(aim.y, origin.y, dims.y)
                         : (aim.y - origin.y);
      const unsigned facing = game::pe32Direction8FromDelta(dx, dy);
      const auto [leftDir, rightDir] = game::pe32TangleVinePerpendicularDirs(facing);
      spawnWing(leftDir, chainRem);
      spawnWing(rightDir, chainRem);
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

} // namespace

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

void advanceSecondaryStatusesAndAlignment(cs::Continuation &c,
                                          const Profile &profile,
                                          m::OwnedCreatureCommands &commands,
                                          const cs::NativeConsequences &fx) {
  // 1. Secondary status timer expirations, Lucifer's Farewell DOT pacing, & alignment drift.
  const unsigned lfDur =
      (c.native.wizards && c.native.wizards->spells.size() > 79u &&
       c.native.wizards->spells[79].duration > 0)
          ? unsigned(c.native.wizards->spells[79].duration)
          : pe32SpellDescriptor(79u).defaultDuration;
  for (auto &a : c.world.creatures) {
    if (!living(a))
      continue;
    const unsigned slot = a.ai.slot;
    auto &maint = c.maintenance.at(slot);
    auto &exec = c.execution.at(slot);
    const unsigned baseCombat =
        m::isWizardKind(a.ai.kind) ? profile.wizardBaseCombatRating(slot) : 0u;
    if (maint.status821 == 0 && exec.valueScale8ed != baseCombat) {
      exec.valueScale8ed = baseCombat;
      exec.dirtyValue = 1;
    }
    if (maint.status8c5 == 0 && !a.ai.ranged && a.rangedDistance != 0) {
      a.rangedDistance = 0;
      exec.dirtyValue = 1;
    }
    if (maint.status8cd != 0) {
      if (a.ai.type == 27u) {
        // Exact Chaos.exe 0x00567a78 + 0x0050a43c..0x0050a468 (Hermes lifetime):
        // Hermes uses status8cd (200 -> 0 -> -1 -> PRINTFX_8 9-tick fade-out) as a
        // despawn timer while flying freely — never petrify/freeze Hermes.
        if (maint.status8cd < 0) {
          if (maint.status8cd <= -10) {
            cs::NativeCreatureGeometry geom(c, profile.native);
            geom.reserve(a, a.ai.position, false);
            a.ai.motion = false;
            a.ai.health = 0;
            a.ai.active = false;
            maint.status8cd = 0;
            if (c.native.ownerSources)
              cs::updateNativeWorldPlannerSources(c);
            continue;
          }
          --maint.status8cd;
        }
      } else if (a.block723 == 0 || a.block71c == 0) {
        a.block723 = 1;
        a.block71c = 1;
        exec.dirtyValue = 1;
      }
    }
    const bool inStickyHazardZone = [&]() -> bool {
      if (!c.native.wizards)
        return false;
      for (const auto &ef : c.native.wizards->effects) {
        if (!ef.active || !ef.extended)
          continue;
        if (ef.extended->kind != cs::NativeExtendedEffectKind::persistentZone ||
            !pe32SpellDescriptor(ef.spell).isStickyHazard)
          continue;
        if (isAllied(c, int(ef.extended->owner), a.ai.owner) ||
            isTargetMagicImmune(c, slot, &profile))
          continue;
        for (const auto &tc : ef.extended->trailCells) {
          if (tc.x == a.ai.position.x && tc.y == a.ai.position.y &&
              std::abs(tc.z - a.ai.position.z) <= 1)
            return true;
        }
      }
      return false;
    }();
    if (maint.status819 == 0 && a.block723 != 0 && maint.status114 == 0 &&
        maint.status8cd == 0 && maint.lifespan == 0 && !inStickyHazardZone &&
        exec.block722 == 0u && exec.routeChanged == 0u) {
      a.block723 = 0;
      exec.dirtyValue = 1;
      if (a.ai.behavior == 6u) {
        commands.transition(a, 1u);
      } else if (!m::isWizardKind(a.ai.kind)) {
        fx.maintenance.health(a, -15, -1, true);
      }
    }
    if (!living(a))
      continue;
    if (maint.status78c > 0u && maint.damageEffect.has_value()) {
      if (c.native.tick > maint.status790) {
        fx.maintenance.health(a, -1, int(a.ai.owner), true);
        if (!living(a))
          continue;
        maint.status790 = c.native.tick + lfDur;
      } else if (maint.status790 > c.native.tick + lfDur) {
        maint.status790 = c.native.tick + lfDur;
      }
    }
    const bool nativeFlyer =
        a.ai.type < profile.native.types.size() && profile.native.types[a.ai.type].canFly;
    if (!nativeFlyer && maint.flight809 == 0 && maint.status819 == 0 && a.flag104 != 0) {
      a.flag104 = 0;
      exec.dirtyValue = 1;
    }
  }
  auto &sInit = *c.native.wizards;
  if (sInit.economy.alignDrift > 0 && sInit.tick % sInit.economy.alignDrift == 0) {
    for (auto &ctrl : sInit.controllers) {
      if (!ctrl.spellbook.enabled)
        continue;
      if (ctrl.spellbook.alignmentBalance > 0)
        --ctrl.spellbook.alignmentBalance;
      else if (ctrl.spellbook.alignmentBalance < 0)
        ++ctrl.spellbook.alignmentBalance;
    }
  }
}

void tickTargetedExtendedEffect(cs::Continuation &c, const Profile &profile,
                                m::OwnedCreatureCommands &commands,
                                const cs::NativeConsequences &fx,
                                cs::NativeWizardState &s,
                                const Pe32SpellDescriptor &desc,
                                cs::NativeWizardEffect &e) {
  if (s.economy.originalRules && desc.kind == Pe32SpellHandlerKind::levitate)
    return; // Ticked pre-creature in advancePreCreatureWizardEffects (0x0050a3af).
  auto &ex = *e.extended;
  if (!ex.resolved) {
    if (ex.pulseCounter > 0u) {
      --ex.pulseCounter;
    } else {
      applyTargetedStatus(c, profile, commands, fx, s, e.spell, ex);
    }
  }
  if (ex.remainingTicks <= 1) {
    if (desc.kind == Pe32SpellHandlerKind::unsummon && ex.resolved &&
        ex.appliedCount > 0u && ex.target < c.world.creatures.size()) {
      auto &victim = c.world.creatures.at(ex.target);
      auto &maint = c.maintenance.at(ex.target);
      if (maint.status8cd == -1)
        maint.status8cd = 0;
      if (living(victim))
        fx.maintenance.health(victim, -int(victim.ai.health), int(ex.owner), true);
    }
    e.active = false;
    e.extended.reset();
  } else {
    --ex.remainingTicks;
  }
}

void tickAreaProjectileEffect(cs::Continuation &c, const Profile &profile,
                              const cs::NativeConsequences &fx,
                              cs::NativeWizardState &s,
                              const Pe32SpellDescriptor &desc, unsigned slotIdx,
                              cs::NativeWizardEffect &e,
                              SparseType3ProjectilePool &pool) {
  auto &ex = *e.extended;
  const auto result = pool.step(slotIdx, e.movement, c, profile);
  e.placement = pool.records()[slotIdx];
  const m::Cell curCell{int(e.placement.position[0]),
                        int(e.placement.position[1]),
                        int(e.placement.position[2])};
  if (ex.trailCells.size() < 64 &&
      (ex.trailCells.empty() || !(ex.trailCells.back() == curCell)))
    ex.trailCells.push_back(curCell);

  // Exact Chaos.exe 0x00499082..0x00499320 (ET 57 / 0x39 Thrown Thor's Hammer):
  if (ex.hopsRemaining == 0x39u || e.placement.type == 0x39u) {
    const unsigned hitId = e.placement.parameters[7];
    const bool hitValid =
        (result == 0) && hitId < c.world.creatures.size() &&
        living(c.world.creatures.at(hitId));
    // Map Type-3 step result (0=creature, 3=in-flight, 1/2/other=terrain/bound) to 0x0049908a.
    const std::int32_t flightStep =
        (result == 0) ? 0 : (result == 3 ? 4 : 1);
    const auto out = game::pe32EvaluateThrownArtifactTick(
        flightStep, hitValid, /*dropCellFound=*/true);
    if (out.updateOrPlayLoopSound && ex.remainingTicks > 1u) {
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::artifactAudio,
              out.loopSoundId, ex.source, 0u, curCell});
      --ex.remainingTicks;
      return;
    }
    if (out.applyCreatureImpact && hitValid &&
        !isTargetMagicImmune(c, hitId, &profile)) {
      auto &hitActorRef = c.world.creatures.at(hitId);
      if (ex.damage > 0) {
        fx.damage(hitActorRef, ex.damage, int(ex.owner), ex.source);
        increment(s.impacts);
      }
      notifySpellAttackRetaliation(c, hitActorRef, ex.source);
    }
    if (out.destroyEffect || ex.remainingTicks <= 1u) {
      e.active = false;
      e.extended.reset();
    } else {
      --ex.remainingTicks;
    }
    return;
  }

  const bool hitActor = (result == 0);
  const bool hitTerrain = (result != 0 && result != 3);
  const bool expired = (ex.remainingTicks <= 1);
  if (hitActor || hitTerrain || expired) {
    m::Cell impactFine{int(e.placement.units[0]), int(e.placement.units[1]),
                       int(e.placement.units[2])};
    m::Cell impactCell = curCell;
    if (hitActor) {
      const unsigned hitId = e.placement.parameters[7];
      if (hitId < c.world.creatures.size() &&
          living(c.world.creatures.at(hitId)) &&
          !isTargetMagicImmune(c, hitId, &profile)) {
        auto &hitActorRef = c.world.creatures.at(hitId);
        impactFine = {hitActorRef.finePosition.x + hitActorRef.aimXY,
                      hitActorRef.finePosition.y + hitActorRef.aimXY,
                      hitActorRef.finePosition.z + hitActorRef.aimZ};
        impactCell = hitActorRef.ai.position;
        const bool fireBlocked = (desc.isFireDamage && hitActorRef.protection8c9 > 0);
        if (!fireBlocked && ex.damage > 0) {
          fx.damage(hitActorRef, ex.damage, int(ex.owner), ex.source);
          increment(s.impacts);
        }
        notifySpellAttackRetaliation(c, hitActorRef, ex.source);
        if (desc.ignitesTarget && !fireBlocked && ex.damage > 0 && living(hitActorRef)) {
          const unsigned burnTime =
              hitActorRef.ai.type < profile.native.types.size()
                  ? profile.native.types[hitActorRef.ai.type].burnTime
                  : 0u;
          if (burnTime > 0u) {
            auto &hm = c.maintenance.at(hitId);
            hm.status744 = std::max(hm.status744, burnTime);
            hm.status748 = 0u;
            hm.status74c = ex.owner;
          }
        }
      }
    }
    if (e.spell == 71u || e.spell == 62u || e.spell == 89u) {
      recordEffectImpact(
          c, {0u, c.native.tick, e.spell, slotIdx, e.generation, impactFine,
              impactCell, e.spell == 62u || e.spell == 89u});
    }
    if (desc.isSplashProjectile) {
      applyAreaDamage(c, fx, s, ex.source, ex.owner, curCell,
                      std::max(3u, ex.radius), std::max(1, ex.damage / 2),
                      false, true, desc.ignitesTarget, false, false, &profile);
    } else if (hitTerrain) {
      increment(s.bounces);
    } else if (expired && !hitActor) {
      increment(s.expirations);
    }
    e.active = false;
    e.extended.reset();
  } else {
    --ex.remainingTicks;
  }
}

void tickBombardmentEffect(cs::Continuation &c, const Profile &profile,
                           const cs::NativeConsequences &fx,
                           cs::NativeWizardState &s,
                           const Pe32SpellDescriptor &desc, unsigned slotIdx,
                           cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  bool triggerStrike = false;
  if (const auto trigFn = bombardmentTriggerTable()[kindIdx(desc.kind)]) {
    triggerStrike = trigFn(c, s, desc, ex);
  } else if (ex.pulseCounter == 0) {
    triggerStrike = true;
    ex.pulseCounter = ex.pulseInterval;
  } else {
    --ex.pulseCounter;
  }
  if (triggerStrike) {
    // Exact Chaos.exe 0x00484150 + 0x004840c0 (0x0048dec7 Storm Lightning,
    // 0x0048e0ed Meteor Shower): sample strike offset inside midpoint-circle span table
    // using world simulation PRNG (0x006e1ac8 = c.native.random).
    const int rInt = int(std::max(1u, ex.radius));
    const auto [dx, dy] =
        game::pe32SampleEffectCircleOffset(rInt, m::nextRandom(c.native.random));
    const m::Cell strike =
        profile.navigationSeal.empty()
            ? m::Cell{wrapCoord(ex.aim.x + dx, dims.x),
                      wrapCoord(ex.aim.y + dy, dims.y), ex.aim.z}
            : m::Cell{std::clamp(ex.aim.x + dx, 1, std::max(1, dims.x - 2)),
                      std::clamp(ex.aim.y + dy, 1, std::max(1, dims.y - 2)),
                      ex.aim.z};
    if (ex.trailCells.size() < 64)
      ex.trailCells.push_back(strike);
    if (s.economy.originalRules &&
        (desc.kind == Pe32SpellHandlerKind::stormLightning ||
         desc.kind == Pe32SpellHandlerKind::meteorShower)) {
      // Exact Chaos.exe 0x0048a270 (Effect::TraceSkyDropImpact, GAP-512B-36):
      // step fineZ downward from mapDepth*16 probing 8x8x4 terrain voxels (0x4e10e0)
      // and 27-neighbor 3D creature hitboxes (0x4e1200) while excluding caster self-slot.
      const game::Pe32IntVec3 targetSub{
          strike.x * 32 + 16, strike.y * 32 + 16, std::max(0, ex.aim.z) * 16};
      auto getSkyCell = [&](std::int32_t tx, std::int32_t ty,
                            std::int32_t tz) -> game::Pe32SkyDropCellInfo {
        game::Pe32SkyDropCellInfo info{};
        const std::size_t idx =
            (std::size_t(tz) * std::size_t(dims.y) + std::size_t(ty)) *
                std::size_t(dims.x) +
            std::size_t(tx);
        if (idx < c.native.cells.size()) {
          const auto &cell = c.native.cells[idx];
          info.tileId = cell.kind;
          if (cell.occupant != 0xffffu && cell.occupant > 0u)
            info.occupant = std::uint16_t(cell.occupant - 1u);
        }
        return info;
      };
      auto isSkyVoxelSolid = [&](std::uint16_t tileId, std::int32_t vx,
                                 std::int32_t vy, std::int32_t vz) -> bool {
        if (tileId == 0u || tileId >= profile.native.terrain.size())
          return false;
        game::Pe32VoxelMask32 mask{};
        for (std::size_t bi = 0u; bi < 32u; ++bi) {
          mask[bi] = std::to_integer<std::uint8_t>(
              profile.native.terrain[tileId].unknown_00[bi]);
        }
        return game::pe32IsTerrainVoxelSolid(mask, vx, vy, vz);
      };
      auto lookupSkyCreature =
          [&](std::int32_t slot) -> std::optional<game::Pe32ProjectileTarget> {
        if (slot < 0 || std::size_t(slot) >= c.world.creatures.size())
          return std::nullopt;
        const auto &cr = c.world.creatures[std::size_t(slot)];
        if (!living(cr))
          return std::nullopt;
        game::Pe32ProjectileTarget t{};
        t.creatureId = slot;
        t.speciesId = int(cr.ai.type);
        t.subPos = {cr.finePosition.x, cr.finePosition.y, cr.finePosition.z};
        t.hitbox = game::Pe32CreatureHitbox::init(int(std::max(1u, cr.height)),
                                                  cr.width > 1u);
        return t;
      };
      const int casterSlot =
          ex.source < c.world.creatures.size() ? int(ex.source) : -1;
      const auto sky = game::pe32TraceSkyDropImpact(
          targetSub, casterSlot, dims.x, dims.y, dims.z, getSkyCell,
          isSkyVoxelSolid, lookupSkyCreature);
      int impactZ = ex.aim.z;
      if (sky.valid) {
        impactZ = std::clamp(sky.impactFineZ >> 4, 0, std::max(0, dims.z - 1));
      } else {
        impactZ = -1;
      }
      if (sky.valid && desc.kind == Pe32SpellHandlerKind::stormLightning) {
        // Exact Chaos.exe 0x0048dfdd -> EffectType 0x15 (SPELL_72 Lightning):
        // allocates lowest free effect slot (0..N) with fixed 6-tick descent before
        // striking column (strike.x, strike.y, impactZ), rolling 0x48eb5a fire-ignition,
        // and morphing to SPELL_58 Fire on burnable terrain.
        const unsigned src = ex.source;
        const unsigned own = ex.owner;
        const int dmg = std::max(1, ex.damage);
        unsigned childSlot = UINT32_MAX;
        for (unsigned j = 0u; j < s.effects.size(); ++j) {
          if (!s.effects[j].active) {
            childSlot = j;
            break;
          }
        }
        const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
        if (childSlot == UINT32_MAX && s.effects.size() < cap) {
          childSlot = unsigned(s.effects.size());
          s.effects.emplace_back();
        }
        if (childSlot != UINT32_MAX) {
          auto &ce = s.effects[childSlot];
          const unsigned gen = ce.generation;
          ce = {};
          ce.generation = gen;
          increment(ce.generation);
          ce.active = true;
          ce.spell = 72u;
          cs::NativeExtendedEffect cex;
          cex.kind = cs::NativeExtendedEffectKind::lightning;
          cex.source = src;
          cex.target = sky.hitCreatureSlot >= 0 ? unsigned(sky.hitCreatureSlot) : UINT32_MAX;
          cex.owner = own;
          cex.origin = {strike.x, strike.y, std::max(0, dims.z - 1)};
          cex.aim = {strike.x, strike.y, impactZ};
          cex.radius = 1u;
          cex.damage = dmg;
          cex.hopsRemaining = 1u;
          cex.pulseCounter = 0u;
          cex.pulseInterval = 6u;
          cex.remainingTicks = 8u;
          ce.extended = std::move(cex);
        }
      } else if (sky.valid) {
        applyAreaDamage(c, fx, s, ex.source, ex.owner, {strike.x, strike.y, impactZ}, 0u,
                        std::max(1, ex.damage), false, true, desc.isFireDamage,
                        false, false, &profile);
      }
    } else {
      applyAreaDamage(c, fx, s, ex.source, ex.owner, strike, 2u,
                      std::max(1, ex.damage), false, true, desc.isFireDamage,
                      false, false, &profile);
    }
    ++s.effects[slotIdx].extended->appliedCount;
  }
  auto &curE = s.effects[slotIdx];
  if (!curE.active || !curE.extended)
    return;
  if (curE.extended->remainingTicks <= 1) {
    increment(s.expirations);
    curE.active = false;
    curE.extended.reset();
  } else {
    --curE.extended->remainingTicks;
  }
}

void tickPersistentZoneEffect(cs::Continuation &c, const Profile &profile,
                              m::OwnedCreatureCommands &commands,
                              const cs::NativeConsequences &fx,
                              cs::NativeWizardState &s,
                              const Pe32SpellDescriptor &desc, unsigned slotIdx,
                              cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  ZoneTickContext zctx{c, profile, commands, fx, s, desc, ex};
  if (desc.kind == Pe32SpellHandlerKind::tangleVine && s.economy.originalRules) {
    if (ex.pulseCounter == 0u) {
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
    return;
  }
  if (desc.kind == Pe32SpellHandlerKind::gooeyBlob) {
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
      if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
        pulseFn(zctx);
      for (const auto &tc : ex.trailCells)
        linkGooeyActionObject(c, profile, tc);
      ++ex.appliedCount;
      ex.pulseCounter = ex.pulseInterval;
    } else {
      immobilizeStickyHazardTargets(zctx, false);
      --ex.pulseCounter;
    }
  } else if (desc.kind == Pe32SpellHandlerKind::fireTile) {
    constexpr unsigned kFireBlastWaveSentinel = 64u;
    auto tickSingleFireTile = [&](cs::NativeWizardEffect &fe, bool decrementLifetime) {
      if (!fe.active || !fe.extended)
        return;
      auto &fex = *fe.extended;
      ZoneTickContext fzctx{c, profile, commands, fx, s, desc, fex};
      // Single ground Fire tile (e.g. Lightning-morphed SPELL_58):
      // Exact Chaos.exe 0x00499d75..0x00499e23 (shared gravity-armed waterline check for ET 14).
      if (!c.native.cells.empty() && c.world.dimensions.x > 0 && c.world.dimensions.y > 0 &&
          c.world.dimensions.z > 1 && fex.aim.x >= 0 && fex.aim.x < c.world.dimensions.x &&
          fex.aim.y >= 0 && fex.aim.y < c.world.dimensions.y && fex.aim.z > 0 &&
          fex.aim.z < c.world.dimensions.z) {
        const auto dims = c.world.dimensions;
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
              c.native.cells[(std::size_t(fex.aim.z - 1) * std::size_t(dims.y) +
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
      if (s.economy.originalRules && c.world.dimensions.x > 0 &&
          c.world.dimensions.y > 0 && c.world.dimensions.z > 1) {
        if (fex.hopsRemaining == 0u) {
          const int fireSpreadStr = spellMetaFor(s, 58u).strength;
          const unsigned spreadPeriod =
              unsigned(fireSpreadStr > 0 ? fireSpreadStr : 25);
          fex.hopsRemaining = spreadPeriod;
          const auto dims = c.world.dimensions;
          auto nextFirePrng = [&]() -> std::uint32_t {
            return m::nextRandom(c.native.random);
          };
          auto probeFireCell = [&](std::int32_t x, std::int32_t y,
                                   std::int32_t z) -> game::Pe32FireSpreadCellInfo {
            game::Pe32FireSpreadCellInfo info;
            if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
              return info;
            const std::size_t idx =
                (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                    std::size_t(dims.x) +
                std::size_t(x);
            if (idx >= c.native.cells.size())
              return info;
            const auto &cell = c.native.cells[idx];
            info.tileId = cell.kind;
            info.flags = cell.flags;
            info.flammability = terrainFlammabilityA0(profile, cell.kind);
            return info;
          };
          const auto spread = game::pe32EvaluateFireSpreadLazy(
              {fex.aim.x, fex.aim.y, fex.aim.z}, {dims.x, dims.y, dims.z},
              nextFirePrng, probeFireCell);
          if (spread.spread && fex.trailCells.size() < 24u) {
            const m::Cell nextCell{spread.targetCell.x, spread.targetCell.y,
                                   spread.targetCell.z};
            const bool insideBorder =
                profile.navigationSeal.empty() ||
                (nextCell.x >= 1 && nextCell.x < dims.x - 1 &&
                 nextCell.y >= 1 && nextCell.y < dims.y - 1);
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
    };
    auto igniteActorFromFire = [&](m::AutonomousCreature &victim, unsigned ownerId) {
      if (!living(victim) || isTargetMagicImmune(c, victim.ai.slot) ||
          victim.protection8c9 > 0u)
        return;
      const unsigned burnTime =
          victim.ai.type < profile.native.types.size()
              ? profile.native.types[victim.ai.type].burnTime
              : 0u;
      if (burnTime == 0u)
        return;
      auto &maint = c.maintenance.at(victim.ai.slot);
      // Exact Chaos.exe Effect 14 (TickFire) ignition: only ignite creatures that
      // are not already burning (status744 == 0); standing on a fire tile does not
      // reset an active burn countdown back to full burnTime.
      if (maint.status744 == 0u) {
        maint.status748 = unsigned(std::max<std::int32_t>(
            1, profile.pe32StatusTick.spell58FireData1));
        maint.status744 = burnTime;
        maint.status74c = ownerId;
      }
    };

    if (ex.hopsRemaining == kFireBlastWaveSentinel) {
      // Exact Chaos.exe 0x0048dc0f -> 0x0049f5c0 -> 0x004a02e0 -> 0x00498779..0x00498892
      // + 0x00497e89..0x00497f30:
      // Multi-tile SPELL_58 Fire BlastWave cluster housed in a single effect slot
      // (ex.trailCells[k] = active ground Fire tile, e.placement.parameters[k] = birthTick).
      const auto dims = c.world.dimensions;
      const bool wrapToroidal = profile.navigationSeal.empty();
      const int spreadStr = spellMetaFor(s, 58u).strength;
      const unsigned spreadPeriod = unsigned(spreadStr > 0 ? spreadStr : 25);
      const unsigned data1 = unsigned(std::max<std::int32_t>(
          1, profile.pe32StatusTick.spell58FireData1));
      std::vector<std::pair<m::Cell, unsigned>> pendingNewTiles;

      auto clearOneFireCellFlags = [&](const m::Cell &fc, std::size_t selfIdx) {
        if (c.native.cells.empty() || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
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
        if (fc.x >= 0 && fc.x < dims.x && fc.y >= 0 && fc.y < dims.y &&
            fc.z >= 0 && fc.z < dims.z) {
          const std::size_t idx =
              (std::size_t(fc.z) * std::size_t(dims.y) + std::size_t(fc.y)) *
                  std::size_t(dims.x) +
              std::size_t(fc.x);
          if (idx < c.native.cells.size()) {
            const std::uint16_t baseKind = c.native.cells[idx].kind;
            const bool baseIsGround16 =
                baseKind != 0u && baseKind < profile.native.terrain.size() &&
                profile.native.terrain[baseKind].classification_94 == 16;
            c.native.cells[idx].flags &= ~0x10u;
            if (baseIsGround16 && fc.z + 1 < dims.z &&
                !tileStillBurningAt(fc.x, fc.y, fc.z + 1)) {
              const std::size_t aboveIdx =
                  (std::size_t(fc.z + 1) * std::size_t(dims.y) + std::size_t(fc.y)) *
                      std::size_t(dims.x) +
                  std::size_t(fc.x);
              if (aboveIdx < c.native.cells.size())
                c.native.cells[aboveIdx].flags &= ~0x10u;
            }
          }
        }
      };

      auto probePlace = [&](std::int32_t x, std::int32_t y,
                            std::int32_t z) -> game::Pe32FirePlacementCellInfo {
        game::Pe32FirePlacementCellInfo info;
        if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
          return info;
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                std::size_t(dims.x) +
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
      };

      // 1. Tick all currently live ground Fire tiles (born before c.native.tick),
      //    interleaving any deferred earlier single-tile Fire effects (e.g. early-cast
      //    Lightning Fire at EffectManager slot 2) at their exact reused-slot rank.
      std::vector<std::pair<unsigned, unsigned>> deferredEarlyFires;
      if (s.economy.originalRules && !ex.trailCells.empty()) {
        for (unsigned j = 0u; j < slotIdx && j < s.effects.size(); ++j) {
          const auto &other = s.effects[j];
          if (!other.active || !other.extended || other.spell != 58u)
            continue;
          if (other.extended->kind != cs::NativeExtendedEffectKind::persistentZone ||
              other.extended->hopsRemaining == kFireBlastWaveSentinel)
            continue;
          const unsigned lowerSlots = other.placement.parameters[0] >> 16u;
          if (lowerSlots > 0u)
            deferredEarlyFires.emplace_back(j, lowerSlots);
        }
      }
      std::vector<bool> deferredTicked(deferredEarlyFires.size(), false);
      std::vector<bool> keepTile(ex.trailCells.size(), true);
      std::size_t liveTileIdx = 0u;
      for (std::size_t k = 0u; k < ex.trailCells.size(); ++k) {
        const m::Cell fc = ex.trailCells[k];
        const unsigned packedMeta =
            (k < e.placement.parameters.size()) ? e.placement.parameters[k] : 0u;
        const unsigned birthTick = packedMeta & 0xffffu;
        if (c.native.tick <= birthTick)
          continue;
        for (std::size_t di = 0u; di < deferredEarlyFires.size(); ++di) {
          if (!deferredTicked[di] && liveTileIdx >= deferredEarlyFires[di].second) {
            deferredTicked[di] = true;
            tickSingleFireTile(s.effects[deferredEarlyFires[di].first], true);
          }
        }
        ++liveTileIdx;
        const unsigned age = c.native.tick - birthTick;
        // Exact 0x00497e89: draw 1 simulation PRNG (1 + (rand() & 0x7fffffff) % 99).
        (void)(1u + ((m::nextRandom(c.native.random) & 0x7fffffffu) % 99u));
        std::uint16_t cellKind = 0u;
        if (fc.x >= 0 && fc.x < dims.x && fc.y >= 0 && fc.y < dims.y &&
            fc.z >= 0 && fc.z < dims.z) {
          const std::size_t idx =
              (std::size_t(fc.z) * std::size_t(dims.y) + std::size_t(fc.y)) *
                  std::size_t(dims.x) +
              std::size_t(fc.x);
          if (idx < c.native.cells.size())
            cellKind = c.native.cells[idx].kind;
        }
        const unsigned burnC4 = std::max(1u, terrainBurnTimeC4(profile, cellKind));
        // Exact 0x00497ec0..0x00497ed1 -> 0x00498034:
        // When pre-decrement 0x1d2 == 0 (age == burnC4 + 1), set animation stop-loop
        // flag (0x180 = 1) and jump to 0x00499d75 (skipping spread/damage/anim step
        // on THIS tick!). On subsequent ticks, 0x1d2 is negative (!= 0), so spread
        // and animation still tick until the 12-frame loop completes ((age - 1) % 12 == 11).
        if (age == burnC4 + 1u)
          continue;
        const unsigned effectiveAge = (age > burnC4 + 1u) ? (age - 1u) : age;
        // Exact 0x00497ef1..0x00497f12 -> 0x0048a540: Fire spread every (spreadPeriod + 1) ticks.
        if (effectiveAge % (spreadPeriod + 1u) == 0u && dims.x > 0 && dims.y > 0 && dims.z > 1) {
          auto nextFirePrng = [&]() -> std::uint32_t {
            return m::nextRandom(c.native.random);
          };
          auto probeSpreadCell = [&](std::int32_t x, std::int32_t y,
                                     std::int32_t z) -> game::Pe32FireSpreadCellInfo {
            game::Pe32FireSpreadCellInfo info;
            if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
              return info;
            const std::size_t idx =
                (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                    std::size_t(dims.x) +
                std::size_t(x);
            if (idx >= c.native.cells.size())
              return info;
            const auto &cell = c.native.cells[idx];
            info.tileId = cell.kind;
            info.flags = cell.flags;
            info.flammability = terrainFlammabilityA0(profile, cell.kind);
            return info;
          };
          const auto spread = game::pe32EvaluateFireSpreadLazy(
              {fc.x, fc.y, fc.z}, {dims.x, dims.y, dims.z},
              nextFirePrng, probeSpreadCell);
          if (spread.spread) {
            const m::Cell nextCell{spread.targetCell.x, spread.targetCell.y,
                                   spread.targetCell.z};
            const bool insideBorder =
                profile.navigationSeal.empty() ||
                (nextCell.x >= 1 && nextCell.x < dims.x - 1 &&
                 nextCell.y >= 1 && nextCell.y < dims.y - 1);
            if (insideBorder) {
              // Exact Chaos.exe 0x0048a665 -> 0x00495135: validate & mark 0x10 IMMEDIATELY
              // so later tiles in the SAME tick see the newly ignited neighbor and do not
              // re-roll flammability (0x0048a5d9) against it!
              const auto res = game::pe32ValidateAndDropFirePlacement(
                  {nextCell.x, nextCell.y, nextCell.z}, {dims.x, dims.y, dims.z},
                  static_cast<std::int32_t>(profile.waterLevel), probePlace);
              if (res.valid) {
                const m::Cell landed{res.landedCell.x, res.landedCell.y, res.landedCell.z};
                markFireCellHazardFlags(c, profile, landed);
                pendingNewTiles.emplace_back(landed, 0u);
              }
            }
          }
        }
        // Exact 0x00497f17..0x00497f2c -> 0x0048db4c: periodic burn damage on cell(x, y, z+1).
        if (effectiveAge % (data1 + 1u) == 0u && fc.z + 1 < dims.z) {
          const std::size_t aboveIdx =
              (std::size_t(fc.z + 1) * std::size_t(dims.y) + std::size_t(fc.y)) *
                  std::size_t(dims.x) +
              std::size_t(fc.x);
          if (aboveIdx < c.native.cells.size() &&
              c.native.cells[aboveIdx].occupant != 0xffffu) {
            const unsigned occSlot = unsigned(c.native.cells[aboveIdx].occupant - 1u);
            if (occSlot < c.world.creatures.size()) {
              auto &victim = c.world.creatures[occSlot];
              if (living(victim) && !isTargetMagicImmune(c, victim.ai.slot)) {
                const int fireDmg = game::pe32ResolveFireTileDamage(
                    targetFireDamage(profile, victim), victim.protection8c9 > 0, 10);
                if (fireDmg > 0) {
                  fx.damage(victim, fireDmg, int(ex.owner), ex.source);
                  increment(s.impacts);
                }
                igniteActorFromFire(victim, ex.owner);
              }
            }
          }
        }
        // Exact 0x00497f31..0x0049802a: after stop-loop (age > burnC4 + 1), destroy
        // when the 12-frame Fire animation loop completes its final frame.
        if (age > burnC4 + 1u && (effectiveAge % 12u) == 11u) {
          clearOneFireCellFlags(fc, k);
          keepTile[k] = false;
          continue;
        }
      }
      for (std::size_t di = 0u; di < deferredEarlyFires.size(); ++di) {
        if (!deferredTicked[di]) {
          deferredTicked[di] = true;
          tickSingleFireTile(s.effects[deferredEarlyFires[di].first], true);
        }
      }

      // 2. Advance the delayed BlastWave ring schedule (elapsed = 10..16) in exact
      //    Chaos.exe 0x00605908 (MSVC6 qsort) slot order so in-place ET 44 -> ET 45 -> ET 14
      //    tiles retain their exact EffectManager iteration order.
      const unsigned elapsed = ex.appliedCount + 1u;
      if (elapsed >= 10u && elapsed <= 16u) {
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
              {0, 0, 0}, {std::abs(off.x), std::abs(off.y), std::abs(off.z) / 2},
              dims.x, dims.y);
          // Exact 0x004a0455 + 0x0049cdb0: the first 3 BlastWave slots (< ET=6's slot)
          // do not tick on the spawn tick, delaying their ET 44 -> ET 45 -> ET 14 by +1.
          const unsigned slotDelay = (blastSlot <= 3u) ? 1u : 0u;
          const unsigned hitElapsed = unsigned((delayDist / 2) + 1) + 9u + slotDelay;
          if (hitElapsed != elapsed)
            continue;
          const int cx = wrapToroidal
                             ? wrapCoord(ex.aim.x + off.x, dims.x)
                             : (ex.aim.x + off.x);
          const int cy = wrapToroidal
                             ? wrapCoord(ex.aim.y + off.y, dims.y)
                             : (ex.aim.y + off.y);
          if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
            continue;
          // Exact 0x00498779..0x0049885e: ignite any creature standing at (cx, cy, cz).
          for (auto &a : c.world.creatures) {
            if (living(a) && a.ai.position.x == cx && a.ai.position.y == cy &&
                a.ai.position.z == cz) {
              igniteActorFromFire(a, ex.owner);
            }
          }
          pendingNewTiles.emplace_back(m::Cell{cx, cy, cz}, blastSlot);
        }
      }
      ++ex.appliedCount;

      // 3. Compact expired tiles before committing newly ignited tiles.
      {
        std::size_t writeIdx = 0u;
        for (std::size_t k = 0u; k < ex.trailCells.size(); ++k) {
          if (!keepTile[k])
            continue;
          if (writeIdx != k) {
            ex.trailCells[writeIdx] = ex.trailCells[k];
            if (writeIdx < e.placement.parameters.size() &&
                k < e.placement.parameters.size()) {
              e.placement.parameters[writeIdx] = e.placement.parameters[k];
            }
          }
          ++writeIdx;
        }
        ex.trailCells.resize(writeIdx);
      }

      // 4. Commit newly ignited tiles via exact 0x0048a770 (pe32ValidateAndDropFirePlacement)
      //    + 0x00495236..0x004952b0 (ignite creature occupying z+1).
      bool addedAnyTile = false;
      for (const auto &[cand, slotOrd] : pendingNewTiles) {
        if (ex.trailCells.size() >= e.placement.parameters.size())
          break;
        m::Cell landed = cand;
        if (slotOrd != 0u) {
          const auto res = game::pe32ValidateAndDropFirePlacement(
              {cand.x, cand.y, cand.z}, {dims.x, dims.y, dims.z},
              static_cast<std::int32_t>(profile.waterLevel), probePlace);
          if (!res.valid)
            continue;
          landed = {res.landedCell.x, res.landedCell.y, res.landedCell.z};
          markFireCellHazardFlags(c, profile, landed);
        }
        const std::size_t newIdx = ex.trailCells.size();
        ex.trailCells.push_back(landed);
        e.placement.parameters[newIdx] =
            (c.native.tick & 0xffffu) | ((slotOrd & 0xffffu) << 16u);
        addedAnyTile = true;
        if (landed.z + 1 < dims.z) {
          const std::size_t aboveIdx =
              (std::size_t(landed.z + 1) * std::size_t(dims.y) + std::size_t(landed.y)) *
                  std::size_t(dims.x) +
              std::size_t(landed.x);
          if (aboveIdx < c.native.cells.size() &&
              c.native.cells[aboveIdx].occupant != 0xffffu) {
            const unsigned occSlot = unsigned(c.native.cells[aboveIdx].occupant - 1u);
            if (occSlot < c.world.creatures.size())
              igniteActorFromFire(c.world.creatures[occSlot], ex.owner);
          }
        }
      }
      if (addedAnyTile && ex.trailCells.size() > 1u) {
        // Keep active tiles sorted by EffectManager slot order (upper 16 bits of parameters[k]).
        std::vector<std::pair<m::Cell, unsigned>> ordered;
        ordered.reserve(ex.trailCells.size());
        for (std::size_t k = 0u; k < ex.trailCells.size(); ++k)
          ordered.emplace_back(ex.trailCells[k], e.placement.parameters[k]);
        std::stable_sort(ordered.begin(), ordered.end(),
                         [](const auto &a, const auto &b) {
                           return (a.second >> 16u) < (b.second >> 16u);
                         });
        for (std::size_t k = 0u; k < ordered.size(); ++k) {
          ex.trailCells[k] = ordered[k].first;
          e.placement.parameters[k] = ordered[k].second;
        }
      }

      if (ex.appliedCount >= 16u && ex.trailCells.empty()) {
        increment(s.expirations);
        e.active = false;
        e.extended.reset();
      }
      return;
    }

    // Single ground Fire tile (e.g. Lightning-morphed SPELL_58):
    // If an active Fire BlastWave cluster in a later slot has live tiles that reused
    // EffectManager slots below this early-cast Fire tile, defer to the cluster loop
    // so tiles update in exact ascending Chaos.exe EffectManager slot order.
    if (s.economy.originalRules && (e.placement.parameters[0] >> 16u) > 0u) {
      bool deferToBlastWave = false;
      for (unsigned j = slotIdx + 1u; j < s.effects.size(); ++j) {
        const auto &other = s.effects[j];
        if (other.active && other.extended && other.spell == 58u &&
            other.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
            other.extended->hopsRemaining == kFireBlastWaveSentinel &&
            !other.extended->trailCells.empty()) {
          deferToBlastWave = true;
          break;
        }
      }
      if (deferToBlastWave)
        return;
    }
    tickSingleFireTile(e, false);
  } else if (desc.kind == Pe32SpellHandlerKind::pestilence) {
    // Exact Chaos.exe 0x0048d85b -> EffectType 0x20 -> 0x0048fdd0 (height=7 for Pestilence 65) -> 0x004908a0:
    // Pestilence totem occupies a solid 7-tile-tall column blocking LOS & movement.
    if (ex.appliedCount == 0u && ex.pulseCounter == 0u)
      setTotemColumnBlocked(c, profile, ex.aim, true, e.spell);
    if (ex.pulseCounter == 0u) {
      if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
        pulseFn(zctx);
      ++ex.appliedCount;
      ex.pulseCounter = ex.pulseInterval;
    } else {
      --ex.pulseCounter;
    }
    if (ex.remainingTicks <= 1u)
      setTotemColumnBlocked(c, profile, ex.aim, false, e.spell);
  } else if (desc.kind == Pe32SpellHandlerKind::superFireball) {
    // Exact Chaos.exe 0x0049f6e0 -> 0x004a02e0 -> 0x00498897..0x00498a97 (EffectType 0x2c -> 0x2d):
    // Each cell at offset (rx, ry, rz) inside [-9, 9]^3 receives its delayed blast wave
    // at elapsed = (pe32CreatureDistance3D(0, {|rx|, |ry|, |rz|/2}) / 2 + 1) + 9 ticks
    // after detonation, evaluated via pe32EvaluateExplosion45Tick (mode 0: exact midpoint
    // height match, retaliation timer, and active Gooey Blob lifetime drain).
    const unsigned elapsed = ex.appliedCount + 1u;
    if (elapsed == 1u) {
      m::Cell impFine{ex.aim.x * 32 + 16, ex.aim.y * 32 + 16, ex.aim.z * 16 + 16};
      m::Cell impCell = ex.aim;
      if (ex.target < c.world.creatures.size() && living(c.world.creatures[ex.target])) {
        const auto &tgt = c.world.creatures[ex.target];
        impFine = {tgt.finePosition.x + int(tgt.aimXY),
                   tgt.finePosition.y + int(tgt.aimXY),
                   tgt.finePosition.z + tgt.aimZ};
        impCell = tgt.ai.position;
      }
      recordEffectImpact(
          c, {0u, c.native.tick, e.spell, slotIdx, e.generation, impFine, impCell, true});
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
          wave = propagateNativeBlastWave(
              c, profile, ex.aim, std::max(1, ex.damage),
              std::max(1, ex.strength), false);
        }
        return *wave;
      };
      auto tileIdAt = [&](int x, int y, int z) -> std::uint16_t {
        if (c.native.cells.empty() || x < 0 || x >= dims.x || y < 0 || y >= dims.y ||
            z < 0 || z >= dims.z)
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
        if (std::abs(rx) > game::kPe32BlastGridCenter ||
            std::abs(ry) > game::kPe32BlastGridCenter ||
            std::abs(rz) > game::kPe32BlastGridCenter)
          continue;
        const int dist = game::pe32CreatureDistance3D(
            {0, 0, 0}, {std::abs(rx), std::abs(ry), std::abs(rz) / 2},
            dims.x, dims.y);
        const unsigned hitElapsed = unsigned((dist / 2) + 1) + 9u;
        if (elapsed != hitElapsed)
          continue;
        const int pwr = ensureWave().atOffset(rx, ry, rz);
        if (pwr <= 0)
          continue;
        const game::Pe32TileCoord3 blastOrigin{a.ai.position.x, a.ai.position.y, hitZ};
        const auto probeCell = [&](game::Pe32TileCoord3 cell) -> game::Pe32Explosion45CellOccupant {
          game::Pe32Explosion45CellOccupant occ;
          if (cell.x == a.ai.position.x && cell.y == a.ai.position.y &&
              cell.z == hitZ) {
            occ.hasCreature = true;
            occ.creatureSlot = a.ai.slot;
            occ.creaturePos = {a.ai.position.x, a.ai.position.y, a.ai.position.z};
            occ.creatureDefHeight = a.height;
          }
          return occ;
        };
        const auto exp45 = game::pe32EvaluateExplosion45Tick(
            game::Pe32Explosion45Mode::blastDamageAndBurn, blastOrigin, mapDims,
            tileIdAt(blastOrigin.x, blastOrigin.y, blastOrigin.z),
            0u, 0u, 0, pwr, casterId, probeCell, wrapToroidal);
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
      for (auto &other : s.effects) {
        if (&other == &e || !other.active || !other.extended || other.spell != 33u)
          continue;
        auto &oex = *other.extended;
        if (oex.kind != cs::NativeExtendedEffectKind::persistentZone || oex.appliedCount == 0u)
          continue;
        const int rx = game::pe32TorusSignedDelta(oex.aim.x, ex.aim.x, dims.x);
        const int ry = game::pe32TorusSignedDelta(oex.aim.y, ex.aim.y, dims.y);
        const int rz = oex.aim.z - ex.aim.z;
        if (std::abs(rx) > game::kPe32BlastGridCenter ||
            std::abs(ry) > game::kPe32BlastGridCenter ||
            std::abs(rz) > game::kPe32BlastGridCenter)
          continue;
        const int dist = game::pe32CreatureDistance3D(
            {0, 0, 0}, {std::abs(rx), std::abs(ry), std::abs(rz) / 2},
            dims.x, dims.y);
        const unsigned hitElapsed = unsigned((dist / 2) + 1) + 9u;
        if (elapsed != hitElapsed)
          continue;
        const int pwr = ensureWave().atOffset(rx, ry, rz);
        if (pwr <= 0)
          continue;
        const game::Pe32TileCoord3 blobOrigin{oex.aim.x, oex.aim.y, oex.aim.z};
        const auto exp45 = game::pe32EvaluateExplosion45Tick(
            game::Pe32Explosion45Mode::blastDamageAndBurn, blobOrigin, mapDims,
            tileIdAt(blobOrigin.x, blobOrigin.y, blobOrigin.z),
            0x20u, 0x1au, static_cast<std::int32_t>(oex.remainingTicks),
            pwr, casterId, nullptr, wrapToroidal);
        if (exp45.blobDrain.hitBlob) {
          if (exp45.blobDrain.newRemainingLifetime <= 0) {
            for (const auto &tc : oex.trailCells)
              unlinkGooeyActionObject(c, profile, tc);
            increment(s.expirations);
            other.active = false;
            other.extended.reset();
          } else {
            oex.remainingTicks = static_cast<unsigned>(exp45.blobDrain.newRemainingLifetime);
          }
        }
      }
    }
    ++ex.appliedCount;
  } else if (desc.kind == Pe32SpellHandlerKind::tornado) {
    // Exact Chaos.exe 0x0048e900: Tornado ticks every world frame (0x00492b40 spin-up
    // spawning 4 sub-vortices/tick up to 36 / ceiling, then 0x00492de0 full vortex).
    if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
      pulseFn(zctx);
    ++ex.appliedCount;
  } else if (ex.pulseCounter == 0) {
    if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
      pulseFn(zctx);
    ++ex.appliedCount;
    ex.pulseCounter = ex.pulseInterval;
  } else {
    if (desc.isStickyHazard)
      immobilizeStickyHazardTargets(zctx, false);
    --ex.pulseCounter;
  }
  if (ex.remainingTicks <= 1) {
    if (desc.kind == Pe32SpellHandlerKind::gooeyBlob) {
      for (const auto &tc : ex.trailCells)
        unlinkGooeyActionObject(c, profile, tc);
    } else if (e.spell == 58u) {
      clearFireHazardFlags(c, profile, e);
    }
    increment(s.expirations);
    e.active = false;
    e.extended.reset();
  } else {
    --ex.remainingTicks;
  }
}

void stepFallingTerrainCollapse(cs::Continuation &c, const Profile &profile,
                                const cs::NativeConsequences &fx,
                                cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  // Exact Chaos.exe EffectType 0x17 (0x00496827 -> 0x00488bd0 -> 0x00499d75..0x0049a240):
  // falling collapsed terrain tile accelerates 1 fineZ/tick^2, checks quarter-Z
  // voxel solidity (0x00488f96 / 0x004e10e0) + wall flag 0x4000, skips casterId
  // self-hit (0x00488cd1), runs shared waterline/landing dispatch via
  // pe32EvaluateFallingEffectWaterlineAndLanding, and crushes creatures underneath with
  // (collapseWeight / 2) * ((fallSpeed >> 5) + 1).
  if (ex.appliedCount == 0u) {
    ex.appliedCount = 1u;
    ex.pulseCounter = 0u;
  }
  const std::uint32_t prevFineZ = static_cast<std::uint32_t>(std::max(0, ex.strength));
  const unsigned steps = ex.pulseCounter++;
  const auto dims = c.world.dimensions;
  int cachedQuarterZ = -1;
  std::uint32_t gravityStepResult = 3u; // 0=surface, 1=impact, 2=OOB cleanup, 3=still falling
  for (unsigned st = 0u; st < steps && gravityStepResult == 3u; ++st) {
    --ex.strength;
    if (ex.strength < 0) {
      gravityStepResult = 2u;
      break;
    }
    const int newCellZ = ex.strength >> 4;
    if (newCellZ != ex.aim.z) {
      ex.aim.z = newCellZ;
      if (ex.aim.x < 0 || ex.aim.x >= dims.x || ex.aim.y < 0 ||
          ex.aim.y >= dims.y || newCellZ < 0 || newCellZ >= dims.z) {
        gravityStepResult = 2u;
        break;
      }
    }
    const int qz = (ex.strength >> 2) & 3;
    if (qz != cachedQuarterZ) {
      cachedQuarterZ = qz;
      if (ex.aim.x >= 0 && ex.aim.x < dims.x && ex.aim.y >= 0 &&
          ex.aim.y < dims.y && ex.aim.z >= 0 && ex.aim.z < dims.z) {
        const std::size_t cellIdx =
            (std::size_t(ex.aim.z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
                std::size_t(dims.x) +
            std::size_t(ex.aim.x);
        if (cellIdx < c.native.cells.size()) {
          const auto &cell = c.native.cells[cellIdx];
          if (cell.kind != 0u) {
            bool solid = true;
            if (cell.kind < profile.native.terrain.size()) {
              const auto *mask = reinterpret_cast<const game::Pe32VoxelMask32 *>(
                  profile.native.terrain[cell.kind].unknown_00.data());
              solid = game::pe32IsTerrainVoxelSolid(*mask, 4, 4, qz);
            }
            if (solid || (cell.flags & 0x4000u) != 0u) {
              gravityStepResult = 0u;
              break;
            }
          }
        }
      }
    }
    for (auto &a : c.world.creatures) {
      if (!living(a))
        continue;
      // Exact 0x00488cd1 (G02): skip caster self-hit when casterId is set.
      if (ex.source != UINT32_MAX && ex.source < c.world.creatures.size() &&
          a.ai.slot == ex.source && ex.hopsRemaining == 1u)
        continue;
      const int w = int(std::max(1u, a.width));
      const int h = int(std::max(1u, a.height));
      if (ex.aim.x >= a.ai.position.x && ex.aim.x < a.ai.position.x + w &&
          ex.aim.y >= a.ai.position.y && ex.aim.y < a.ai.position.y + w &&
          ex.aim.z >= a.ai.position.z && ex.aim.z < a.ai.position.z + h) {
        const int dmg = (ex.damage / 2) * int((ex.pulseCounter >> 5) + 1u);
        if (dmg > 0)
          fx.damage(a, dmg, -1, UINT32_MAX);
        gravityStepResult = 1u;
        break;
      }
    }
  }
  const auto fallOut = game::pe32EvaluateFallingEffectWaterlineAndLanding(
      true, e.active, 0x17u, ex.aim.z, prevFineZ, 0, gravityStepResult);
  const bool terminated =
      fallOut.landingDispatch != game::Pe32FallingLandingDispatch::none;
  if (terminated || ex.remainingTicks <= 1u) {
    e.active = false;
    e.extended.reset();
  } else {
    --ex.remainingTicks;
  }
}

void stepFallingWorldObject(cs::Continuation &c, const Profile &profile,
                            cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  // Exact Chaos.exe EffectType 0x3d (0x00543f30 -> 0x004967ad -> 0x00488bd0 -> 0x00499d75..0x0049a195):
  // falling WorldObject accelerates 1 fineZ/tick^2, evaluates shared waterline/landing dispatch
  // via pe32EvaluateFallingEffectWaterlineAndLanding, snaps via 0x00493530, and restores object.
  if (ex.appliedCount == 0u) {
    ex.appliedCount = 1u;
    ex.pulseCounter = 0u;
  }
  const std::uint32_t prevFineZ = static_cast<std::uint32_t>(std::max(0, ex.strength));
  const unsigned steps = ex.pulseCounter++;
  const auto dims = c.world.dimensions;
  int cachedQuarterZ = -1;
  std::uint32_t gravityStepResult = 3u;
  for (unsigned st = 0u; st < steps && gravityStepResult == 3u; ++st) {
    --ex.strength;
    if (ex.strength <= 0) {
      ex.strength = 0;
      ex.aim.z = 0;
      gravityStepResult = 2u;
      break;
    }
    const int newCellZ = ex.strength >> 4;
    if (newCellZ != ex.aim.z) {
      if (ex.aim.x < 0 || ex.aim.x >= dims.x || ex.aim.y < 0 ||
          ex.aim.y >= dims.y || newCellZ < 0 || newCellZ >= dims.z) {
        gravityStepResult = 2u;
        break;
      }
    }
    const int qz = (ex.strength >> 2) & 3;
    if (qz != cachedQuarterZ || newCellZ != ex.aim.z) {
      cachedQuarterZ = qz;
      if (ex.aim.x >= 0 && ex.aim.x < dims.x && ex.aim.y >= 0 &&
          ex.aim.y < dims.y && newCellZ >= 0 && newCellZ < dims.z) {
        const std::size_t cellIdx =
            (std::size_t(newCellZ) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
                std::size_t(dims.x) +
            std::size_t(ex.aim.x);
        if (cellIdx < c.native.cells.size() && c.native.cells[cellIdx].kind != 0u) {
          const auto &cell = c.native.cells[cellIdx];
          bool solid = true;
          if (cell.kind < profile.native.terrain.size()) {
            const auto *mask = reinterpret_cast<const game::Pe32VoxelMask32 *>(
                profile.native.terrain[cell.kind].unknown_00.data());
            solid = game::pe32IsTerrainVoxelSolid(*mask, 4, 4, qz);
          }
          if (solid || (cell.flags & 0x4000u) != 0u) {
            gravityStepResult = 0u;
            break;
          }
        }
      }
    }
    ex.aim.z = newCellZ;
  }
  const auto fallOut = game::pe32EvaluateFallingEffectWaterlineAndLanding(
      true, e.active, 0x3du, ex.aim.z, prevFineZ,
      static_cast<std::int32_t>(profile.waterLevel), gravityStepResult);
  const bool landed =
      fallOut.landingDispatch != game::Pe32FallingLandingDispatch::none;
  if (e.placement.active)
    e.placement.units[2] = static_cast<std::uint32_t>(std::max(0, ex.strength));
  if (landed || ex.remainingTicks <= 1u) {
    m::Cell dest = ex.aim;
    if (dims.x > 0 && dims.y > 0 && dims.z > 1) {
      // Exact 0x0049353a -> 0x0048a0c0 Effect::DropToGroundSurface pre-snap.
      auto probeDrop = [&](std::int32_t x, std::int32_t y,
                           std::int32_t z) -> game::Pe32GroundDropCellInfo {
        game::Pe32GroundDropCellInfo info;
        if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
          return info;
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                std::size_t(dims.x) +
            std::size_t(x);
        if (idx >= c.native.cells.size())
          return info;
        const auto &cell = c.native.cells[idx];
        info.tileId = cell.kind;
        if (cell.kind < profile.native.terrain.size())
          info.classification94 = profile.native.terrain[cell.kind].classification_94;
        return info;
      };
      const auto drop = game::pe32DropEffectToGroundSurface(
          {dest.x, dest.y, dest.z}, {dims.x, dims.y, dims.z}, probeDrop);
      if (!drop.released)
        dest = {drop.landedCell.x, drop.landedCell.y, drop.landedCell.z};
      const bool wrapToroidal = profile.navigationSeal.empty();
      auto probeCell = [&](std::int32_t x, std::int32_t y,
                           std::int32_t z) -> game::Pe32GroundSnapCellInfo {
        game::Pe32GroundSnapCellInfo info;
        if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
          return info;
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                std::size_t(dims.x) +
            std::size_t(x);
        if (idx >= c.native.cells.size())
          return info;
        const auto &cell = c.native.cells[idx];
        info.tileId = cell.kind;
        info.creatureOccupant = cell.occupant;
        info.itemOccupant = worldObjectOccupantAt(c, {x, y, z});
        if (cell.kind < profile.native.terrain.size()) {
          info.flagsB0 = profile.native.terrain[cell.kind].flags_b0;
          info.classification94 = profile.native.terrain[cell.kind].classification_94;
        }
        return info;
      };
      const auto snap = game::pe32SnapToNearestValidGroundCell25(
          {dest.x, dest.y, dest.z}, {dims.x, dims.y, dims.z}, probeCell, wrapToroidal);
      if (snap.found)
        dest = {snap.snappedCell.x, snap.snappedCell.y, snap.snappedCell.z};
    }
    const unsigned restoreId = static_cast<unsigned>(std::max(0, ex.damage));
    for (auto &obj : c.native.worldObjects) {
      if (obj.id == restoreId && !obj.active) {
        obj.position = dest;
        obj.active = true;
        break;
      }
    }
    e.active = false;
    e.extended.reset();
  } else {
    --ex.remainingTicks;
  }
}

void tickCastDeliveryEffect(cs::Continuation &c, const Profile &profile,
                            m::OwnedCreatureCommands &commands,
                            const cs::NativeConsequences &fx,
                            cs::NativeWizardState &s,
                            const Pe32SpellDescriptor &desc, unsigned slotIdx,
                            cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  const unsigned spell = e.spell;
  const auto dims = c.world.dimensions;
  const unsigned total = std::max(1u, ex.pulseInterval);
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const std::array<int, 3> startFine{
      int(e.placement.parameters[0]), int(e.placement.parameters[1]),
      int(e.placement.parameters[2])};
  std::array<int, 3> endFine{
      int(e.placement.parameters[3]), int(e.placement.parameters[4]),
      int(e.placement.parameters[5])};
  const int arcPeakZ = int(e.placement.parameters[6]);
  if (desc.tracksTargetActor &&
      ex.target < c.world.creatures.size() &&
      living(c.world.creatures.at(ex.target))) {
    const auto &tgt = c.world.creatures.at(ex.target);
    endFine = {wrapCoord(tgt.finePosition.x + 16, spanFx),
               wrapCoord(tgt.finePosition.y + 16, spanFy),
               std::clamp(tgt.finePosition.z + 12, 0, maxFz)};
    ex.aim = tgt.ai.position;
  }
  ++ex.pulseCounter;
  const double t = double(std::min(ex.pulseCounter, total)) / double(total);
  const int dxFine = game::pe32TorusSignedDelta(endFine[0], startFine[0], spanFx);
  const int dyFine = game::pe32TorusSignedDelta(endFine[1], startFine[1], spanFy);
  const int fxPos = wrapCoord(
      int(std::lround(double(startFine[0]) + double(dxFine) * t)), spanFx);
  const int fyPos = wrapCoord(
      int(std::lround(double(startFine[1]) + double(dyFine) * t)), spanFy);
  const int baseZ = int(std::lround(
      double(startFine[2]) + double(endFine[2] - startFine[2]) * t));
  const int arcZ =
      arcPeakZ > 0 ? int(std::lround(4.0 * t * (1.0 - t) * double(arcPeakZ))) : 0;
  setCastDeliveryPlacement(c, e, fxPos, fyPos, baseZ + arcZ, startFine,
                           endFine, arcPeakZ);
  const m::Cell curCell{int(e.placement.position[0]),
                        int(e.placement.position[1]),
                        int(e.placement.position[2])};
  if (ex.trailCells.size() < 64 &&
      (ex.trailCells.empty() || !(ex.trailCells.back() == curCell)))
    ex.trailCells.push_back(curCell);
  if (ex.pulseCounter < total) {
    if (ex.remainingTicks > 1u)
      --ex.remainingTicks;
    return;
  }
  // Cast orb arrived at target/destination: activate authentic spell payload!
  if (desc.category == cs::NativeSpellCategory::specialSummon) {
    const unsigned source = ex.source;
    const unsigned target = ex.target;
    const m::Cell aim = ex.aim;
    const int manaCost = std::max(0, ex.damage);
    e.active = false;
    e.extended.reset();
    const bool casterValid =
        source < c.world.creatures.size() && living(c.world.creatures.at(source));
    if (casterValid) {
      const bool summoned =
          performSpecialSummon(c, profile, commands, source, spell, target, aim);
      if (summoned) {
        cs::updateNativeWorldPlannerSources(c);
      } else {
        // Exact Chaos.exe 0x00495aac..0x00495b58 (ET 64 cast-commit failure & refund gates):
        const std::uint32_t flag5c = (manaCost <= 0) ? 4u : 0u;
        const std::int32_t casterSpecies =
            static_cast<std::int32_t>(c.world.creatures.at(source).ai.type);
        const auto failOut = game::pe32EvaluateEffect64CastFailure(
            true, false, true, flag5c, casterSpecies, manaCost);
        if (failOut.manaRefundFp8 > 0u)
          refundSpecialSummonMana(c, source, failOut.manaRefundFp8);
      }
    }
    return;
  }
  if (desc.kind == Pe32SpellHandlerKind::superFireball &&
      ex.target < c.world.creatures.size() &&
      living(c.world.creatures.at(ex.target))) {
    // Exact Chaos.exe 0x0048b306 -> 0x0049f5c0 impact voxel: EffectType 2
    // (EXPLODINGMISSILE) steps along the 3D ray from caster muzzle to target
    // aim center and detonates at Effect+0x1f6/+0x1fa/+0x1fe (the last map
    // cell occupied by the missile before entering the target's 3D footprint).
    const auto &tgt = c.world.creatures.at(ex.target);
    const std::int32_t wSub = dims.x * 32;
    const std::int32_t hSub = dims.y * 32;
    const std::int32_t dSub = dims.z * 16;
    auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
      if (span <= 0)
        return v;
      std::int32_t m = v % span;
      return m < 0 ? m + span : m;
    };
    std::int32_t sx = ex.origin.x * 32 + 16;
    std::int32_t sy = ex.origin.y * 32 + 16;
    std::int32_t sz = ex.origin.z * 16 + 32;
    if (ex.source < c.world.creatures.size()) {
      const auto &src = c.world.creatures.at(ex.source);
      const unsigned dir = ex.source < c.actions.motion.size()
                               ? (c.actions.motion[ex.source].direction & 7u)
                               : 0u;
      const m::Cell off =
          src.ai.type < profile.native.types.size()
              ? profile.native.types[src.ai.type].muzzleOffsets.at(dir)
              : m::Cell{};
      sx = wrapSub(src.finePosition.x + src.aimXY + off.x, wSub);
      sy = wrapSub(src.finePosition.y + src.aimXY + off.y, hSub);
      sz = std::clamp<std::int32_t>(src.finePosition.z + src.aimZ + off.z, 0,
                                    std::max<std::int32_t>(0, dSub - 1));
    }
    const std::int32_t tx = wrapSub(tgt.finePosition.x + tgt.aimXY, wSub);
    const std::int32_t ty = wrapSub(tgt.finePosition.y + tgt.aimXY, hSub);
    const std::int32_t tz = std::clamp<std::int32_t>(
        tgt.finePosition.z + tgt.aimZ, 0, std::max<std::int32_t>(0, dSub - 1));
    const auto footprint =
        reconstruction::initializeCreatureFootprint(tgt.height, tgt.width == 2);
    const std::int32_t boundXY = std::min<std::int32_t>(64, int(tgt.width) * 32);
    const std::int32_t boundZ = int(tgt.height) * 16;
    bool foundImpact = false;
    if (wSub > 0 && hSub > 0 && dSub > 0 && (sx != tx || sy != ty || sz != tz)) {
      std::int32_t x = sx, y = sy, z = sz, dist = 0, dummy = 0;
      auto ray = game::Pe32Ray3D::init(x, y, z, tx, ty, tz, dims.x, dims.y, 32, &dummy);
      m::Cell curCell{x >> 5, y >> 5, z >> 4};
      m::Cell prevCell = curCell;
      for (unsigned stepIdx = 0; stepIdx < 4096u; ++stepIdx) {
        ray.step(x, y, z, dist);
        if (z < 0 || z >= dSub)
          break;
        x = wrapSub(x, wSub);
        y = wrapSub(y, hSub);
        const m::Cell nextCell{x >> 5, y >> 5, z >> 4};
        if (nextCell.x != curCell.x || nextCell.y != curCell.y ||
            nextCell.z != curCell.z) {
          prevCell = curCell;
          curCell = nextCell;
        }
        const std::int32_t fdx =
            game::pe32TorusSignedDelta(x, tgt.finePosition.x, wSub);
        const std::int32_t fdy =
            game::pe32TorusSignedDelta(y, tgt.finePosition.y, hSub);
        const std::int32_t fdz = z - tgt.finePosition.z;
        if (fdx >= 0 && fdx < boundXY && fdy >= 0 && fdy < boundXY &&
            fdz >= 0 && fdz < boundZ && footprint.occupied(fdx, fdy, fdz)) {
          ex.aim = prevCell;
          foundImpact = true;
          break;
        }
        if (x == tx && y == ty && z == tz)
          break;
      }
    }
    if (!foundImpact) {
      const int dx = game::pe32TorusSignedDelta(ex.origin.x, tgt.ai.position.x, dims.x);
      const int dy = game::pe32TorusSignedDelta(ex.origin.y, tgt.ai.position.y, dims.y);
      int cx = tgt.ai.position.x;
      int cy = tgt.ai.position.y;
      if (std::abs(dy) >= std::abs(dx) && dy != 0)
        cy += (dy > 0 ? int(tgt.width) : -1);
      else if (dx != 0)
        cx += (dx > 0 ? int(tgt.width) : -1);
      if (profile.navigationSeal.empty()) {
        cx = wrapCoord(cx, dims.x);
        cy = wrapCoord(cy, dims.y);
      } else {
        cx = std::clamp(cx, 0, std::max(0, dims.x - 1));
        cy = std::clamp(cy, 0, std::max(0, dims.y - 1));
      }
      const int cz = std::clamp(tgt.ai.position.z + int(tgt.height >> 1),
                                0, std::max(0, dims.z - 1));
      ex.aim = {cx, cy, cz};
    }
  }
  if (desc.kind == Pe32SpellHandlerKind::tangleVine && s.economy.originalRules) {
    // Exact Chaos.exe 0x0048e49b (case 0x23) -> EffectType 0x38 (0x00492450):
    // Step 1 cell back toward caster if aimed at an occupied creature cell,
    // arm root pillar (wingDir = -1, chainRem = Data1 - 1, maxHeight = SpellStrength),
    // and execute the initial z+0 growth step on the landing tick.
    if (ex.target < c.world.creatures.size() &&
        living(c.world.creatures.at(ex.target))) {
      const auto &tgt = c.world.creatures.at(ex.target);
      const int dx = game::pe32TorusSignedDelta(ex.origin.x, tgt.ai.position.x, dims.x);
      const int dy = game::pe32TorusSignedDelta(ex.origin.y, tgt.ai.position.y, dims.y);
      int cx = tgt.ai.position.x;
      int cy = tgt.ai.position.y;
      if (std::abs(dy) >= std::abs(dx) && dy != 0)
        cy += (dy > 0 ? 1 : -1);
      else if (dx != 0)
        cx += (dx > 0 ? 1 : -1);
      if (profile.navigationSeal.empty()) {
        cx = wrapCoord(cx, dims.x);
        cy = wrapCoord(cy, dims.y);
      } else {
        cx = std::clamp(cx, 0, std::max(0, dims.x - 1));
        cy = std::clamp(cy, 0, std::max(0, dims.y - 1));
      }
      ex.aim = {cx, cy, tgt.ai.position.z};
    }
    if (!activateExtendedSpellPayload(s, e)) {
      e.active = false;
      e.extended.reset();
      return;
    }
    auto &ex2 = *s.effects[slotIdx].extended;
    const int chainLen = spellData1(profile, 35u, desc.defaultData1 > 0 ? desc.defaultData1 : 5);
    ex2.hopsRemaining = unsigned(std::max(0, chainLen - 2));
    ex2.damage = 0; // Root pillar sentinel (decoded as wingDir = damage - 1 = -1)
    ex2.strength = std::max(1, ex2.strength > 0 ? ex2.strength : desc.defaultStrength);
    ex2.appliedCount = 0u;
    ex2.pulseInterval = 1u;
    ex2.pulseCounter = 0u;
    ex2.remainingTicks = 40u;
    stepTangleVinePillar(c, profile, s, slotIdx, true);
    return;
  }
  if (desc.kind == Pe32SpellHandlerKind::fireTile && s.economy.originalRules) {
    // Exact Chaos.exe 0x0048dc0f..0x0048dc7f (SPELL_58 Fire THROWCAST arrival):
    // launches BlastWave(mode=1, power=(SPELL[58].Duration*5+15)*4, falloff=20, ignoreResistance=true)
    // from the impact cell (lifting onto z+1 if aimed into a full solid block class94==16).
    if (!c.native.cells.empty() && ex.aim.x >= 0 && ex.aim.x < dims.x &&
        ex.aim.y >= 0 && ex.aim.y < dims.y && ex.aim.z >= 0 &&
        ex.aim.z + 1 < dims.z) {
      const std::size_t idx =
          (std::size_t(ex.aim.z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
              std::size_t(dims.x) +
          std::size_t(ex.aim.x);
      if (idx < c.native.cells.size()) {
        const unsigned kind = c.native.cells[idx].kind;
        if (kind != 0u && kind < profile.native.terrain.size() &&
            profile.native.terrain[kind].classification_94 == 16) {
          ++ex.aim.z;
        }
      }
    }
    e.placement = {};
    ex.kind = cs::NativeExtendedEffectKind::persistentZone;
    // Exact Chaos.exe 0x0048dc31..0x0048dc56: reads SPELL[58].Radius enum (0=SMALL, 1=MEDIUM, 2=LARGE;
    // NativeSpellMetadata stores tile radius 3/5/7), computing initialPower = (enum * 5 + 15) * 4 = 80
    // with falloffPerTile = 20 (0x14).
    const unsigned metaRad = spellMetaFor(s, 58u).radius;
    const int fireRadEnum = metaRad >= 3u ? int((metaRad - 3u) / 2u) : 0;
    ex.damage = (fireRadEnum * 5 + 15) * 4;
    ex.strength = 20;                   // Exact 0x0048dc54 falloffPerTile = 0x14
    ex.hopsRemaining = 64u;             // Fire BlastWave cluster sentinel (<= 64 wire bound)
    ex.appliedCount = 0u;
    ex.pulseInterval = 1u;
    ex.pulseCounter = 0u;
    ex.remainingTicks = 600u;
    ex.resolved = false;
    ex.trailCells.clear();
    return;
  }
  if (!activateExtendedSpellPayload(s, e) ||
      !validateAndDropFireAnchor(c, profile, e) ||
      !validateTotemPlacementAndClearHazards(c, profile, s, e) ||
      !snapGroundSpellAnchor25(c, profile, e)) {
    e.active = false;
    e.extended.reset();
    return;
  }
  if (ex.kind == cs::NativeExtendedEffectKind::targetedBuff ||
      ex.kind == cs::NativeExtendedEffectKind::targetedDebuff) {
    if (desc.warmupTicks == 0u)
      applyTargetedStatus(c, profile, commands, fx, s, spell, ex);
  } else if (desc.kind == Pe32SpellHandlerKind::tornado && s.economy.originalRules) {
    // Exact Chaos.exe 0x0048e945..0x0048e955: Tornado impact draws 1 SIM PRNG
    // (0x0048eb40(2, 0) on 0x006e1ac8) for spin direction and transitions to EffectType 9.
    (void)game::pe32RollTornadoDirection(m::nextRandom(c.native.random));
  } else if (ex.kind == cs::NativeExtendedEffectKind::terrainEdit) {
    if (desc.warmupTicks == 0u) {
      if (const auto editFn = terrainEditTable()[kindIdx(desc.kind)])
        editFn(c, profile, fx, slotIdx);
    }
  } else if (desc.kind == Pe32SpellHandlerKind::gooeyBlob) {
    // Exact Chaos.exe 0x0048d9a7 -> 0x00489f90: Gooey Blob THROWCAST impact drops
    // to the ground surface before creating the ground blob / entangling targets,
    // so mid-air hits on airborne flyers (e.g. Griffin at z=7) drop to the floor
    // without entangling the flying creature in mid-air.
    if (s.economy.originalRules && !c.native.cells.empty() &&
        dims.x > 0 && dims.y > 0 && dims.z > 1) {
      auto probeDrop = [&](std::int32_t x, std::int32_t y,
                           std::int32_t z) -> game::Pe32GroundDropCellInfo {
        game::Pe32GroundDropCellInfo info;
        if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
          return info;
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                std::size_t(dims.x) +
            std::size_t(x);
        if (idx >= c.native.cells.size())
          return info;
        const auto &cell = c.native.cells[idx];
        info.tileId = cell.kind;
        if (cell.kind < profile.native.terrain.size())
          info.classification94 = profile.native.terrain[cell.kind].classification_94;
        return info;
      };
      const auto drop = game::pe32DropEffectToGroundSurface(
          {ex.aim.x, ex.aim.y, ex.aim.z}, {dims.x, dims.y, dims.z}, probeDrop);
      if (!drop.released) {
        ex.aim = {drop.landedCell.x, drop.landedCell.y, drop.landedCell.z};
        ex.trailCells = {ex.aim};
      }
    }
    expandGooeyBlob2x2Footprint(c, profile, ex);
    // Chaos.exe 0x0048d9a7 / 0x004954f2 -> 0x0050cf30: THROWCAST impact enters
    // entangled behavior 6 (including wizards) without locking block723 yet so
    // GOOEY_BLOBSTART warmup runs before GOOEY_BLOBNORM entangles.
    for (auto &a : c.world.creatures) {
      if (!living(a) || isAllied(c, int(ex.owner), a.ai.owner) ||
          isTargetMagicImmune(c, a.ai.slot, &profile))
        continue;
      if (a.ai.position.x == ex.aim.x && a.ai.position.y == ex.aim.y &&
          std::abs(a.ai.position.z - ex.aim.z) <= 1) {
        (void)enterEntangledBehavior6(c, profile, commands, a);
      }
    }
  }
}

} // namespace mnm::encounter::spell_detail
