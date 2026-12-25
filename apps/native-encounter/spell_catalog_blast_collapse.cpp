#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_doors_traps.hpp"
#include "../../game/simulation/pe32_spell_effects.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../../reconstruction/animation/controller.hpp"
#include "../../reconstruction/combat/melee.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_regional_graph.hpp"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace mnm::encounter::spell_detail {

std::optional<m::Cell> findLegalStandNear(cs::NativeCreatureGeometry &geometry,
                                          const m::AutonomousCreature &probe,
                                          m::Cell center, m::Extent dims,
                                          int maxRadius,
                                          bool wrapEdges) {
  const int maxX = std::max(1, dims.x - int(probe.width));
  const int maxY = std::max(1, dims.y - int(probe.width));
  for (int radius = 0; radius <= maxRadius; ++radius) {
    for (int dy = -radius; dy <= radius; ++dy) {
      for (int dx = -radius; dx <= radius; ++dx) {
        if (std::max(std::abs(dx), std::abs(dy)) != radius)
          continue;
        int nx = center.x + dx;
        int ny = center.y + dy;
        if (wrapEdges) {
          nx = wrapCoord(nx, dims.x);
          ny = wrapCoord(ny, dims.y);
        } else if (nx < 1 || nx > maxX || ny < 1 || ny > maxY) {
          continue;
        }
        // Exact Chaos.exe 0x004f5503..0x004f56ee: probe dz in 0..3 (incl z=0) and
        // apply downward gravity-drop settle onto ground when above open air.
        for (int dz : {0, 1, -1, 2, -2, 3, -3}) {
          int nz = center.z + dz;
          if (nz < 0 || nz >= dims.z)
            continue;
          if (!geometry.legal(probe, {nx, ny, nz}))
            continue;
          while (nz > 0 && !geometry.ground(probe, {nx, ny, nz})) {
            const m::Cell below{nx, ny, nz - 1};
            if (!geometry.legal(probe, below))
              break;
            --nz;
          }
          const m::Cell q{nx, ny, nz};
          if (geometry.legal(probe, q) && geometry.ground(probe, q))
            return q;
        }
      }
    }
  }
  return std::nullopt;
}


void applyAreaDamageWithCallback(
    cs::Continuation &c,
    const std::function<void(m::AutonomousCreature &, int, int, unsigned)> &applyDmg,
    cs::NativeWizardState &s, unsigned source, unsigned owner,
    m::Cell center, unsigned radius, int damage,
    bool affectAllies, bool affectWizards, bool applyBurn,
    bool applyPoison, bool applyFear,
    const Profile *profile) {
  std::optional<game::Pe32BlastWaveGrid> blastWave;
  if (profile != nullptr && damage > 0) {
    blastWave = propagateNativeBlastWave(c, *profile, center, damage, 0, false);
  }
  const auto dims = c.world.dimensions;
  for (auto &a : c.world.creatures) {
    if (!living(a))
      continue;
    if (!affectWizards && m::isWizardKind(a.ai.kind))
      continue;
    if (!affectAllies && isAllied(c, int(owner), a.ai.owner))
      continue;
    if (!withinRadius(a.ai.position, center, radius, c.world.dimensions))
      continue;
    const unsigned slot = a.ai.slot;
    if (isTargetMagicImmune(c, slot))
      continue;
    int effDamage = damage;
    if (blastWave.has_value()) {
      const int dx = game::pe32TorusSignedDelta(a.ai.position.x, center.x, dims.x);
      const int dy = game::pe32TorusSignedDelta(a.ai.position.y, center.y, dims.y);
      const int dz = a.ai.position.z - center.z;
      if (std::abs(dx) <= 9 && std::abs(dy) <= 9 && std::abs(dz) <= 9) {
        effDamage = blastWave->atOffset(dx, dy, dz);
        if (effDamage <= 0)
          continue; // Shielded by solid 3D terrain wall (0x0049F6E0 / 0x0049F7E0).
      }
    }
    if (effDamage > 0) {
      if (!(applyBurn && a.protection8c9 > 0)) {
        applyDmg(a, effDamage, int(owner), source);
        increment(s.impacts);
        notifySpellAttackRetaliation(c, a, source);
      }
    }
    if (!living(a))
      continue;
    auto &maint = c.maintenance.at(slot);
    if (applyBurn && a.protection8c9 == 0) {
      // Exact PE32 finite on-fire timer (+0x744/+0x748/+0x74c); never status78c (Lucifer's Farewell).
      maint.status744 = std::max(maint.status744, 30u);
      maint.status748 = 0u;
      maint.status74c = owner;
    }
    if (applyPoison) {
      maint.status8d5 = std::min(100u, maint.status8d5 + 6u);
      maint.status8d9 = c.native.tick + 4u;
      maint.status8dd = owner;
    }
    if (applyFear && !m::isWizardKind(a.ai.kind)) {
      maint.status780 = std::max(maint.status780, 60u);
    }
  }
  // Exact Chaos.exe 0x004A02E0 -> 0x004EB040 / 0x004EB490 / 0x004EB710
  // destructible terrain blast morphing for explosive fire/blast spells
  // (Super Fireball 62/89, Meteor Shower 34, Creature Explode 90, Lucifer's Farewell 79).
  if (profile != nullptr && damage > 0 && applyBurn) {
    const int terrainFalloff = std::max(1, damage / int(std::max(1u, radius)));
    (void)applyNativeBlastTerrainDamage(c, *profile, center, damage,
                                        terrainFalloff, false);
  }
}

