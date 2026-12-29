#include "wizards_internal.hpp"
#include "spell_catalog.hpp"
#include "spell_catalog_internal.hpp"
#include "species.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_los_raycast.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_wizards.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace mnm::encounter::detail {

bool WizardFrame::summonCellInRange(m::Cell a, m::Cell b, m::Extent dims,
                                    unsigned rangeTiles) {
  int dx = std::abs(a.x - b.x);
  int dy = std::abs(a.y - b.y);
  const int dz = std::abs(a.z - b.z);
  if (dims.x > 0 && dx > dims.x / 2)
    dx = dims.x - dx;
  if (dims.y > 0 && dy > dims.y / 2)
    dy = dims.y - dy;
  // Matches PE32 0x4e1400: spells.cfg Range is in full tiles (1 XY tile = 32 fine, 1 Z layer = 16 fine).
  const std::int64_t fdx = std::int64_t(dx) * 32;
  const std::int64_t fdy = std::int64_t(dy) * 32;
  const std::int64_t fdz = std::int64_t(dz) * 16;
  const std::int64_t fr = std::int64_t(rangeTiles) * 32;
  return fdx * fdx + fdy * fdy + fdz * fdz <= fr * fr;
}

std::optional<m::Cell> WizardFrame::summonPoint(unsigned actor, const m::AutonomousCreature &probe,
                                                std::optional<m::Cell> preferredAim,
                                                unsigned maxRange) {
  const auto casterPos = c.world.creatures.at(actor).ai.position;
  const auto dims = c.world.dimensions;
  // INTENTIONAL NATIVE FIX (RBF-07, see docs/retail-bug-fixes.md):
  // Wall-summoning exploit guard — when an explicit aim tile is requested on a real
  // voxel map, every candidate landing cell (including snapped ring/radius neighbors)
  // must have a clear ballistic throw arc from the caster so clicking a solid wall
  // cannot teleport a summon across it.
  const auto clearSummonArc = [&](const m::Cell &cell) -> bool {
    if (!preferredAim.has_value() || c.native.cells.empty() || cell == casterPos)
      return true;
    // Engine Bug #23: Summon spells have Spell.Speed == 0 and previously fell back to
    // speed=16, which is physically capped below ~4.3 tiles for +6-layer uphill throws even
    // in unobstructed air, softlocking Medieval R4 Altaripa's designed podium-to-balcony
    // puzzle (Hermes EVENT_84). minSpeed=32 preserves RBF-07's full solid wall/roof blocking
    // while allowing unobstructed open-atrium uphill summons within spellRange.
    return hasClearBallisticThrowArc(c, profile, actor, cell, probe.ai.type, std::nullopt, 32);
  };
  const auto tryPe32RingPlacement = [&](m::Cell anchor, bool enforceRange) -> std::optional<m::Cell> {
    if (!s.economy.originalRules || !isRealmBattle(profile.bytes) ||
        dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
      return std::nullopt;
    // Exact Chaos.exe 0x004f5230 concentric ring search (cardinal-before-diagonal
    // with local R250 seeded by cell index).
    const std::uint32_t seedCell = std::uint32_t(
        (std::clamp(anchor.z, 0, dims.z - 1) * dims.y +
         std::clamp(anchor.y, 0, dims.y - 1)) *
            dims.x +
        std::clamp(anchor.x, 0, dims.x - 1));
    auto localRng = m::seedRandom(seedCell);
    game::Pe32NearestPlacementInput pin{};
    pin.anchor = {anchor.x, anchor.y, anchor.z};
    pin.speciesId = int(probe.ai.type);
    pin.canFly = probe.flag104 != 0u || probe.ai.flying != 0u;
    pin.movementKind = int(probe.movementKind);
    pin.waterLevel = int(profile.waterLevel);
    pin.mapWidthTiles = dims.x;
    pin.mapHeightTiles = dims.y;
    pin.mapDepthTiles = dims.z;
    pin.wrapToroidal = profile.navigationSeal.empty();
    auto cellOk = [&](game::Pe32IntVec3 q) -> bool {
      const m::Cell cell{q.x, q.y, q.z};
      return (!enforceRange || summonCellInRange(casterPos, cell, dims, maxRange)) &&
             geometry.legal(probe, cell) &&
             clearSummonArc(cell);
    };
    const auto placed = game::pe32FindNearestValidPlacement(
        pin,
        [&]() { return m::nextRandom(localRng); },
        cellOk,
        [&](game::Pe32IntVec3 q) { return !cellOk(q); },
        [&](game::Pe32IntVec3 q) { return geometry.ground(probe, {q.x, q.y, q.z}); },
        cellOk);
    if (placed.found)
      return m::Cell{placed.cell.x, placed.cell.y, placed.cell.z};
    return std::nullopt;
  };
  if (preferredAim && s.economy.originalRules && !c.native.cells.empty() &&
      dims.x > 0 && dims.y > 0 && dims.z > 0) {
    // Exact Chaos.exe 0x0048f490 -> 0x004f5230 (Map::FindFreeCellNear):
    // Concentric (r, k) ring search seeded by cell index (z * dy + y) * dx + x,
    // testing dz = 0, +1, -1, .. +-3, descending to ground when !flag104, requiring
    // valid (0x4f46b0) & !boundary (0x4f41a0) & ground (0x4f4330) & unoccupied (0x4f47d0)
    // and line-of-sight (0x4f4ba0) from first creature-blocked anchor if any.
    const bool sealed = !profile.navigationSeal.empty();
    auto norm = [&](m::Cell q) -> m::Cell {
      if (sealed)
        return {std::clamp(q.x, 0, dims.x - 1), std::clamp(q.y, 0, dims.y - 1),
                std::clamp(q.z, 0, dims.z - 1)};
      return {wrap(q.x, dims.x), wrap(q.y, dims.y), std::clamp(q.z, 0, dims.z - 1)};
    };
    const m::Cell origin = norm(*preferredAim);
    const std::uint32_t seedCell = std::uint32_t(
        (origin.z * dims.y + origin.y) * dims.x + origin.x);
    auto localRng = m::seedRandom(seedCell);
    auto h = geometry.movement();
    const auto params = reconstruction::creature_movement_parameters(geometry.actor(probe.ai.slot));
    auto validAndClear = [&](int nx, int ny, int nz) -> bool {
      if (nz < 0 || nz >= dims.z)
        return false;
      if (sealed && (nx < 0 || nx >= dims.x || ny < 0 || ny >= dims.y))
        return false;
      const m::Cell p = norm({nx, ny, nz});
      const reconstruction::Coordinates q{p.x, p.y, p.z};
      return h.check(reconstruction::MovementCheck::check_46b0, q, params) &&
             !h.check(reconstruction::MovementCheck::check_41a0, q, params);
    };
    bool hasBlockedAnchor = false;
    m::Cell blockedAnchor{};
    for (int r = 0; r <= 5; ++r) {
      for (int k = 0; k <= r; ++k) {
        int count = (r != 0) ? 4 : 2;
        if (k != 0)
          count *= 2;
        if (r == k)
          count /= 2;
        std::array<int, 8> bag{{0, 1, 2, 3, 4, 5, 6, 7}};
        int rem = count;
        while (rem > 0) {
          const int pick = int((m::nextRandom(localRng) & 0x7fffffffu) % unsigned(rem));
          const int cIdx = bag[unsigned(pick)];
          bag[unsigned(pick)] = bag[unsigned(rem - 1)];
          --rem;
          int ox = 0, oy = 0;
          switch (cIdx) {
          case 0: ox = r; oy = k; break;
          case 1: ox = -k; oy = r; break;
          case 2: ox = -r; oy = -k; break;
          case 3: ox = k; oy = -r; break;
          case 4: ox = k; oy = r; break;
          case 5: ox = -r; oy = k; break;
          case 6: ox = -k; oy = -r; break;
          case 7: ox = r; oy = -k; break;
          default: break;
          }
          const int nx = origin.x + ox;
          const int ny = origin.y + oy;
          if (sealed && (nx < 0 || nx >= dims.x || ny < 0 || ny >= dims.y))
            continue;
          int nz = origin.z;
          for (int dz = 0; dz <= 3; ++dz) {
            if (origin.z + dz < dims.z && validAndClear(nx, ny, origin.z + dz)) {
              nz = origin.z + dz;
              break;
            }
            if (origin.z - dz >= 0 && validAndClear(nx, ny, origin.z - dz)) {
              nz = origin.z - dz;
              break;
            }
          }
          const bool needGround =
              (probe.flag104 == 0u) &&
              !(probe.movementKind == 2u && nz < profile.native.environment.waterline);
          if (needGround) {
            while (nz > 0 && !geometry.ground(probe, norm({nx, ny, nz})) &&
                   validAndClear(nx, ny, nz - 1)) {
              --nz;
            }
            if (!geometry.ground(probe, norm({nx, ny, nz})))
              continue;
          }
          if (!validAndClear(nx, ny, nz))
            continue;
          const m::Cell test = norm({nx, ny, nz});
          if (geometry.cell(probe, test) && clearSummonArc(test)) {
            if (!hasBlockedAnchor || geometry.line(probe, blockedAnchor, test))
              return test;
          } else if (!hasBlockedAnchor && probe.ai.type != 22u) {
            blockedAnchor = test;
            hasBlockedAnchor = true;
          }
        }
      }
    }
    return std::nullopt;
  }
  if (preferredAim) {
    const auto target = *preferredAim;
    const auto withinRange = [&](const m::Cell &q) {
      return summonCellInRange(casterPos, q, dims, maxRange);
    };
    const auto tryCell = [&](int nx, int ny, int baseZ) -> std::optional<m::Cell> {
      if (isRealmBattle(profile.bytes)) {
        const bool sealed = !profile.navigationSeal.empty();
        const int maxX = std::max(1, dims.x - int(probe.width));
        const int maxY = std::max(1, dims.y - int(probe.width));
        if (sealed && (nx < 1 || nx > maxX || ny < 1 || ny > maxY))
          return std::nullopt;
        const int wx = sealed ? nx : wrap(nx, dims.x);
        const int wy = sealed ? ny : wrap(ny, dims.y);
        for (int dz : {0, 1, -1, 2, -2}) {
          const int nz = baseZ + dz;
          if (nz < 1 || nz >= dims.z - 1)
            continue;
          const m::Cell q{wx, wy, nz};
          if (withinRange(q) && geometry.legal(probe, q) && geometry.ground(probe, q) &&
              clearSummonArc(q))
            return q;
        }
        return std::nullopt;
      }
      const bool sealed = isRosterBattle(profile.bytes);
      if (sealed && (nx < 0 || nx >= dims.x || ny < 0 || ny >= dims.y))
        return std::nullopt;
      const int wx = sealed ? nx : wrap(nx, dims.x);
      const int wy = sealed ? ny : wrap(ny, dims.y);
      for (int dz : {0, 1, -1}) {
        const int nz = baseZ + dz;
        if (nz < 0 || nz >= dims.z)
          continue;
        const m::Cell q{wx, wy, nz};
        if (withinRange(q) && geometry.legal(probe, q) && geometry.ground(probe, q) &&
            clearSummonArc(q))
          return q;
      }
      return std::nullopt;
    };
    if (const auto exact = tryCell(target.x, target.y, target.z))
      return exact;
    if (const auto ring = tryPe32RingPlacement(target, true))
      return ring;
    for (int radius = 1; radius <= 3; ++radius) {
      for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != radius)
            continue;
          if (const auto near = tryCell(target.x + dx, target.y + dy, target.z))
            return near;
        }
      }
    }
    return std::nullopt;
  }
  const auto origin = casterPos;
  if (s.economy.originalRules && isRealmBattle(profile.bytes) && origin.z > 1) {
    // When an AI wizard casts a summon at its own finePosition (x*32, y*32, z*16)
    // from an elevated dais (e.g. Place of Power), the ballistic throw from
    // (x*32+16, y*32+16) through the NW tile corner (x*32, y*32) drops off the
    // edge into (x-1, y-1, z-1) before hitting ground.
    const bool sealed = !profile.navigationSeal.empty();
    const int nwX = sealed ? (origin.x - 1) : wrap(origin.x - 1, dims.x);
    const int nwY = sealed ? (origin.y - 1) : wrap(origin.y - 1, dims.y);
    const bool nwInBounds =
        !sealed || (nwX >= 1 && nwX <= std::max(1, dims.x - int(probe.width)) &&
                    nwY >= 1 && nwY <= std::max(1, dims.y - int(probe.width)));
    if (nwInBounds &&
        !geometry.ground(probe, {nwX, nwY, origin.z}) &&
        geometry.legal(probe, {nwX, nwY, origin.z - 1}) &&
        geometry.ground(probe, {nwX, nwY, origin.z - 1})) {
      return m::Cell{nwX, nwY, origin.z - 1};
    }
  }
  if (const auto ring = tryPe32RingPlacement(origin, false))
    return ring;
  if (isRealmBattle(profile.bytes)) {
    const bool sealed = !profile.navigationSeal.empty();
    const int maxX = std::max(1, dims.x - int(probe.width));
    const int maxY = std::max(1, dims.y - int(probe.width));
    for (int radius = 1; radius <= 6; ++radius) {
      for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != radius)
            continue;
          const int nx = origin.x + dx;
          const int ny = origin.y + dy;
          if (sealed && (nx < 1 || nx > maxX || ny < 1 || ny > maxY))
            continue;
          const int wx = sealed ? nx : wrap(nx, dims.x);
          const int wy = sealed ? ny : wrap(ny, dims.y);
          for (int dz : {0, 1, -1}) {
            const int nz = origin.z + dz;
            if (nz < 1 || nz >= dims.z - 1)
              continue;
            const m::Cell q{wx, wy, nz};
            if (geometry.legal(probe, q) && geometry.ground(probe, q))
              return q;
          }
        }
      }
    }
    // Fallback for elevated/sloped wizard positions (e.g. authored MPS hills)
    // where surrounding open ground within spell range lies >1 Z layer away.
    for (int radius = 1; radius <= 6; ++radius) {
      for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != radius)
            continue;
          const int nx = origin.x + dx;
          const int ny = origin.y + dy;
          if (sealed && (nx < 1 || nx > maxX || ny < 1 || ny > maxY))
            continue;
          const int wx = sealed ? nx : wrap(nx, dims.x);
          const int wy = sealed ? ny : wrap(ny, dims.y);
          for (int dz : {2, -2, 3, -3, 4, -4}) {
            const int nz = origin.z + dz;
            if (nz < 1 || nz >= dims.z - 1)
              continue;
            const m::Cell q{wx, wy, nz};
            if (summonCellInRange(origin, q, dims, maxRange) &&
                geometry.legal(probe, q) && geometry.ground(probe, q))
              return q;
          }
        }
      }
    }
    return std::nullopt;
  }
  const bool sealed = isRosterBattle(profile.bytes);
  for (int radius = 2; radius <= 5; ++radius)
    for (int x = -radius; x <= radius; ++x)
      for (int y = -radius; y <= radius; ++y) {
        if (std::abs(x) != radius && std::abs(y) != radius)
          continue;
        const int nx = origin.x + x, ny = origin.y + y;
        if (sealed && (nx < 0 || nx >= c.world.dimensions.x ||
                       ny < 0 || ny >= c.world.dimensions.y))
          continue;
        m::Cell q{wrap(nx, c.world.dimensions.x),
                  wrap(ny, c.world.dimensions.y), origin.z};
        if (geometry.legal(probe, q) && geometry.ground(probe, q))
          return q;
      }
  return std::nullopt;
}

