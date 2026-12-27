#include "campaign_mission_internal.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include "../../reconstruction/rendering/effect_placement.hpp"
#include "../../reconstruction/rendering/effect_trajectory_initializer.hpp"
#include "../command-session/native_geometry.hpp"
#include "spell_catalog.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace mnm::encounter {
using namespace mission_detail;
namespace {

void spawnCollapsedTerrainBlockEffects(
    cs::Continuation &c, const Profile &profile,
    const std::vector<std::pair<cs::model::Cell, std::uint16_t>> &collapsedTiles) {
  if (collapsedTiles.empty() || !c.native.wizards)
    return;
  // Exact Chaos.exe 0x0046f3c0 -> 0x0046f49f (EffectType 0x17 falling collapsed tile):
  // spawn one falling-block effect per collapsed non-empty tile with exact 0x004e1190
  // voxel collapse weight so 0x00488bd0 / 0x0049a240 crushes creatures underneath.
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
    for (std::size_t slot = 0; slot < ws.effects.size(); ++slot) {
      if (!ws.effects[slot].active) {
        chosen = slot;
        break;
      }
    }
    if (chosen == ws.effects.size() && ws.effects.size() < maxSlots)
      ws.effects.emplace_back();
    if (chosen >= ws.effects.size())
      break;
    auto &e = ws.effects[chosen];
    const unsigned prevGen = e.generation;
    e = {};
    e.generation = prevGen + 1u;
    if (e.generation == 0u)
      e.generation = 1u;
    e.active = true;
    e.spell = 38u; // Terrain catalog ID (Bury) for EffectType 0x17 falling tile
    e.movement.candidate = reconstruction::NoCreature;

    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
    ex.resolved = true;
    ex.source = UINT32_MAX;
    ex.target = UINT32_MAX;
    ex.owner = 0u;
    ex.origin = tc;
    ex.aim = tc;
    ex.radius = 0x17u; // Tag: Chaos.exe EffectType 0x17 falling collapsed block
    ex.damage = static_cast<int>(collapseWeight);
    ex.strength = tc.z * 16; // Exact fineZ (z << 4)
    ex.appliedCount = 0u;    // +0x222 gravityArmed (armed on first tick)
    ex.pulseCounter = 0u;    // +0x226 fallSpeed (0, 1, 2, ...)
    ex.pulseInterval = 1u;
    ex.remainingTicks = 256u;
    e.extended = std::move(ex);
  }
}

