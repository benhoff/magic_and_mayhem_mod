#include "combat_internal.hpp"
#include "spell_catalog.hpp"
#include "../../game/simulation/pe32_spatial_types.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_task_inputs.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_route.hpp"
#include "../../reconstruction/creature-ai/regional_navigation.hpp"
#include "../../reconstruction/combat/autonomy_tables.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace mnm::encounter::combat_detail {

void Combat::ensureArtifactSlots() {
  if (aux->actorArtifacts.size() < c.world.creatures.size())
    aux->actorArtifacts.resize(c.world.creatures.size());
}

void Combat::restoreGlassesSightIfNeeded(unsigned slot) {
  if (!c.native.ownerVisibility ||
      slot >= c.native.ownerVisibility->definitions.size())
    return;
  bool hasGlasses = false;
  const bool alive = slot < c.world.creatures.size() &&
                     c.world.creatures[slot].ai.active &&
                     c.world.creatures[slot].ai.health > 0u;
  if (alive && c.native.wizards) {
    const auto ait = c.native.wizards->activeArtifacts.find(slot);
    if (ait != c.native.wizards->activeArtifacts.end()) {
      for (const auto &entry : ait->second) {
        if (entry.first == 15u && entry.second > 0u) {
          hasGlasses = true;
          break;
        }
      }
    }
  } else if (alive && slot < aux->actorArtifacts.size()) {
    for (const auto &eff : aux->actorArtifacts[slot]) {
      if (eff.objectId == 15u && eff.remainingTicks > 0u) {
        hasGlasses = true;
        break;
      }
    }
  }
  if (c.native.wizards) {
    auto &gs = c.native.wizards->glassesSavedRange;
    const auto git = gs.find(slot);
    if (git != gs.end()) {
      if (!hasGlasses) {
        c.native.ownerVisibility->definitions[slot].range = git->second;
        gs.erase(git);
        aux->glassesSavedSightRange.erase(slot);
      }
      return;
    }
  }
  const auto it = aux->glassesSavedSightRange.find(slot);
  if (it == aux->glassesSavedSightRange.end())
    return;
  if (!hasGlasses) {
    c.native.ownerVisibility->definitions[slot].range = it->second;
    aux->glassesSavedSightRange.erase(it);
  }
}

void Combat::syncSlotArtifactsFromMaintenance(unsigned slot) {
  ensureArtifactSlots();
  if (slot >= c.world.creatures.size() || slot >= c.maintenance.size())
    return;
  auto &effects = aux->actorArtifacts[slot];
  const auto &a = c.world.creatures[slot];
  const auto &mt = c.maintenance[slot];
  if (c.native.wizards) {
    // Authoritative persisted timed-artifact list in CMD1 v40: prune against
    // maintenance timers (e.g. Disenchant) and mirror cleanly into aux.
    auto &aa = c.native.wizards->activeArtifacts;
    const auto ait = aa.find(slot);
    effects.clear();
    if (ait != aa.end()) {
      auto &persisted = ait->second;
      persisted.erase(
          std::remove_if(persisted.begin(), persisted.end(),
                         [&](const std::pair<unsigned, unsigned> &entry) {
                           if (entry.second == 0u)
                             return true;
                           if (entry.first == 7u)
                             return mt.status81d == 0u;
                           if (entry.first == 8u)
                             return a.specialVision == 0u;
                           if (entry.first == 17u)
                             return mt.status821 == 0u;
                           if (entry.first == 21u)
                             return mt.status8c5 == 0u;
                           if (entry.first == 24u)
                             return a.protection8c9 == 0u;
                           if (entry.first == 26u)
                             return mt.status778 == 0u;
                           return false;
                         }),
          persisted.end());
      if (persisted.empty()) {
        aa.erase(ait);
      } else {
        for (const auto &entry : persisted)
          effects.push_back(game::ActiveArtifactEffect{entry.first, entry.second});
      }
    }
    restoreGlassesSightIfNeeded(slot);
    return;
  }
  if (!effects.empty()) {
    effects.erase(
        std::remove_if(effects.begin(), effects.end(),
                       [&](const game::ActiveArtifactEffect &eff) {
                         if (eff.objectId == 7u)
                           return mt.status81d == 0u;
                         if (eff.objectId == 8u)
                           return a.specialVision == 0u;
                         if (eff.objectId == 17u)
                           return mt.status821 == 0u;
                         if (eff.objectId == 21u)
                           return mt.status8c5 == 0u;
                         if (eff.objectId == 24u)
                           return a.protection8c9 == 0u;
                         if (eff.objectId == 26u)
                           return mt.status778 == 0u;
                         return false;
                       }),
        effects.end());
  }
  restoreGlassesSightIfNeeded(slot);
}

game::EffectiveUnitModifiers Combat::unitArtifactMods(unsigned slot) {
  syncSlotArtifactsFromMaintenance(slot);
  return game::evaluateUnitModifiers(aux->actorArtifacts[slot], p->artifactCatalog,
                                     game::CampaignDifficulty::apprentice, false);
}

void Combat::recordCorpse(const m::AutonomousCreature &a) {
  if (!isCombatCreature(a.ai.type) || a.ai.type == 6u || a.ai.type == 8u ||
      a.ai.type == 22u)
    return;
  // Exact Chaos.exe 0x0050d64b..0x0050d686: only Skeleton (11), Zombie (14),
  // and living physical creatures (!IsUndead && IsPhysical) leave corpses.
  if (a.ai.type != 11u && a.ai.type != 14u) {
    const auto &nt = p->native.types.at(a.ai.type);
    if (a.ai.physical != 0u || nt.isUndead || !nt.isPhysical)
      return;
  }
  if (a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].lifespan > 0)
    return; // Illusions leave no corpse
  const unsigned gen =
      a.ai.slot < c.generations.size() ? c.generations[a.ai.slot] : 0u;
  for (const auto &existing : aux->corpses) {
    if (existing.slot == a.ai.slot && existing.generation == gen)
      return; // Deduplicate between health->0 and deathBehavior::registerCorpse
  }
  if (aux->corpses.size() >= 128u)
    aux->corpses.erase(aux->corpses.begin());
  aux->corpses.push_back(
      RegisteredCorpse{a.ai.position, a.ai.type, a.ai.slot, gen, c.native.tick});
}

void Combat::unregisterCorpse(const m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0052af60 (CreatureManager::UnregisterCorpseListAndFlag):
  // remove decayed corpse (corpseB == 4) from the corpse registry.
  const unsigned gen =
      a.ai.slot < c.generations.size() ? c.generations[a.ai.slot] : 0u;
  auto it = std::find_if(aux->corpses.begin(), aux->corpses.end(),
                         [&](const RegisteredCorpse &rc) {
                           return rc.slot == a.ai.slot && rc.generation == gen;
                         });
  if (it != aux->corpses.end()) {
    aux->corpses.erase(it);
    return;
  }
  auto byPos = std::find_if(aux->corpses.begin(), aux->corpses.end(),
                            [&](const RegisteredCorpse &rc) {
                              return rc.position == a.ai.position && rc.species == a.ai.type;
                            });
  if (byPos != aux->corpses.end())
    aux->corpses.erase(byPos);
}