bool WizardFrame::summon(unsigned actor, unsigned spell, m::Cell aim, bool explicitTarget) {
  const auto &caster = c.world.creatures.at(actor);
  const auto owner = caster.ai.owner;
  const bool hasExplicitAim = explicitTarget ||
                              aim.x != caster.ai.position.x ||
                              aim.y != caster.ai.position.y ||
                              aim.z != caster.ai.position.z;
  const std::optional<m::Cell> preferred =
      hasExplicitAim ? std::optional<m::Cell>(aim) : std::nullopt;
  const unsigned spellRange =
      spell < s.spells.size() && s.spells[spell].range > 0
          ? unsigned(s.spells[spell].range)
          : 7u;
  if (!profile.dynamicSpecies.empty()) {
    const auto spIt = profile.dynamicSpecies.find(spell);
    if (spIt == profile.dynamicSpecies.end())
      return false;
    const auto &sp = spIt->second;
    auto at = std::find_if(
        c.world.creatures.begin(), c.world.creatures.end(), [&](const auto &a) {
          return cs::nativeWorldSummonAvailable(c, a.ai.slot);
        });
    if (at == c.world.creatures.end())
      return false;
    const unsigned slot = at->ai.slot;
    const auto savedDormant = *at;
    at->ai.slot = slot;
    at->ai.type = sp.type;
    at->ai.kind = 1;
    at->ai.owner = owner;
    at->width = unsigned(sp.nativeType.width);
    at->height = unsigned(sp.nativeType.height);
    at->movementKind = unsigned(sp.nativeType.movementKind);
    // Exact Chaos.exe 0x0048f490 -> 0x00491280 -> 0x004f5230:
    // flying summons (canFly) populate object_104=1 on the placement probe so
    // Map::FindFreeCellNear skips the ground descent requirement and can place
    // flyers airborne at z+1 when the anchor ground cell is occupied/blocked.
    at->flag104 = sp.canFly ? 1u : 0u;
    const auto point = summonPoint(actor, *at, preferred, spellRange);
    *at = savedDormant;
    if (!point)
      return false;
    cs::reuseNativeWorldSummon(c, profile.initial, slot);
    at = c.world.creatures.begin() + std::ptrdiff_t(slot);
    applyLoadedSpeciesToActor(c, slot, owner, sp);
    if (c.native.ownerVisibility) {
      c.native.ownerVisibility->definitions.at(slot) = sp.sight;
      const auto &sharing = c.native.ownerVisibility->sharing;
      const unsigned actorOwner = unsigned(owner);
      for (unsigned observer = 0; observer < 8; ++observer) {
        at->ai.visible[observer] =
            (observer == actorOwner ||
             (c.world.relation[actorOwner][observer] &&
              sharing[actorOwner][observer]))
                ? 30
                : 0;
      }
    }
    if (c.native.worldSummonGenerations)
      c.native.worldSummonGenerations->at(slot) = c.generations.at(slot);
    resetCombatSlot(c, slot, sp.maximumHealth);
    at->ai.active = true;
    refreshPe32CreatureValuation(c, profile, slot);
    s.usedSummonSlots.at(slot) = 1;
    if (!c.native.pe32PhaseSlots.empty() && slot < c.native.pe32PhaseSlots.size()) {
      // Exact Chaos.exe CreatureManager::Alloc: reuse lowest PE32 slot not held
      // by any currently active creature (living or active corpse).
      unsigned cand = 0u;
      for (;;) {
        bool inUse = false;
        for (unsigned i = 0u; i < c.world.creatures.size() && i < c.native.pe32PhaseSlots.size(); ++i) {
          if (i != slot && c.world.creatures[i].ai.active && c.native.pe32PhaseSlots[i] == cand) {
            inUse = true;
            break;
          }
        }
        if (!inUse)
          break;
        ++cand;
      }
      c.native.pe32PhaseSlots[slot] = cand;
      if (cand + 1u > c.native.nextPe32PhaseSlot)
        c.native.nextPe32PhaseSlot = cand + 1u;
    }
    at->ai.position = *point;
    at->ai.home = at->destination = *point;
    if (s.economy.originalRules && at->flag104 != 0u &&
        !geometry.ground(*at, *point)) {
      // Exact Chaos.exe 0x0048f74c -> 0x005070e0: flyers placed without ground
      // support (e.g. z+1 above an occupied/blocked anchor) spawn airborne.
      at->ai.flying = 1u;
    }
    c.execution.at(slot).roamHome = *point;
    geometry.snap(*at, *point);
    geometry.reserve(*at, *point, true);
    // Exact Chaos.exe 0x005065c9 -> 0x0051aa30: Creature::Init checks fire
    // hazard flag 0x10 (0x0051aaab..0x0051ac5b) and morphs trampled terrain
    // (+0xc8 morphKind) under the summoned creature's footprint.
    morphTerrainUnderCreatureFootprint(c, profile, *at);
    if (s.economy.originalRules && !c.native.cells.empty()) {
      const auto d = c.world.dimensions;
      const unsigned span = std::max(1u, at->width);
      bool onBurningCell = false;
      for (unsigned dy = 0u; dy < span && !onBurningCell; ++dy) {
        for (unsigned dx = 0u; dx < span && !onBurningCell; ++dx) {
          const int nx = wrap(point->x + int(dx), d.x);
          const int ny = wrap(point->y + int(dy), d.y);
          for (int z = point->z; z >= point->z - 1 && !onBurningCell; --z) {
            if (z < 0 || z >= d.z)
              continue;
            const std::size_t idx =
                (std::size_t(z) * std::size_t(d.y) + std::size_t(ny)) * std::size_t(d.x) +
                std::size_t(nx);
            if (idx < c.native.cells.size() && (c.native.cells[idx].flags & 0x10u) != 0u)
              onBurningCell = true;
          }
        }
      }
      if (onBurningCell)
        spell_detail::igniteActorFromFireTile(c, profile, *at, UINT32_MAX);
    }
    if (s.economy.originalRules && slot < c.actions.motion.size()) {
      // Exact Chaos.exe 0x00506ac9..0x00506af2 (Creature::Init):
      // If the owner has a wizard, call 0x00508250(wiz.x, wiz.y) (leaving
      // Creature::Init's zeroed direction = 0 if dx == 0 && dy == 0);
      // only default to direction = 3 (SE) when no wizard exists for owner.
      unsigned initDir = 3u;
      const auto dims = c.world.dimensions;
      for (const auto &w : c.world.creatures) {
        if (w.ai.active && w.ai.health && w.ai.owner == owner &&
            m::isWizardKind(w.ai.kind)) {
          initDir = 0u;
          const int dx = game::pe32TorusSignedDelta(w.ai.position.x, point->x, dims.x);
          const int dy = game::pe32TorusSignedDelta(w.ai.position.y, point->y, dims.y);
          if (const auto f = cs::nativeFacingFromDelta(
                  dx, dy, profile.native.cameraTurn, false)) {
            initDir = f->direction;
          }
          break;
        }
      }
      c.actions.motion[slot].direction = initDir;
      c.execution.at(slot).animationFacing =
          (initDir - 2u * profile.native.cameraTurn) & 7u;
    }
    commands.reset(*at);
    increment(s.summons);
    // Exact Chaos.exe 0x00494f28 (EffectType 8 summon materialize): plays 0x2d6 (726)
    // only when owner == localOwner ([0x644520]) or the summon cell's FOW brightness
    // exceeds AmbientLight (-50, 0x005e18e8) under Map::BuildLightKernels (R=17, ramp=7).
    bool play726 = !s.economy.originalRules ||
                   (owner >= 0 && owner < 8 && c.world.human.at(unsigned(owner)));
    if (!play726) {
      const auto dims = c.world.dimensions;
      for (const auto &obs : c.world.creatures) {
        if (!living(obs) || obs.ai.owner < 0 || obs.ai.owner >= 8)
          continue;
        bool humanView = c.world.human.at(unsigned(obs.ai.owner));
        if (!humanView && c.native.ownerVisibility) {
          for (unsigned h = 0u; h < 8u; ++h) {
            if (c.world.human.at(h) &&
                c.world.relation[unsigned(obs.ai.owner)][h] &&
                c.native.ownerVisibility->sharing[unsigned(obs.ai.owner)][h]) {
              humanView = true;
              break;
            }
          }
        }
        if (!humanView)
          continue;
        const int dx = std::abs(game::pe32TorusSignedDelta(obs.ai.position.x, point->x, dims.x));
        const int dy = std::abs(game::pe32TorusSignedDelta(obs.ai.position.y, point->y, dims.y));
        const int dz = std::abs((obs.ai.position.z >> 1) - (point->z >> 1));
        if (dx >= 17 || dy >= 17 || dz >= 17)
          continue;
        const int dxy = int(std::hypot(double(dx * 7), double(dy * 7)));
        const int d3d = int(std::hypot(double(dxy), double(dz * 7)));
        const int att = std::clamp(d3d + (127 - 17 * 7), 0, 127);
        if (-att > -50) {
          play726 = true;
          break;
        }
      }
    }
    if (play726) {
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue, 726u,
              slot, spell, *point});
    }
    return true;
  }
  auto at = std::find_if(
      c.world.creatures.begin(), c.world.creatures.end(), [&](const auto &a) {
        return a.ai.owner == owner && a.ai.type == spell &&
               cs::nativeWorldSummonAvailable(c, a.ai.slot);
      });
  if (at == c.world.creatures.end())
    return false;
  const auto point = summonPoint(actor, *at, preferred, spellRange);
  if (!point)
    return false;
  cs::reuseNativeWorldSummon(c, profile.initial, at->ai.slot);
  if (isVeterancyBattle(profile.bytes))
    resetVeterancy(c, at->ai.slot);
  at->ai.health = at->ai.maximumHealth;
  at->ai.active = true;
  s.usedSummonSlots.at(at->ai.slot) = 1;
  if (!c.native.pe32PhaseSlots.empty() &&
      at->ai.slot < c.native.pe32PhaseSlots.size()) {
    unsigned cand = 0u;
    for (;;) {
      bool inUse = false;
      for (unsigned i = 0u; i < c.world.creatures.size() && i < c.native.pe32PhaseSlots.size(); ++i) {
        if (i != at->ai.slot && c.world.creatures[i].ai.active && c.native.pe32PhaseSlots[i] == cand) {
          inUse = true;
          break;
        }
      }
      if (!inUse)
        break;
      ++cand;
    }
    c.native.pe32PhaseSlots[at->ai.slot] = cand;
    if (cand + 1u > c.native.nextPe32PhaseSlot)
      c.native.nextPe32PhaseSlot = cand + 1u;
  }
  at->ai.position = *point;
  at->ai.home = at->destination = *point;
  c.execution.at(at->ai.slot).roamHome = *point;
  geometry.snap(*at, *point);
  geometry.reserve(*at, *point, true);
  commands.reset(*at);
  if (s.economy.originalRules && !c.native.cells.empty()) {
    // Exact Chaos.exe 0x0051aaab..0x0051ac5b (Creature::PlaceOnMap / MoveTo):
    // placing a newly summoned creature onto a cell with fire hazard flag 0x10
    // (at z or z-1) immediately ignites it with CreatureDef.burnTime and SPELL_58.Data1.
    const auto d = c.world.dimensions;
    const unsigned span = std::max(1u, at->width);
    bool onBurningCell = false;
    for (unsigned dy = 0u; dy < span && !onBurningCell; ++dy) {
      for (unsigned dx = 0u; dx < span && !onBurningCell; ++dx) {
        const int nx = wrap(point->x + int(dx), d.x);
        const int ny = wrap(point->y + int(dy), d.y);
        for (int z = point->z; z >= point->z - 1 && !onBurningCell; --z) {
          if (z < 0 || z >= d.z)
            continue;
          const std::size_t idx =
              (std::size_t(z) * std::size_t(d.y) + std::size_t(ny)) * std::size_t(d.x) +
              std::size_t(nx);
          if (idx < c.native.cells.size() && (c.native.cells[idx].flags & 0x10u) != 0u)
            onBurningCell = true;
        }
      }
    }
    if (onBurningCell)
      spell_detail::igniteActorFromFireTile(c, profile, *at, UINT32_MAX);
  }
  if (!c.native.worldSummonGenerations && c.native.mixedSummonSources &&
      !c.world.human.at(unsigned(owner))) {
    auto &sources = *c.native.mixedSummonSources;
    const auto slot = at->ai.slot;
    const auto atSource = std::lower_bound(
        sources.begin(), sources.end(), slot,
        [](const auto &source, unsigned id) { return source.actor < id; });
    sources.insert(atSource, cs::makeNativeOwnerSingleton(
                                unsigned(owner), slot, c.seed + slot));
  }
  increment(s.summons);
  bool play726 = !s.economy.originalRules ||
                 (owner >= 0 && owner < 8 && c.world.human.at(unsigned(owner)));
  if (!play726) {
    const auto dims = c.world.dimensions;
    for (const auto &obs : c.world.creatures) {
      if (!living(obs) || obs.ai.owner < 0 || obs.ai.owner >= 8)
        continue;
      bool humanView = c.world.human.at(unsigned(obs.ai.owner));
      if (!humanView && c.native.ownerVisibility) {
        for (unsigned h = 0u; h < 8u; ++h) {
          if (c.world.human.at(h) &&
              c.world.relation[unsigned(obs.ai.owner)][h] &&
              c.native.ownerVisibility->sharing[unsigned(obs.ai.owner)][h]) {
            humanView = true;
            break;
          }
        }
      }
      if (!humanView)
        continue;
      const int dx = std::abs(game::pe32TorusSignedDelta(obs.ai.position.x, point->x, dims.x));
      const int dy = std::abs(game::pe32TorusSignedDelta(obs.ai.position.y, point->y, dims.y));
      const int dz = std::abs((obs.ai.position.z >> 1) - (point->z >> 1));
      if (dx >= 17 || dy >= 17 || dz >= 17)
        continue;
      const int dxy = int(std::hypot(double(dx * 7), double(dy * 7)));
      const int d3d = int(std::hypot(double(dxy), double(dz * 7)));
      const int att = std::clamp(d3d + (127 - 17 * 7), 0, 127);
      if (-att > -50) {
        play726 = true;
        break;
      }
    }
  }
  if (play726) {
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue, 726u,
            at->ai.slot, spell, *point});
  }
  return true;
}

