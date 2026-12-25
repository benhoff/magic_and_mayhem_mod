#include "strategic_ai_internal.hpp"
#include "../../game/simulation/pe32_spatial_types.hpp"
#include "../../reconstruction/creature-ai/owner_task_lifecycle.hpp"
#include "../../reconstruction/creature-ai/regional_danger.hpp"
#include "../../reconstruction/pathfinding/route_line.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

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
namespace {
using namespace strategic_detail;

void collectMapItems(cs::Continuation &c, const cs::NativeConsequences &fx) {
  if (!c.native.wizards || c.native.wizards->strategic.items.empty())
    return;
  auto &ws = *c.native.wizards;
  auto &strat = ws.strategic;
  for (auto &item : strat.items) {
    if (!item.active)
      continue;
    for (auto &a : c.world.creatures) {
      if (!living(a))
        continue;
      if (cellChebyshev(a.ai.position, item.position) > 1 ||
          std::abs(a.ai.position.z - item.position.z) > 1)
        continue;
      auto *wiz = findOwnerWizard(c, a.ai.owner);
      if (item.kind != cs::NativeMapItemKind::food && !wiz)
        continue;
      if (item.kind == cs::NativeMapItemKind::food && a.ai.health >= a.ai.maximumHealth)
        continue;
      item.active = false;
      ++strat.itemsCollected;
      switch (item.kind) {
      case cs::NativeMapItemKind::manaShard:
        if (wiz) {
          auto &res = ws.admission.resource.at(wiz->actor);
          const unsigned maxMana = wiz->maximumMana * 256u;
          const unsigned gain = item.magnitude * 256u;
          if (res + gain <= maxMana) {
            res += gain;
          } else {
            res = maxMana;
            // Store excess mana shard in wizard inventory (kind 19) for later useMana.
            auto &inv = c.world.creatures.at(wiz->actor).inventory;
            for (auto &slot : inv) {
              if (!slot.available || slot.count == 0) {
                slot = {19u, item.magnitude, 1u, 1u};
                break;
              }
            }
          }
        }
        break;
      case cs::NativeMapItemKind::ingredient:
        if (wiz && wiz->spellbook.enabled && item.itemId < 21) {
          wiz->spellbook.ingredients[item.itemId] =
              std::min(99u, wiz->spellbook.ingredients[item.itemId] + 1u);
          // Auto-slot into first open talisman if available.
          for (unsigned align = 0; align < 3; ++align) {
            const unsigned cap = std::min(wiz->spellbook.talismanCounts[align], 21u);
            bool slotted = false;
            for (unsigned slot = 0; slot < cap; ++slot) {
              if (wiz->spellbook.assignments[align * 21u + slot] < 0) {
                if (cs::assignWizardTalisman(*wiz, ws.ingredientRecipes, align,
                                             slot, int(item.itemId))) {
                  slotted = true;
                  break;
                }
              }
            }
            if (slotted)
              break;
          }
        }
        break;
      case cs::NativeMapItemKind::talisman:
        if (wiz && wiz->spellbook.enabled && item.itemId < 3) {
          wiz->spellbook.talismanCounts[item.itemId] =
              std::min(21u, wiz->spellbook.talismanCounts[item.itemId] + 1u);
        }
        break;
      case cs::NativeMapItemKind::food:
        if (a.ai.health < a.ai.maximumHealth)
          fx.maintenance.health(a, int(item.magnitude), a.ai.owner, true);
        break;
      }
      break;
    }
  }
}

bool cellCanTriggerFriendlyDisplacement(const cs::Continuation &c,
                                        const m::AutonomousCreature &a,
                                        m::Cell dest) {
  const auto d = c.world.dimensions;
  if (dest.x < 0 || dest.x >= d.x || dest.y < 0 || dest.y >= d.y ||
      dest.z < 0 || dest.z >= d.z)
    return false;
  const std::size_t idx = (std::size_t(dest.z) * std::size_t(d.y) + std::size_t(dest.y)) *
                              std::size_t(d.x) +
                          std::size_t(dest.x);
  if (idx >= c.native.cells.size())
    return false;
  const auto occ = c.native.cells[idx].occupant;
  if (occ == 0xffffu || occ == 0u)
    return false;
  const unsigned slot = unsigned(occ) - 1u;
  if (slot >= c.world.creatures.size() || slot == a.ai.slot)
    return false;
  const auto &b = c.world.creatures[slot];
  if (!living(b))
    return false;
  // Exact Chaos.exe Kind-8 PoP relief (0x434500 / b13): only step onto an occupied PoP
  // to relieve the same owner's wizard; never displace another non-wizard or allied
  // Wandering creature (e.g. Redcap3_1 on CF52 PoP).
  return b.ai.owner == a.ai.owner && m::isWizardKind(b.ai.kind);
}

void issueSquadMove(cs::Continuation &c, const Profile &profile,
                    m::OwnedCreatureCommands &commands,
                    const std::vector<unsigned> &members, m::Cell dest) {
  cs::NativeCreatureGeometry geometry(c, profile.native);
  for (unsigned slot : members) {
    auto &a = c.world.creatures.at(slot);
    if (actorBusyOrLocked(a))
      continue;
    if (cellChebyshev(a.ai.position, dest) <= 1 &&
        std::abs(a.ai.position.z - dest.z) <= 1)
      continue;
    if (a.ai.behavior == 2 && cellChebyshev(a.destination, dest) <= 2)
      continue;
    if (auto stand = findStandNear(geometry, a, dest, c.world.dimensions, 4))
      commands.move(a, *stand);
  }
}

void issuePowerPointMove(cs::Continuation &c, const Profile &profile,
                         m::OwnedCreatureCommands &commands,
                         const std::vector<unsigned> &members, m::Cell pt) {
  cs::NativeCreatureGeometry geometry(c, profile.native);
  bool leadAssigned = false;
  for (unsigned slot : members) {
    auto &a = c.world.creatures.at(slot);
    if (actorBusyOrLocked(a))
      continue;
    if (!leadAssigned && !m::isWizardKind(a.ai.kind)) {
      leadAssigned = true;
      // Exact Chaos.exe Kind-8 PoP occupation (0x434500 / b13 friendly displacement):
      // step directly onto the PoP tile itself, allowing friendly displacement (b13)
      // to politely shift a friendly wizard off the PoP onto an adjacent tile.
      if (isOnExactPowerPoint(a.ai.position, pt))
        continue;
      if (a.ai.behavior == 2 && isOnExactPowerPoint(a.destination, pt))
        continue;
      if ((geometry.legal(a, pt) && geometry.ground(a, pt)) ||
          cellCanTriggerFriendlyDisplacement(c, a, pt)) {
        commands.move(a, pt);
      } else if (auto stand = findStandNear(geometry, a, pt, c.world.dimensions, 4)) {
        commands.move(a, *stand);
      }
      continue;
    }
    if (cellChebyshev(a.ai.position, pt) <= 1 &&
        std::abs(a.ai.position.z - pt.z) <= 1)
      continue;
    if (a.ai.behavior == 2 && cellChebyshev(a.destination, pt) <= 2)
      continue;
    if (auto stand = findStandNear(geometry, a, pt, c.world.dimensions, 4))
      commands.move(a, *stand);
  }
}

// Execute one tick of PE32 Task Kind 7 Cautious Attack (0x00433cd0) for an
// active strategic order, applying danger/arrival abort, formation holds, and
// coordinated threat-spread targeting.
void executeKind7CautiousAttackOrder(cs::Continuation &c, const Profile &profile,
                                     m::OwnedCreatureCommands &commands,
                                     cs::NativeStrategicOrder &ord) {
  game::Pe32AiKind7Input k7;
  k7.targetCenterX = ord.destination.x;
  k7.targetCenterY = ord.destination.y;
  k7.targetCenterZ = ord.destination.z;

  const auto *wizCtrl = findOwnerWizardConst(c, int(ord.owner));
  if (wizCtrl && wizCtrl->actor < c.world.creatures.size()) {
    const auto &wiz = c.world.creatures[wizCtrl->actor];
    if (living(wiz)) {
      // Exact Chaos.exe 0x00433dba -> 0x0052a3a0 (WizardIsCriticalLowHealthAndDanger):
      // hp <= maxHp/2 && danger / wizPower > 0.5.
      std::int32_t wizDanger = 0;
      if (c.native.regionalDanger && wiz.region >= 0 &&
          std::size_t(wiz.region) < c.native.regions.size()) {
        wizDanger = m::regionDanger(
            wiz, c.native.regions[std::size_t(wiz.region)],
            c.native.regionalRiskPowers);
      } else {
        for (const auto &other : c.world.creatures) {
          if (!living(other) || isAllied(c, int(ord.owner), other.ai.owner))
            continue;
          if (cellChebyshev(wiz.ai.position, other.ai.position) <= 4u)
            wizDanger += std::max(1, int(other.ai.health));
        }
      }
      const std::int32_t wizPower =
          (wizCtrl->actor < c.execution.size() &&
           c.execution[wizCtrl->actor].combatValue[2] > 0)
              ? c.execution[wizCtrl->actor].combatValue[2]
              : std::max(1, int(wiz.ai.maximumHealth));
      k7.wizardInDanger = game::pe32AiWizardIsCriticalLowHealthAndDanger(
          true, wiz.block7c != 0u, static_cast<std::int32_t>(wiz.ai.health),
          static_cast<std::int32_t>(wiz.ai.maximumHealth), wizDanger, wizPower);
    }
  }

  std::int64_t sumEx = 0, sumEy = 0, sumEz = 0;
  for (const auto &other : c.world.creatures) {
    if (!living(other) || isAllied(c, int(ord.owner), other.ai.owner) ||
        !other.ai.visible[ord.owner])
      continue;
    if (cellChebyshev(other.ai.position, ord.destination) > 12u)
      continue;
    game::Pe32AiKind7Enemy e;
    e.slot = other.ai.slot;
    e.species = other.ai.type;
    e.isWizard = m::isWizardKind(other.ai.kind);
    e.isUndead = other.ai.type < profile.native.types.size() &&
                 profile.native.types[other.ai.type].isUndead;
    e.health = std::max(1, int(other.ai.health));
    const int cv = (other.ai.slot < c.execution.size() &&
                    c.execution[other.ai.slot].combatValue[2] > 0)
                       ? c.execution[other.ai.slot].combatValue[2]
                       : int(other.ai.maximumHealth);
    e.combatValue = std::max(1, cv);
    if (other.ai.target >= 0 &&
        std::size_t(other.ai.target) < c.world.creatures.size()) {
      const auto &tt = c.world.creatures[std::size_t(other.ai.target)];
      if (living(tt) && tt.ai.owner == int(ord.owner)) {
        e.targetOwnedByUs = true;
        e.targetIsWizard = m::isWizardKind(tt.ai.kind);
        // Exact Chaos.exe 0x0043416d: ranged-ally *2 bonus requires 0x51e470 != 0 (busy/engaged).
        e.targetIsRanged = (tt.ai.ranged != 0u || tt.rangedDistance > 0) &&
                           (tt.ai.engaged || tt.ai.motion);
      }
    }
    sumEx += other.ai.position.x;
    sumEy += other.ai.position.y;
    sumEz += other.ai.position.z;
    k7.enemies.push_back(e);
  }
  if (!k7.enemies.empty()) {
    const std::int64_t n = std::int64_t(k7.enemies.size());
    ord.destination = {int(sumEx / n), int(sumEy / n), int(sumEz / n)};
    k7.targetCenterX = ord.destination.x;
    k7.targetCenterY = ord.destination.y;
    k7.targetCenterZ = ord.destination.z;
  }

  for (unsigned slot : ord.members) {
    const auto &a = c.world.creatures.at(slot);
    if (!living(a))
      continue;
    game::Pe32AiKind7Member member;
    member.slot = slot;
    member.species = a.ai.type;
    member.isWizard = m::isWizardKind(a.ai.kind);
    member.isUndead = a.ai.type < profile.native.types.size() &&
                      profile.native.types[a.ai.type].isUndead;
    member.hasRangedAttack = (a.ai.ranged != 0u || a.rangedDistance > 0);
    member.isMeleeUnit = !member.hasRangedAttack;
    member.isBusy = actorBusyOrLocked(a);
    member.dirty = (a.ai.dirty932 != 0u);
    // Exact Chaos.exe 0x00433d55 -> 0x0052a430: regional danger threshold
    // percent * (raw - net) / 100 < raw - risk (falling back to hazard check
    // when regional danger is absent).
    if (c.native.regionalDanger && a.region >= 0 &&
        std::size_t(a.region) < c.native.regions.size()) {
      const auto &nr = c.native.regions[std::size_t(a.region)];
      const std::int32_t rawDanger =
          m::regionDanger(a, nr, c.native.regionalRiskPowers);
      const std::int32_t unitPower =
          (slot < c.execution.size() && c.execution[slot].combatValue[2] > 0)
              ? c.execution[slot].combatValue[2]
              : std::max(1, int(a.ai.maximumHealth));
      const std::int32_t netDanger = std::max(0, rawDanger - unitPower);
      const std::int32_t pct =
          a.ai.maximumHealth > 0u
              ? static_cast<std::int32_t>((a.ai.health * 100u) / a.ai.maximumHealth)
              : 0;
      member.exceedsDanger =
          rawDanger > 0 && ((pct * (rawDanger - netDanger)) / 100 < netDanger);
    } else {
      member.exceedsDanger = (a.ai.maximumHealth > 0u &&
                              a.ai.health * 4u < a.ai.maximumHealth &&
                              isActorInsideHostileHazard(c, slot, a.ai.position));
    }
    member.x = a.ai.position.x;
    member.y = a.ai.position.y;
    member.z = a.ai.position.z;
    const int cv = (slot < c.execution.size() &&
                    c.execution[slot].combatValue[2] > 0)
                       ? c.execution[slot].combatValue[2]
                       : int(a.ai.maximumHealth);
    member.combatValue = std::max(1, cv);
    k7.members.push_back(member);
  }

  const auto res = game::pe32AiExecuteKind7CautiousAttack(k7);
  std::vector<unsigned> advancingMembers;
  for (const auto &act : res.actions) {
    auto &a = c.world.creatures.at(act.memberSlot);
    if (!living(a))
      continue;
    switch (act.kind) {
    case game::Pe32AiKind7ActionKind::stop:
      if (!a.block7c)
        commands.reset(a);
      break;
    case game::Pe32AiKind7ActionKind::attack:
      if (!actorBusyOrLocked(a) && a.ai.target != int(act.targetEnemySlot))
        commands.target(a, int(act.targetEnemySlot));
      break;
    case game::Pe32AiKind7ActionKind::advance:
      advancingMembers.push_back(act.memberSlot);
      break;
    case game::Pe32AiKind7ActionKind::none:
      break;
    }
  }
  if (!advancingMembers.empty())
    issueSquadMove(c, profile, commands, advancingMembers, ord.destination);
  if (!res.continued)
    ord.complete = true;
}

bool isStrategicOrderInvalidOrDone(const cs::Continuation &c,
                                   const Profile &profile,
                                   const cs::NativeWizardState &ws,
                                   cs::NativeStrategicOrder &ord) {
  const auto &strat = ws.strategic;
  ord.members.erase(
      std::remove_if(ord.members.begin(), ord.members.end(),
                     [&](unsigned slot) {
                       return slot >= c.world.creatures.size() ||
                              !living(c.world.creatures.at(slot)) ||
                              c.world.creatures.at(slot).ai.owner != int(ord.owner);
                     }),
      ord.members.end());
  bool done = ord.complete || ord.members.empty() || ws.tick >= ord.expires;
  if (!done && ord.kind == 9) {
    if ((ord.targetIndex & kWorldObjectItemTag) != 0u) {
      const unsigned wi = ord.targetIndex & ~kWorldObjectItemTag;
      if (wi >= c.native.worldObjects.size() || !c.native.worldObjects[wi].active)
        done = true;
    } else if (ord.targetIndex >= strat.items.size() || !strat.items[ord.targetIndex].active) {
      done = true;
    }
  } else if (!done && ord.kind == 8) {
    if (ord.targetIndex >= strat.powerPoints.size() ||
        powerPointOccupiedByAlly(c, profile, ord.owner, ord.targetIndex))
      done = true;
  } else if (!done && ord.kind == 10) {
    // Exact Chaos.exe 0x438a00 Kind 10 abort: stop evading if locked in melee,
    // or if the chosen concealment spot itself became exposed after departure.
    for (unsigned slot : ord.members) {
      const auto &a = c.world.creatures.at(slot);
      if (a.ai.engaged || a.ai.behavior == 3) {
        done = true;
        break;
      }
    }
    if (!done && ws.tick > ord.started + 6u &&
        cellObservedByAnyHostile(c, profile, ord.owner, ord.destination)) {
      done = true;
    }
  } else if (!done && ord.kind == 11) {
    // Cancel passive scouting immediately once any hostile enemy is sighted so
    // Camulos's guards/HardRedcaps engage via Kind-6 instead of walking past foes.
    for (const auto &other : c.world.creatures) {
      if (living(other) && !isAllied(c, int(ord.owner), other.ai.owner) &&
          other.ai.visible[ord.owner]) {
        done = true;
        break;
      }
    }
  } else if (!done && ord.kind == 14) {
    if (ord.targetIndex >= c.world.creatures.size() ||
        !living(c.world.creatures.at(ord.targetIndex)))
      done = true;
  }
  return done;
}

bool executeStrategicOrderTick(cs::Continuation &c, const Profile &profile,
                               m::OwnedCreatureCommands &commands,
                               cs::NativeStrategicOrder &ord) {
  if (ord.complete || ord.members.empty())
    return false;
  if (ord.kind == 7) {
    executeKind7CautiousAttackOrder(c, profile, commands, ord);
  } else if (ord.kind == 14) {
    const auto &attacker = c.world.creatures.at(ord.targetIndex);
    if (living(attacker) && !isAllied(c, int(ord.owner), attacker.ai.owner)) {
      for (unsigned slot : ord.members) {
        auto &a = c.world.creatures.at(slot);
        if (!actorBusyOrLocked(a) && a.ai.target != int(ord.targetIndex))
          commands.target(a, int(ord.targetIndex));
      }
    } else {
      issueSquadMove(c, profile, commands, ord.members, ord.destination);
    }
  } else if (ord.kind == 8) {
    issuePowerPointMove(c, profile, commands, ord.members, ord.destination);
  } else if (ord.kind == 10) {
    // Exact Chaos.exe 0x438a00 Kind 10 EvadeDetection: move into concealed
    // LOS-broken destination and complete once concealed at destination.
    issueSquadMove(c, profile, commands, ord.members, ord.destination);
    const bool allConcealedAtDest = std::all_of(
        ord.members.begin(), ord.members.end(), [&](unsigned slot) {
          return cellChebyshev(c.world.creatures.at(slot).ai.position,
                               ord.destination) <= 2u &&
                 !isActorDetectedByHostile(c, profile, slot, ord.owner);
        });
    if (allConcealedAtDest)
      ord.complete = true;
  } else {
    issueSquadMove(c, profile, commands, ord.members, ord.destination);
    if (ord.kind == 11 || ord.kind == 12 || ord.kind == 13) {
      const bool allNear = std::all_of(
          ord.members.begin(), ord.members.end(), [&](unsigned slot) {
            return cellChebyshev(c.world.creatures.at(slot).ai.position,
                                 ord.destination) <= 2;
          });
      if (allNear)
        ord.complete = true;
    }
  }
  return !ord.complete;
}

void installStrategicOrderRecord(cs::Continuation &c, const Profile &profile,
                                 m::OwnedCreatureCommands &commands,
                                 unsigned source, unsigned owner,
                                 const std::vector<unsigned> &members,
                                 unsigned serial,
                                 const cs::NativeStrategicCandidate &cand) {
  auto &ws = *c.native.wizards;
  auto &strat = ws.strategic;
  strat.orders.erase(
      std::remove_if(strat.orders.begin(), strat.orders.end(),
                     [&](const cs::NativeStrategicOrder &o) {
                       if (o.source == source || o.serial == serial)
                         return true;
                       return membersOverlap(o.members, members);
                     }),
      strat.orders.end());
  if (strat.orders.size() >= 128u)
    return;
  cs::NativeStrategicOrder ord;
  ord.source = source;
  ord.owner = owner;
  ord.kind = cand.kind;
  ord.serial = serial;
  ord.started = ws.tick;
  ord.expires = ws.tick + static_cast<unsigned>(std::max(1, cand.duration));
  ord.targetIndex = cand.targetIndex;
  ord.destination = cand.destination;
  ord.members = members;
  ord.score = std::clamp(cand.score, -1.0f, 1.0f);
  strat.orders.push_back(ord);
  switch (cand.kind) {
  case 7: ++strat.kind7Installs; break;
  case 8: ++strat.kind8Installs; break;
  case 9: ++strat.kind9Installs; break;
  case 10: ++strat.kind10Installs; break;
  case 11: ++strat.kind11Installs; break;
  case 12: ++strat.kind12Installs; break;
  case 13: ++strat.kind13Installs; break;
  case 14: ++strat.kind14Installs; break;
  default: break;
  }
  (void)executeStrategicOrderTick(c, profile, commands, strat.orders.back());
}

bool strategicSquadPrefersSplit(const cs::Continuation &c, unsigned owner,
                                const std::vector<unsigned> &members) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled ||
      members.size() < 2u || owner >= 8u)
    return false;
  const auto &strat = c.native.wizards->strategic;
  // 1. If a multi-member squad has one unit stationed on a PoP, split so the
  //    free member(s) can engage enemies, collect items, or claim another PoP.
  if (findStationedPoP(c, strat, members).has_value())
    return true;
  // 2. If there is an unclaimed nearby PoP plus a second distinct objective
  //    (another unclaimed PoP, collectible item, or visible enemy), split to
  //    parallelize objectives.
  const auto *wizCtrl = findOwnerWizardConst(c, int(owner));
  const int pOccupy = (wizCtrl && wizCtrl->spellbook.enabled)
                          ? std::max(0, wizCtrl->spellbook.occupyPowerPoint)
                          : 120;
  if (pOccupy <= 0 || strat.powerPoints.empty())
    return false;
  const auto &lead = c.world.creatures.at(members.front());
  if (!living(lead))
    return false;
  unsigned unclaimedPoPs = 0u;
  for (const auto &pt : strat.powerPoints) {
    if (cellChebyshev(lead.ai.position, pt) < 20u &&
        !powerPointHeldByOtherFriendly(c, owner, members, pt))
      ++unclaimedPoPs;
  }
  if (unclaimedPoPs == 0u)
    return false;
  if (unclaimedPoPs >= 2u)
    return true;
  const int pCollect = (wizCtrl && wizCtrl->spellbook.enabled)
                           ? std::max(0, wizCtrl->spellbook.collectMana)
                           : 120;
  if (pCollect > 0) {
    for (const auto &it : strat.items) {
      if (it.active && it.kind != cs::NativeMapItemKind::food &&
          cellChebyshev(lead.ai.position, it.position) < 20u)
        return true;
    }
  }
  for (const auto &other : c.world.creatures) {
    if (living(other) && !isAllied(c, int(owner), other.ai.owner) &&
        other.ai.visible[owner])
      return true;
  }
  return false;
}