bool Combat::adjustDuplicateFlightAltitude(m::Cell &cell) const {
  // Exact Chaos.exe 0x00514630 (Creature::AdjustDuplicateFlightAltitude):
  // probe vertical z up then down for a legal non-solid layer when a flying
  // creature receives a duplicate queued move waypoint.
  const auto d = c.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 1 || cell.x < 0 || cell.x >= d.x ||
      cell.y < 0 || cell.y >= d.y)
    return false;
  auto openLayer = [&](int z) -> bool {
    if (z < 0 || z >= d.z)
      return false;
    const auto idx = cellIndex(d, {cell.x, cell.y, z});
    if (idx >= c.native.cells.size())
      return false;
    const auto &tc = c.native.cells[idx];
    if ((tc.flags & 0x4000u) != 0u || tc.occupant != 0xffffu)
      return false;
    return tc.kind == 0u || tc.kind >= p->native.terrain.size() ||
           p->native.terrain[tc.kind].classification_94 < 16;
  };
  const int baseZ = std::clamp(cell.z, 0, d.z - 1);
  for (int z = baseZ + 1; z < d.z - 1; ++z) {
    if (openLayer(z)) {
      cell.z = z;
      return true;
    }
  }
  for (int z = baseZ - 1; z >= 0; --z) {
    if (openLayer(z)) {
      cell.z = z;
      return true;
    }
  }
  return false;
}

void Combat::checkStepTileFireAndCrush(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0051aa30 (Creature::CheckStepTileFireAndCrush):
  // 1. Stepping onto an active SPELL_58 (EffectType 0x0e) fire tile ignites
  //    non-fire-immune creatures with species burnTime and SPELL_58.Data1 interval.
  // 2. Stepping onto a crushable terrain tile (+0xc8 morph kind != -1) invokes
  //    0x004eb820 to morph cell.kind and update cell.flags bits 0..1.
  if (!a.ai.active || !a.ai.health)
    return;
  if (a.protection8c9 == 0u && c.native.wizards) {
    const unsigned burnTime =
        a.ai.type < p->native.types.size() ? p->native.types[a.ai.type].burnTime : 0u;
    if (burnTime > 0u) {
      const auto dims = c.world.dimensions;
      const int w = std::max(1, int(a.width));
      const bool wrapToroidal = p->navigationSeal.empty();
      auto overlapsFireCell = [&](const m::Cell &fc) -> bool {
        // Exact Chaos.exe 0x0049519a..0x004951f4 + 0x0051aa72:
        // Fire sets hazard bit 0x10 on (fc.x, fc.y, fc.z) and (only when fc is a
        // full solid ground block classification_94 == 16) on (fc.x, fc.y, fc.z + 1).
        // Creature::CheckStepTileFireAndCrush tests (cell(pos).flags & 0x10) != 0,
        // so creatures lifted above a burning slope (class94 != 16) are NOT ignited.
        if (a.ai.position.z != fc.z && a.ai.position.z != fc.z + 1)
          return false;
        if (a.ai.position.z == fc.z + 1 && !c.native.cells.empty() &&
            dims.x > 0 && dims.y > 0 && dims.z > 0 &&
            fc.x >= 0 && fc.x < dims.x && fc.y >= 0 && fc.y < dims.y &&
            fc.z >= 0 && fc.z < dims.z) {
          const std::size_t fcIdx =
              (std::size_t(fc.z) * std::size_t(dims.y) + std::size_t(fc.y)) *
                  std::size_t(dims.x) +
              std::size_t(fc.x);
          if (fcIdx < c.native.cells.size()) {
            const unsigned fk = c.native.cells[fcIdx].kind;
            const bool flatGround =
                fk != 0u && fk < p->native.terrain.size() &&
                p->native.terrain[fk].classification_94 == 16;
            if (!flatGround)
              return false;
          }
        }
        for (int oy = 0; oy < w; ++oy) {
          for (int ox = 0; ox < w; ++ox) {
            const int fx = wrapToroidal && dims.x > 0
                               ? r::normalize_coordinate(a.ai.position.x + ox, dims.x)
                               : (a.ai.position.x + ox);
            const int fy = wrapToroidal && dims.y > 0
                               ? r::normalize_coordinate(a.ai.position.y + oy, dims.y)
                               : (a.ai.position.y + oy);
            if (fx == fc.x && fy == fc.y)
              return true;
          }
        }
        return false;
      };
      for (const auto &ef : c.native.wizards->effects) {
        if (!ef.active || ef.spell != 58u || !ef.extended ||
            ef.extended->kind != cs::NativeExtendedEffectKind::persistentZone)
          continue;
        const auto &ex = *ef.extended;
        bool onFireTile = false;
        if (!ex.trailCells.empty()) {
          for (const auto &fc : ex.trailCells) {
            if (overlapsFireCell(fc)) {
              onFireTile = true;
              break;
            }
          }
        } else {
          onFireTile = overlapsFireCell(ex.aim);
        }
        if (onFireTile) {
          auto &mt = c.maintenance.at(a.ai.slot);
          // Exact Chaos.exe 0x0051aa30 (Creature::CheckStepTileFireAndCrush):
          // stepping onto a burning tile resets status744/748/74c even if already burning.
          mt.status744 = burnTime;
          mt.status748 =
              unsigned(std::max<std::int32_t>(1, p->pe32StatusTick.spell58FireData1));
          mt.status74c = ex.owner;
          break;
        }
      }
    }
  }
  const auto d = c.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 0 || p->native.terrain.empty())
    return;
  const int z = a.ai.position.z;
  if (z < 0 || z >= d.z)
    return;
  const int w = std::max(1, int(a.width));
  const bool wrapToroidal = p->navigationSeal.empty();
  cs::NativeCreatureGeometry geometry(c, p->native);
  for (int oy = 0; oy < w; ++oy) {
    for (int ox = 0; ox < w; ++ox) {
      const int x = wrapToroidal ? r::normalize_coordinate(a.ai.position.x + ox, d.x)
                                 : (a.ai.position.x + ox);
      const int y = wrapToroidal ? r::normalize_coordinate(a.ai.position.y + oy, d.y)
                                 : (a.ai.position.y + oy);
      if (x < 0 || x >= d.x || y < 0 || y >= d.y)
        continue;
      std::size_t idx = cellIndex(d, {x, y, z});
      if (idx >= c.native.cells.size())
        continue;
      std::uint16_t kind = c.native.cells[idx].kind;
      // 0x0051ab38..0x0051ab72: if cell at (x,y,z) has classification_94 == 16,
      // probe supporting tile at (x,y,z-1).
      if (kind < p->native.terrain.size() &&
          p->native.terrain[kind].classification_94 == 16u && z > 0) {
        idx = cellIndex(d, {x, y, z - 1});
        kind = c.native.cells[idx].kind;
      }
      if (kind >= p->native.terrain.size())
        continue;
      std::int32_t morphKind = -1;
      // TerrainValidityRecord offset +0xc8 lies at unknown_b1[0x17..0x1a] (0xc8 - 0xb1).
      std::memcpy(&morphKind, p->native.terrain[kind].unknown_b1.data() + 0x17,
                  sizeof(morphKind));
      if (morphKind < 0 || std::size_t(morphKind) >= p->native.terrain.size() ||
          std::uint16_t(morphKind) == kind)
        continue;
      // Exact 0x004eb820: update cell.kind and classification_94 == 16 / kind == 0 flags
      // only when unoccupied so an occupying creature's footprint flags (bits 0..1) are preserved.
      auto &cell = c.native.cells[idx];
      const bool unoccupied = (cell.occupant == 0xffffu);
      if (unoccupied && p->native.terrain[kind].classification_94 == 16u)
        cell.flags &= static_cast<std::uint16_t>(~0x0001u);
      cell.kind = static_cast<std::uint16_t>(morphKind);
      if (p->native.terrain[std::size_t(morphKind)].classification_94 == 16u)
        cell.flags |= 0x0001u;
      else if (unoccupied && morphKind == 0)
        cell.flags &= static_cast<std::uint16_t>(~0x0003u);
      ++c.native.cellEpoch;
      geometry.syncEditedCell(idx);
    }
  }
}