// Statue/wall-mounted TrapSpell emitters (e.g. Medieval/REGION15 MM03 Fire Gen 3)
// can sit inside a solid terrain block or solid subcell bitmask, causing instant
// step-1 terrain self-collision. Lift above or step out toward the target cell
// until the initial tick trajectory clears solid terrain.
void adjustTrapLaunchClearance(const cs::Continuation &c, const Profile &profile,
                               cs::model::Cell &srcCell,
                               cs::model::Cell targetCell, bool isWizardFireball,
                               game::Pe32PixelCoord3D &srcPx,
                               const game::Pe32PixelCoord3D &tgtPx,
                               int &launchZ, int aimZ, int maxFineZ) {
  const auto dims = c.world.dimensions;
  const unsigned w = static_cast<unsigned>(dims.x);
  const unsigned h = static_cast<unsigned>(dims.y);
  const unsigned l = static_cast<unsigned>(dims.z);
  const auto cellBlockedAt = [&](unsigned cx, unsigned cy, unsigned cz) -> bool {
    if (cx >= w || cy >= h || cz >= l)
      return true;
    const std::size_t idx = (std::size_t(cz) * h + cy) * w + cx;
    return idx >= c.native.cells.size() || (c.native.cells[idx].flags & 0x4000u) != 0u;
  };
  const auto subcellSolid = [&](unsigned terrainKind, unsigned fx, unsigned fy,
                                unsigned fz) -> bool {
    if (terrainKind >= profile.native.terrain.size())
      return true;
    const unsigned lx = (fx >> 2) & 7u;
    const unsigned ly = (fy >> 2) & 7u;
    const unsigned lz = (fz >> 2) & 3u;
    const auto byte = std::to_integer<std::uint8_t>(
        profile.native.terrain[terrainKind].unknown_00[ly + lz * 8u]);
    return (byte & (0x80u >> lx)) != 0u;
  };
  const auto wrapCoord = [](std::uint32_t raw, unsigned period) -> unsigned {
    const std::int64_t s =
        raw <= 0x7fffffffu ? std::int64_t(raw) : std::int64_t(raw) - 0x100000000ll;
    const std::int64_t p = static_cast<std::int64_t>(period);
    std::int64_t m = s % p;
    if (m < 0)
      m += p;
    return static_cast<unsigned>(m);
  };
  const auto probeLaunchClear = [&](const cs::model::Cell &candCell, int candLaunchZ,
                                    unsigned stepCount) -> bool {
    if (candCell.x < 1 || candCell.x >= dims.x - 1 ||
        candCell.y < 1 || candCell.y >= dims.y - 1 ||
        candCell.z < 0 || candCell.z >= dims.z)
      return false;
    const auto candPx = game::pe32TrapTileToPixelCenter(candCell.x, candCell.y, candCell.z);
    const int clampedZ = std::clamp(candLaunchZ, 0, maxFineZ);
    const unsigned startCx = static_cast<unsigned>(candPx.x) >> 5;
    const unsigned startCy = static_cast<unsigned>(candPx.y) >> 5;
    const unsigned startCz = static_cast<unsigned>(clampedZ) >> 4;
    if (cellBlockedAt(startCx, startCy, startCz))
      return false;
    const std::size_t startIdx = (std::size_t(startCz) * h + startCy) * w + startCx;
    if (subcellSolid(c.native.cells[startIdx].kind, static_cast<unsigned>(candPx.x),
                     static_cast<unsigned>(candPx.y), static_cast<unsigned>(clampedZ)))
      return false;
    if (stepCount == 0u)
      return true;
    const std::array<std::uint32_t, 3> from{
        static_cast<std::uint32_t>(candPx.x),
        static_cast<std::uint32_t>(candPx.y),
        static_cast<std::uint32_t>(clampedZ)};
    const std::array<std::uint32_t, 3> to{
        static_cast<std::uint32_t>(tgtPx.x),
        static_cast<std::uint32_t>(tgtPx.y),
        static_cast<std::uint32_t>(aimZ)};
    reconstruction::EffectTrajectory traj{};
    std::uint32_t changes = 0u;
    reconstruction::initializeEffectTrajectory(traj, from, to, {w, h}, 32, changes);
    std::array<std::uint32_t, 3> u = from;
    for (unsigned st = 0u; st < stepCount; ++st) {
      traj.step(u, changes);
      if (u[2] >= l * 16u)
        return false;
      const unsigned ux = wrapCoord(u[0], w * 32u);
      const unsigned uy = wrapCoord(u[1], h * 32u);
      const unsigned cx = ux >> 5;
      const unsigned cy = uy >> 5;
      const unsigned cz = u[2] >> 4;
      if (cellBlockedAt(cx, cy, cz))
        return false;
      const std::size_t idx = (std::size_t(cz) * h + cy) * w + cx;
      if (subcellSolid(c.native.cells[idx].kind, ux, uy, u[2]))
        return false;
    }
    return true;
  };

  const int dx = targetCell.x - srcCell.x;
  const int dy = targetCell.y - srcCell.y;
  const int cheb = std::max(std::abs(dx), std::abs(dy));
  const unsigned probeSteps = cheb > 1 ? (isWizardFireball ? 24u : 28u) : 0u;
  if (probeLaunchClear(srcCell, launchZ, probeSteps))
    return;

  std::vector<cs::model::Cell> candidates;
  candidates.reserve(40);
  for (int dz : {1, 2})
    candidates.push_back({srcCell.x, srcCell.y, srcCell.z + dz});
  if (cheb > 1) {
    const int maxStep = std::min(3, cheb - 1);
    for (int dist = 1; dist <= maxStep; ++dist) {
      const int nx = srcCell.x + static_cast<int>(std::lround(double(dx) * dist / cheb));
      const int ny = srcCell.y + static_cast<int>(std::lround(double(dy) * dist / cheb));
      for (int dz : {0, 1, -1, 2})
        candidates.push_back({nx, ny, srcCell.z + dz});
    }
  }
  std::array<std::pair<int, int>, 8> ring{{
      {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};
  std::sort(ring.begin(), ring.end(), [&](const auto &a, const auto &b) {
    const int da = (srcCell.x + a.first - targetCell.x) * (srcCell.x + a.first - targetCell.x) +
                   (srcCell.y + a.second - targetCell.y) * (srcCell.y + a.second - targetCell.y);
    const int db = (srcCell.x + b.first - targetCell.x) * (srcCell.x + b.first - targetCell.x) +
                   (srcCell.y + b.second - targetCell.y) * (srcCell.y + b.second - targetCell.y);
    return da < db;
  });
  for (const auto &[ox, oy] : ring) {
    for (int dz : {0, 1, 2})
      candidates.push_back({srcCell.x + ox, srcCell.y + oy, srcCell.z + dz});
  }

  for (const auto &cand : candidates) {
    const int candZ = std::clamp(cand.z * 16 + 8, 0, maxFineZ);
    if (probeLaunchClear(cand, candZ, probeSteps)) {
      srcCell = cand;
      srcPx = game::pe32TrapTileToPixelCenter(srcCell.x, srcCell.y, srcCell.z);
      launchZ = candZ;
      return;
    }
  }
  if (probeSteps > 0u) {
    for (const auto &cand : candidates) {
      const int candZ = std::clamp(cand.z * 16 + 8, 0, maxFineZ);
      if (probeLaunchClear(cand, candZ, 0u)) {
        srcCell = cand;
        srcPx = game::pe32TrapTileToPixelCenter(srcCell.x, srcCell.y, srcCell.z);
        launchZ = candZ;
        return;
      }
    }
  }
}

} // namespace

void CampaignMissionSession::applyTerrainTrap(
    cs::Continuation &c, cs::model::OwnedCreatureCommands &commands,
    const game::ScenarioTrapAction &trap, cs::model::Cell targetCell,
    game::Pe32TrapTerrainEvent terrainEventKind, unsigned trapScriptSoundId,
    bool &terrainEdited) {
  const auto dims = c.world.dimensions;
  // Exact PE32 0x0056A32A terrain dispatch:
  //   DESTRUCTION (1): clear tile + clear door bits (0xFE7F) + 0x004ec8b0 drop check
  //   COLLAPSE (2): 0x0046f3c0 clear tile + 0x004ec8b0 drop check + falling block crush
  //   CREATION (3): write createdTerrain + set blocking + clear door bits (0xFE7F) + update nav
  const bool creating = (terrainEventKind == game::Pe32TrapTerrainEvent::Creation) ||
                        (terrainEventKind == game::Pe32TrapTerrainEvent::None &&
                         trap.createdTerrain.has_value());
  std::vector<std::pair<cs::model::Cell, int>> targetCells;
  const auto matchedAreas = !trap.trapTargetLocation.empty()
                                ? runner_.areas().findAreas(trap.trapTargetLocation)
                                : std::vector<game::ScenarioAreaBox>{};
  if (!matchedAreas.empty()) {
    for (const auto &box : matchedAreas) {
      const auto lo = config_.coordTransform.toArena(box.minPoint, dims.z);
      const auto hi = config_.coordTransform.toArena(box.maxPoint, dims.z);
      const int z0 = std::max(0, std::min(lo.z, hi.z));
      const int z1 = std::min(dims.z - 1, std::max(lo.z, hi.z));
      if (trapScriptSoundId > 0u) {
        // Exact Chaos.exe 0x0056a295..0x0056a2c4: play the configured EVT terrain
        // sound once per matching named area box at the box's (minX, minY, minZ) origin.
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::effectCue, trapScriptSoundId,
                0u, 0u,
                cs::model::Cell{std::clamp(std::min(lo.x, hi.x), 0, dims.x - 1),
                                std::clamp(std::min(lo.y, hi.y), 0, dims.y - 1), z0}});
      }
      // Exact Chaos.exe toroidal EVT box iteration: when lo.x > hi.x (or lo.y > hi.y),
      // the box crosses the toroidal map seam (e.g. Medieval R9 MC00 Collpase RndTbl
      // spanning x=98..2 across x=0), NOT the complementary interior [hi.x..lo.x].
      std::vector<int> xs;
      if (lo.x <= hi.x) {
        for (int x = std::max(0, lo.x); x <= std::min(dims.x - 1, hi.x); ++x)
          xs.push_back(x);
      } else {
        for (int x = std::max(0, lo.x); x < dims.x; ++x)
          xs.push_back(x);
        for (int x = 0; x <= std::min(dims.x - 1, hi.x); ++x)
          xs.push_back(x);
      }
      std::vector<int> ys;
      if (lo.y <= hi.y) {
        for (int y = std::max(0, lo.y); y <= std::min(dims.y - 1, hi.y); ++y)
          ys.push_back(y);
      } else {
        for (int y = std::max(0, lo.y); y < dims.y; ++y)
          ys.push_back(y);
        for (int y = 0; y <= std::min(dims.y - 1, hi.y); ++y)
          ys.push_back(y);
      }
      for (int z = z0; z <= z1; ++z) {
        for (int y : ys) {
          for (int x : xs)
            targetCells.emplace_back(cs::model::Cell{x, y, z}, box.sectionRotation);
        }
      }
    }
  } else if (!trap.trapTargetLocation.empty()) {
    // Exact Chaos.exe 0x0056a209 / 0x0056a22b (#26 G05): when TrapTargetLocation
    // is named but matches no area boxes on the generated map, TerrainEvent is a no-op.
    return;
  } else {
    if (trapScriptSoundId > 0u) {
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue, trapScriptSoundId,
              0u, 0u, targetCell});
    }
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        const int x = targetCell.x + dx;
        const int y = targetCell.y + dy;
        if (x >= 1 && x < dims.x - 1 && y >= 1 && y < dims.y - 1)
          targetCells.emplace_back(cs::model::Cell{x, y, targetCell.z}, 0);
      }
    }
  }
  std::vector<cs::NativeTerrainEdit> edits;
  std::vector<std::pair<cs::model::Cell, std::uint16_t>> clearedWithOldKind;
  std::vector<std::pair<cs::model::Cell, std::uint16_t>> collapsedTiles;
  for (const auto &[tc, sectionRot] : targetCells) {
    const std::size_t idx =
        (static_cast<std::size_t>(tc.z) * static_cast<std::size_t>(dims.y) +
         static_cast<std::size_t>(tc.y)) *
            static_cast<std::size_t>(dims.x) +
        static_cast<std::size_t>(tc.x);
    if (idx >= c.native.cells.size())
      continue;
    const auto cell = c.native.cells[idx];
    std::uint16_t targetKind = cell.kind;
    // Exact Chaos.exe 0x0056A377/0x0056A534 -> 0x004F2EB0 (Map::RemoveAnimatedTile)
    // and 0x0056A466 (andw $0xfe7f): clear animated-tile bit 0x0008 and door bits 0x0080/0x0100.
    // On CREATION, do NOT set 0x4000 (map-border seal flag); on DESTRUCTION/COLLAPSE, clear 0x4000 too.
    const std::uint16_t flagMask = creating
                                       ? static_cast<std::uint16_t>(
                                             game::kPe32DoorTileFlagUnlocked |
                                             game::kPe32DoorTileFlagLocked |
                                             game::kPe32MapCellFlagAnimated)
                                       : static_cast<std::uint16_t>(
                                             0x4000u | game::kPe32DoorTileFlagUnlocked |
                                             game::kPe32DoorTileFlagLocked |
                                             game::kPe32MapCellFlagAnimated);
    const std::uint16_t flagValue = 0u;
    if (creating) {
      if (trap.createdTerrain && *trap.createdTerrain >= 0 &&
          static_cast<std::size_t>(*trap.createdTerrain) < profile_.native.terrain.size()) {
        std::uint16_t baseKind = static_cast<std::uint16_t>(*trap.createdTerrain);
        // Exact Chaos.exe 0x0056a429 (jump table 0x0056a8b4): select orientation-specific
        // tile variant from terrainDef (+0x84, +0x90, +0x8c, +0x88) for section rotation 0..3.
        const auto *raw = profile_.native.terrain[baseKind].unknown_00.data();
        std::int32_t t84 = 0, t88 = 0, t8c = 0, t90 = 0;
        std::memcpy(&t84, raw + 0x84, sizeof(t84));
        std::memcpy(&t88, raw + 0x88, sizeof(t88));
        std::memcpy(&t8c, raw + 0x8c, sizeof(t8c));
        std::memcpy(&t90, raw + 0x90, sizeof(t90));
        const std::int32_t oriented =
            game::pe32TrapCreationTileVariant(sectionRot, t84, t90, t8c, t88);
        if (oriented > 0 &&
            static_cast<std::size_t>(oriented) < profile_.native.terrain.size()) {
          targetKind = static_cast<std::uint16_t>(oriented);
        } else {
          targetKind = baseKind;
        }
      }
    } else {
      if (cell.kind == 0u && terrainEventKind == game::Pe32TrapTerrainEvent::Collapse)
        continue;
      targetKind = 0u;
      clearedWithOldKind.emplace_back(tc, cell.kind);
      if (terrainEventKind == game::Pe32TrapTerrainEvent::Collapse && cell.kind != 0u)
        collapsedTiles.emplace_back(tc, cell.kind);
    }
    edits.push_back({tc, targetKind, flagMask, flagValue});
  }
  if (!edits.empty()) {
    cs::editNativeTerrain(c, profile_.native, edits);
    terrainEdited = true;
  }
  spawnCollapsedTerrainBlockEffects(c, profile_, collapsedTiles);
  // Exact Chaos.exe 0x0046f3c0 / 0x0046f800 / 0x004ec8b0:
  // Enqueue cleared cells onto the persistent deduplicated CollapseManager deque,
  // run TriggerUnsupportedDropsAndFalls (class94==0x10 layer, 2x2 actors, attached
  // effect gravity arming), and drain cascading floating-terrain collapses.
  if (!creating && !clearedWithOldKind.empty()) {
    for (const auto &[cc, oldKind] : clearedWithOldKind) {
      (void)oldKind;
      enqueueCellCollapse(c, cc);
    }
    triggerUnsupportedDropsAndFalls(c, profile_, &commands, clearedWithOldKind);
    if (drainPendingTerrainCollapses(c, profile_, &commands) > 0u)
      terrainEdited = true;
  }
}

