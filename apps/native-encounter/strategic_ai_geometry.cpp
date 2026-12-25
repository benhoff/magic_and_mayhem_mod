#include "strategic_ai_internal.hpp"
#include "../../game/simulation/pe32_spatial_types.hpp"
#include "../../reconstruction/creature-ai/regional_danger.hpp"
#include "../../reconstruction/pathfinding/route_line.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::strategic_detail {

std::optional<m::Cell> findStandNear(cs::NativeCreatureGeometry &geometry,
                                     const m::AutonomousCreature &probe,
                                     m::Cell target, m::Extent dims,
                                     int maxRadius) {
  const int maxX = std::max(1, dims.x - int(probe.width));
  const int maxY = std::max(1, dims.y - int(probe.width));
  for (int radius = 0; radius <= maxRadius; ++radius) {
    for (int dy = -radius; dy <= radius; ++dy) {
      for (int dx = -radius; dx <= radius; ++dx) {
        if (std::max(std::abs(dx), std::abs(dy)) != radius)
          continue;
        const int nx = target.x + dx;
        const int ny = target.y + dy;
        if (nx < 1 || nx > maxX || ny < 1 || ny > maxY)
          continue;
        for (int dz : {0, 1, -1}) {
          const int nz = target.z + dz;
          if (nz < 1 || nz >= dims.z - 1)
            continue;
          const m::Cell q{nx, ny, nz};
          if (geometry.legal(probe, q) && geometry.ground(probe, q))
            return q;
        }
      }
    }
  }
  return std::nullopt;
}

std::vector<game::Pe32AiGridCell> traceLineCells(m::Cell from, m::Cell to,
                                                 unsigned maxSteps) {
  std::vector<game::Pe32AiGridCell> path;
  const int dx = to.x - from.x;
  const int dy = to.y - from.y;
  const int steps = std::min<int>(int(maxSteps), std::max(std::abs(dx), std::abs(dy)));
  if (steps <= 0) {
    path.push_back({from.x, from.y, from.z});
    return path;
  }
  path.reserve(std::size_t(steps) + 1u);
  for (int i = 0; i <= steps; ++i) {
    const int x = from.x + (dx * i) / steps;
    const int y = from.y + (dy * i) / steps;
    const int z = from.z + ((to.z - from.z) * i) / steps;
    if (path.empty() || path.back().x != x || path.back().y != y || path.back().z != z)
      path.push_back({x, y, z});
  }
  return path;
}

std::vector<game::Pe32AiUnitCluster>
clusterOwnerUnitsLive(const cs::Continuation &c, const Profile &profile,
                      const std::vector<game::Pe32AiClusterUnit> &units) {
  if (units.empty())
    return {};
  const auto dims = c.world.dimensions;
  const bool wrapToroidal =
      profile.navigationSeal.empty() && dims.x > 0 && dims.y > 0;
  const int mapW = wrapToroidal ? dims.x : 0;
  const int mapH = wrapToroidal ? dims.y : 0;
  const reconstruction::CreatureMovementParameters shape{4, 1, 1, 3, 0, 0, 0};
  cs::NativeCreatureGeometry geom(const_cast<cs::Continuation &>(c),
                                  profile.native);
  const auto moveHandle = geom.movement();
  game::Pe32AiRegionMidpointFn regionalFn;
  if (!c.native.regions.empty()) {
    regionalFn = [&](std::int32_t regA, std::int32_t regB) -> std::int32_t {
      int outMid = -1;
      if (!m::regionalDangerCenter(c.native.regions, regA, regB, shape, dims,
                                   outMid)) {
        return -1;
      }
      return outMid;
    };
  }
  game::Pe32AiPairReachableFn lineFn =
      [&](game::Pe32AiGridCell a, game::Pe32AiGridCell b, bool) -> bool {
    return reconstruction::test_creature_line(
        {a.x, a.y, a.z}, {b.x, b.y, b.z}, shape,
        {moveHandle.dimensions,
         [moveHandle](auto p0, auto p1, const auto &params, int &cat,
                      int orig) {
           return reconstruction::test_movement(p0, p1, params, cat, orig,
                                                moveHandle);
         }});
  };
  return game::pe32AiClusterOwnerUnits(units, lineFn, mapW, mapH, regionalFn);
}