bool Combat::hasAdjacentHostileForRenewal(const m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x00516fd0 (Creature::HasAdjacentHostileForRenewal):
  // returns true when a visible active living hostile is within melee reach (0x0050bd60)
  // and actor is not already block723 or Levitating (+0x798 = status819, temporarily
  // cleared across movementBehavior renewal at 0x00510045..0x0051011b).
  if (!a.ai.active || !a.ai.health || a.block723 != 0u)
    return false;
  if (a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].status819 != 0u)
    return false;
  if (a.ai.owner < 0 || a.ai.owner >= 8)
    return false;
  cs::NativeCreatureGeometry geometry(c, p->native);
  for (const auto &other : c.world.creatures) {
    if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
      continue;
    if (other.ai.owner < 0 || other.ai.owner >= 8)
      continue;
    if (c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(other.ai.owner)) != 0)
      continue;
    if (other.ai.visible.at(unsigned(a.ai.owner)) == 0u)
      continue;
    if (geometry.reach(a, other, a.ai.position))
      return true;
  }
  return false;
}

m::Cell Combat::resolveSpiralDuplicateCell(const m::AutonomousCreature &a, m::Cell adjusted) {
  // Exact Chaos.exe 0x00517e80 (Creature::ResolveSpiralDuplicateCell):
  // scatters duplicate flying waypoints over the 16-entry 0x005e5408/0x005e53cc spiral
  // checking legal (0x00414940) and line reachability (0x00517db0 -> 0x004f4ba0).
  // Progression index is derived deterministically from persisted orders.back().destination.
  const auto d = c.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 0 || adjusted.z < 0 || adjusted.z >= d.z)
    return adjusted;
  static constexpr std::array<std::pair<int, int>, 16> kSpiral{{
      {1, -1},  {1, 1},   {-1, 1},  {-1, -1}, // 1..4:  1x diag (0x005e5408[1..4])
      {0, -2},  {2, 0},   {0, 2},   {-2, 0},  // 5..8:  2x card (0x005e5408[5..8] * 2)
      {2, -2},  {2, 2},   {-2, 2},  {-2, -2}, // 9..12: 2x diag (0x005e53c8[9..12] * 2)
      {0, -4},  {4, 0},   {0, 4},   {-4, 0},  // 13..16:4x card (0x005e53c8[13..16] * 4)
  }};
  std::size_t start = 0u;
  if (a.ai.slot < c.execution.size() && !c.execution[a.ai.slot].orders.empty()) {
    const auto &prevDest = c.execution[a.ai.slot].orders.back().destination;
    const int curDx = r::wrapped_difference(prevDest.x, adjusted.x, d.x);
    const int curDy = r::wrapped_difference(prevDest.y, adjusted.y, d.y);
    for (std::size_t k = 0; k < kSpiral.size(); ++k) {
      if (kSpiral[k].first == curDx && kSpiral[k].second == curDy) {
        start = (k + 1u) % kSpiral.size();
        break;
      }
    }
  }
  cs::NativeCreatureGeometry geometry(c, p->native);
  for (std::size_t step = 0; step < kSpiral.size(); ++step) {
    const auto [dx, dy] = kSpiral[(start + step) % kSpiral.size()];
    const m::Cell cand{r::normalize_coordinate(adjusted.x + dx, d.x),
                       r::normalize_coordinate(adjusted.y + dy, d.y), adjusted.z};
    if (geometry.legal(a, cand) && geometry.line(a, adjusted, cand))
      return cand;
  }
  return adjusted;
}