void WizardFrame::setSummonThrowPlacement(const cs::Continuation &c,
                                          cs::NativeWizardEffect &e,
                                          int fx, int fy, int fz) {
  const auto dims = c.world.dimensions;
  const unsigned w = unsigned(std::max(1, dims.x));
  const unsigned h = unsigned(std::max(1, dims.y));
  const unsigned l = unsigned(std::max(1, dims.z));
  const unsigned ux = unsigned(wrap(fx, int(w * 32u)));
  const unsigned uy = unsigned(wrap(fy, int(h * 32u)));
  const unsigned uz = unsigned(std::clamp(fz, 0, int(l * 16u - 1u)));
  e.placement.active = true;
  e.placement.initialized = true;
  e.placement.type = 6u; // PE32 THROWCAST
  e.placement.units = {ux, uy, uz};
  e.placement.position = {ux >> 5, uy >> 5, uz >> 4};
  e.placement.cell =
      (e.placement.position[2] * h + e.placement.position[1]) * w +
      e.placement.position[0];
  e.placement.parameters[0] = ux;
  e.placement.parameters[1] = uy;
  e.placement.parameters[2] = uz;
  e.placement.next = r::NoEffect;
}

std::array<int, 3> WizardFrame::evaluateSummonArcFine(const m::Cell &origin,
                                                      const m::Cell &aim,
                                                      m::Extent dims,
                                                      double t) {
  const double u = std::clamp(t, 0.0, 1.0);
  // Authentic Chaos.exe THROWCAST (Effect 6) trajectory observed via MnmOracle.dll v2:
  // launches from wizard staff height (origin.z*16 + 16), arcs gently (~1.0-1.5 tiles
  // above ground so it clears creatures without shooting off-screen), and lands at aim.z*16.
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int dxTiles = game::pe32TorusSignedDelta(aim.x, origin.x, dims.x);
  const int dyTiles = game::pe32TorusSignedDelta(aim.y, origin.y, dims.y);
  const double sx = double(origin.x * 32 + 16);
  const double sy = double(origin.y * 32 + 16);
  const double sz = double(origin.z * 16 + 28);
  const double ez = double(aim.z * 16 + 4);
  const double distTiles = std::hypot(double(dxTiles), double(dyTiles));
  const double arcPeak = 16.0 + std::min(10.0, distTiles * 1.5);
  const double fx = sx + double(dxTiles * 32) * u;
  const double fy = sy + double(dyTiles * 32) * u;
  const double fz = sz + (ez - sz) * u + 4.0 * arcPeak * u * (1.0 - u);
  return {wrap(int(std::lround(fx)), spanFx),
          wrap(int(std::lround(fy)), spanFy),
          int(std::lround(fz))};
}