void applyAreaDamage(cs::Continuation &c, const cs::NativeConsequences &fx,
                     cs::NativeWizardState &s, unsigned source, unsigned owner,
                     m::Cell center, unsigned radius, int damage,
                     bool affectAllies, bool affectWizards, bool applyBurn,
                     bool applyPoison, bool applyFear,
                     const Profile *profile) {
  applyAreaDamageWithCallback(c, fx.damage, s, source, owner, center, radius,
                              damage, affectAllies, affectWizards, applyBurn,
                              applyPoison, applyFear, profile);
}

void pushFleeMove(cs::Continuation &c, const Profile &profile,
                  m::OwnedCreatureCommands &commands, m::AutonomousCreature &a,
                  m::Cell awayFrom) {
  if (!living(a) || a.ai.motion || a.block7c || a.block723 || a.block71c)
    return;
  cs::NativeCreatureGeometry geometry(c, profile.native);
  const auto dims = c.world.dimensions;
  const int dx = game::pe32TorusSignedDelta(a.ai.position.x, awayFrom.x, dims.x);
  const int dy = game::pe32TorusSignedDelta(a.ai.position.y, awayFrom.y, dims.y);
  const int stepX = dx == 0 ? 1 : (dx > 0 ? 1 : -1);
  const int stepY = dy == 0 ? 0 : (dy > 0 ? 1 : -1);
  const m::Cell goal = profile.navigationSeal.empty()
                           ? m::Cell{wrapCoord(a.ai.position.x + stepX * 4, dims.x),
                                     wrapCoord(a.ai.position.y + stepY * 4, dims.y),
                                     a.ai.position.z}
                           : m::Cell{std::clamp(a.ai.position.x + stepX * 4, 1,
                                                std::max(1, dims.x - 2)),
                                     std::clamp(a.ai.position.y + stepY * 4, 1,
                                                std::max(1, dims.y - 2)),
                                     a.ai.position.z};
  if (auto stand = findLegalStandNear(geometry, a, goal, dims, 4,
                                      profile.navigationSeal.empty()))
    commands.move(a, *stand);
}

} // namespace mnm::encounter::spell_detail