void cleanupStrategicOrdersAndUrgentRoots(
    cs::Continuation &c, const Profile &profile,
    std::vector<unsigned> &completedSerials,
    std::vector<unsigned> &urgentRoots) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled)
    return;
  auto &ws = *c.native.wizards;
  auto &strat = ws.strategic;
  for (auto it = strat.orders.begin(); it != strat.orders.end();) {
    if (it->source >= 0x8000u) {
      ++it;
      continue;
    }
    if (isStrategicOrderInvalidOrDone(c, profile, ws, *it)) {
      completedSerials.push_back(it->serial);
      it = strat.orders.erase(it);
      continue;
    }
    ++it;
  }
  if (!c.native.ownerSources)
    return;
  for (const auto &row : c.native.ownerSources->planners) {
    if (!row.planner || row.planner->members.empty())
      continue;
    const unsigned owner = row.planner->owner;
    if (owner >= 8u || c.world.human.at(owner) ||
        c.environment.ownerController.at(owner) < 0)
      continue;
    const auto &lead = c.world.creatures.at(row.planner->members.front());
    if (!living(lead))
      continue;
    unsigned activeKind = 0u;
    for (const auto &ord : strat.orders) {
      if (!ord.complete && ws.tick < ord.expires &&
          ord.serial == row.planner->activeSerial) {
        activeKind = ord.kind;
        break;
      }
    }
    bool urgent = false;
    if (activeKind != 13u &&
        isActorInsideHostileHazard(c, lead.ai.slot, lead.ai.position)) {
      urgent = true;
    }
    const auto *wizCtrl = findOwnerWizardConst(c, int(owner));
    const bool hasSb = wizCtrl && wizCtrl->spellbook.enabled;
    if (!urgent && activeKind != 10u && activeKind != 12u &&
        activeKind != 13u &&
        (row.planner->activeSerial == 0u || activeKind == 11u ||
         activeKind == 9u)) {
      const int pEv = hasSb ? std::max(0, wizCtrl->spellbook.evadeDetection) : 0;
      if (pEv > 0 && isActorDetectedByHostile(c, profile, lead.ai.slot, owner))
        urgent = true;
    }
    if (!urgent && activeKind != 12u &&
        (row.planner->activeSerial == 0u ||
         lead.ai.health * 100u < lead.ai.maximumHealth * 35u)) {
      const int pRet = hasSb ? std::max(0, wizCtrl->spellbook.retreat) : 100;
      const unsigned retPct =
          pRet <= 0 ? 0u
                    : static_cast<unsigned>(std::clamp(18 + pRet / 6, 20, 60));
      if (retPct > 0u && lead.ai.health * 100u < lead.ai.maximumHealth * retPct) {
        for (const auto &other : c.world.creatures) {
          if (living(other) && !isAllied(c, int(owner), other.ai.owner) &&
              cellChebyshev(lead.ai.position, other.ai.position) < 9u) {
            urgent = true;
            break;
          }
        }
      }
    }
    if (!urgent &&
        (row.planner->activeSerial == 0u || activeKind == 11u ||
         activeKind == 9u) &&
        wizCtrl) {
      const int pProt = hasSb ? std::max(0, wizCtrl->spellbook.protectWizard) : 90;
      const auto &wiz = c.world.creatures.at(wizCtrl->actor);
      if (pProt > 0 && living(wiz)) {
        const unsigned protDist =
            5u + static_cast<unsigned>(std::clamp(pProt / 30, 1, 7));
        for (const auto &other : c.world.creatures) {
          if (living(other) && !isAllied(c, int(owner), other.ai.owner) &&
              other.ai.visible[owner] &&
              cellChebyshev(wiz.ai.position, other.ai.position) < protDist) {
            urgent = true;
            break;
          }
        }
      }
    }
    if (!urgent && row.planner->activeSerial == 0u &&
        !strat.powerPoints.empty()) {
      const int pOcc =
          hasSb ? std::max(0, wizCtrl->spellbook.occupyPowerPoint) : 120;
      if (pOcc > 0) {
        for (const auto &pt : strat.powerPoints) {
          if (cellChebyshev(lead.ai.position, pt) <= 2u &&
              !powerPointHeldByOtherFriendly(c, owner, row.planner->members, pt)) {
            urgent = true;
            break;
          }
        }
      }
    }
    if (urgent)
      urgentRoots.push_back(row.source);
  }
}

} // namespace