bool Combat::tryAdjacentObstacleFallback(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0050ed80 (Creature::TryAdjacentHazardOrObstacleInteract):
  // 1. Mandatory destination cell flags check: (flags & 0x30) == 0x20 (0x0050edce/0x0050edd7).
  // 2. Vertical adjacency |dest.z - pos.z| <= 1 (0x0050edf8) and exact 1x1 (8-neighbor) vs
  //    2x2 (12-tile perimeter excluding {0,1}x{0,1}) XY adjacency (0x0050ee60/0x0050ee8e).
  // 3. Exclude wizards {0, 24..26} and Spying Eye {22} (0x0050eec6 switch 0x0050ef94).
  // 4. Orient toward dest, clear marker (+0xb8b = 0), enter action 15.
  // 5. Inspect dest cell head effect (EffectType 0x1a / Gooey Blob):
  //    - No head effect or non-0x1a: stay in action 15 and return true (0x0050ef14/0x0050ef40).
  //    - Gooey Blob with remainingTicks <= 10: routePhase = 1, cooldown = 10, stay in action 15.
  //    - Gooey Blob with remainingTicks > 10: issue strike action 18 (0x0050ef4f..0x0050ef70).
  if (!commands || !a.ai.active || !a.ai.health)
    return false;
  const auto d = c.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 0)
    return false;
  if (a.destination.z < 0 || a.destination.z >= d.z)
    return false;
  const m::Cell dest{r::normalize_coordinate(a.destination.x, d.x),
                     r::normalize_coordinate(a.destination.y, d.y), a.destination.z};
  const auto idx = cellIndex(d, dest);
  if (idx >= c.native.cells.size() || (c.native.cells[idx].flags & 0x30u) != 0x20u)
    return false;
  if (std::abs(dest.z - a.ai.position.z) > 1)
    return false;
  const int dx = r::wrapped_difference(dest.x, a.ai.position.x, d.x);
  const int dy = r::wrapped_difference(dest.y, a.ai.position.y, d.y);
  if (a.width == 2u) {
    // 2x2 footprint {0,1}x{0,1}: exact 12-tile perimeter dx,dy in [-1..2] \ {0,1}x{0,1}.
    if (dx < -1 || dx > 2 || dy < -1 || dy > 2)
      return false;
    if (dx >= 0 && dx <= 1 && dy >= 0 && dy <= 1)
      return false;
  } else {
    // 1x1 footprint: exact 8 neighbors dx,dy in [-1..1] \ {(0,0)}.
    if (dx < -1 || dx > 1 || dy < -1 || dy > 1 || (dx == 0 && dy == 0))
      return false;
  }
  if (a.ai.type == 0u || a.ai.type == 22u || a.ai.type == 24u || a.ai.type == 25u ||
      a.ai.type == 26u)
    return false;

  orientActorToward(a, dest);
  a.ai.marker = 0u;
  commands->action(a, 15u);

  // Check exact dest cell head effect for Gooey Blob (EffectType 0x1a == 26).
  bool headIsGooeyBlob = false;
  if (idx < c.actions.objects.heads.size()) {
    const std::uint16_t head = c.actions.objects.heads[idx];
    if (head != 0xffffu && head < c.actions.objects.objects.size() &&
        c.actions.objects.objects[head].kind == 26u) {
      headIsGooeyBlob = true;
    }
  }
  bool hasExactBlob = false;
  unsigned blobRemaining = UINT32_MAX;
  if (c.native.wizards) {
    auto wrapCell = [&](m::Cell pCell) {
      return m::Cell{r::normalize_coordinate(pCell.x, d.x),
                     r::normalize_coordinate(pCell.y, d.y), pCell.z};
    };
    for (const auto &ef : c.native.wizards->effects) {
      if (!ef.active || ef.spell != 33u || !ef.extended ||
          ef.extended->kind != cs::NativeExtendedEffectKind::persistentZone)
        continue;
      const auto &ex = *ef.extended;
      bool onDest = (wrapCell(ex.aim) == dest);
      if (!onDest) {
        for (const auto &tc : ex.trailCells) {
          if (wrapCell(tc) == dest) {
            onDest = true;
            break;
          }
        }
      }
      if (onDest) {
        hasExactBlob = true;
        blobRemaining = std::min(blobRemaining, ex.remainingTicks);
      }
    }
  }
  if (!headIsGooeyBlob && !hasExactBlob)
    return true; // Stay in action 15 (0x0050ef14 / 0x0050ef40)
  if (hasExactBlob && blobRemaining <= 10u) {
    a.routePhase = 1u;
    a.cooldown = 10u;
    return true;
  }
  commands->action(a, 18u);
  return true;
}

void Combat::runOwnerConversionAura(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x00514c60 (Creature::ScanOwnerConversion, bonusMode124 == 2):
  // Scans 10 creature slots per tick (cursor wrapping at 125 for full worlds) and
  // converts nearby hostile same-species living creatures within wrapped XY custom
  // distance max(dx, dy) + |dx - dy| / 2 <= 2 while the owner's wizard creature
  // count (+0x8f5) remains below their control limit (+0x8f1).
  if (!a.ai.active || !a.ai.health || a.ai.owner < 0 || a.ai.owner >= 8)
    return;
  const std::size_t n = c.world.creatures.size();
  if (n == 0u || a.ai.slot >= n)
    return;

  auto &state = aux->ownerConversion;
  if (state.cursor.size() < n)
    state.cursor.resize(n, 0);
  if (state.limits.size() < n)
    state.limits.resize(n);

  auto refreshOwnerLimit = [&](int owner) -> std::optional<unsigned> {
    const auto wizSlot = findOwnerWizardSlot(owner);
    if (!wizSlot || *wizSlot >= state.limits.size())
      return std::nullopt;
    std::int32_t current = 0;
    for (const auto &other : c.world.creatures) {
      if (other.ai.active && other.ai.health > 0u && other.ai.owner == owner &&
          !m::isWizardKind(other.ai.kind)) {
        ++current;
      }
    }
    std::int32_t maximum = 8;
    if (c.native.wizards) {
      for (const auto &ctrl : c.native.wizards->controllers) {
        if (ctrl.actor == *wizSlot) {
          maximum = static_cast<std::int32_t>(ctrl.spellbook.controlLimit);
          break;
        }
      }
    }
    state.limits[*wizSlot] = {current, maximum};
    return wizSlot;
  };

  m::OwnerConversionServices svc;
  svc.subject = [&](int owner) -> std::optional<unsigned> {
    return refreshOwnerLimit(owner);
  };
  svc.notify = [&](unsigned) { count(5); };
  svc.transfer = [&](m::AutonomousCreature &candidate, int newOwner) {
    if (candidate.ai.owner == newOwner)
      return;
    candidate.ai.owner = newOwner;
    if (candidate.ai.slot < c.execution.size())
      c.execution[candidate.ai.slot].dirtyValue = 1u;
    if (commands) {
      commands->reset(candidate);
      for (auto &peer : c.world.creatures) {
        if (peer.ai.active && peer.ai.target == int(candidate.ai.slot) &&
            peer.ai.owner >= 0 && peer.ai.owner < 8 && newOwner >= 0 &&
            newOwner < 8 &&
            c.world.relation.at(unsigned(peer.ai.owner)).at(unsigned(newOwner)) != 0) {
          commands->reset(peer);
        }
      }
    }
    if (c.native.ownerVisibility && newOwner >= 0 && newOwner < 8) {
      const auto &sharing = c.native.ownerVisibility->sharing;
      for (unsigned obs = 0; obs < 8u; ++obs) {
        candidate.ai.visible[obs] =
            (obs == unsigned(newOwner) ||
             (c.world.relation[unsigned(newOwner)][obs] &&
              sharing[unsigned(newOwner)][obs]))
                ? 30
                : 0;
      }
    }
    cs::updateNativeWorldPlannerSources(c);
    if (const auto wiz = findOwnerWizardSlot(newOwner);
        wiz && *wiz < state.limits.size()) {
      ++state.limits[*wiz].current;
    }
    if (c.native.wizards)
      ++c.native.wizards->subversions;
  };

  if (n >= 125u) {
    if (state.cursor[a.ai.slot] < 0 || state.cursor[a.ai.slot] >= 125)
      state.cursor[a.ai.slot] = 0;
    m::scanOwnerConversion(a, c.world, state, svc);
    return;
  }

  // Bounded equivalent of reconstruction::combat::scanOwnerConversion for compact
  // native skirmish/test arenas with fewer than 125 total creature slots.
  const auto subject = svc.subject(a.ai.owner);
  auto full = [&] {
    if (!subject)
      return false;
    const auto &limit = state.limits.at(*subject);
    return limit.current >= limit.maximum;
  };
  if (full())
    return;
  const unsigned bound = unsigned(n);
  int cursor = state.cursor.at(a.ai.slot);
  if (cursor < 0 || unsigned(cursor) >= bound)
    cursor = 0;
  const int stop = int(std::min(unsigned(cursor) + 10u, bound));
  auto axisDist = [](int u, int v, int size) {
    const int diff = u >= v ? u - v : v - u;
    return diff > size / 2 ? size - diff : diff;
  };
  while (cursor < stop) {
    auto &candidate = c.world.creatures.at(unsigned(cursor));
    if (candidate.ai.active && candidate.ai.health &&
        candidate.ai.owner >= 0 && candidate.ai.owner < 8 &&
        !c.world.relation[unsigned(a.ai.owner)][unsigned(candidate.ai.owner)] &&
        candidate.ai.type == a.ai.type) {
      const int x = axisDist(a.ai.position.x, candidate.ai.position.x,
                             c.world.dimensions.x);
      const int y = axisDist(a.ai.position.y, candidate.ai.position.y,
                             c.world.dimensions.y);
      const int distance = std::max(x, y) + (x >= y ? x - y : y - x) / 2;
      if (distance <= 2) {
        svc.notify(candidate.ai.slot);
        svc.transfer(candidate, a.ai.owner);
        if (full())
          break;
      }
    }
    ++cursor;
  }
  state.cursor.at(a.ai.slot) = unsigned(cursor) >= bound ? 0 : cursor;
}