namespace mnm::encounter {
using namespace spell_detail;

game::Pe32BlastWaveGrid propagateNativeBlastWave(const cs::Continuation &c,
                                                 const Profile &profile,
                                                 cs::model::Cell center,
                                                 int initialPower,
                                                 int falloffPerTile,
                                                 bool ignoreResistance) {
  const auto dims = c.world.dimensions;
  const std::size_t tCount = profile.native.terrain.size();
  std::vector<game::Pe32BlastTerrainAtten> attenTable(tCount);
  std::vector<game::Pe32BlastTerrainRecord> recTable(tCount);
  for (std::size_t i = 0u; i < tCount; ++i) {
    attenTable[i] =
        game::pe32ComputeBlastTerrainAtten(profile.native.terrain[i].unknown_00.data());
    recTable[i] = game::pe32DecodeBlastTerrainRecord(&profile.native.terrain[i]);
  }
  const auto query = [&](std::int32_t wx, std::int32_t wy,
                         std::int32_t wz) -> game::Pe32BlastCellInfo {
    game::Pe32BlastCellInfo info;
    if (wx < 0 || wx >= dims.x || wy < 0 || wy >= dims.y || wz < 0 || wz >= dims.z)
      return info;
    const std::size_t idx =
        (std::size_t(wz) * std::size_t(dims.y) + std::size_t(wy)) * std::size_t(dims.x) +
        std::size_t(wx);
    if (idx >= c.native.cells.size())
      return info;
    const auto &cell = c.native.cells[idx];
    info.blockedFlag0x40 = (cell.flags & 0x4000u) != 0u;
    if (cell.kind < tCount) {
      info.atten = attenTable[cell.kind];
      info.blastResistance = recTable[cell.kind].blastResistance;
      info.destroyedTileId = recTable[cell.kind].destroyedMorphKind;
    }
    return info;
  };
  return game::pe32PropagateBlastWave(
      {center.x, center.y, center.z}, initialPower, falloffPerTile, ignoreResistance,
      dims.x, dims.y, dims.z, query);
}

namespace {
void extinguishFireOnClearedCell(cs::Continuation &c, const Profile &profile,
                                 std::int32_t wx, std::int32_t wy,
                                 std::int32_t wz) {
  if (!c.native.wizards)
    return;
  const auto dims = c.world.dimensions;
  auto clearFlagsAt = [&](int x, int y, int z) {
    if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || x < 0 || x >= dims.x ||
        y < 0 || y >= dims.y || z < 0 || z >= dims.z)
      return;
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
            std::size_t(dims.x) +
        std::size_t(x);
    if (idx < c.native.cells.size() && (c.native.cells[idx].flags & 0x10u) != 0u) {
      c.native.cells[idx].flags &= ~0x10u;
      ++c.native.cellEpoch;
      cs::NativeCreatureGeometry geom(c, profile.native);
      geom.syncEditedCell(idx);
    }
  };
  for (auto &ef : c.native.wizards->effects) {
    if (!ef.active || !ef.extended || ef.spell != 58u)
      continue;
    auto &fex = *ef.extended;
    if (!fex.trailCells.empty()) {
      std::size_t writeIdx = 0u;
      bool removedAny = false;
      for (std::size_t k = 0u; k < fex.trailCells.size(); ++k) {
        const auto &fc = fex.trailCells[k];
        if (fc.x == wx && fc.y == wy && fc.z == wz) {
          removedAny = true;
          continue;
        }
        if (writeIdx != k) {
          fex.trailCells[writeIdx] = fex.trailCells[k];
          if (writeIdx < ef.placement.parameters.size() &&
              k < ef.placement.parameters.size()) {
            ef.placement.parameters[writeIdx] = ef.placement.parameters[k];
          }
        }
        ++writeIdx;
      }
      if (removedAny) {
        fex.trailCells.resize(writeIdx);
        clearFlagsAt(wx, wy, wz);
        clearFlagsAt(wx, wy, wz + 1);
      }
    } else if (fex.aim.x == wx && fex.aim.y == wy &&
               (fex.aim.z == wz || fex.aim.z == wz + 1)) {
      ef.active = false;
      ef.extended.reset();
    }
  }
}
} // namespace