unsigned campaignStrategicTaskDuration(unsigned kind, int travel,
                                       cs::model::RandomState &rng) {
  const int safeTravel = std::max(0, travel);
  auto drawExp100 = [&]() -> int {
    for (int tries = 0; tries < 4; ++tries) {
      try {
        return std::max(0, m::ownerTaskDuration(rng));
      } catch (const std::invalid_argument &) {
        // Degenerate zero 31-bit draw (2^-31); advance rng and retry.
      }
    }
    return 100;
  };
  const int exp100 = drawExp100();
  int dur = exp100 + safeTravel + 50;
  switch (kind) {
  case 7u:
    // Exact Chaos.exe 0x0043390E: truncate(exponential(100) + travel + 100).
    dur = exp100 + safeTravel + 100;
    break;
  case 8u:
    // Exact Chaos.exe owner_campaign_candidates.cpp:259:
    // max(travel, truncate(exponential(100)) + 400).
    dur = std::max(safeTravel, exp100 + 400);
    break;
  case 10u:
    // Exact Chaos.exe 0x00438828: truncate(exponential(100) + travel + 100).
    dur = exp100 + safeTravel + 100;
    break;
  case 9u:
  case 11u:
  case 13u:
    // Exact Chaos.exe owner_campaign_candidates.cpp:159 & owner_campaign_kind11.cpp:130:
    // truncate(exponential(100) + travel + 50).
    dur = exp100 + safeTravel + 50;
    break;
  case 12u:
    // Exact Chaos.exe owner_campaign_candidates.cpp:466:
    // truncate(exponential(20) + travel).
    dur = std::max(1, exp100 / 5 + safeTravel);
    break;
  case 14u:
    // Exact Chaos.exe owner_campaign_candidates.cpp:498:
    // truncate(exponential(100) + travel + 600).
    dur = exp100 + safeTravel + 600;
    break;
  default:
    dur = exp100 + safeTravel + 50;
    break;
  }
  return static_cast<unsigned>(std::clamp(dur, 1, 100000));
}

