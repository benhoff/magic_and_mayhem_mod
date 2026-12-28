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
#include <queue>
#include <stdexcept>
#include <unordered_map>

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
      applyDmg(a, effDamage, int(owner), source);
      increment(s.impacts);
      notifySpellAttackRetaliation(c, a, source);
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
  const bool originalRules =
      c.native.wizards && c.native.wizards->economy.originalRules;
  // Exact Chaos.exe 0x00522970 (Creature::TimedForcedMove): calls MoveTo (0x0050fae0)
  // directly without guarding on a.ai.motion/block7c/block723/block71c; if the creature
  // is mid-step (a.ai.motion != 0), MoveTo defers the flee destination into route renewal.
  if (!living(a) ||
      (!originalRules && (a.ai.motion || a.block7c || a.block723 || a.block71c)))
    return;
  const auto dims = c.world.dimensions;
  const int dx = game::pe32TorusSignedDelta(a.ai.position.x, awayFrom.x, dims.x);
  const int dy = game::pe32TorusSignedDelta(a.ai.position.y, awayFrom.y, dims.y);
  if (originalRules) {
    // Exact Chaos.exe 0x00490bc4..0x00490d08 -> 0x00522970 (Creature::StartFleeMove):
    // Step away by (SPELL[91].Duration >> 1) tiles (3) along signed dx/dy while
    // preserving a.ai.position.z (so flying creatures flee horizontally without
    // diving to ground) and invoke OrderMove(goal) directly.
    const int spellDur =
        (91u < c.native.wizards->spells.size() &&
         c.native.wizards->spells[91u].duration > 0)
            ? c.native.wizards->spells[91u].duration
            : 6;
    const int fleeDist = std::max(1, spellDur >> 1);
    const int stepX = dx == 0 ? 0 : (dx > 0 ? 1 : -1);
    const int stepY = dy == 0 ? 0 : (dy > 0 ? 1 : -1);
    const m::Cell goal = profile.navigationSeal.empty()
                             ? m::Cell{wrapCoord(a.ai.position.x + stepX * fleeDist, dims.x),
                                       wrapCoord(a.ai.position.y + stepY * fleeDist, dims.y),
                                       a.ai.position.z}
                             : m::Cell{std::clamp(a.ai.position.x + stepX * fleeDist, 1,
                                                  std::max(1, dims.x - 2)),
                                       std::clamp(a.ai.position.y + stepY * fleeDist, 1,
                                                  std::max(1, dims.y - 2)),
                                       a.ai.position.z};
    commands.move(a, goal);
    return;
  }
  cs::NativeCreatureGeometry geometry(c, profile.native);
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

namespace {

struct CachedBlastTablesSpell {
  const void *terrainData = nullptr;
  std::size_t terrainSize = 0u;
  std::uint64_t fingerprint = 0u;
  std::uint64_t age = 0u;
  std::vector<game::Pe32BlastTerrainAtten> atten;
  std::vector<game::Pe32BlastTerrainRecord> rec;
};

template <class TerrainVec>
std::uint64_t spellBlastTerrainFingerprint(const TerrainVec &terrain) noexcept {
  std::uint64_t h = 14695981039346656037ull;
  auto mix = [&](std::uint64_t v) noexcept {
    h ^= v;
    h *= 1099511628211ull;
  };
  const std::size_t n = terrain.size();
  mix(n);
  mix(reinterpret_cast<std::uintptr_t>(terrain.data()));
  if (n == 0u)
    return h;
  auto mixRec = [&](std::size_t idx) noexcept {
    const auto &t = terrain[idx];
    for (std::size_t w = 0u; w < 4u; ++w) {
      std::uint64_t word = 0u;
      std::memcpy(&word, t.unknown_00.data() + w * 8u, sizeof(word));
      mix(word);
    }
    const auto rec = game::pe32DecodeBlastTerrainRecord(&t);
    mix(rec.blastResistance);
    mix(rec.destroyedMorphKind);
  };
  for (std::size_t i = 0u; i < n; ++i)
    mixRec(i);
  return h;
}

const CachedBlastTablesSpell &cachedSpellBlastTables(const Profile &profile) {
  constexpr std::size_t kSlots = 4u;
  thread_local std::array<CachedBlastTablesSpell, kSlots> cache{};
  thread_local std::uint64_t clock = 0u;
  const auto &terrain = profile.native.terrain;
  const void *data = terrain.data();
  const std::size_t count = terrain.size();
  const std::uint64_t fp = spellBlastTerrainFingerprint(terrain);
  std::size_t victim = 0u;
  std::uint64_t oldest = std::numeric_limits<std::uint64_t>::max();
  for (std::size_t i = 0u; i < kSlots; ++i) {
    if (cache[i].terrainData == data && cache[i].terrainSize == count &&
        cache[i].fingerprint == fp) {
      cache[i].age = ++clock;
      return cache[i];
    }
    if (cache[i].age < oldest) {
      oldest = cache[i].age;
      victim = i;
    }
  }
  auto &slot = cache[victim];
  slot.terrainData = data;
  slot.terrainSize = count;
  slot.fingerprint = fp;
  slot.age = ++clock;
  slot.atten.resize(count);
  slot.rec.resize(count);
  for (std::size_t i = 0u; i < count; ++i) {
    slot.atten[i] =
        game::pe32ComputeBlastTerrainAtten(terrain[i].unknown_00.data());
    slot.rec[i] = game::pe32DecodeBlastTerrainRecord(&terrain[i]);
  }
  return slot;
}

} // namespace