std::size_t applyNativeBlastWaveGridTerrainDamage(
    cs::Continuation &c,
    const Profile &profile,
    const game::Pe32BlastWaveGrid &wave,
    cs::model::OwnedCreatureCommands *commands) {
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 ||
      c.native.cells.empty() || profile.native.terrain.empty()) {
    return 0u;
  }

  const std::size_t tCount = profile.native.terrain.size();
  std::vector<game::Pe32BlastTerrainRecord> terrainRecs(tCount);
  for (std::size_t i = 0u; i < tCount; ++i) {
    terrainRecs[i] = game::pe32DecodeBlastTerrainRecord(&profile.native.terrain[i]);
  }

  cs::NativeCreatureGeometry geometry(c, profile.native);
  const bool repairRegions =
      c.native.present && c.native.regionalMaintenance.has_value() &&
      c.native.route.useRegions && !c.native.regions.empty();

  auto cellIdx = [&](std::int32_t wx, std::int32_t wy, std::int32_t wz) -> std::size_t {
    return (std::size_t(wz) * std::size_t(dims.y) + std::size_t(wy)) *
               std::size_t(dims.x) +
           std::size_t(wx);
  };

  auto getCell = [&](std::int32_t wx, std::int32_t wy,
                     std::int32_t wz) -> game::Pe32BlastMorphCellState {
    game::Pe32BlastMorphCellState st;
    if (wx < 0 || wx >= dims.x || wy < 0 || wy >= dims.y || wz < 0 || wz >= dims.z)
      return st;
    const std::size_t idx = cellIdx(wx, wy, wz);
    if (idx >= c.native.cells.size())
      return st;
    const auto &cell = c.native.cells[idx];
    // Preserve bottom bedrock floor layer z == 0 from turning into bottomless air void.
    if (wz == 0 && cell.kind != 0u && cell.kind < tCount &&
        terrainRecs[cell.kind].destroyedMorphKind == 0u) {
      return st;
    }
    st.kind = cell.kind;
    st.occupant = cell.occupant;
    st.links = cell.links;
    st.flags = cell.flags;
    return st;
  };

  auto setCell = [&](std::int32_t wx, std::int32_t wy, std::int32_t wz,
                     const game::Pe32BlastMorphCellState &updated) {
    const std::size_t idx = cellIdx(wx, wy, wz);
    if (idx >= c.native.cells.size())
      return;
    const m::Cell q{wx, wy, wz};
    std::optional<m::NavigationChangeSignature> beforeSig;
    if (repairRegions) {
      auto services = cs::nativeRegionalGraphServices(c, profile.native, geometry);
      beforeSig = m::navigationChangeSignature(q, services);
    }
    auto &cell = c.native.cells[idx];
    cell.kind = updated.kind;
    cell.flags = updated.flags;
    if (cell.kind != 0u) {
      cell.links &= std::uint16_t(~0x80u);
    } else if (cell.occupant == 0xffffu && !(cell.flags & 0x2000u) &&
               (c.actions.objects.heads.empty() ||
                c.actions.objects.heads.at(idx) == 0xffffu)) {
      cell.links |= 0x80u;
    }
    ++c.native.cellEpoch;
    geometry.syncEditedCell(idx);
    if (repairRegions && beforeSig) {
      auto services = cs::nativeRegionalGraphServices(c, profile.native, geometry);
      const auto afterSig = m::navigationChangeSignature(q, services);
      m::enqueueNavigationRepair(c.native.regions, q,
                                 m::navigationChangeMode(*beforeSig, afterSig),
                                 dims, c.native.regionalMaintenance->state);
    }
  };

  // Exact Chaos.exe 0x004EB1B9 & 0x004EB3F6 (GAP-1K-09):
  // - Blasting a totem-pillar tile [0x14d..0x16e] collapses any active totem in
  //   the column above (0x490260).
  // - Blasting a tile tears down attached totems (0x21) and destroys attached
  //   Fire (0x0e = spell 58) when the tile becomes air.
  game::Pe32BlastEffectCallbacks effectCallbacks;
  auto collapseTotemsAtColumn = [&](std::int32_t wx, std::int32_t wy,
                                    std::int32_t wz, bool includeBaseOnly) -> bool {
    if (!c.native.wizards)
      return false;
    bool collapsed = false;
    for (auto &ef : c.native.wizards->effects) {
      if (!ef.active || !ef.extended)
        continue;
      const bool isTotemSpell =
          ef.extended->kind == cs::NativeExtendedEffectKind::totem ||
          ef.spell == 65u || ef.spell == 69u || ef.spell == 70u ||
          ef.spell == 91u || ef.spell == 92u;
      if (!isTotemSpell)
        continue;
      const auto &ta = ef.extended->aim;
      if (ta.x != wx || ta.y != wy)
        continue;
      const bool matchZ = includeBaseOnly
                              ? (ta.z == wz || ta.z == wz + 1)
                              : (ta.z <= wz && wz <= ta.z + 8);
      if (!matchZ)
        continue;
      setTotemColumnBlocked(c, profile, ta, false, ef.spell);
      ef.active = false;
      ef.extended.reset();
      collapsed = true;
    }
    return collapsed;
  };
  effectCallbacks.collapseTotemColumn = [&](std::int32_t wx, std::int32_t wy,
                                            std::int32_t wz) -> bool {
    return collapseTotemsAtColumn(wx, wy, wz, /*includeBaseOnly=*/false);
  };
  effectCallbacks.onTileDestroyed = [&](std::int32_t wx, std::int32_t wy,
                                        std::int32_t wz, bool becameAir) {
    collapseTotemsAtColumn(wx, wy, wz, /*includeBaseOnly=*/true);
    if (!becameAir)
      return;
    extinguishFireOnClearedCell(c, profile, wx, wy, wz);
  };

  const auto edits = game::pe32ApplyBlastWaveToTerrain(
      wave, dims.x, dims.y, dims.z, terrainRecs, getCell, setCell,
      &effectCallbacks);
  // Exact Chaos.exe 0x004eb040 -> 0x0046f3c0 / 0x004ec8b0: enqueue every cell
  // cleared to air by blast damage onto the persistent CollapseManager deque so
  // non-trap terrain destruction cascades floating collapses and drops/falls.
  std::vector<std::pair<m::Cell, std::uint16_t>> blastCleared;
  for (const auto &ed : edits) {
    if (ed.newKind == 0u && ed.oldKind != 0u) {
      const m::Cell cc{ed.cell.x, ed.cell.y, ed.cell.z};
      enqueueCellCollapse(c, cc);
      blastCleared.emplace_back(cc, ed.oldKind);
    }
  }
  if (!blastCleared.empty())
    triggerUnsupportedDropsAndFalls(c, profile, commands, blastCleared);
  return edits.size();
}