std::uint32_t deterministicAiRollSeed(std::uint32_t worldSeed,
                                      std::uint64_t tick,
                                      unsigned actorSlot) {
  std::uint64_t x = (static_cast<std::uint64_t>(worldSeed) << 32u) ^
                    (tick * 0x9e3779b97f4a7c15ull) ^
                    (static_cast<std::uint64_t>(actorSlot) * 0xbf58476d1ce4e5b9ull);
  x ^= x >> 30u;
  x *= 0xbf58476d1ce4e5b9ull;
  x ^= x >> 27u;
  x *= 0x94d049bb133111ebull;
  x ^= x >> 31u;
  return static_cast<std::uint32_t>(x & 0xffffffffu);
}

bool wizardNeedsEmergencyHazardEscape(const cs::Continuation &c, unsigned actor) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled ||
      actor >= c.world.creatures.size())
    return false;
  const auto &w = c.world.creatures[actor];
  if (!living(w))
    return false;
  return isActorInsideHostileHazard(c, actor, w.ai.position);
}

std::optional<cs::NativeStrategicCandidate> evaluateBestWizardStrategicDefense(
    cs::Continuation &c, const Profile &profile, unsigned actor,
    bool allowPassive) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled ||
      actor >= c.world.creatures.size())
    return std::nullopt;
  const auto &w = c.world.creatures[actor];
  if (!living(w) || w.ai.owner < 0 || w.ai.owner >= 8 ||
      c.world.human.at(unsigned(w.ai.owner)) ||
      c.environment.ownerController.at(unsigned(w.ai.owner)) < 0)
    return std::nullopt;
  auto cands = evaluateStrategicCandidatesForMembers(
      c, profile, unsigned(w.ai.owner), {actor}, true, allowPassive);
  if (cands.empty())
    return std::nullopt;
  return *std::max_element(cands.begin(), cands.end(),
                           [](const auto &a, const auto &b) {
                             if (a.emergency != b.emergency)
                               return !a.emergency && b.emergency;
                             return a.score < b.score;
                           });
}