void Combat::pulseLureAura(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x00514040 (Creature::PulseLureAura) + 0x00515270 (sight/LOS):
  // every tick while Lure (SPELL_50) status780 > 0, scans active living non-wizard
  // creatures and attracts those in sight/LOS passing (100 * S) / (S + this->intelligence),
  // calling orderTarget (0x0050ad10) and setting other.block784 = 1.
  if (!a.ai.active || !a.ai.health || !commands)
    return;
  const auto &mt = c.maintenance.at(a.ai.slot);
  if (c.native.wizards && mt.statusEffect != 50u)
    return;
  unsigned strength = 8u;
  if (c.native.wizards && 50u < c.native.wizards->spellMeta.size() &&
      c.native.wizards->spellMeta[50u].strength > 0) {
    strength = unsigned(c.native.wizards->spellMeta[50u].strength);
  }
  unsigned intelligence = unsigned(std::max(0, a.intelligence));
  if (intelligence == 0u) {
    if (const auto spIt = p->dynamicSpecies.find(a.ai.type);
        spIt != p->dynamicSpecies.end())
      intelligence = spIt->second.intelligence;
    else
      intelligence = 50u;
  }
  const unsigned denom = std::max(1u, intelligence + strength);
  const unsigned threshold = (100u * strength) / denom;
  const m::Cell targetFine{
      a.finePosition.x + int(a.aimXY > 0 ? a.aimXY : a.width * 16u),
      a.finePosition.y + int(a.aimXY > 0 ? a.aimXY : a.width * 16u),
      a.finePosition.z + (a.aimZ > 0 ? a.aimZ : int(a.height) * 8)};
  const auto dims = c.world.dimensions;
  for (auto &other : c.world.creatures) {
    if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
      continue;
    if (other.ai.type == 0u || other.ai.type == 24u || other.ai.type == 25u ||
        other.ai.type == 26u || m::isWizardKind(other.ai.kind))
      continue;
    if (other.ai.target == int(a.ai.slot) || other.block784 != 0u ||
        other.blockDE3 != 0u)
      continue;
    const unsigned roll = (m::nextRandom(c.native.random) & 0x7fffffffu) % 100u;
    int sight = 8;
    if (const auto osp = p->dynamicSpecies.find(other.ai.type);
        osp != p->dynamicSpecies.end() && osp->second.sight.range > 0)
      sight = osp->second.sight.range;
    const int dxTile = std::abs(game::pe32TorusSignedDelta(
        a.ai.position.x, other.ai.position.x, dims.x));
    const int dyTile = std::abs(game::pe32TorusSignedDelta(
        a.ai.position.y, other.ai.position.y, dims.y));
    if (dxTile > sight || dyTile > sight)
      continue;
    if (c.native.ownerVisibility &&
        !cs::nativePointSight(c, p->native, other.ai.slot, targetFine))
      continue;
    if (roll < threshold) {
      if (commands->target(other, int(a.ai.slot))) {
        // Exact Chaos.exe 0x00514198 (Creature::PulseLureAura): sets +0x784 = 1
        // without modifying +0x788 (which remains 0 from Creature::Init).
        other.block784 = 1u;
      }
    }
  }
}

void Combat::forceOrnithopterLanding(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0051ef60 (Creature::ForceOrnithopterLanding):
  // - G01/G08 (0x0051ef87/0x0051f18e): when already grounded (flying == 0), skip placement
  //   search and run +0x71d (block71d) Ornithopter equip-mode-3 teardown only.
  // - G02/G03 (0x0051efe9/0x0051f04a): when airborne (flying != 0), search nearest valid
  //   ground stand (concentric r=0..5 with downward gravity drop, 0x4f5230) and verify
  //   direct flight reachability (0x517db0 / geometry.line).
  // - G04/G07 (0x0051f070/0x0051f132): if a distant reachable ground tile exists, issue
  //   MoveTo (commands->move); if still in idle behavior 1 afterward, re-probe ground stand
  //   to update flying (+0x108), else latch block71c = 1.
  // - G05/G06 (0x0051f07c/0x0051f0d3): otherwise run +0x71d teardown if set, clear
  //   block71c = 0, reset species 27 (Hermes) via commands->reset, or record landingKind = z,
  //   clear combat/order flags (+0xb8b/+0xde3/+0x962/+0x963/+0x164), and enter behavior 16.
  if (!a.ai.active || !a.ai.health)
    return;
  auto &mt = c.maintenance.at(a.ai.slot);
  auto &exec = c.execution.at(a.ai.slot);

  auto teardownOrnithopter71d = [&]() {
    if (mt.block71d == 0u)
      return;
    a.flag104 = 0u;
    mt.flight809 = 0u;
    a.protection8c9 = 0u;
    if (a.animationKind == 3u)
      a.animationKind = 0u;
    clearActiveTargetedSpellEffects(c, a.ai.slot, 84u);
    if (a.mode == 3u) {
      a.mode = 0u;
      a.form = 0u;
    }
    mt.block71d = 0u;
    exec.dirtyValue = 1u;
  };

  // G01 / G08: already grounded (+0x108 == 0) -> teardown +0x71d only, no placement search.
  if (a.ai.flying == 0u) {
    teardownOrnithopter71d();
    return;
  }

  const unsigned savedFlag104 = a.flag104;
  const auto d = c.world.dimensions;
  std::optional<m::Cell> landingTarget;
  if (d.x > 0 && d.y > 0 && d.z > 0) {
    a.flag104 = 0u;
    cs::NativeCreatureGeometry g(c, p->native);
    auto tryGroundColumn = [&](int cx, int cy) -> std::optional<m::Cell> {
      const int nx = r::normalize_coordinate(cx, d.x);
      const int ny = r::normalize_coordinate(cy, d.y);
      const int baseZ = std::clamp(a.ai.position.z, 0, d.z - 1);
      for (int dz : {0, 1, -1, 2, -2, 3, -3}) {
        int z = baseZ + dz;
        if (z < 0 || z >= d.z)
          continue;
        if (!g.legal(a, {nx, ny, z}))
          continue;
        // Downward gravity settle (0x004f5665) onto supported ground stand.
        while (z > 0 && !g.ground(a, {nx, ny, z}) && g.legal(a, {nx, ny, z - 1}))
          --z;
        if (g.ground(a, {nx, ny, z}))
          return m::Cell{nx, ny, z};
      }
      return std::nullopt;
    };
    for (int rad = 0; rad <= 5 && !landingTarget; ++rad) {
      for (int dy = -rad; dy <= rad && !landingTarget; ++dy) {
        for (int dx = -rad; dx <= rad && !landingTarget; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != rad)
            continue;
          landingTarget = tryGroundColumn(a.ai.position.x + dx, a.ai.position.y + dy);
        }
      }
    }
    a.flag104 = savedFlag104;

    // G03 (0x0051f04a): verify direct flight reachability (0x517db0) to distant landing stand.
    if (landingTarget && !(*landingTarget == a.ai.position)) {
      const unsigned savedFlyCap = a.flag104;
      a.flag104 = 1u;
      cs::NativeCreatureGeometry gAir(c, p->native);
      const bool reachable = gAir.line(a, a.ai.position, *landingTarget);
      a.flag104 = savedFlyCap;
      if (!reachable)
        landingTarget.reset();
    }
  }

  // G04 / G07 (0x0051f070 / 0x0051f132): reachable distant ground tile -> MoveTo.
  if (landingTarget && !(*landingTarget == a.ai.position) && commands) {
    commands->move(a, *landingTarget);
    if (a.ai.behavior == 1u) {
      cs::NativeCreatureGeometry gNow(c, p->native);
      a.ai.flying = gNow.ground(a, a.ai.position) ? 0u : 1u;
    } else {
      a.block71c = 1u;
    }
    return;
  }

  // G04 / G05 / G06 (0x0051f07c..0x0051f0e3): immediate forced drop / Hermes reset.
  teardownOrnithopter71d();
  a.block71c = 0u;
  if (a.ai.type == 27u) {
    if (commands)
      commands->reset(a);
    return;
  }
  c.movement.at(a.ai.slot).landingKind = unsigned(std::max(0, a.ai.position.z));
  a.ai.marker = 0u;
  a.blockDE3 = 0u;
  exec.block962 = 0u;
  exec.block963 = 0u;
  a.ai.engaged = 0u;
  exec.dirtyValue = 1u;
  if (commands)
    commands->transition(a, 16u);
}