void CampaignMissionSession::applyGenericSpellTrap(
    cs::Continuation &c, const game::ScenarioTrapAction &trap,
    std::optional<unsigned> targetActorSlot, cs::model::Cell targetCell) {
  const auto dims = c.world.dimensions;
  const unsigned rawSpell = static_cast<unsigned>(*trap.trapSpell);
  // Spell 44 (Earthbind, e.g. Greek R10 Attica E62 arena boundary trap) is a non-damaging
  // anti-flight grounding spell — never turn it into a 25-damage projectile against grounded actors.
  if (rawSpell == 44u) {
    if (targetActorSlot && *targetActorSlot < c.world.creatures.size()) {
      auto &actor = c.world.creatures[*targetActorSlot];
      if (isLiving(actor) && actor.ai.flying != 0) {
        actor.ai.flying = 0;
        actor.block71c = 1u;
        if (*targetActorSlot < c.maintenance.size())
          c.maintenance[*targetActorSlot].flight110 = 0u;
      }
    }
    return;
  }
  cs::model::Cell srcCell = targetCell;
  if (trap.resolvedSourceLocation)
    srcCell = config_.coordTransform.toArena(*trap.resolvedSourceLocation, dims.z);
  srcCell.x = std::clamp(srcCell.x, 1, std::max(1, dims.x - 2));
  srcCell.y = std::clamp(srcCell.y, 1, std::max(1, dims.y - 2));
  srcCell.z = std::clamp(srcCell.z, 1, std::max(1, dims.z - 2));
  targetCell.x = std::clamp(targetCell.x, 1, std::max(1, dims.x - 2));
  targetCell.y = std::clamp(targetCell.y, 1, std::max(1, dims.y - 2));
  targetCell.z = std::clamp(targetCell.z, 1, std::max(1, dims.z - 2));
  const unsigned trapTarget = targetActorSlot ? *targetActorSlot : 0u;
  int targetOwner = 0;
  if (targetActorSlot && *targetActorSlot < c.world.creatures.size()) {
    targetOwner = c.world.creatures[*targetActorSlot].ai.owner;
  } else if (!trap.triggeringCharacter.empty()) {
    if (const auto *trig = findActor(trap.triggeringCharacter);
        trig && trig->slot < c.world.creatures.size()) {
      targetOwner = c.world.creatures[trig->slot].ai.owner;
    }
  }
  // Choose an environmental owner hostile to targetOwner so friendly-fire guards
  // never suppress scripted trap damage.
  int trapOwner = -1;
  const int preferred = (targetOwner == 0) ? 2 : 0;
  if (targetOwner < 0 || targetOwner >= 8 ||
      c.world.relation[static_cast<std::size_t>(preferred)]
                      [static_cast<std::size_t>(targetOwner)] == 0) {
    trapOwner = preferred;
  } else {
    for (int candidate = 0; candidate < 8; ++candidate) {
      if (candidate != targetOwner &&
          c.world.relation[static_cast<std::size_t>(candidate)]
                          [static_cast<std::size_t>(targetOwner)] == 0) {
        trapOwner = candidate;
        break;
      }
    }
  }
  if (trapOwner < 0)
    trapOwner = (targetOwner == 0) ? 2 : 0;
  // Environmental map traps have no creature caster in Chaos.exe; passing UINT32_MAX
  // avoids falsely crediting slot 0 (Cornelius) as victim.ai.recent attacker.
  unsigned trapAttacker = UINT32_MAX;
  if (!trap.resolvedSourceLocation) {
    trapAttacker =
        (trapOwner == 0) ? 0u : (1u < c.world.creatures.size() ? 1u : 0u);
    if (targetActorSlot && trapAttacker == *targetActorSlot && c.world.creatures.size() > 1u)
      trapAttacker = (*targetActorSlot == 0u) ? 1u : 0u;
  }
  const int spellDamage =
      (c.native.wizards && rawSpell < c.native.wizards->spellMeta.size() &&
       c.native.wizards->spellMeta[rawSpell].damage > 0)
          ? c.native.wizards->spellMeta[rawSpell].damage
          : 25;

  const bool isWizardFireball = (rawSpell == 71u || rawSpell == 62u || rawSpell == 89u);
  if (!isWizardFireball &&
      launchScriptedTrapSpell(c, profile_, rawSpell, srcCell, targetCell,
                              targetActorSlot, trapAttacker, trapOwner)) {
    return;
  }
  auto srcPx = game::pe32TrapTileToPixelCenter(srcCell.x, srcCell.y, srcCell.z);
  auto tgtPx = game::pe32TrapTileToPixelCenter(targetCell.x, targetCell.y, targetCell.z);
  const int maxFineZ = std::max(8, dims.z * 16 - 1);
  // Exact Chaos.exe 0x00569f2e + 0x0057ba15..0x0057ba26: scripted spell traps launch
  // at srcZ * 16, and when targeting a living creature aim at
  // (fine.x + width*16, fine.y + width*16, fine.z + aimZ) instead of tgtZ*16+16.
  const bool exactPe32TrapZ =
      (c.native.wizards && c.native.wizards->economy.originalRules && isWizardFireball);
  int launchZ = std::clamp(srcPx.z + (exactPe32TrapZ ? 0 : 8), 0, maxFineZ);
  int aimZ = std::clamp(tgtPx.z + (targetActorSlot ? 16 : 8), 0, maxFineZ);
  if (exactPe32TrapZ) {
    if (targetActorSlot && *targetActorSlot < c.world.creatures.size() &&
        c.world.creatures[*targetActorSlot].ai.active &&
        c.world.creatures[*targetActorSlot].ai.health > 0) {
      const auto &tgt = c.world.creatures[*targetActorSlot];
      const int offXY = int(std::max(1u, tgt.width)) * 16;
      const int offZ = tgt.aimZ > 0 ? tgt.aimZ : int(tgt.height) * 8;
      const int spanX = std::max(1, dims.x * 32);
      const int spanY = std::max(1, dims.y * 32);
      tgtPx.x = ((tgt.finePosition.x + offXY) % spanX + spanX) % spanX;
      tgtPx.y = ((tgt.finePosition.y + offXY) % spanY + spanY) % spanY;
      aimZ = std::clamp(tgt.finePosition.z + offZ, 0, maxFineZ);
    } else {
      aimZ = std::clamp(tgtPx.z, 0, maxFineZ);
    }
  }

  if (!exactPe32TrapZ) {
    adjustTrapLaunchClearance(c, profile_, srcCell, targetCell, isWizardFireball,
                              srcPx, tgtPx, launchZ, aimZ, maxFineZ);
  }

  std::array<std::uint32_t, 63> input{};
  input[0] = static_cast<std::uint32_t>(srcPx.x);
  input[1] = static_cast<std::uint32_t>(srcPx.y);
  input[2] = static_cast<std::uint32_t>(launchZ);
  input[3] = static_cast<std::uint32_t>(tgtPx.x);
  input[4] = static_cast<std::uint32_t>(tgtPx.y);
  input[5] = static_cast<std::uint32_t>(aimZ);
  input[6] = trapAttacker;
  input[7] = trapTarget;
  input[8] = 73u; // Type-3 projectile collision kind
  unsigned spellSpeed = 24u;
  if (c.native.wizards && rawSpell < c.native.wizards->spells.size() &&
      c.native.wizards->spells[rawSpell].speed > 0) {
    spellSpeed = static_cast<unsigned>(
        std::clamp(c.native.wizards->spells[rawSpell].speed, 4, 64));
  }
  input[9] = spellSpeed;

  bool spawnedWizardEffect = false;
  if (isWizardFireball && c.native.wizards) {
    auto &ws = *c.native.wizards;
    const std::size_t maxSlots = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
    std::size_t chosen = ws.effects.size();
    for (std::size_t slot = 0; slot < ws.effects.size(); ++slot) {
      if (!ws.effects[slot].active) {
        chosen = slot;
        break;
      }
    }
    if (chosen == ws.effects.size() && ws.effects.size() < maxSlots)
      ws.effects.emplace_back();
    if (chosen < ws.effects.size()) {
      auto &e = ws.effects[chosen];
      const unsigned prevGen = e.generation;
      e = {};
      e.generation = prevGen + 1u;
      if (e.generation == 0u)
        e.generation = 1u;
      e.active = true;
      e.spell = rawSpell;
      e.movement.candidate = reconstruction::NoCreature;

      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
      ex.source = trapAttacker;
      ex.target = trapTarget;
      ex.owner = static_cast<unsigned>(trapOwner);
      ex.origin = srcCell;
      ex.aim = targetCell;
      ex.radius = (rawSpell == 62u || rawSpell == 89u) ? 3u : 2u;
      ex.damage = spellDamage;
      ex.strength = spellDamage;
      ex.remainingTicks = 48u;
      ex.pulseInterval = 1u;
      initializeType3Projectile(c, input, e.placement, e.movement.movement);
      if (ws.economy.originalRules && rawSpell == 71u) {
        // Exact Chaos.exe 0x00488b19..0x00488b51: SPELL_71 Fireball is EffectType 2.
        e.placement.type = 2u;
        if (rawSpell < ws.spells.size() && ws.spells[rawSpell].range > 0)
          e.placement.parameters[20] = unsigned(ws.spells[rawSpell].range) * 32u;
      }
      e.extended = std::move(ex);
      // Exact Chaos.exe 0x00569ec1 -> 0x0057b710 -> PlaySpellCastSound(rawSpell):
      // scripted spell traps emit cast audio (e.g. SPELL_71 -> 708) on launch.
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::cast, rawSpell, trapAttacker,
              0u, srcCell});
      spawnedWizardEffect = true;
    }
  }

  if (!spawnedWizardEffect && c.native.projectiles.size() < 64) {
    // Fallback to creature projectile pool (99 = Fire Attack, 97 = magic bolt, 93..100).
    unsigned projSpell = 97u;
    unsigned dmgKind = 1u;
    if (rawSpell >= 93u && rawSpell <= 100u) {
      projSpell = rawSpell;
      dmgKind = (rawSpell == 99u || rawSpell == 100u) ? 2u : 1u;
    } else if (rawSpell == 71u || rawSpell == 62u || rawSpell == 58u || rawSpell == 89u) {
      projSpell = 99u;
      dmgKind = 2u;
    }
    cs::NativeCreatureProjectile pr{};
    pr.active = true;
    pr.generation = static_cast<unsigned>(c.native.projectiles.size() + 1u);
    pr.spell = projSpell;
    pr.attacker = trapAttacker;
    pr.owner = trapOwner;
    pr.target = trapTarget;
    pr.damage = spellDamage;
    pr.damageKind = dmgKind;
    pr.remaining = 36u;
    pr.movement.candidate = reconstruction::NoCreature;
    input[9] = projSpell == 94u ? 16u : 28u;
    const unsigned rangeTiles =
        unsigned(game::pe32DefaultCreatureProjectileRangeTiles(projSpell));
    initializeCreatureProjectile(c, profile_, projSpell, rangeTiles, input,
                                 pr.placement, pr.movement.movement);
    c.native.projectiles.push_back(pr);
  }
}