std::optional<m::Cell> WizardFrame::resolveSummonDestination(unsigned actor, unsigned spell,
                                                             m::Cell aim) {
  const auto &caster = c.world.creatures.at(actor);
  const auto owner = caster.ai.owner;
  const bool hasExplicitAim = aim.x != caster.ai.position.x ||
                              aim.y != caster.ai.position.y ||
                              aim.z != caster.ai.position.z;
  const std::optional<m::Cell> preferred =
      hasExplicitAim ? std::optional<m::Cell>(aim) : std::nullopt;
  const unsigned spellRange =
      spell < s.spells.size() && s.spells[spell].range > 0
          ? unsigned(s.spells[spell].range)
          : 7u;
  unsigned inFlightForOwner = 0u;
  unsigned inFlightForSpell = 0u;
  for (const auto &ef : s.effects) {
    if (ef.active && ef.extended &&
        ef.extended->kind == cs::NativeExtendedEffectKind::summonThrow &&
        ef.extended->owner == unsigned(owner)) {
      ++inFlightForOwner;
      if (ef.spell == spell)
        ++inFlightForSpell;
    }
  }
  if (!profile.dynamicSpecies.empty()) {
    const auto spIt = profile.dynamicSpecies.find(spell);
    if (spIt == profile.dynamicSpecies.end())
      return std::nullopt;
    const auto &sp = spIt->second;
    unsigned freeSlots = 0u;
    auto firstFree = c.world.creatures.end();
    for (auto it = c.world.creatures.begin(); it != c.world.creatures.end(); ++it) {
      if (cs::nativeWorldSummonAvailable(c, it->ai.slot)) {
        if (firstFree == c.world.creatures.end())
          firstFree = it;
        ++freeSlots;
      }
    }
    if (firstFree == c.world.creatures.end() || freeSlots <= inFlightForOwner)
      return std::nullopt;
    const unsigned slot = firstFree->ai.slot;
    const auto savedDormant = *firstFree;
    firstFree->ai.slot = slot;
    firstFree->ai.type = sp.type;
    firstFree->ai.kind = 1;
    firstFree->ai.owner = owner;
    firstFree->width = unsigned(sp.nativeType.width);
    firstFree->height = unsigned(sp.nativeType.height);
    firstFree->movementKind = unsigned(sp.nativeType.movementKind);
    const auto point = summonPoint(actor, *firstFree, preferred, spellRange);
    *firstFree = savedDormant;
    return point;
  }
  unsigned freeSlots = 0u;
  auto firstFree = c.world.creatures.end();
  for (auto it = c.world.creatures.begin(); it != c.world.creatures.end(); ++it) {
    if (it->ai.owner == owner && it->ai.type == spell &&
        cs::nativeWorldSummonAvailable(c, it->ai.slot)) {
      if (firstFree == c.world.creatures.end())
        firstFree = it;
      ++freeSlots;
    }
  }
  if (firstFree == c.world.creatures.end() || freeSlots <= inFlightForSpell)
    return std::nullopt;
  return summonPoint(actor, *firstFree, preferred, spellRange);
}