void Combat::releaseUpkeepContribution(const m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0050d695..0x0050d6f8 (deathBehavior gateFC upkeep credit):
  // credit owner movement/upkeep contribution using manaPerPulse / manaGenDelay.
  if (!c.native.ownerPlanner || !c.native.ownerPlanner->grouped ||
      !c.native.ownerPlanner->grouped->replanning ||
      !c.native.ownerPlanner->grouped->replanning->eventInputs)
    return;
  const float den = float(std::max<std::int32_t>(1, p->pe32StatusTick.manaGenDelay));
  const float ratio = float(std::max<std::int32_t>(0, p->pe32StatusTick.manaPerPulse)) / den;
  const unsigned amount =
      m::contributionAccount(p->taskCredit, a.ai.type, 0, 0, 0, 0, ratio);
  if (amount > 0u)
    cs::creditNativeOwnerMovement(c, a.ai.slot, amount);
}

bool Combat::isEnemyOwner(int owner) const {
  if (owner < 0 || owner >= 8 || c.world.human[unsigned(owner)])
    return false;
  const int refOwner =
      (c.world.localOwner >= 0 && c.world.localOwner < 8) ? c.world.localOwner : 0;
  return c.world.relation[unsigned(refOwner)][unsigned(owner)] == 0;
}

void Combat::count(unsigned i, unsigned n) {
  auto before = get(c.backend, statsOffset(c) + 4 * i);
  need(n <= 0xffffffffu - before, "encounter statistic overflow");
  put(c.backend, statsOffset(c) + 4 * i, before + n);
}

void Combat::aoeDeathBurst(m::AutonomousCreature &a, int power, DamageKind kind) {
  const auto origin = a.ai.position;
  const int attackerOwner = a.ai.owner;
  const unsigned attackerSlot = a.ai.slot;
  remove(a);
  for (auto &other : c.world.creatures) {
    if (!other.ai.active || !other.ai.health || other.ai.slot == attackerSlot)
      continue;
    if (c.world.relation.at(unsigned(attackerOwner))
            .at(unsigned(other.ai.owner)) != 0)
      continue;
    if (m::creatureDistance(origin, other.ai.position, c.world.dimensions) <= 6)
      typedDamage(other, power, kind, attackerOwner, int(attackerSlot), true);
  }
}

void Combat::releaseEffectToken(unsigned token) {
  if (!c.native.wizards || token >= c.native.wizards->effects.size())
    return;
  auto &ef = c.native.wizards->effects[token];
  if (ef.active) {
    ef.active = false;
    ef.extended.reset();
    count(5);
  }
}