namespace {

// NativeStrategicOrder::score is transient (not serialized in CMD1 v32).
// Derive a deterministic per-kind baseline from persisted ord.kind everywhere
// strategic order replacement / priority checks run so CMD1 cold-reloads stay
// bit-exact with uninterrupted runs.
float strategicOrderBaselineScore(unsigned kind) {
  if (kind == 13u)
    return 0.85f;
  if (kind == 12u)
    return 0.75f;
  if (kind == 10u)
    return 0.70f;
  return 0.50f;
}

} // namespace

bool hasActiveWizardStrategicDefense(const cs::Continuation &c, unsigned actor,
                                     unsigned *outKind, float *outScore) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled)
    return false;
  const auto &ws = *c.native.wizards;
  const unsigned wizSrc = 0x8000u + actor;
  for (const auto &ord : ws.strategic.orders) {
    if (!ord.complete && ws.tick < ord.expires && ord.source == wizSrc) {
      if (outKind)
        *outKind = ord.kind;
      if (outScore) {
        *outScore = strategicOrderBaselineScore(ord.kind);
      }
      return true;
    }
  }
  return false;
}

bool installWizardStrategicDefense(cs::Continuation &c, const Profile &profile,
                                   m::OwnedCreatureCommands &commands,
                                   unsigned actor,
                                   const cs::NativeStrategicCandidate &cand) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled ||
      actor >= c.world.creatures.size())
    return false;
  auto &ws = *c.native.wizards;
  auto &strat = ws.strategic;
  const auto &w = c.world.creatures[actor];
  if (!living(w) || w.ai.owner < 0 || w.ai.owner >= 8 ||
      c.world.human.at(unsigned(w.ai.owner)) ||
      c.environment.ownerController.at(unsigned(w.ai.owner)) < 0)
    return false;
  const unsigned owner = unsigned(w.ai.owner);
  const unsigned wizSrc = 0x8000u + actor;
  auto existingIt = std::find_if(
      strat.orders.begin(), strat.orders.end(), [&](const auto &o) {
        return !o.complete && ws.tick < o.expires && o.source == wizSrc;
      });
  if (existingIt != strat.orders.end()) {
    if (existingIt->kind == cand.kind)
      return true;
    if (!cand.emergency) {
      m::OwnerPreviousTask prev;
      prev.started = int(existingIt->started);
      prev.expires =
          std::max(int(existingIt->started) + 1, int(existingIt->expires));
      prev.value = strategicOrderBaselineScore(existingIt->kind);
      prev.completed = existingIt->complete;
      m::OwnerReplacementPolicy policy;
      if (c.native.regionalDanger && owner < 8u) {
        policy.ownerAvailable = true;
        policy.ownerNumerator = std::clamp(
            int(c.native.regionalDanger->state.dangerTotals.at(owner)), 0,
            1000000);
        policy.ownerDenominator = std::max(
            0, int(c.native.regionalDanger->state.deductionTotals.at(owner)));
      }
      if (!m::replaceOwnerTask(cand.score, &prev,
                               std::max(int(ws.tick), prev.started), policy))
        return false;
    }
  }
  const unsigned serial = 0x80000000u + ws.tick * 16u + actor + 1u;
  installStrategicOrderRecord(c, profile, commands, wizSrc, owner, {actor},
                              serial, cand);
  return true;
}