std::size_t applyNativeBlastTerrainDamage(cs::Continuation &c,
                                          const Profile &profile,
                                          cs::model::Cell center,
                                          int initialPower,
                                          int falloffPerTile,
                                          bool ignoreResistance) {
  const auto dims = c.world.dimensions;
  if (initialPower <= 0 || dims.x <= 0 || dims.y <= 0 || dims.z <= 0 ||
      c.native.cells.empty() || profile.native.terrain.empty()) {
    return 0u;
  }
  const auto wave = propagateNativeBlastWave(
      c, profile, center, initialPower, falloffPerTile, ignoreResistance);
  return applyNativeBlastWaveGridTerrainDamage(c, profile, wave, nullptr);
}

bool enqueueCellCollapse(cs::Continuation &c, cs::model::Cell cell) {
  // Exact Chaos.exe 0x0046f4e4..0x0046f5b9 (CollapseManager::TriggerCellCollapse):
  // Deduplicated persistent deque append (returns false if cell already queued).
  if (!c.native.collapseDeque.empty()) {
    for (const auto &existing : c.native.collapseDeque) {
      if (existing == cell)
        return false;
    }
  }
  c.native.collapseDeque.push_back(cell);
  return true;
}

void triggerUnsupportedDropsAndFalls(
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands *commands,
    const std::vector<std::pair<cs::model::Cell, std::uint16_t>> &clearedWithOldKind) {
  // Exact Chaos.exe 0x004ec8b0 (MapCell::TriggerUnsupportedDropsAndFalls):
  // - G01 (0x004ec8e7): inspect z+1 iff oldTile.classification_94 == 0x10 && z+1 < mapZ, else z.
  // - G02 (0x004ec918): record 2x2 overlapping occupant check (cell.flags & 0x2000 or width == 2).
  // - G03 (0x004ec94e): convert static WorldObjects on target cell to EffectType 0x3d.
  // - G04..G06 (0x004ec98c..0x004eca53): check creature support (geom.ground) -> StartFall (beh 16).
  // - G07..G08 (0x004eca69..0x004eca9c): arm gravity (+0x222) on attached effects {14,15,25,26,85}.
  if (clearedWithOldKind.empty())
    return;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const bool wrapToroidal = profile.navigationSeal.empty();

  struct TargetLayerCell {
    m::Cell cell;
    bool scan2x2 = false;
  };
  std::vector<TargetLayerCell> targets;
  targets.reserve(clearedWithOldKind.size());
  for (const auto &[cc, oldKind] : clearedWithOldKind) {
    const bool isFullSolid10 =
        oldKind != 0u && oldKind < profile.native.terrain.size() &&
        profile.native.terrain[oldKind].classification_94 == 0x10;
    const int targetZ = (isFullSolid10 && cc.z + 1 < dims.z) ? (cc.z + 1) : cc.z;
    if (targetZ < 0 || targetZ >= dims.z)
      continue;
    bool has2x2Flag = false;
    const std::size_t tIdx =
        (std::size_t(targetZ) * std::size_t(dims.y) + std::size_t(cc.y)) *
            std::size_t(dims.x) +
        std::size_t(cc.x);
    if (tIdx < c.native.cells.size())
      has2x2Flag = (c.native.cells[tIdx].flags & 0x2000u) != 0u;
    targets.push_back({{cc.x, cc.y, targetZ}, has2x2Flag});
  }

  // G03 (0x004ec94e): convert unsupported static WorldObjects on target cells to EffectType 0x3d.
  if (!c.native.worldObjects.empty() && c.native.wizards) {
    auto &ws = *c.native.wizards;
    auto cellSolidAt = [&](int x, int y, int z) -> bool {
      if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
        return false;
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
          std::size_t(x);
      return idx < c.native.cells.size() && c.native.cells[idx].kind != 0u;
    };
    for (auto &obj : c.native.worldObjects) {
      if (!obj.active)
        continue;
      const bool onTarget = std::any_of(
          targets.begin(), targets.end(),
          [&](const TargetLayerCell &t) { return obj.position == t.cell; });
      if (!onTarget)
        continue;
      if (obj.position.z <= 0 ||
          cellSolidAt(obj.position.x, obj.position.y, obj.position.z) ||
          cellSolidAt(obj.position.x, obj.position.y, obj.position.z - 1)) {
        continue;
      }
      // Reuse existing inactive slot without reallocating ws.effects during active ticks.
      std::size_t chosen = ws.effects.size();
      for (std::size_t slot = 0u; slot < ws.effects.size(); ++slot) {
        if (!ws.effects[slot].active) {
          chosen = slot;
          break;
        }
      }
      const bool hasSlot = chosen < ws.effects.size();
      game::Pe32WorldObjectFallSource src{};
      src.cell = {obj.position.x, obj.position.y, obj.position.z};
      src.objectTypeId = static_cast<std::int32_t>(obj.objectType);
      src.payload6a = static_cast<std::int32_t>(obj.id);
      src.payload6e = static_cast<std::int32_t>(obj.category);
      src.payload72 = static_cast<std::int32_t>(obj.magnitude);
      src.payload76 = static_cast<std::int32_t>(obj.spellGrant);
      const auto params = game::pe32ConvertWorldObjectToFallingEffect3D(src, hasSlot);
      if (!params.spawned)
        break;
      auto &e = ws.effects[chosen];
      const unsigned prevGen = e.generation;
      e = {};
      e.generation = prevGen + 1u;
      if (e.generation == 0u)
        e.generation = 1u;
      e.active = true;
      e.spell = 38u;
      e.movement.candidate = reconstruction::NoCreature;
      e.placement.active = true;
      e.placement.units = {
          static_cast<std::uint32_t>(std::max(0, params.startSubcell.x)),
          static_cast<std::uint32_t>(std::max(0, params.startSubcell.y)),
          static_cast<std::uint32_t>(std::max(0, params.startSubcell.z)),
      };
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      ex.resolved = true;
      ex.source = UINT32_MAX;
      ex.target = UINT32_MAX;
      ex.owner = 0u;
      ex.origin = obj.position;
      ex.aim = obj.position;
      ex.radius = 1u;
      ex.hopsRemaining = params.effectType;
      ex.damage = params.payload6a;
      ex.strength = params.startSubcell.z;
      ex.appliedCount = 0u;
      ex.pulseCounter = 0u;
      ex.pulseInterval = 1u;
      ex.remainingTicks = 256u;
      e.extended = std::move(ex);
      if (params.destroySourceObject)
        obj.active = false;
    }
  }

  // G02 / G04..G06 (0x004ec918..0x004eca5c): single-cell and 2x2 overlapping actor fall check.
  if (commands != nullptr) {
    cs::NativeCreatureGeometry geom(c, profile.native);
    for (auto &a : c.world.creatures) {
      if (!living(a) || a.ai.flying || a.ai.motion || a.ai.behavior == 16u ||
          a.ai.type == 27u)
        continue;
      const int span = std::max(1, int(a.width));
      bool affected = false;
      for (const auto &t : targets) {
        if (a.ai.position.z != t.cell.z)
          continue;
        if (a.ai.position.x == t.cell.x && a.ai.position.y == t.cell.y) {
          affected = true;
          break;
        }
        // 2x2 overlapping-footprint pass (G02: 0x004ec918 -> 0x004ecac4).
        if (span > 1 || t.scan2x2) {
          for (int dy = 0; dy < span && !affected; ++dy) {
            for (int dx = 0; dx < span && !affected; ++dx) {
              const int fx = wrapToroidal
                                 ? wrapCoord(a.ai.position.x + dx, dims.x)
                                 : std::clamp(a.ai.position.x + dx, 0, dims.x - 1);
              const int fy = wrapToroidal
                                 ? wrapCoord(a.ai.position.y + dy, dims.y)
                                 : std::clamp(a.ai.position.y + dy, 0, dims.y - 1);
              if (fx == t.cell.x && fy == t.cell.y)
                affected = true;
            }
          }
          if (affected)
            break;
        }
      }
      if (!affected || geom.ground(a, a.ai.position))
        continue;
      if (a.ai.slot < c.movement.size())
        c.movement[a.ai.slot].landingKind = unsigned(std::max(0, a.ai.position.z));
      a.ai.marker = 0u;
      a.blockDE3 = 0u;
      if (a.ai.slot < c.execution.size()) {
        c.execution[a.ai.slot].block962 = 0u;
        c.execution[a.ai.slot].block963 = 0u;
      }
      a.ai.readiness = 0u;
      if (a.ai.engaged && a.ai.action == 10u && a.ai.target >= 0 &&
          unsigned(a.ai.target) < c.world.creatures.size()) {
        auto &opp = c.world.creatures[unsigned(a.ai.target)];
        a.ai.engaged = 0u;
        if (opp.ai.incoming > 0u)
          --opp.ai.incoming;
      }
      commands->transition(a, 16u);
    }
  }

  // G07 / G08 (0x004eca69..0x004ecab6): arm gravity (+0x222) on attached effects of types
  // {14 (Fire/58), 15, 25, 26 (Gooey Blob/33), 85} via pe32SetEffectGravityArmed222.
  if (c.native.wizards) {
    for (auto &ef : c.native.wizards->effects) {
      if (!ef.active || !ef.extended)
        continue;
      auto &ex = *ef.extended;
      std::uint32_t pe32Type = ef.placement.type;
      if (pe32Type == 0u) {
        if (ef.spell == 58u)
          pe32Type = 14u; // 0x0e Fire
        else if (ef.spell == 33u)
          pe32Type = 26u; // 0x1a Gooey Blob
      }
      const bool gravityEligible =
          (pe32Type == 14u || pe32Type == 15u || pe32Type == 25u ||
           pe32Type == 26u || pe32Type == 85u);
      if (!gravityEligible)
        continue;
      const bool onTarget = std::any_of(
          targets.begin(), targets.end(),
          [&](const TargetLayerCell &t) { return ex.aim == t.cell; });
      if (!onTarget)
        continue;
      game::Pe32EffectPoolSlotMeta meta{};
      meta.active = true;
      meta.effectType = pe32Type;
      meta.gravityArmed222 = static_cast<std::int32_t>(ef.placement.parameters[26]);
      meta.fallSpeed226 = static_cast<std::int32_t>(ef.placement.parameters[27]);
      game::pe32SetEffectGravityArmed222(meta, 1);
      ef.placement.parameters[26] = static_cast<std::uint32_t>(meta.gravityArmed222);
      ef.placement.parameters[27] = static_cast<std::uint32_t>(meta.fallSpeed226);
    }
  }
}