void Combat::updateActorColor(unsigned slot, m::MaintenanceColor op, unsigned key) {
  if (slot >= c.world.creatures.size())
    return;
  if (aux->actorColorMasks.size() < c.world.creatures.size())
    aux->actorColorMasks.resize(c.world.creatures.size(), 0u);
  auto &mask = aux->actorColorMasks[slot];
  const std::uint32_t bit = 1u << (key & 31u);
  switch (op) {
  case m::MaintenanceColor::add:
    mask |= bit;
    break;
  case m::MaintenanceColor::remove:
  case m::MaintenanceColor::clear:
    mask &= ~bit;
    break;
  case m::MaintenanceColor::tick:
    // Retain persistent status tints (bits 0..16), clear transient flash bits (>16).
    mask &= 0x1ffffu;
    // Exact Chaos.exe 0x0050a5d0 -> ColorEffect::Tick(Event 9 -> 0x0051e890):
    // Teleport ColorEffect 9 ticks per-creature immediately after s.action(a), so the
    // teleported actor finishes its own action tick first, then teleports and disengages
    // melee attackers (0x005178c0) before higher-slot creatures run their action tick.
    if (c.native.wizards && c.native.wizards->economy.originalRules && commands) {
      auto &s = *c.native.wizards;
      for (auto &ef : s.effects) {
        if (!ef.active || ef.spell != 55u || !ef.extended ||
            ef.extended->kind != cs::NativeExtendedEffectKind::targetedBuff ||
            ef.extended->source != slot || ef.extended->appliedCount == 0u)
          continue;
        auto &ex = *ef.extended;
        if (!ex.resolved) {
          if (ex.pulseCounter > 0u) {
            --ex.pulseCounter;
          } else {
            if (!performTeleport(c, *p, *commands, ex.source, ex.aim)) {
              if (ex.damage > 0 && ex.source < s.admission.resource.size()) {
                for (const auto &ctrl : s.controllers) {
                  if (ctrl.actor == ex.source) {
                    auto &val = s.admission.resource[ex.source];
                    val = game::pe32AddManaFp8(
                        static_cast<std::int32_t>(val),
                        static_cast<std::int32_t>(unsigned(ex.damage) * 256u),
                        ctrl.maximumMana);
                    break;
                  }
                }
              }
            }
            ex.resolved = true;
            ++ex.appliedCount;
            if (ex.hopsRemaining > 0u) {
              // Exact Chaos.exe 0x0054ddab -> 0x0054dba0: top PRINTFX_9 fades
              // back in for 10 ticks, pops to the stacked underneath PRINTFX_9,
              // which then fades out for 10 ticks and fires Event 9 again (+20t).
              ex.pulseCounter = 9u;
            }
          }
        } else if (ex.hopsRemaining > 0u) {
          if (ex.pulseCounter > 0u) {
            --ex.pulseCounter;
          } else {
            --ex.hopsRemaining;
            ex.resolved = false;
            ex.pulseCounter = 9u;
          }
        }
        if (ex.resolved && ex.hopsRemaining == 0u) {
          if (ex.remainingTicks <= 1u || ex.appliedCount >= 2u) {
            ef.active = false;
            ef.extended.reset();
          } else {
            --ex.remainingTicks;
          }
        } else if (ex.remainingTicks > 1u) {
          --ex.remainingTicks;
        }
      }
      // Exact Chaos.exe 0x0050a43c -> ColorEffect::Tick(PRINTFX_8 Unsummon vanish):
      // Unsummon fade-out completes in Phase 6 per-creature slot order so lower-slot
      // creatures vanish and disengage/reset higher-slot peers before those peers run
      // s.action(a) on the same tick.
      for (auto &ef : s.effects) {
        if (!ef.active || ef.spell != 60u || !ef.extended ||
            (ef.extended->kind != cs::NativeExtendedEffectKind::targetedBuff &&
             ef.extended->kind != cs::NativeExtendedEffectKind::targetedDebuff) ||
            !ef.extended->resolved || ef.extended->appliedCount == 0u ||
            ef.extended->target != slot)
          continue;
        auto &ex = *ef.extended;
        if (ex.remainingTicks <= 1u) {
          auto &victim = c.world.creatures.at(slot);
          auto &maint = c.maintenance.at(slot);
          if (maint.status8cd == -1)
            maint.status8cd = 0;
          if (victim.ai.active && victim.ai.health > 0u) {
            victim.ai.health = 0u;
            victim.ai.corpseA = 0u;
            victim.ai.corpseB = 0u;
            victim.ai.action = 0u;
            victim.ai.behavior = 0u;
            remove(victim);
            if (c.native.ownerSources)
              cs::updateNativeWorldPlannerSources(c);
          }
          ef.active = false;
          ef.extended.reset();
        } else {
          --ex.remainingTicks;
        }
      }
    }
    break;
  }
}

void Combat::endLevitate(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x00520e70 (Creature::EndLevitate):
  // Clears levitation timer (+0x798), push locks (+0x723/+0x722), flight flag (+0x104
  // for non-flyers without Ornithopter animationKind==3), and if airborne (+0x108),
  // records fallStartZ (+0xa4 = landingKind), releases melee engagement, and enters
  // behavior 16 (FALLING).
  const unsigned slot = a.ai.slot;
  auto &maint = c.maintenance.at(slot);
  auto &exec = c.execution.at(slot);
  maint.status819 = 0u;
  a.block723 = 0u;
  exec.block722 = 0u;
  const bool canFly =
      a.ai.type < p->native.types.size() && p->native.types[a.ai.type].canFly;
  if (!canFly && a.animationKind != 3u)
    a.flag104 = 0u;
  if (maint.animation7cc != 0u)
    maint.animation7cc = 0u;
  if (a.ai.health == 0u)
    return;
  if (!a.ai.flying) {
    if (a.mode == 0u && commands)
      commands->reset(a);
    return;
  }
  if (a.ai.type == 27u) {
    if (commands)
      commands->reset(a);
    return;
  }
  c.movement.at(slot).landingKind = unsigned(std::max(0, a.ai.position.z));
  a.ai.marker = 0u;
  a.blockDE3 = 0u;
  exec.block962 = 0u;
  exec.block963 = 0u;
  if (a.ai.engaged != 0u) {
    int peerIdx = -1;
    if (a.ai.action == 10u)
      peerIdx = a.ai.target;
    else if (a.ai.action == 20u)
      peerIdx = a.alternateTarget;
    a.ai.engaged = 0u;
    if (peerIdx >= 0 && unsigned(peerIdx) < c.world.creatures.size()) {
      auto &peer = c.world.creatures[unsigned(peerIdx)];
      if (peer.ai.incoming > 0u)
        --peer.ai.incoming;
    }
  }
  exec.dirtyValue = 1u;
  if (commands)
    commands->transition(a, 16u);
}

void Combat::restoreCreatureForm(m::AutonomousCreature &a, unsigned mode) {
  const unsigned slot = a.ai.slot;
  a.mode = mode;
  if (mode == 0u) {
    a.form = 0u;
    auto &maint = c.maintenance.at(slot);
    auto &exec = c.execution.at(slot);
    maint.status821 = 0u;
    maint.status8c5 = 0u;
    maint.flight809 = 0u;
    a.protection8c9 = 0u;
    if (a.animationKind == 1u || a.animationKind == 2u || a.animationKind == 3u)
      a.animationKind = 0u;
    exec.valueScale8ed =
        m::isWizardKind(a.ai.kind) ? p->wizardBaseCombatRating(slot) : 0u;
    const auto spIt = p->dynamicSpecies.find(a.ai.type);
    if (spIt != p->dynamicSpecies.end()) {
      a.rangedDistance = spIt->second.fireRange;
      a.flag104 = spIt->second.canFly ? 1u : 0u;
    } else {
      a.rangedDistance = (a.ai.type < p->native.types.size() &&
                          p->native.types[a.ai.type].rangedRecovery > 0u)
                             ? 8
                             : 0;
      a.flag104 = 0u;
    }
    exec.dirtyValue = 1u;
    if (commands && a.ai.active && a.ai.health > 0u && !a.ai.motion && a.ai.action != 15u)
      commands->action(a, 15u);
  } else {
    c.execution.at(slot).dirtyValue = 1u;
  }
}

void Combat::drainActorMana(m::AutonomousCreature &a, unsigned quantity) {
  if (quantity == 0u || !c.native.wizards)
    return;
  auto &ws = *c.native.wizards;
  unsigned wizSlot = UINT32_MAX;
  if (a.ai.slot < ws.admission.resource.size() && m::isWizardKind(a.ai.kind)) {
    wizSlot = a.ai.slot;
  } else {
    for (const auto &ctrl : ws.controllers) {
      if (ctrl.actor < c.world.creatures.size() &&
          c.world.creatures[ctrl.actor].ai.owner == a.ai.owner &&
          ctrl.actor < ws.admission.resource.size()) {
        wizSlot = ctrl.actor;
        break;
      }
    }
  }
  if (wizSlot == UINT32_MAX)
    return;
  const unsigned delta = quantity * 256u;
  auto &res = ws.admission.resource[wizSlot];
  if (res > 0u) {
    res = res > delta ? (res - delta) : 0u;
    ++ws.manaUses;
    count(5);
  }
}