game::Pe32BlastWaveGrid propagateNativeBlastWave(const cs::Continuation &c,
                                                 const Profile &profile,
                                                 cs::model::Cell center,
                                                 int initialPower,
                                                 int falloffPerTile,
                                                 bool ignoreResistance) {
  const auto dims = c.world.dimensions;
  const auto &tables = cachedSpellBlastTables(profile);
  using CellT = std::decay_t<decltype(c.native.cells[0])>;
  game::Pe32BlastDirectGridView view;
  view.cellsData = c.native.cells.data();
  view.cellCount = c.native.cells.size();
  view.cellStride = sizeof(CellT);
  view.kindOffset = offsetof(CellT, kind);
  view.flagsOffset = offsetof(CellT, flags);
  view.atten = tables.atten.data();
  view.rec = tables.rec.data();
  view.terrainCount = tables.atten.size();
  return game::pe32PropagateBlastWaveDirect(
      {center.x, center.y, center.z}, initialPower, falloffPerTile, ignoreResistance,
      dims.x, dims.y, dims.z, view);
}

namespace {
void extinguishFireOnClearedCell(cs::Continuation &c, const Profile &profile,
                                 std::int32_t wx, std::int32_t wy,
                                 std::int32_t wz, bool clearFlags) {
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
      if (&ef == gActiveTickingFireCluster) {
        bool removedAny = false;
        for (std::size_t k = 0u; k < fex.trailCells.size(); ++k) {
          const auto &fc = fex.trailCells[k];
          if (fc.x == wx && fc.y == wy && fc.z == wz) {
            cancelFireTileAt(ef, k);
            removedAny = true;
          }
        }
        if (removedAny && clearFlags) {
          clearFlagsAt(wx, wy, wz);
          clearFlagsAt(wx, wy, wz + 1);
        }
        continue;
      }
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
          setFireTileMetaAt(ef, writeIdx, fireTileMetaAt(ef, k));
          setFireTileBirthTickAt(ef, writeIdx, fireTileBirthTickAt(ef, k));
        }
        ++writeIdx;
      }
      if (removedAny) {
        fex.trailCells.resize(writeIdx);
        resizeFireTileMeta(ef, writeIdx);
        if (clearFlags) {
          clearFlagsAt(wx, wy, wz);
          clearFlagsAt(wx, wy, wz + 1);
        }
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
    // Exact Chaos.exe 0x004eb41f..0x004eb43e -> 0x004943f0: MapCell::ApplyBlastDamage
    // inspects ONLY cell.effectHead. If an earlier persistent effect (such as ET 49
    // from Tangle Vine at 0x0049275d) occupies cell.effectHead, appended ET 14 Fire
    // is NOT destroyed. Otherwise blasting a burning tile to air destroys attached
    // ET 14 Fire directly WITHOUT clearing cell flag 0x10.
    const bool originalRules =
        c.native.wizards && c.native.wizards->economy.originalRules;
    bool shieldedByEt49Head = false;
    if (originalRules) {
      const m::Cell cellPos{wx, wy, wz};
      const auto &heads = c.native.wizards->vineEntangleHeadCells;
      shieldedByEt49Head =
          std::find(heads.begin(), heads.end(), cellPos) != heads.end();
    }
    if (!shieldedByEt49Head)
      extinguishFireOnClearedCell(c, profile, wx, wy, wz, !originalRules);
  };

  const auto edits = game::pe32ApplyBlastWaveToTerrain(
      wave, dims.x, dims.y, dims.z, terrainRecs, getCell, setCell,
      &effectCallbacks);
  // Exact Chaos.exe 0x004eb040 -> 0x004eb333 (0x472b30) / 0x004ec8b0:
  // enqueue EVERY blast-mutated cell onto the persistent CollapseManager deque
  // (non-air indestructible morphs still consume a pop slot, matching 0x46f6a0),
  // and trigger unsupported drops/falls for cells cleared to air.
  std::vector<std::pair<m::Cell, std::uint16_t>> blastCleared;
  for (const auto &ed : edits) {
    const m::Cell cc{ed.cell.x, ed.cell.y, ed.cell.z};
    if (ed.newKind != ed.oldKind)
      (void)enqueueCellCollapse(c, cc);
    if (ed.newKind == 0u && ed.oldKind != 0u)
      blastCleared.emplace_back(cc, ed.oldKind);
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
  if (c.native.collapseDeque.size() >= 8192u)
    return false;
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
      // Exact Chaos.exe 0x004ec9ef -> 0x004f4900: actors with flag104 != 0
      // (inherent flyers canFly or active Levitate) bypass support checks and never fall.
      if (!living(a) || a.ai.flying || a.flag104 != 0u || a.ai.motion ||
          a.ai.behavior == 16u || a.ai.type == 27u)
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
    auto &ws = *c.native.wizards;
    for (unsigned ei = 0u; ei < ws.effects.size(); ++ei) {
      auto &ef = ws.effects[ei];
      if (!ef.active || !ef.extended)
        continue;
      auto &ex = *ef.extended;
      if (ef.spell == 58u && ex.hopsRemaining == 64u && !ex.trailCells.empty()) {
        for (std::size_t k = 0u; k < ex.trailCells.size(); ++k) {
          const auto &fc = ex.trailCells[k];
          const bool onTarget = std::any_of(
              targets.begin(), targets.end(),
              [&](const TargetLayerCell &t) { return fc == t.cell; });
          if (!onTarget)
            continue;
          const std::uint64_t fKey =
              (std::uint64_t(ei & 0xffu) << 40u) |
              (std::uint64_t(ef.generation & 0xffffu) << 24u) |
              (std::uint64_t(fc.x & 0xff) << 16u) |
              (std::uint64_t(fc.y & 0xff) << 8u) |
              std::uint64_t(fc.z & 0xff);
          // Exact Chaos.exe slot order: if this Fire tile was allocated ABOVE an
          // active large BlastWave (birthTick > lease.startTick), it ticks AFTER
          // the collapsing ET 45 on c.native.tick (consuming steps=0 today).
          unsigned initSteps = 0u;
          if (ws.economy.originalRules) {
            const unsigned birthTick = fireTileBirthTickAt(ef, k);
            for (const auto &lease : ws.blastPoolLeases) {
              if (lease.admitted >= 512u && birthTick != UINT32_MAX &&
                  birthTick > lease.startTick &&
                  c.native.tick >= lease.startTick) {
                initSteps = 1u;
                break;
              }
            }
          }
          ws.fallingFireTiles.try_emplace(fKey, fc.z * 16, initSteps);
        }
        continue;
      }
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
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.native.cells.empty()) {
    c.native.collapseDeque.clear();
    return 0u;
  }

  // Exact Chaos.exe 0x0046f6a0..0x0046fb39 (CollapseManager::Update):
  // - Persistent FIFO deque processed with per-tick budgets:
  //     nodeBudget = 0x400 (1024), loop stops when nodeBudget < 0x200 (512)
  //     maxPops    = 0x40  (64)
  // - 6-face neighbor tables at 0x005c5d58 / 0x005c70c0:
  //     dirs:    (-1,0,0), (+1,0,0), (0,-1,0), (0,+1,0), (0,0,-1), (0,0,+1)
  //     linkBit: 0x2000,   0x0800,   0x0400,   0x1000,   0x0200,   0x0100
  //     oppBit:  0x0800,   0x2000,   0x1000,   0x0400,   0x0100,   0x0200
  //     cost:    2,        2,        2,        2,        1,        3
  static constexpr int kDx[6] = {-1, 1, 0, 0, 0, 0};
  static constexpr int kDy[6] = {0, 0, -1, 1, 0, 0};
  static constexpr int kDz[6] = {0, 0, 0, 0, -1, 1};
  static constexpr std::uint16_t kLinkBit[6] = {0x2000u, 0x0800u, 0x0400u,
                                                0x1000u, 0x0200u, 0x0100u};
  static constexpr std::uint16_t kOppBit[6] = {0x0800u, 0x2000u, 0x1000u,
                                               0x0400u, 0x0100u, 0x0200u};
  static constexpr int kStepCost[6] = {2, 2, 2, 2, 1, 3};
  static constexpr std::uint16_t kAllLinkBits = 0x3f00u;

  const auto terrainCount = profile.native.terrain.size();
  const auto cellIdx = [&](int x, int y, int z) -> std::size_t {
    return (static_cast<std::size_t>(z) * static_cast<std::size_t>(dims.y) +
            static_cast<std::size_t>(y)) *
               static_cast<std::size_t>(dims.x) +
           static_cast<std::size_t>(x);
  };
  const auto cellKindAt = [&](std::int32_t x, std::int32_t y,
                              std::int32_t z) -> std::uint16_t {
    if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
      return 0u;
    const std::size_t idx = cellIdx(x, y, z);
    return idx < c.native.cells.size() ? c.native.cells[idx].kind : 0u;
  };
  const auto blockMaskAt = [&](std::uint16_t kind) -> const game::Pe32VoxelMask32 * {
    if (kind == 0u || kind >= terrainCount)
      return nullptr;
    return reinterpret_cast<const game::Pe32VoxelMask32 *>(
        profile.native.terrain[kind].unknown_00.data());
  };

  // Exact Chaos.exe 0x00472e30 (IsTileIndestructible): walks morphA4 chain.
  const auto isTileIndestructible = [&](std::uint16_t kind) -> bool {
    std::uint32_t cur = kind;
    for (int step = 0; step < 16; ++step) {
      if (cur == 0u || cur >= terrainCount)
        return false;
      const auto &td = profile.native.terrain[cur];
      std::uint32_t blastRes = 0u;
      std::uint32_t morphA4 = 0u;
      std::memcpy(&blastRes, td.unknown_98.data() + 4, sizeof(blastRes));
      std::memcpy(&morphA4, td.unknown_98.data() + 12, sizeof(morphA4));
      if (blastRes == 0xffu)
        return true;
      if (morphA4 == 0u)
        return false;
      if (morphA4 == cur)
        return true;
      cur = morphA4;
    }
    return true;
  };

  // Exact Chaos.exe 0x0046f2f0 (CollapseManager::IsAnchoredCell).
  const auto isAnchoredCell = [&](int x, int y, int z) -> bool {
    if (z <= 0)
      return true;
    const std::size_t idx = cellIdx(x, y, z);
    if (idx >= c.native.cells.size())
      return true;
    const auto &cell = c.native.cells[idx];
    if ((cell.flags & 0x4000u) != 0u)
      return true;
    if (cell.kind == 0u)
      return false;
    return isTileIndestructible(cell.kind);
  };

  const std::uint16_t flagMask =
      static_cast<std::uint16_t>(0x4000u | game::kPe32DoorTileFlagUnlocked |
                                 game::kPe32DoorTileFlagLocked |
                                 game::kPe32MapCellFlagAnimated);
  std::vector<std::pair<m::Cell, std::uint16_t>> collapsedTiles;

  // Exact Chaos.exe 0x0046f3c0 (CollapseManager::CollapseCell):
  // spawn falling ET 0x17 block, reset terrain cell to empty (0x4eb8a0),
  // trigger unsupported drops/falls (0x4ec8b0), and push cleared cell back onto deque.
  auto collapseSingleCell = [&](const m::Cell &tc) {
    const std::size_t idx = cellIdx(tc.x, tc.y, tc.z);
    if (idx >= c.native.cells.size())
      return;
    const std::uint16_t oldKind = c.native.cells[idx].kind;
    if (oldKind == 0u)
      return;

    if (c.native.wizards) {
      auto &ws = *c.native.wizards;
      const std::size_t maxSlots = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
      unsigned collapseWeight = 0u;
      if (oldKind < terrainCount) {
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
      const bool poolHasRoom =
          !ws.economy.originalRules ||
          pe32DynamicEffectPoolUsed(ws, c.native.tick, &c) < 1875u;
      std::size_t chosen = ws.effects.size();
      if (poolHasRoom) {
        for (std::size_t slot = 0u; slot < ws.effects.size(); ++slot) {
          if (!ws.effects[slot].active &&
              (!ws.economy.originalRules || !isPe32EffectSlotBusy(c, unsigned(slot)))) {
            chosen = slot;
            break;
          }
        }
        if (chosen == ws.effects.size() && ws.effects.size() < maxSlots)
          ws.effects.emplace_back();
      }
      if (poolHasRoom && chosen < ws.effects.size()) {
        const unsigned fireOrd = allocatePe32FireClusterOrd(ws, c.native.tick, 2u);
        auto &ef = ws.effects[chosen];
        const unsigned prevGen = ef.generation;
        ef = {};
        ef.generation = prevGen + 1u;
        if (ef.generation == 0u)
          ef.generation = 1u;
        ef.active = true;
        ef.spell = 38u;
        ef.placement.type = 23u;
        ef.placement.parameters[0] = oldKind;
        ef.movement.candidate = reconstruction::NoCreature;
        ef.placement.parameters[kPe32FireClusterOrdParam] = fireOrd;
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

    if (c.native.regionalMaintenance && c.native.route.useRegions) {
      cs::resetNativeTerrainCells(c, profile.native, {tc});
    } else {
      cs::NativeCreatureGeometry geom(c, profile.native);
      c.native.cells[idx].kind = 0u;
      c.native.cells[idx].flags &= static_cast<std::uint16_t>(~flagMask);
      ++c.native.cellEpoch;
      geom.syncEditedCell(idx);
    }

    collapsedTiles.emplace_back(tc, oldKind);
    triggerUnsupportedDropsAndFalls(c, profile, commands, {{tc, oldKind}});
    (void)enqueueCellCollapse(c, tc);
  };

  int nodeBudget = 0x400; // 1024
  int maxPops = 0x40;     // 64
  while (!c.native.collapseDeque.empty() && maxPops > 0 && nodeBudget >= 0x200) {
    const m::Cell p = c.native.collapseDeque.front();
    c.native.collapseDeque.erase(c.native.collapseDeque.begin());
    --maxPops;
    if (p.x < 0 || p.x >= dims.x || p.y < 0 || p.y >= dims.y ||
        p.z < 0 || p.z >= dims.z) {
      continue;
    }
    auto &pCell = c.native.cells[cellIdx(p.x, p.y, p.z)];
    if (pCell.kind == 0u) {
      // Exact 0x0046f93e..0x0046fb25: popped air cell enqueues linked collapsible neighbors.
      for (int d = 0; d < 6; ++d) {
        const int nz = p.z + kDz[d];
        if (nz < 0 || nz >= dims.z)
          continue;
        const int nx = wrapCoord(p.x + kDx[d], dims.x);
        const int ny = wrapCoord(p.y + kDy[d], dims.y);
        const auto &nbCell = c.native.cells[cellIdx(nx, ny, nz)];
        if (nbCell.kind == 0u || isTileIndestructible(nbCell.kind))
          continue;
        if ((nbCell.links & kAllLinkBits) != 0u &&
            (nbCell.links & kOppBit[d]) == 0u) {
          continue;
        }
        (void)enqueueCellCollapse(c, {nx, ny, nz});
      }
      continue;
    }

    // Exact 0x0046f7a5..0x0046f7fe: skip bedrock or indestructible cells.
    if (p.z <= 0 || isTileIndestructible(pCell.kind))
      continue;

    // Exact 0x0046f800..0x0046f864: validate structural face links via voxel contact.
    bool hasContact = false;
    for (int d = 0; d < 6; ++d) {
      if ((pCell.links & kLinkBit[d]) == 0u)
        continue;
      const int nz = p.z + kDz[d];
      int ct = 0;
      if (nz >= 0 && nz < dims.z) {
        const int nx = wrapCoord(p.x + kDx[d], dims.x);
        const int ny = wrapCoord(p.y + kDy[d], dims.y);
        const auto nbKind = cellKindAt(nx, ny, nz);
        if (nbKind != 0u) {
          const auto *m1 = blockMaskAt(pCell.kind);
          const auto *m2 = blockMaskAt(nbKind);
          if (m1 && m2)
            ct = game::pe32CountVoxelFaceContact(*m1, *m2, kDx[d], kDy[d], kDz[d]);
        }
      }
      if (ct < 1) {
        pCell.links &= static_cast<std::uint16_t>(~kLinkBit[d]);
      } else {
        hasContact = true;
      }
    }
    if (!hasContact) {
      collapseSingleCell(p);
      continue;
    }

    // Exact 0x0046f86a..0x0046f92a -> 0x0042ed60 -> 0x004ebae0:
    // Bounded Dijkstra search along structural links (0x5c7108, cost {2,2,2,2,1,3})
    // looking for any anchored cell (0x0046f2f0).
    int searchBudget = 0x200; // 512
    nodeBudget -= searchBudget;

    struct QueueEntry {
      int cost = 0;
      std::uint32_t seq = 0u;
      std::size_t idx = 0u;
      int x = 0, y = 0, z = 0;
      bool operator>(const QueueEntry &o) const {
        return cost != o.cost ? (cost > o.cost) : (seq > o.seq);
      }
    };
    std::priority_queue<QueueEntry, std::vector<QueueEntry>, std::greater<QueueEntry>> pq;
    std::unordered_map<std::size_t, int> bestCost;
    bestCost.reserve(64u);
    std::uint32_t pushSeq = 0u;
    const std::size_t startIdx = cellIdx(p.x, p.y, p.z);
    bestCost.emplace(startIdx, 0);
    pq.push({0, pushSeq++, startIdx, p.x, p.y, p.z});

    int bestGoalCost = isAnchoredCell(p.x, p.y, p.z) ? 0 : INT_MAX;
    bool anchored = (bestGoalCost == 0);
    while (!anchored && !pq.empty() && searchBudget > 0) {
      const auto cur = pq.top();
      pq.pop();
      const auto it = bestCost.find(cur.idx);
      if (it == bestCost.end() || cur.cost > it->second)
        continue;
      // Exact Chaos.exe 0x0042ee80..0x0042ee8c: stop as soon as top.cost >= bestGoalCost
      // without expanding equal-cost unanchored nodes (preserving searchBudget).
      if (cur.cost >= bestGoalCost) {
        anchored = true;
        break;
      }
      --searchBudget;
      const auto &curCell = c.native.cells[cur.idx];
      for (int d = 0; d < 6; ++d) {
        if ((curCell.links & kLinkBit[d]) == 0u)
          continue;
        const int nz = cur.z + kDz[d];
        if (nz < 0 || nz >= dims.z)
          continue;
        const int nx = wrapCoord(cur.x + kDx[d], dims.x);
        const int ny = wrapCoord(cur.y + kDy[d], dims.y);
        const std::size_t nIdx = cellIdx(nx, ny, nz);
        if (c.native.cells[nIdx].kind == 0u)
          continue;
        const int nc = cur.cost + kStepCost[d];
        auto [nit, inserted] = bestCost.emplace(nIdx, nc);
        if (inserted || nc < nit->second) {
          nit->second = nc;
          pq.push({nc, pushSeq++, nIdx, nx, ny, nz});
          // Exact Chaos.exe 0x0042f058..0x0042f083: evaluate goal predicate on push.
          if (nc < bestGoalCost && isAnchoredCell(nx, ny, nz))
            bestGoalCost = nc;
        }
      }
    }
    if (!anchored && bestGoalCost < INT_MAX &&
        (pq.empty() || pq.top().cost >= bestGoalCost)) {
      anchored = true;
    }
    nodeBudget += searchBudget;
    if (!anchored)
      collapseSingleCell(p);
  }
  return collapsedTiles.size();
}

} // namespace mnm::encounter