void cancelWizardStrategicDefense(cs::Continuation &c, unsigned actor) {
  if (!c.native.wizards)
    return;
  auto &orders = c.native.wizards->strategic.orders;
  const unsigned wizSrc = 0x8000u + actor;
  orders.erase(std::remove_if(orders.begin(), orders.end(),
                              [wizSrc](const cs::NativeStrategicOrder &o) {
                                return o.source == wizSrc;
                              }),
               orders.end());
}

void cleanupAndExecuteWizardStrategicDefense(
    cs::Continuation &c, const Profile &profile,
    m::OwnedCreatureCommands &commands, unsigned actor,
    bool pauseMovementForCast) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled)
    return;
  auto &ws = *c.native.wizards;
  auto &strat = ws.strategic;
  const unsigned wizSrc = 0x8000u + actor;
  for (auto it = strat.orders.begin(); it != strat.orders.end();) {
    if (it->source != wizSrc) {
      ++it;
      continue;
    }
    if (isStrategicOrderInvalidOrDone(c, profile, ws, *it)) {
      it = strat.orders.erase(it);
      continue;
    }
    if (!pauseMovementForCast)
      (void)executeStrategicOrderTick(c, profile, commands, *it);
    ++it;
  }
}

void advanceStrategicWorldAndWizards(cs::Continuation &c, const Profile &profile,
                                     m::OwnedCreatureCommands &commands,
                                     const cs::NativeConsequences &fx) {
  if (!c.native.wizards)
    return;
  auto &ws = *c.native.wizards;
  auto &strat = ws.strategic;

  // 1. Always process map item pickup first (for both human & AI actors),
  //    even when strategic AI planning is disabled (e.g. script-deployed items).
  collectMapItems(c, fx);
  if (!strat.enabled)
    return;

  // 2. Track power-point ownership transitions for telemetry.
  for (const auto &pt : strat.powerPoints) {
    int ownerPresent = -1;
    bool contested = false;
    for (const auto &a : c.world.creatures) {
      if (!living(a))
        continue;
      if (cellChebyshev(a.ai.position, pt) <= 1 &&
          std::abs(a.ai.position.z - pt.z) <= 1) {
        if (ownerPresent < 0)
          ownerPresent = a.ai.owner;
        else if (ownerPresent != a.ai.owner)
          contested = true;
      }
    }
    if (!contested && ownerPresent >= 0 && ws.tick % 20 == 0)
      ++strat.powerPointsCaptured;
  }

  // 3. When unified ownerSources + mixed scheduling is active, ownerSources owns
  //    non-wizard squad orders (source < 0x8000u) and WizardFrame owns AI wizard
  //    defensive/evasion orders (source >= 0x8000u) in coordination with brain1.
  const bool unifiedOwnerSources =
      ws.mixed.has_value() && c.native.ownerSources.has_value();
  if (unifiedOwnerSources)
    return;

  // 4. Fallback non-ownerSources squad order maintenance and scheduling
  //    (reuses the single shared evaluateStrategicCandidatesForMembers evaluator).
  for (auto it = strat.orders.begin(); it != strat.orders.end();) {
    if (it->source >= 0x8000u) {
      ++it;
      continue;
    }
    if (isStrategicOrderInvalidOrDone(c, profile, ws, *it)) {
      it = strat.orders.erase(it);
      continue;
    }
    (void)executeStrategicOrderTick(c, profile, commands, *it);
    ++it;
  }

  const unsigned cadence =
      std::max(1u, unsigned(profile.aiDecisionProfile.effectiveCadenceTicks(4u)));
  if (ws.tick % cadence != (1u % cadence))
    return;

  auto evaluateAndInstallFallbackSource =
      [&](unsigned sourceId, unsigned owner, const std::vector<unsigned> &members,
          unsigned serial) {
        auto cands = evaluateStrategicCandidatesForMembers(
            c, profile, owner, members, false);
        if (cands.empty())
          return;
        std::stable_sort(
            cands.begin(), cands.end(), [](const auto &a, const auto &b) {
              if (a.emergency != b.emergency)
                return a.emergency && !b.emergency;
              return a.score > b.score;
            });
        std::size_t picked = 0u;
        const std::uint32_t rollWord =
            deterministicAiRollSeed(c.seed, ws.tick, sourceId);
        if (!cands[0].emergency && cands.size() > 1u &&
            game::pe32ShouldUseRandomAiDecision(
                rollWord, static_cast<std::uint32_t>(profile.difficulty),
                profile.pe32DifficultyTable)) {
          picked = 1u + (static_cast<std::size_t>(rollWord >> 8u) %
                         (cands.size() - 1u));
        }
        const auto &chosen = cands[picked];
        auto existingIt = std::find_if(
            strat.orders.begin(), strat.orders.end(), [&](const auto &o) {
              return !o.complete && ws.tick < o.expires &&
                     (o.source == sourceId || membersOverlap(o.members, members));
            });
        if (existingIt != strat.orders.end()) {
          if (existingIt->kind == chosen.kind)
            return;
          if (existingIt->kind == 8u &&
              (chosen.kind == 9u || chosen.kind == 11u))
            return;
          if (!chosen.emergency) {
            m::OwnerPreviousTask prev;
            prev.started = int(existingIt->started);
            prev.expires = std::max(int(existingIt->started) + 1,
                                    int(existingIt->expires));
            prev.value = strategicOrderBaselineScore(existingIt->kind);
            prev.completed = existingIt->complete;
            m::OwnerReplacementPolicy policy;
            if (c.native.regionalDanger && owner < 8u) {
              policy.ownerAvailable = true;
              policy.ownerNumerator = std::clamp(
                  int(c.native.regionalDanger->state.dangerTotals.at(owner)), 0,
                  1000000);
              policy.ownerDenominator = std::max(
                  0, int(c.native.regionalDanger->state.deductionTotals.at(
                         owner)));
            }
            if (!m::replaceOwnerTask(chosen.score, &prev,
                                     std::max(int(ws.tick), prev.started),
                                     policy))
              return;
          }
        }
        installStrategicOrderRecord(c, profile, commands, sourceId, owner,
                                    members, serial, chosen);
      };

  for (const auto &a : c.world.creatures) {
    if (!living(a) || !isCombatCreature(a.ai.type) || a.ai.owner < 0 ||
        a.ai.owner >= 8 || c.world.human.at(unsigned(a.ai.owner)) ||
        c.environment.ownerController.at(unsigned(a.ai.owner)) < 0)
      continue;
    const unsigned serial = ws.tick * 16u + unsigned(strat.orders.size()) + 1u;
    evaluateAndInstallFallbackSource(a.ai.slot, unsigned(a.ai.owner),
                                     {a.ai.slot}, serial);
  }
}