bool Combat::isCellHazardous(const m::AutonomousCreature &a, m::Cell pt) const {
  const auto d = c.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 0 || pt.z < 0 || pt.z >= d.z)
    return false;
  const unsigned span = std::max(1u, a.width);
  for (unsigned dy = 0; dy < span; ++dy) {
    for (unsigned dx = 0; dx < span; ++dx) {
      const int nx = r::normalize_coordinate(pt.x + int(dx), d.x);
      const int ny = r::normalize_coordinate(pt.y + int(dy), d.y);
      for (int z = pt.z; z >= pt.z - 1; --z) {
        if (z < 0 || z >= d.z)
          continue;
        const auto idx = cellIndex(d, {nx, ny, z});
        if (idx >= c.native.cells.size())
          continue;
        const auto &cell = c.native.cells[idx];
        if ((cell.flags & 0x10u) != 0u)
          return true;
        if (!(c.native.wizards && c.native.wizards->economy.originalRules) &&
            z == pt.z && !a.ai.flying && !a.protection8c9 &&
            cell.kind < p->native.terrain.size() &&
            (p->native.terrain[cell.kind].flags_b0 & 2u) != 0u)
          return true;
      }
    }
  }
  // Exact Chaos.exe 0x00522f50 (Creature::IsCellHazardous):
  // Tests ONLY map cell flags bit 0x10 across the creature's width x width footprint at
  // z and z - 1 (burning SPELL_58 Fire tiles mark 0x10 via markFireCellHazardFlags).
  // Do NOT treat Gooey Blob (33), Storm Lightning anchor (88), or other spell radii as
  // 0x00522f50 fire hazards in originalRules mode.
  if (c.native.wizards && !c.native.wizards->economy.originalRules) {
    const bool undead =
        a.ai.type < p->native.types.size() && p->native.types[a.ai.type].isUndead;
    for (const auto &ef : c.native.wizards->effects) {
      if (!ef.active || !ef.extended)
        continue;
      const auto &ex = *ef.extended;
      if (ex.kind != cs::NativeExtendedEffectKind::persistentZone &&
          ex.kind != cs::NativeExtendedEffectKind::bombardment)
        continue;
      if (ef.spell == 65u && undead)
        continue;
      const bool isHarmfulZone = ex.damage > 0 || ef.spell == 33u || ef.spell == 34u ||
                                 ef.spell == 35u || ef.spell == 58u || ef.spell == 65u ||
                                 ef.spell == 68u || ef.spell == 75u || ef.spell == 76u ||
                                 ef.spell == 77u || ef.spell == 81u || ef.spell == 88u;
      if (!isHarmfulZone)
        continue;
      const int radius = std::max(1, int(ex.radius));
      if (std::abs(pt.z - ex.aim.z) <= 2 &&
          m::creatureDistance(pt, ex.aim, d) <= radius)
        return true;
    }
  }
  return false;
}

bool Combat::threatReachesActor(const m::AutonomousCreature &a,
                        const m::AiThreat &threat) const {
  const auto d = c.world.dimensions;
  if (threat.spell == 70u && c.native.wizards && c.native.wizards->economy.originalRules) {
    // Exact Chaos.exe 0x00519619..0x0051966e (1-2KB #37 G07 Guardian threat avoidance):
    // Uses 0x004e1400 3D fine distance < SPELL[70].Range * 32 (strict <) to
    // (totem.x*32+16, totem.y*32+16, (totem.z+1)*16) without ray-casting into totem voxel.
    int rangeTiles = 10;
    if (p->spellCfg[70u].loaded && p->spellCfg[70u].data1 > 0)
      rangeTiles = p->spellCfg[70u].data1;
    const int ax = a.ai.position.x * 32 + 16;
    const int ay = a.ai.position.y * 32 + 16;
    const int az = (a.ai.position.z + 1) * 16;
    const int tx = threat.position.x * 32 + 16;
    const int ty = threat.position.y * 32 + 16;
    const int tz = (threat.position.z + 1) * 16;
    const int dx = game::pe32TorusSignedDelta(ax, tx, d.x * 32);
    const int dy = game::pe32TorusSignedDelta(ay, ty, d.y * 32);
    const int dz = az - tz;
    const std::int64_t distSq = std::int64_t(dx) * dx + std::int64_t(dy) * dy + std::int64_t(dz) * dz;
    const std::int64_t maxFine = std::int64_t(rangeTiles) * 32;
    return distSq < maxFine * maxFine;
  }
  if (std::abs(a.ai.position.z - threat.position.z) > 3)
    return false;
  int radius = 6;
  if (c.native.wizards) {
    for (const auto &ef : c.native.wizards->effects) {
      if (ef.active && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::totem &&
          ef.spell == threat.spell && ef.extended->aim == threat.position) {
        radius = std::max(radius, int(ef.extended->radius));
        break;
      }
    }
  }
  if (m::creatureDistance(a.ai.position, threat.position, d) > radius)
    return false;
  if (c.native.ownerVisibility) {
    const m::Cell targetFine{threat.position.x * 32 + 16,
                             threat.position.y * 32 + 16,
                             threat.position.z * 16 + 8};
    return cs::nativePointSight(c, p->native, a.ai.slot, targetFine);
  }
  return true;
}

std::int32_t Combat::resolveActorRegion(const m::AutonomousCreature &a) const {
  if (c.native.regions.empty())
    return -1;
  cs::NativeCreatureGeometry geom(c, p->native);
  const auto regQuery = cs::nativeRegionalQuery(geom, a, {a.ai.slot, a.ai.owner, 0, 0});
  const auto regServices = cs::nativeRegionalServices(c, p->native, geom, a);
  const int lookedUp = m::lookupNavigationRegion(
      c.native.regions, a.ai.position, regQuery, c.world.dimensions,
      p->native.boundary, 0, 0, regServices);
  if (lookedUp >= 0)
    return std::int32_t(lookedUp);
  std::int32_t best = -1;
  int bestDist = INT32_MAX;
  for (std::size_t i = 0; i < c.native.regions.size(); ++i) {
    const int dist =
        m::creatureDistance(a.ai.position, c.native.regions[i].position, c.world.dimensions);
    if (dist < bestDist) {
      bestDist = dist;
      best = std::int32_t(i);
    }
  }
  return best;
}

void Combat::orientActorToward(m::AutonomousCreature &a, m::Cell target) {
  const auto d = c.world.dimensions;
  const int dx = r::wrapped_difference(target.x, a.ai.position.x, d.x);
  const int dy = r::wrapped_difference(target.y, a.ai.position.y, d.y);
  if (!dx && !dy)
    return;
  auto &e = c.execution.at(a.ai.slot);
  if (const auto facing =
          cs::nativeFacingFromDelta(dx, dy, p->native.cameraTurn, e.block722 != 0)) {
    c.actions.motion.at(a.ai.slot).direction = facing->direction;
    e.animationFacing = facing->animation;
  }
}

} // namespace mnm::encounter::combat_detail