bool cellObservedByAnyHostile(const cs::Continuation &c, const Profile &profile,
                              unsigned owner, m::Cell cell) {
  if (owner >= 8u)
    return false;
  std::array<bool, 8> hostileOwners{};
  for (const auto &other : c.world.creatures) {
    if (!living(other) || other.ai.owner < 0 || other.ai.owner >= 8 ||
        isAllied(c, int(owner), other.ai.owner))
      continue;
    hostileOwners[unsigned(other.ai.owner)] = true;
  }
  for (const auto &op : c.native.observationPoints) {
    if (op.owner < 0 || op.owner >= 8 || isAllied(c, int(owner), op.owner))
      continue;
    if (op.permanent || op.remaining > 0u)
      hostileOwners[unsigned(op.owner)] = true;
  }
  if (c.native.ownerVisibility) {
    for (unsigned eOwner = 0u; eOwner < 8u; ++eOwner) {
      if (hostileOwners[eOwner] &&
          cs::nativeCellObservedByOwner(c, profile.native, int(eOwner), cell))
        return true;
    }
    return false;
  }
  for (const auto &other : c.world.creatures) {
    if (!living(other) || isAllied(c, int(owner), other.ai.owner))
      continue;
    if (cellChebyshev(other.ai.position, cell) <= 10u)
      return true;
  }
  return false;
}

bool isActorDetectedByHostile(const cs::Continuation &c, const Profile &profile,
                              unsigned slot, unsigned owner) {
  if (slot >= c.world.creatures.size() || owner >= 8u)
    return false;
  const auto &a = c.world.creatures[slot];
  if (!living(a))
    return false;
  for (unsigned eOwner = 0u; eOwner < 8u; ++eOwner) {
    if (eOwner != owner && c.world.relation[owner][eOwner] == 0 &&
        a.ai.visible[eOwner] > 0)
      return true;
  }
  if (a.specialVision != 0u)
    return false; // Invisible unless explicitly revealed above.
  return cellObservedByAnyHostile(c, profile, owner, a.ai.position);
}

std::optional<unsigned> findStationedPoP(const cs::Continuation &c,
                                         const cs::NativeStrategicState &strat,
                                         const std::vector<unsigned> &members) {
  for (unsigned pi = 0; pi < strat.powerPoints.size(); ++pi) {
    const auto &pt = strat.powerPoints[pi];
    for (unsigned slot : members) {
      if (slot >= c.world.creatures.size())
        continue;
      const auto &a = c.world.creatures[slot];
      if (living(a) && !m::isWizardKind(a.ai.kind) &&
          isOnExactPowerPoint(a.ai.position, pt))
        return pi;
    }
  }
  return std::nullopt;
}

bool powerPointHeldByOtherFriendly(const cs::Continuation &c, unsigned owner,
                                   const std::vector<unsigned> &members,
                                   m::Cell pt) {
  for (const auto &a : c.world.creatures) {
    if (!living(a) || !isAllied(c, int(owner), a.ai.owner) ||
        m::isWizardKind(a.ai.kind))
      continue;
    if (std::find(members.begin(), members.end(), a.ai.slot) != members.end())
      continue;
    if (isOnExactPowerPoint(a.ai.position, pt))
      return true;
  }
  return false;
}

bool powerPointOccupiedByAlly(const cs::Continuation &c, const Profile &profile,
                              unsigned owner, unsigned popIdx) {
  if (!c.native.wizards || owner >= 8u)
    return false;
  const auto &pts = c.native.wizards->strategic.powerPoints;
  if (popIdx >= pts.size())
    return false;
  std::vector<game::Pe32AiGridCell> powerPoints;
  powerPoints.reserve(pts.size());
  for (const auto &pt : pts)
    powerPoints.push_back({pt.x, pt.y, pt.z});
  std::vector<game::Pe32AiPopAllyProbeCreature> probes;
  probes.reserve(c.world.creatures.size());
  for (const auto &a : c.world.creatures) {
    if (!living(a))
      continue;
    bool stationed = false;
    for (const auto &pt : pts) {
      if (isOnExactPowerPoint(a.ai.position, pt)) {
        stationed = true;
        break;
      }
    }
    probes.push_back({true, stationed, a.ai.owner,
                      {a.ai.position.x, a.ai.position.y, a.ai.position.z}});
  }
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty();
  return game::pe32AiPlaceOfPowerOccupiedByAlly(
      int(owner), int(popIdx), powerPoints, probes,
      [&](std::int32_t ownerA, std::int32_t ownerB) {
        return isAllied(c, ownerA, ownerB);
      },
      {dims.x, dims.y, dims.z}, wrapToroidal);
}

std::optional<m::Cell> stepOneCellTowardCreature(const cs::Continuation &c,
                                                 const Profile &profile,
                                                 m::Cell from, m::Cell target) {
  const auto dims = c.world.dimensions;
  const std::size_t expectedCells =
      dims.x > 0 && dims.y > 0 && dims.z > 0
          ? std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z)
          : 0u;
  if (expectedCells == 0u || c.native.cells.size() != expectedCells)
    return std::nullopt;
  const bool wrapToroidal = profile.navigationSeal.empty();
  game::Pe32AiGridCell pos{from.x, from.y, from.z};
  auto probeCell = [&](std::int32_t x, std::int32_t y,
                       std::int32_t z) -> game::Pe32AiStepCellProbe {
    game::Pe32AiStepCellProbe pr;
    if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
      return pr;
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
            std::size_t(dims.x) +
        std::size_t(x);
    const auto &cell = c.native.cells[idx];
    pr.isVoid = (cell.flags & 0x4000u) != 0u;
    pr.terrainId = cell.kind;
    if (cell.kind < profile.native.terrain.size())
      pr.classification94 = profile.native.terrain[cell.kind].classification_94;
    pr.unoccupied = (cell.occupant == 0xffffu);
    return pr;
  };
  if (!game::pe32AiStepOneCellTowardTarget(
          pos, {target.x, target.y, target.z}, {dims.x, dims.y, dims.z},
          probeCell, wrapToroidal)) {
    return std::nullopt;
  }
  return m::Cell{pos.x, pos.y, pos.z};
}