cs::NativeStrategicSourceServices buildNativeStrategicSourceServices(
    cs::Continuation &c, const Profile &profile,
    m::OwnedCreatureCommands &commands, const cs::NativeConsequences &) {
  cs::NativeStrategicSourceServices services;

  services.evaluateCandidates = [&c, &profile](unsigned owner,
                                               const std::vector<unsigned> &members,
                                               bool) {
    return evaluateStrategicCandidatesForMembers(c, profile, owner, members,
                                                 false);
  };

  services.blocksHostileKind6 = [&c](unsigned,
                                     const std::vector<unsigned> &members) {
    if (!c.native.wizards || !c.native.wizards->strategic.enabled)
      return false;
    return findStationedPoP(c, c.native.wizards->strategic, members).has_value();
  };

  services.blocksMergePartner = [&c](unsigned source, unsigned,
                                     const std::vector<unsigned> &members) {
    if (!c.native.wizards || !c.native.wizards->strategic.enabled)
      return false;
    const auto &ws = *c.native.wizards;
    const auto &strat = ws.strategic;
    if (findStationedPoP(c, strat, members).has_value())
      return true;
    for (const auto &ord : strat.orders) {
      if (ord.complete || ws.tick >= ord.expires || ord.source >= 0x8000u)
        continue;
      if ((ord.source == source || membersOverlap(ord.members, members)) &&
          (ord.kind == 8u || ord.kind == 10u || ord.kind == 12u ||
           ord.kind == 13u))
        return true;
    }
    return false;
  };

  services.prefersSplit = [&c](unsigned, unsigned owner,
                               const std::vector<unsigned> &members) {
    return strategicSquadPrefersSplit(c, owner, members);
  };

  services.cleanup = [&c, &profile](std::vector<unsigned> &completedSerials,
                                    std::vector<unsigned> &urgentRoots) {
    cleanupStrategicOrdersAndUrgentRoots(c, profile, completedSerials,
                                         urgentRoots);
  };

  services.installTask = [&c, &profile, &commands](
                             unsigned source, unsigned owner,
                             const std::vector<unsigned> &members,
                             unsigned serial,
                             const cs::NativeStrategicCandidate &cand) {
    installStrategicOrderRecord(c, profile, commands, source, owner, members,
                                serial, cand);
  };

  services.executeTask = [&c, &profile, &commands](unsigned serial,
                                                   int &budget) -> bool {
    if (!c.native.wizards)
      return false;
    auto &strat = c.native.wizards->strategic;
    for (auto &ord : strat.orders) {
      if (ord.serial == serial) {
        --budget;
        return executeStrategicOrderTick(c, profile, commands, ord);
      }
    }
    return false;
  };

  services.hasTask = [&c](unsigned serial) -> bool {
    if (!c.native.wizards)
      return false;
    const auto &orders = c.native.wizards->strategic.orders;
    return std::any_of(orders.begin(), orders.end(),
                       [serial](const auto &o) { return o.serial == serial; });
  };

  services.retireTask = [&c](unsigned serial) {
    if (!c.native.wizards)
      return;
    auto &orders = c.native.wizards->strategic.orders;
    orders.erase(std::remove_if(orders.begin(), orders.end(),
                                [serial](const auto &o) {
                                  return o.serial == serial;
                                }),
                 orders.end());
  };

  services.injectedOrderTask =
      [&c](unsigned source) -> std::optional<m::OwnerPreviousTask> {
    if (!c.native.wizards)
      return std::nullopt;
    const auto &ws = *c.native.wizards;
    for (const auto &ord : ws.strategic.orders) {
      if (ord.complete || ws.tick >= ord.expires || ord.source != source)
        continue;
      bool boundToPlanner = false;
      if (c.native.ownerSources) {
        for (const auto &row : c.native.ownerSources->planners) {
          if (row.planner && row.planner->activeSerial == ord.serial) {
            boundToPlanner = true;
            break;
          }
        }
      }
      if (!boundToPlanner) {
        m::OwnerPreviousTask prev;
        prev.started = int(ord.started);
        prev.expires = std::max(int(ord.started) + 1, int(ord.expires));
        prev.value = strategicOrderBaselineScore(ord.kind);
        prev.completed = ord.complete;
        return prev;
      }
    }
    return std::nullopt;
  };

  return services;
}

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