void CampaignMissionSession::applyTrap(const game::ScenarioTrapAction &trap) {
  ++stats_.trapsExecuted;
  const auto spellDispatch = trap.pe32SpellDispatch();
  const bool hasSpellTrap =
      spellDispatch == game::Pe32TrapSpellDispatch::TeleportSwap ||
      spellDispatch == game::Pe32TrapSpellDispatch::DirectUnsummon ||
      (spellDispatch == game::Pe32TrapSpellDispatch::GenericSpellCast &&
       trap.trapSpell && *trap.trapSpell > 0);
  const auto terrainEventKind = trap.pe32TerrainEvent();
  const bool isTerrainTrap =
      !hasSpellTrap &&
      (terrainEventKind != game::Pe32TrapTerrainEvent::None || trap.createdTerrain.has_value());

  // Exact Chaos.exe 0x00569c80 ExecuteTrap (0x00569f58, 0x0056a117, 0x0056a2bf,
  // 0x0056a86a): emit scripted Sound=<id> via PlaySound3D when SoundDelay == 0.
  auto parseTrapSoundId = [](const game::ScenarioTrapAction &t) -> unsigned {
    if (t.sound.empty() || t.soundDelay.value_or(0) != 0)
      return 0u;
    try {
      std::size_t pos = 0;
      const long parsed = std::stol(t.sound, &pos, 10);
      if (pos == t.sound.size() && parsed > 0)
        return static_cast<unsigned>(parsed);
    } catch (...) {
    }
    return 0u;
  };
  const unsigned trapScriptSoundId = parseTrapSoundId(trap);

  // Keep DoorGateSystem door state/events synced when a TerrainEvent targets a
  // registered door/gate. For map-authored .evt terrain boxes (COLLAPSE/DESTRUCTION/
  // CREATION), fall through into applyTerrainTrap so the full .evt Z bounds, ET 0x17
  // falling blocks, unsupported drops, and CollapseManager cascading execute identically
  // to Chaos.exe (0x0056a32a / 0x0046f3c0); only synthetic doors without map .evt boxes
  // rely on DoorGateSystem's direct terrain deltas.
  // Exact Chaos.exe 0x00569cc4 / 0x0056a1c2 / 0x0056a1cd / 0x0056a6a9:
  //   TrapSpell != -1, TerrainEvent != 0, and Poison/Promotion are mutually exclusive
  //   if / else if / else arms (only Poison + Promotion run sequentially in the final else).
  if (isTerrainTrap && !doors_.doors().empty()) {
    game::ScenarioTrapAction arenaTrap = trap;
    if (arenaTrap.resolvedTargetLocation) {
      const auto dims = session_.continuation().world.dimensions;
      const auto arenaCell =
          config_.coordTransform.toArena(*arenaTrap.resolvedTargetLocation, dims.z);
      arenaTrap.resolvedTargetLocation = {arenaCell.x, arenaCell.y, arenaCell.z};
    }
    game::DoorStepResult doorStep;
    if (doors_.applyScenarioTrap(arenaTrap, &doorStep) > 0u) {
      const bool hasMapEvtAreas =
          !trap.trapTargetLocation.empty() &&
          !runner_.areas().findAreas(trap.trapTargetLocation).empty();
      if (hasMapEvtAreas) {
        doorStep.terrainDeltas.clear();
        applyDoorStepResult(doorStep);
      } else {
        applyDoorStepResult(doorStep);
        if (trapScriptSoundId > 0u) {
          session_.mutate([&](cs::Continuation &c) {
            cs::model::Cell pos{c.world.dimensions.x / 2, c.world.dimensions.y / 2,
                                std::min(2, std::max(1, c.world.dimensions.z - 2))};
            if (arenaTrap.resolvedTargetLocation) {
              pos = {arenaTrap.resolvedTargetLocation->x, arenaTrap.resolvedTargetLocation->y,
                     arenaTrap.resolvedTargetLocation->z};
            } else if (!doorStep.events.empty()) {
              if (const auto *door = doors_.findDoor(doorStep.events.front().doorId)) {
                pos = {(door->minCorner.x + door->maxCorner.x) / 2,
                       (door->minCorner.y + door->maxCorner.y) / 2, door->minCorner.z};
              }
            }
            recordSimulationCue(
                c, {0u, c.native.tick, SimulationCueKind::effectCue, trapScriptSoundId, 0u, 0u, pos});
          });
        }
        // Do NOT return early on DESTRUCTION / COLLAPSE: multi-gate authored boxes
        // may exceed DoorGateSystem::kMaxFootprintSpan (8) and need applyTerrainTrap
        // to clear remaining solid tiles (already-cleared door cells are no-ops).
        if (terrainEventKind != game::Pe32TrapTerrainEvent::Destruction &&
            terrainEventKind != game::Pe32TrapTerrainEvent::Collapse) {
          return;
        }
      }
    }
  }

  bool terrainEdited = false;

  session_.mutateWithCommands(
      [&](cs::Continuation &c, cs::model::OwnedCreatureCommands &commands) {
    const auto dims = c.world.dimensions;
    const auto resolveTargetActorSlot = [&]() -> std::optional<unsigned> {
      if (!trap.trapTargetCharacter.empty()) {
        if (const auto *tgt = findActor(trap.trapTargetCharacter);
            tgt && tgt->slot < c.world.creatures.size()) {
          return tgt->slot;
        }
      }
      const auto targetKind = trap.pe32Target();
      if ((targetKind == game::Pe32TrapTarget::Active ||
           targetKind == game::Pe32TrapTarget::Triggering) &&
          !trap.triggeringCharacter.empty()) {
        if (const auto *trig = findActor(trap.triggeringCharacter);
            trig && trig->slot < c.world.creatures.size()) {
          return trig->slot;
        }
        // Unbound summoned/wandering creatures are projected into ScenarioRunner
        // as "__slot_<N>" (campaign_mission.cpp); parse directly so ACTIVE /
        // CREATURE_TYPE traps (e.g. GreekScript10 EVENT_62 Earthbind) target them.
        constexpr std::string_view kSlotPrefix = "__slot_";
        if (trap.triggeringCharacter.size() > kSlotPrefix.size() &&
            trap.triggeringCharacter.compare(0, kSlotPrefix.size(), kSlotPrefix) == 0) {
          unsigned parsedSlot = 0u;
          bool digitsOk = true;
          for (std::size_t i = kSlotPrefix.size(); i < trap.triggeringCharacter.size(); ++i) {
            const char ch = trap.triggeringCharacter[i];
            if (ch < '0' || ch > '9') {
              digitsOk = false;
              break;
            }
            parsedSlot = parsedSlot * 10u + unsigned(ch - '0');
          }
          if (digitsOk && parsedSlot < c.world.creatures.size())
            return parsedSlot;
        }
      }
      return std::nullopt;
    };

    const auto targetActorSlot = resolveTargetActorSlot();

    cs::model::Cell targetCell{dims.x / 2, dims.y / 2, std::min(2, std::max(1, dims.z - 2))};
    if (trap.resolvedTargetLocation) {
      targetCell = config_.coordTransform.toArena(*trap.resolvedTargetLocation, dims.z);
    } else if (!trap.trapTargetCharacter.empty()) {
      // Exact Chaos.exe 0x00569ce5..0x00569dd4 (TrapTarget = CHARACTER):
      // use live actor position when alive, or cached death/exit coordinates
      // (lastScriptPosition) when dead or EXITED_FROM_BATTLE.
      if (const auto *tgt = findActor(trap.trapTargetCharacter)) {
        if (!tgt->exited && tgt->slot < c.world.creatures.size() &&
            isLiving(c.world.creatures[tgt->slot])) {
          targetCell = c.world.creatures[tgt->slot].ai.position;
        } else {
          targetCell = config_.coordTransform.toArena(tgt->lastScriptPosition, dims.z);
        }
      }
    } else if (targetActorSlot) {
      targetCell = c.world.creatures[*targetActorSlot].ai.position;
    }

    // Exact Chaos.exe 0x00569c80 ExecuteTrap dispatch (0x00569cc4 / 0x0056a1c2 /
    // 0x0056a1cd / 0x0056a6a9): TrapSpell != -1, TerrainEvent != 0, and
    // PoisonCharacter+Promotion are mutually exclusive if / else if / else arms
    // (each jumps to 0x0056a07c CompleteEvent; only Poison + Promotion run
    // sequentially in the final else block).
    if (hasSpellTrap) {
      // 1. Exact PE32 Spell Trap dispatch (0x00569EE0):
      //    Spell 55 = Teleport swap, Spell 60 = Direct Unsummon (sound 728), others = projectile cast.
      auto unlockTrapTargetDiscovery = [&](unsigned slot) {
        for (auto &binding : actors_) {
          if (binding.slot == slot) {
            binding.discovered = true;
            break;
          }
        }
      };
      if (spellDispatch == game::Pe32TrapSpellDispatch::TeleportSwap) {
        if (targetActorSlot && trap.resolvedSourceLocation) {
          auto &actor = c.world.creatures[*targetActorSlot];
          if (isLiving(actor)) {
            unlockTrapTargetDiscovery(*targetActorSlot);
            cs::model::Cell dest =
                config_.coordTransform.toArena(*trap.resolvedSourceLocation, dims.z);
            dest.x = std::clamp(dest.x, 1, std::max(1, dims.x - 2));
            dest.y = std::clamp(dest.y, 1, std::max(1, dims.y - 2));
            dest.z = std::clamp(dest.z, 1, std::max(1, dims.z - 2));
            // Exact Chaos.exe 0x0056a093..0x0056a180: route Teleport trap through
            // full teleport delivery (occupancy/fire/crush/visibility/stun/form/region)
            // while preserving clean motion/marker/chosenDestination reset.
            if (!performTeleport(c, profile_, commands, *targetActorSlot, dest, false)) {
              cs::NativeCreatureGeometry geom(c, profile_.native);
              unreserveOwnedActorOccupancy(c, profile_, actor);
              if (const auto stand = findLegalStandNear(c, actor, dest, actor.ai.flying != 0))
                dest = *stand;
              actor.ai.motion = false;
              actor.ai.position = dest;
              actor.destination = dest;
              actor.ai.home = dest;
              c.execution.at(*targetActorSlot).roamHome = dest;
              if (*targetActorSlot < c.actions.segments.size()) {
                c.actions.segments[*targetActorSlot].cursor = 0u;
                c.actions.segments[*targetActorSlot].count = 0u;
              }
              geom.snap(actor, dest);
              geom.reserve(actor, dest, true);
              commands.reset(actor);
              if (c.native.wizards)
                ++c.native.wizards->teleports;
            }
            actor.ai.marker = 0u;
            actor.chosenDestination = actor.ai.position;
            if (*targetActorSlot < c.actions.motion.size()) {
              const unsigned dir = c.actions.motion[*targetActorSlot].direction;
              c.actions.motion[*targetActorSlot] = {};
              c.actions.motion[*targetActorSlot].direction = dir;
            }
            recordSimulationCue(
                c, {0u, c.native.tick, SimulationCueKind::cast, 55u,
                    *targetActorSlot, 0u, actor.ai.position});
            // Exact Chaos.exe 0x0056a093 (#26 G03): unlock Teleport (55) spell-journal
            // discovery when the teleported target is visible to the local player.
            const bool visibleToLocal =
                c.world.localOwner >= 0 && c.world.localOwner < 8 &&
                (actor.ai.owner == c.world.localOwner ||
                 actor.ai.visible[unsigned(c.world.localOwner)] != 0u);
            (void)recordAuraSpellJournalDiscovery(c, 55u, visibleToLocal,
                                                  actor.ai.slot, actor.ai.position);
          }
        }
      } else if (spellDispatch == game::Pe32TrapSpellDispatch::DirectUnsummon) {
        if (targetActorSlot) {
          auto &actor = c.world.creatures[*targetActorSlot];
          if (isLiving(actor)) {
            // Exact Chaos.exe 0x00569f97..0x0056a075 (no wizard species exclusion):
            // unlock target discovery ([eax+0x2a8]) + spell-journal discovery (60),
            // invoke Creature::Unsummon (0x51e820 / Event 8), clear active route
            // segments, and play sound 0x2d8 (728).
            unlockTrapTargetDiscovery(*targetActorSlot);
            const cs::model::Cell unsummonPos = actor.ai.position;
            const bool visibleToLocal =
                c.world.localOwner >= 0 && c.world.localOwner < 8 &&
                (actor.ai.owner == c.world.localOwner ||
                 actor.ai.visible[unsigned(c.world.localOwner)] != 0u);
            (void)recordAuraSpellJournalDiscovery(c, 60u, visibleToLocal,
                                                  actor.ai.slot, unsummonPos);
            if (*targetActorSlot < c.maintenance.size())
              c.maintenance[*targetActorSlot].status8cd = -1;
            (void)dispatchCreatureEffectCallback(
                c, profile_, commands, *targetActorSlot, 8u, unsummonPos, false);
            if (*targetActorSlot < c.actions.segments.size()) {
              c.actions.segments[*targetActorSlot].cursor = 0u;
              c.actions.segments[*targetActorSlot].count = 0u;
            }
            syncMixedSummonSource(c, *targetActorSlot);
            recordSimulationCue(
                c, {0u, c.native.tick, SimulationCueKind::effectCue, 0x2d8u,
                    *targetActorSlot, 60u, unsummonPos});
          }
        }
      } else if (spellDispatch == game::Pe32TrapSpellDispatch::GenericSpellCast &&
                 trap.trapSpell && *trap.trapSpell > 0) {
        applyGenericSpellTrap(c, trap, targetActorSlot, targetCell);
      }
      if (trapScriptSoundId > 0u) {
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::effectCue, trapScriptSoundId,
                targetActorSlot.value_or(0u), 0u, targetCell});
      }
      return;
    }

    if (isTerrainTrap) {
      // 2. Exact PE32 TerrainEvent dispatch (0x0056A1CD..0x0056A6A9).
      applyTerrainTrap(c, commands, trap, targetCell, terrainEventKind,
                       trapScriptSoundId, terrainEdited);
      return;
    }

    // 3. Exact PE32 PoisonCharacter & Promotion (0x0056A6AE..0x0056A85F).
    if (targetActorSlot && *targetActorSlot < c.world.creatures.size()) {
      const auto &actor = c.world.creatures[*targetActorSlot];
      if (isLiving(actor)) {
        if (trap.poisonCharacter && *trap.poisonCharacter > 0 &&
            *targetActorSlot < c.maintenance.size()) {
          const bool undead = actor.ai.type < profile_.native.types.size() &&
                              profile_.native.types[actor.ai.type].isUndead;
          if (!undead) {
            c.maintenance[*targetActorSlot].status8d5 =
                std::min(1000u, c.maintenance[*targetActorSlot].status8d5 +
                                    static_cast<unsigned>(*trap.poisonCharacter));
          }
        }
        const auto promo = trap.pe32Promotion();
        if (promo != game::Pe32TrapPromotion::Common &&
            *targetActorSlot < c.generations.size()) {
          (void)grantPe32TrapPromotion(
              c, profile_, {*targetActorSlot, c.generations[*targetActorSlot]}, promo);
        }
      }
    }
    if (trapScriptSoundId > 0u) {
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue, trapScriptSoundId,
              targetActorSlot.value_or(0u), 0u, targetCell});
    }
  });
  if (terrainEdited)
    ++stats_.terrainEditsExecuted;
}

} // namespace mnm::encounter