game::AiWizardArmySnapshot
buildAiArmySnapshot(const cs::Continuation &c, int owner,
                    const cs::NativeWizardController *wizCtrl) {
  game::AiWizardArmySnapshot snap;
  unsigned ownedCreatures = 0u;
  unsigned freeSummonSlots = 0u;
  for (const auto &a : c.world.creatures) {
    if (living(a)) {
      if (a.ai.owner == owner && isCombatCreature(a.ai.type))
        ++ownedCreatures;
    } else if (cs::nativeWorldSummonAvailable(c, a.ai.slot)) {
      ++freeSummonSlots;
    }
  }
  snap.creatures = double(ownedCreatures);
  snap.summonSlotsFree = freeSummonSlots;
  if (wizCtrl && c.native.wizards) {
    const auto &ws = *c.native.wizards;
    const auto &wiz = c.world.creatures.at(wizCtrl->actor);
    snap.wizardHealth = double(wiz.ai.health);
    snap.wizardMaxHealth = double(std::max(1u, wiz.ai.maximumHealth));
    snap.mana = double(ws.admission.resource.at(wizCtrl->actor)) / 256.0;
    snap.maxMana = double(std::max(1u, wizCtrl->maximumMana));
    snap.manaGain = double(ws.regenerationRate);
    snap.totalPowerPoints = std::uint32_t(ws.strategic.powerPoints.size());
    for (const auto &pt : ws.strategic.powerPoints) {
      for (const auto &a : c.world.creatures) {
        if (living(a) && a.ai.owner == owner &&
            cellChebyshev(a.ai.position, pt) <= 1 &&
            std::abs(a.ai.position.z - pt.z) <= 1) {
          ++snap.controlledPowerPoints;
          break;
        }
      }
    }
    for (const auto &item : ws.strategic.items) {
      if (item.active)
        ++snap.availableMapItems;
    }
  }
  return snap;
}

} // namespace mnm::encounter::strategic_detail

namespace mnm::encounter {
using namespace strategic_detail;

NativeBlastEstimate evaluateNativeBlastTarget(
    const cs::Continuation &c, const Profile &profile, int casterOwner,
    cs::model::Cell center, unsigned radius, int initialPower,
    int falloffPerTile, bool fireDamage, bool affectAllies,
    bool affectWizards, unsigned excludeSlot) {
  NativeBlastEstimate out{};
  if (initialPower <= 0 || radius == 0u)
    return out;
  const auto wave = strategic_detail::propagateNativeBlastWaveCached(
      c, profile, center, initialPower, std::max(0, falloffPerTile), false);
  const auto dims = c.world.dimensions;
  for (const auto &a : c.world.creatures) {
    if (!living(a) || a.ai.slot == excludeSlot)
      continue;
    if (!affectWizards && m::isWizardKind(a.ai.kind))
      continue;
    if (!withinRadius(a.ai.position, center, radius))
      continue;
    if (fireDamage && a.protection8c9 > 0)
      continue;
    if (a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].status8c5 > 0)
      continue;
    const bool allied = isAllied(c, casterOwner, a.ai.owner);
    if (allied && !affectAllies)
      continue;
    if (!allied && c.native.ownerVisibility && casterOwner >= 0 && casterOwner < 8 &&
        a.ai.visible[unsigned(casterOwner)] == 0)
      continue;
    const int dx = game::pe32TorusSignedDelta(a.ai.position.x, center.x, dims.x);
    const int dy = game::pe32TorusSignedDelta(a.ai.position.y, center.y, dims.y);
    const int dz = a.ai.position.z - center.z;
    int wavePower = initialPower;
    if (std::abs(dx) <= 9 && std::abs(dy) <= 9 && std::abs(dz) <= 9) {
      wavePower = wave.atOffset(dx, dy, dz);
    }
    if (wavePower <= 0)
      continue;
    if (allied) {
      ++out.exposedAllies;
      out.allyDamageTotal += wavePower;
    } else {
      ++out.exposedEnemies;
      out.enemyDamageTotal += wavePower;
    }
  }
  return out;
}

} // namespace mnm::encounter