bool WizardFrame::launchSummonThrow(unsigned actor, unsigned spell, m::Cell aim,
                                    std::optional<m::Cell> aimFineOverride) {
  const auto &casterRef = c.world.creatures.at(actor);
  const bool hasExplicitAim = aim.x != casterRef.ai.position.x ||
                              aim.y != casterRef.ai.position.y ||
                              aim.z != casterRef.ai.position.z;
  std::optional<m::Cell> dest;
  if (s.economy.originalRules && hasExplicitAim && !c.native.cells.empty() &&
      c.world.dimensions.x > 0 && c.world.dimensions.y > 0 && c.world.dimensions.z > 0) {
    // Exact Chaos.exe 0x0048b4ee -> 0x0048f490: ET 6 throws toward the raw command aim
    // cell and resolves nearest legal spawn tile via 0x004f5230 only on impact.
    unsigned inFlight = 0u;
    for (const auto &ef : s.effects) {
      if (ef.active && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::summonThrow &&
          int(ef.extended->owner) == casterRef.ai.owner)
        ++inFlight;
    }
    unsigned freeSlots = 0u;
    if (!profile.dynamicSpecies.empty()) {
      if (profile.dynamicSpecies.find(spell) != profile.dynamicSpecies.end()) {
        for (const auto &a : c.world.creatures) {
          if (cs::nativeWorldSummonAvailable(c, a.ai.slot))
            ++freeSlots;
        }
      }
    } else {
      for (const auto &a : c.world.creatures) {
        if (a.ai.owner == casterRef.ai.owner && a.ai.type == spell &&
            cs::nativeWorldSummonAvailable(c, a.ai.slot))
          ++freeSlots;
      }
    }
    if (freeSlots <= inFlight)
      return false;
    dest = aim;
  } else {
    dest = resolveSummonDestination(actor, spell, aim);
    if (!dest)
      return false;
  }
  unsigned slot = UINT32_MAX;
  for (unsigned i = 0; i < s.effects.size(); ++i) {
    if (!s.effects[i].active &&
        (!s.economy.originalRules || !isPe32EffectSlotBusy(c, i))) {
      slot = i;
      break;
    }
  }
  if (slot == UINT32_MAX) {
    if (s.effects.size() < s.effectCapacity) {
      slot = unsigned(s.effects.size());
      s.effects.emplace_back();
    } else {
      // Pool full: fall back cleanly to immediate summon so cast is never dropped.
      return summon(actor, spell, *dest);
    }
  }
  const auto &caster = c.world.creatures.at(actor);
  auto &e = s.effects.at(slot);
  const unsigned nextGen = e.generation ? e.generation + 1u : 1u;
  e = {};
  e.active = true;
  e.generation = nextGen;
  e.spell = spell;
  e.movement = {};
  cs::NativeExtendedEffect ex;
  ex.kind = cs::NativeExtendedEffectKind::summonThrow;
  ex.source = actor;
  ex.target = UINT32_MAX;
  ex.owner = unsigned(caster.ai.owner);
  ex.origin = caster.ai.position;
  ex.aim = *dest;
  ex.radius = 1u;
  ex.damage = int(std::min<unsigned>(costs.at(spell), 100000u));
  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  if (s.economy.originalRules && !c.native.cells.empty() &&
      dims.x > 0 && dims.y > 0 && dims.z > 0) {
    // Exact Chaos.exe 0x0057b915..0x0057b99e + 0x004e2a00 + 0x00489080:
    // Solve ballistic lob velocity with terrain & creature blocking probes and step live.
    const unsigned dir = actor < c.actions.motion.size()
                             ? (c.actions.motion[actor].direction & 7u)
                             : 0u;
    const m::Cell off =
        caster.ai.type < profile.native.types.size()
            ? profile.native.types[caster.ai.type].muzzleOffsets.at(dir)
            : m::Cell{};
    const int aimXY = caster.aimXY > 0 ? caster.aimXY : int(caster.width) * 16;
    const int aimZ = caster.aimZ > 0 ? caster.aimZ : int(caster.height) * 8;
    const game::Pe32IntVec3 bOrigin{
        wrap(caster.finePosition.x + aimXY + off.x, spanFx),
        wrap(caster.finePosition.y + aimXY + off.y, spanFy),
        std::clamp(caster.finePosition.z + aimZ + off.z, 0, maxFz)};
    // Exact Chaos.exe owner_campaign_summon.cpp:200 (0x004426d0 -> 0x0057b915):
    // when an AI wizard casts a self-aim summon (no enemy placement target), it
    // submits caster.finePosition (the NW corner x*32, y*32, z*16 of its tile)
    // rather than a pre-selected neighbor tile center.
    const bool aiSelfAim = !hasExplicitAim && caster.ai.owner >= 0 &&
                           caster.ai.owner < 8 &&
                           !c.world.human.at(unsigned(caster.ai.owner));
    const game::Pe32IntVec3 bAim =
        aimFineOverride
            ? game::Pe32IntVec3{
                  wrap(aimFineOverride->x, spanFx),
                  wrap(aimFineOverride->y, spanFy),
                  std::clamp(aimFineOverride->z, 0, maxFz)}
            : (aiSelfAim
                   ? game::Pe32IntVec3{
                         wrap(caster.finePosition.x, spanFx),
                         wrap(caster.finePosition.y, spanFy),
                         std::clamp(caster.finePosition.z, 0, maxFz)}
                   : game::Pe32IntVec3{
                         wrap(dest->x * 32 + 16, spanFx),
                         wrap(dest->y * 32 + 16, spanFy),
                         std::clamp(dest->z * 16 + 8, 0, maxFz)});
    const int speed = std::clamp(
        (spell < s.spells.size() && s.spells[spell].speed > 0) ? s.spells[spell].speed : 16,
        8, 48);
    const std::size_t terrainCount = profile.native.terrain.size();
    auto voxelProbe = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                          std::int32_t vx, std::int32_t vy,
                          std::int32_t vz) -> bool {
      if (tz < 0 || tz >= dims.z)
        return true;
      const int wx = wrap(tx, dims.x);
      const int wy = wrap(ty, dims.y);
      const std::size_t idx =
          (std::size_t(tz) * std::size_t(dims.y) + std::size_t(wy)) *
              std::size_t(dims.x) +
          std::size_t(wx);
      if (idx >= c.native.cells.size())
        return false;
      const auto &cell = c.native.cells[idx];
      if (cell.kind == 0u || cell.kind >= terrainCount)
        return false;
      game::Pe32VoxelMask32 mask{};
      for (std::size_t i = 0u; i < 32u; ++i)
        mask[i] = std::to_integer<std::uint8_t>(profile.native.terrain[cell.kind].unknown_00[i]);
      return game::pe32IsTerrainVoxelSolid(mask, vx & 7, vy & 7, vz & 3);
    };
    auto creatureProbe = [&](std::int32_t cx, std::int32_t cy, std::int32_t zCell,
                             std::int32_t cellGx, std::int32_t cellGy, bool isFine,
                             const std::function<void(std::int32_t, std::int32_t)> &blockSpan) {
      if (zCell < 0 || zCell >= dims.z)
        return;
      const int wx = wrap(cx, dims.x);
      const int wy = wrap(cy, dims.y);
      const std::size_t idx =
          (std::size_t(zCell) * std::size_t(dims.y) + std::size_t(wy)) *
              std::size_t(dims.x) +
          std::size_t(wx);
      if (idx >= c.native.cells.size())
        return;
      const auto &cell = c.native.cells[idx];
      if ((cell.flags & 0x3u) == 0u || cell.occupant == 0xffffu)
        return;
      const unsigned ordinal = unsigned(cell.occupant - 1u);
      if (ordinal == actor || ordinal >= c.world.creatures.size())
        return;
      const auto &other = c.world.creatures[ordinal];
      if (!living(other) || other.ai.type == 27u)
        return;
      const std::int32_t zPx = zCell * 16;
      if (!isFine) {
        blockSpan(zPx, 16);
        return;
      }
      const std::int32_t dx =
          game::pe32TorusSignedDelta(cellGx, other.finePosition.x, spanFx);
      const std::int32_t dy =
          game::pe32TorusSignedDelta(cellGy, other.finePosition.y, spanFy);
      const std::int32_t boundXY = std::min<std::int32_t>(64, int(other.width) * 32);
      if (dx < 0 || dx >= boundXY || dy < 0 || dy >= boundXY)
        return;
      const std::int32_t actorTop = other.finePosition.z + int(other.height) * 16;
      const std::int32_t zLo = std::max(zPx, other.finePosition.z);
      std::int32_t zHi = actorTop;
      if (std::uint32_t(zPx) <= std::uint32_t(actorTop - 31))
        zHi = zPx + 16;
      zHi = std::min<std::int32_t>(zHi, dims.z * 16);
      if (zLo >= zHi)
        return;
      const auto hb = game::Pe32CreatureHitbox::init(
          int(other.height), other.width == 2u);
      for (std::int32_t zi = zLo; zi < zHi; zi += 4) {
        const std::int32_t dz = zi - other.finePosition.z;
        if (hb.contains(dx, dy, dz))
          blockSpan(zi, 4);
      }
    };
    const auto sol = game::pe32SolveBallisticThrowVelocity(
        bOrigin, bAim, speed, dims.x, dims.y, dims.z, voxelProbe, true,
        game::kPe32BallisticGravity, nullptr, creatureProbe);
    if (sol.clear || sol.vx != 0.0f || sol.vy != 0.0f || sol.vz != 0.0f) {
      ex.pulseInterval = 80u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 85u;
      setSummonThrowPlacement(c, e, bOrigin.x, bOrigin.y, bOrigin.z);
      auto floatBits = [](float v) -> std::uint32_t {
        std::uint32_t u = 0u;
        std::memcpy(&u, &v, sizeof(u));
        return u;
      };
      e.placement.parameters[0] = static_cast<std::uint32_t>(bOrigin.x);
      e.placement.parameters[1] = static_cast<std::uint32_t>(bOrigin.y);
      e.placement.parameters[2] = static_cast<std::uint32_t>(bOrigin.z);
      e.placement.parameters[3] = floatBits(sol.vx);
      e.placement.parameters[4] = floatBits(sol.vy);
      e.placement.parameters[5] = floatBits(sol.vz);
      e.placement.parameters[6] = 0u;
      e.placement.parameters[7] = 1u;
      if (s.economy.originalRules) {
        e.placement.parameters[spell_detail::kPe32FireClusterOrdParam] =
            spell_detail::allocatePe32FireClusterOrd(s, c.native.tick, 2u,
                                                     &c.native.projectiles, 0u);
      }
      ex.trailCells.push_back(ex.origin);
      e.extended = std::move(ex);
      return true;
    }
  }
  // Exact Chaos.exe THROWCAST -> SUMMON_CREATURE timing: SpellDef[spell].Speed
  // (16 fine units/tick = 0.5 tiles/tick) plus launch & materialization frames.
  const int dxTiles =
      game::pe32TorusSignedDelta(dest->x, ex.origin.x, c.world.dimensions.x);
  const int dyTiles =
      game::pe32TorusSignedDelta(dest->y, ex.origin.y, c.world.dimensions.y);
  const double distFine =
      std::hypot(double(dxTiles) * 32.0, double(dyTiles) * 32.0);
  const double spellSpeed =
      (spell < s.spells.size() && s.spells[spell].speed > 0)
          ? double(s.spells[spell].speed)
          : 16.0;
  // Exact Chaos.exe THROWCAST -> SUMMON_CREATURE timing:
  // dx=2 (64 fine, speed=16) lands at cast+7 (travel=6); dx=3 (96 fine) lands at cast+8 (travel=7).
  const unsigned travelTicks =
      (distFine <= 48.0)
          ? 3u
          : (spell == 22u && spellSpeed >= 20.0)
                ? unsigned(std::clamp(int(std::floor(distFine / spellSpeed)) + 1, 3, 24))
                : (distFine <= 72.0 && spellSpeed <= 16.0)
                      ? unsigned(std::clamp(int(std::ceil(distFine / spellSpeed)) + 2, 5, 24))
                      : unsigned(std::clamp(int(std::ceil(distFine / spellSpeed)) + 1, 5, 24));
  ex.pulseInterval = travelTicks;
  ex.pulseCounter = 0u;
  ex.remainingTicks = travelTicks;
  const auto p0 = evaluateSummonArcFine(ex.origin, ex.aim, c.world.dimensions, 0.0);
  setSummonThrowPlacement(c, e, p0[0], p0[1], p0[2]);
  ex.trailCells.push_back(ex.origin);
  e.extended = std::move(ex);
  return true;
}