std::size_t drainPendingTerrainCollapses(
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands *commands) {
  if (c.native.collapseDeque.empty())
    return 0u;
  const auto dims = c.world.dimensions;
  std::vector<game::Pe32IntVec3> removedVec;
  removedVec.reserve(c.native.collapseDeque.size());
  for (const auto &rc : c.native.collapseDeque)
    removedVec.push_back({rc.x, rc.y, rc.z});
  c.native.collapseDeque.clear();

  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.native.cells.empty())
    return 0u;
  auto cellKindAt = [&](std::int32_t x, std::int32_t y, std::int32_t z) -> std::uint16_t {
    const std::size_t idx =
        (static_cast<std::size_t>(z) * static_cast<std::size_t>(dims.y) +
         static_cast<std::size_t>(y)) *
            static_cast<std::size_t>(dims.x) +
        static_cast<std::size_t>(x);
    return idx < c.native.cells.size() ? c.native.cells[idx].kind : 0u;
  };
  auto blockMaskAt = [&](std::uint16_t kind) -> const game::Pe32VoxelMask32 * {
    if (kind == 0u || kind >= profile.native.terrain.size())
      return nullptr;
    return reinterpret_cast<const game::Pe32VoxelMask32 *>(
        profile.native.terrain[kind].unknown_00.data());
  };
  auto isAnchored = [&](std::int32_t x, std::int32_t y, std::int32_t z) -> bool {
    if (z == 0)
      return true;
    const std::size_t idx =
        (static_cast<std::size_t>(z) * static_cast<std::size_t>(dims.y) +
         static_cast<std::size_t>(y)) *
            static_cast<std::size_t>(dims.x) +
        static_cast<std::size_t>(x);
    if (idx >= c.native.cells.size())
      return true;
    const auto &cell = c.native.cells[idx];
    if ((cell.flags & 0x4000u) != 0u)
      return true;
    if (cell.kind < profile.native.terrain.size()) {
      std::uint32_t prop9c = 0u;
      std::memcpy(&prop9c,
                  profile.native.terrain[cell.kind].unknown_98.data() + 4,
                  sizeof(prop9c));
      if (prop9c == 0xffu)
        return true;
    }
    return false;
  };
  const auto floatingCells = game::pe32FindFloatingTerrainCollapse(
      removedVec, dims.x, dims.y, dims.z, cellKindAt, blockMaskAt, isAnchored);
  if (floatingCells.empty())
    return 0u;

  const std::uint16_t flagMask =
      static_cast<std::uint16_t>(0x4000u | game::kPe32DoorTileFlagUnlocked |
                                 game::kPe32DoorTileFlagLocked |
                                 game::kPe32MapCellFlagAnimated);
  std::vector<cs::NativeTerrainEdit> floatingEdits;
  std::vector<std::pair<m::Cell, std::uint16_t>> collapsedTiles;
  floatingEdits.reserve(floatingCells.size());
  collapsedTiles.reserve(floatingCells.size());
  for (const auto &fc : floatingCells) {
    const m::Cell tc{fc.x, fc.y, fc.z};
    const std::uint16_t oldKind = cellKindAt(fc.x, fc.y, fc.z);
    if (oldKind == 0u)
      continue;
    floatingEdits.push_back({tc, 0u, flagMask, 0u});
    collapsedTiles.emplace_back(tc, oldKind);
  }
  if (floatingEdits.empty())
    return 0u;
  if (c.native.regionalMaintenance && c.native.route.useRegions) {
    // Exact Chaos.exe 0x004eb8a0 (TerrainCell::ResetToEmpty): route cleared
    // collapse tiles through resetNativeTerrainCells (animated unlink, flag/link masks,
    // mist/effect/object emptiness check for links bit 0x0080, and regional repair enqueue).
    std::vector<m::Cell> resetPositions;
    resetPositions.reserve(floatingEdits.size());
    for (const auto &ed : floatingEdits)
      resetPositions.push_back(ed.position);
    cs::resetNativeTerrainCells(c, profile.native, resetPositions);
  } else {
    cs::NativeCreatureGeometry geom(c, profile.native);
    for (const auto &ed : floatingEdits) {
      const std::size_t idx =
          (std::size_t(ed.position.z) * std::size_t(dims.y) + std::size_t(ed.position.y)) *
              std::size_t(dims.x) +
          std::size_t(ed.position.x);
      if (idx < c.native.cells.size()) {
        c.native.cells[idx].kind = 0u;
        c.native.cells[idx].flags &= static_cast<std::uint16_t>(~ed.flagsMask);
        ++c.native.cellEpoch;
        geom.syncEditedCell(idx);
      }
    }
  }

  // Spawn EffectType 0x17 falling collapsed block effects for each collapsed tile.
  if (c.native.wizards) {
    auto &ws = *c.native.wizards;
    const std::size_t maxSlots = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
    for (const auto &[tc, oldKind] : collapsedTiles) {
      unsigned collapseWeight = 0u;
      if (oldKind < profile.native.terrain.size()) {
        const auto *raw = reinterpret_cast<const std::uint8_t *>(
            &profile.native.terrain[oldKind]);
        std::uint32_t h = 0u;
        std::memcpy(&h, raw + 0x80, 4);
        const unsigned layers = std::min<unsigned>(h << 2, 16u);
        for (unsigned bi = 0u; bi < layers * 8u; ++bi) {
          unsigned byteVal = raw[bi];
          while (byteVal != 0u) {
            collapseWeight += byteVal & 1u;
            byteVal >>= 1u;
          }
        }
      }
      std::size_t chosen = ws.effects.size();
      for (std::size_t slot = 0u; slot < ws.effects.size(); ++slot) {
        if (!ws.effects[slot].active) {
          chosen = slot;
          break;
        }
      }
      if (chosen == ws.effects.size() && ws.effects.size() < maxSlots)
        ws.effects.emplace_back();
      if (chosen >= ws.effects.size())
        break;
      auto &ef = ws.effects[chosen];
      const unsigned prevGen = ef.generation;
      ef = {};
      ef.generation = prevGen + 1u;
      if (ef.generation == 0u)
        ef.generation = 1u;
      ef.active = true;
      ef.spell = 38u;
      ef.movement.candidate = reconstruction::NoCreature;
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      ex.resolved = true;
      ex.source = UINT32_MAX;
      ex.target = UINT32_MAX;
      ex.owner = 0u;
      ex.origin = tc;
      ex.aim = tc;
      ex.radius = 0x17u;
      ex.damage = static_cast<int>(collapseWeight);
      ex.strength = tc.z * 16;
      ex.appliedCount = 0u;
      ex.pulseCounter = 0u;
      ex.pulseInterval = 1u;
      ex.remainingTicks = 256u;
      ef.extended = std::move(ex);
    }
  }

  triggerUnsupportedDropsAndFalls(c, profile, commands, collapsedTiles);
  return collapsedTiles.size();
}

} // namespace mnm::encounter