bool WizardFrame::advanceSummonThrowAtSlot(unsigned i) {
  if (i >= s.effects.size())
    return false;
  auto &e = s.effects[i];
  if (!e.active || !e.extended ||
      e.extended->kind != cs::NativeExtendedEffectKind::summonThrow)
    return false;
  auto &ex = *e.extended;
  if (ex.appliedCount == c.native.tick + 1u)
    return false;
  ex.appliedCount = c.native.tick + 1u;
  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  if (s.economy.originalRules && e.placement.active &&
      e.placement.parameters[7] == 1u && dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      !c.native.cells.empty()) {
    auto bitsToFloat = [](std::uint32_t u) -> float {
      float v = 0.0f;
      std::memcpy(&v, &u, sizeof(v));
      return v;
    };
    const game::Pe32IntVec3 bOrigin{
        static_cast<std::int32_t>(e.placement.parameters[0]),
        static_cast<std::int32_t>(e.placement.parameters[1]),
        static_cast<std::int32_t>(e.placement.parameters[2])};
    const float vx = bitsToFloat(e.placement.parameters[3]);
    const float vy = bitsToFloat(e.placement.parameters[4]);
    const float vz = bitsToFloat(e.placement.parameters[5]);
    std::int32_t accDist = static_cast<std::int32_t>(e.placement.parameters[6]);
    std::int32_t x = static_cast<std::int32_t>(e.placement.units[0]);
    std::int32_t y = static_cast<std::int32_t>(e.placement.units[1]);
    std::int32_t z = static_cast<std::int32_t>(e.placement.units[2]);
    const std::int32_t frame = static_cast<std::int32_t>(++ex.pulseCounter);
    const auto arc = game::pe32EvalBallisticArcStep(bOrigin, vx, vy, vz, frame, dims.z);
    if (arc.outOfZBounds || frame > 80) {
      e.active = false;
      e.extended.reset();
      return false;
    }
    const std::int32_t nx = wrap(arc.nextSubPos.x, spanFx);
    const std::int32_t ny = wrap(arc.nextSubPos.y, spanFy);
    const std::int32_t nz = arc.nextSubPos.z;
    const std::int32_t spellSubRange =
        static_cast<std::int32_t>((e.spell < s.spells.size() && s.spells[e.spell].range > 0)
                                      ? s.spells[e.spell].range
                                      : 7) * 32;
    const std::size_t terrainCount = profile.native.terrain.size();
    // Exact Chaos.exe 0x004891c3..0x004891e0 -> 0x004df4f2: ET 6 ballistic
    // step passes &accDist (+0x1ce) to Ray3D::init, resetting accDist = 0 each tick.
    accDist = 0;
    auto ray = game::Pe32Ray3D::init(x, y, z, nx, ny, nz, dims.x, dims.y, 32, &accDist);
    bool hitTerrain = false;
    unsigned hitCreatureSlot = UINT32_MAX;
    m::Cell curCell{x >> 5, y >> 5, z >> 4};
    m::Cell hitCell = curCell;
    bool destroyedOob = false;
    for (unsigned st = 0u; st < 1000u; ++st) {
      if (x == nx && y == ny && z == nz)
        break;
      ray.step(x, y, z, accDist);
      if (z < 0 || z >= dims.z * 16) {
        destroyedOob = true;
        break;
      }
      x = wrap(x, spanFx);
      y = wrap(y, spanFy);
      const int cx = x >> 5;
      const int cy = y >> 5;
      const int cz = z >> 4;
      curCell = {cx, cy, cz};
      const std::size_t cIdx =
          (std::size_t(cz) * std::size_t(dims.y) + std::size_t(cy)) *
              std::size_t(dims.x) +
          std::size_t(cx);
      if (cIdx < c.native.cells.size()) {
        const auto &cell = c.native.cells[cIdx];
        if ((cell.flags & 0x4000u) != 0u) {
          hitTerrain = true;
          hitCell = curCell;
          break;
        }
        if (cell.kind != 0u && cell.kind < terrainCount) {
          game::Pe32VoxelMask32 mask{};
          for (std::size_t k = 0u; k < 32u; ++k)
            mask[k] = std::to_integer<std::uint8_t>(
                profile.native.terrain[cell.kind].unknown_00[k]);
          if (game::pe32IsTerrainVoxelSolid(mask, (x >> 2) & 7, (y >> 2) & 7,
                                            (z >> 2) & 3)) {
            hitTerrain = true;
            hitCell = curCell;
            break;
          }
        }
        for (std::size_t n = 0u; n < 27u && hitCreatureSlot == UINT32_MAX; ++n) {
          const game::Pe32IntVec3 off =
              (n == 0u) ? game::Pe32IntVec3{0, 0, 0} : game::kPe32NeighborOffsets27[n];
          const int nzCell = cz + off.z;
          if (nzCell < 0 || nzCell >= dims.z)
            continue;
          const int nxCell = wrap(cx + off.x, dims.x);
          const int nyCell = wrap(cy + off.y, dims.y);
          const std::size_t nIdx =
              (std::size_t(nzCell) * std::size_t(dims.y) + std::size_t(nyCell)) *
                  std::size_t(dims.x) +
              std::size_t(nxCell);
          if (nIdx >= c.native.cells.size())
            continue;
          const std::uint16_t occVal = c.native.cells[nIdx].occupant;
          if (occVal == 0xffffu)
            continue;
          const unsigned occSlot = unsigned(occVal - 1u);
          if (occSlot >= c.world.creatures.size() || occSlot == ex.source)
            continue;
          const auto &occ = c.world.creatures[occSlot];
          if (!living(occ) || occ.ai.type == 27u)
            continue;
          const int odx = game::pe32TorusSignedDelta(x, occ.finePosition.x, spanFx);
          const int ody = game::pe32TorusSignedDelta(y, occ.finePosition.y, spanFy);
          const int odz = z - occ.finePosition.z;
          const auto hb = game::Pe32CreatureHitbox::init(
              int(occ.height), occ.width == 2u);
          if (hb.contains(odx, ody, odz)) {
            hitCreatureSlot = occSlot;
            hitCell = curCell;
            break;
          }
        }
        if (hitCreatureSlot != UINT32_MAX)
          break;
      }
      if ((accDist / 2) > (spellSubRange + 32)) {
        destroyedOob = true;
        break;
      }
    }
    if (destroyedOob) {
      e.active = false;
      e.extended.reset();
      return false;
    }
    if (hitTerrain || hitCreatureSlot < c.world.creatures.size()) {
      const unsigned source = ex.source;
      const unsigned spell = e.spell;
      const unsigned refundMana = unsigned(std::max(0, ex.damage)) * 256u;
      bool materialized = false;
      if (source < c.world.creatures.size() && living(c.world.creatures.at(source))) {
        if (summon(source, spell, hitCell, true)) {
          materialized = true;
        } else if (refundMana > 0u) {
          mana(source, refundMana);
        }
      }
      if (materialized) {
        // Morph ET 6 in-place to ET 8 summon puff (active spawnTick..spawnTick+8 = 9 ticks,
        // freed on spawnTick+9, matching Chaos.exe EffectManager slot hold and
        // campaign_mission_deployments.cpp) using a resolved terrainEdit carrier.
        e.spell = 38u;
        e.placement.active = false;
        e.placement.type = 8u;
        ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
        ex.resolved = true;
        ex.radius = 0u;
        ex.pulseInterval = 1u;
        ex.hopsRemaining = 8u;
        // Exact Chaos.exe 0x00489200 + 0x00494ab0 (ET 8 CREATESPELL animation length):
        // 2x2/special species {2, 4, 6, 7, 8, 9, 17, 18} select ANI_17..19 (8 ticks);
        // standard species select ANI_14 (Chaos, 9t), ANI_15 (Law, 9t), or ANI_16 (Neutral, 8t).
        const bool isLargeOrSpecialCreateAnim =
            spell == 2u || spell == 4u || spell == 6u || spell == 7u ||
            spell == 8u || spell == 9u || spell == 17u || spell == 18u;
        const unsigned align =
            (spell >= 1u && spell < s.spellMeta.size()) ? s.spellMeta[spell].alignment : 1u;
        ex.remainingTicks =
            (!isLargeOrSpecialCreateAnim && (align == 0u || align == 2u)) ? 9u : 8u;
        ex.appliedCount = c.native.tick + 1u;
      } else {
        e.active = false;
        e.extended.reset();
      }
      return materialized;
    }
    const unsigned uFx = unsigned(wrap(x, spanFx));
    const unsigned uFy = unsigned(wrap(y, spanFy));
    const unsigned uFz = unsigned(std::clamp(z, 0, maxFz));
    const unsigned cx = uFx >> 5;
    const unsigned cy = uFy >> 5;
    const unsigned cz = uFz >> 4;
    e.placement.units = {uFx, uFy, uFz};
    e.placement.position = {cx, cy, cz};
    e.placement.cell = (cz * unsigned(dims.y) + cy) * unsigned(dims.x) + cx;
    e.placement.parameters[6] = static_cast<std::uint32_t>(accDist);
    const m::Cell trailCell{int(cx), int(cy), int(cz)};
    if (ex.trailCells.size() < 64 &&
        (ex.trailCells.empty() || !(ex.trailCells.back() == trailCell)))
      ex.trailCells.push_back(trailCell);
    ex.remainingTicks = std::max(ex.remainingTicks, 2u);
    return false;
  }
  ++ex.pulseCounter;
  const unsigned total = std::max(1u, ex.pulseInterval);
  const double t = double(std::min(ex.pulseCounter, total)) / double(total);
  const auto pt = evaluateSummonArcFine(ex.origin, ex.aim, c.world.dimensions, t);
  setSummonThrowPlacement(c, e, pt[0], pt[1], pt[2]);
  const m::Cell curCell{int(e.placement.position[0]),
                        int(e.placement.position[1]),
                        int(e.placement.position[2])};
  if (ex.trailCells.size() < 64 &&
      (ex.trailCells.empty() || !(ex.trailCells.back() == curCell)))
    ex.trailCells.push_back(curCell);
  if (ex.remainingTicks > 1u)
    --ex.remainingTicks;
  if (ex.pulseCounter >= total) {
    const unsigned source = ex.source;
    const unsigned spell = e.spell;
    const m::Cell dest = ex.aim;
    const unsigned refundMana = unsigned(std::max(0, ex.damage)) * 256u;
    e.active = false;
    e.extended.reset();
    if (source < c.world.creatures.size() && living(c.world.creatures.at(source))) {
      if (summon(source, spell, dest))
        return true;
      else if (refundMana > 0u)
        mana(source, refundMana);
    }
  }
  return false;
}

void WizardFrame::advanceSummonThrows() {
  bool summonedAny = false;
  for (unsigned i = 0; i < s.effects.size(); ++i) {
    if (advanceSummonThrowAtSlot(i))
      summonedAny = true;
  }
  if (summonedAny)
    cs::updateNativeWorldPlannerSources(c);
}

} // namespace mnm::encounter::detail
