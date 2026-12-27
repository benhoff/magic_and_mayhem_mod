#include "strategic_ai_internal.hpp"
#include "../../reconstruction/creature-ai/regional_danger.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::strategic_detail {
namespace {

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
    // Exact Chaos.exe owner_campaign_tasks.cpp:74 (mayMove): wizards may be
    // redirected mid-step (a.ai.motion != 0) via orderMove's pending=2 queue,
    // while non-wizard creatures wait until not busy/moving.
    const bool locked =
        !living(a) || (!m::isWizardKind(a.ai.kind) && a.ai.motion) || a.mode ||
        a.form || a.ai.behavior == 8 || a.block7c || a.blockDE3 || a.block71c ||
        a.block723;
    if (locked ||
        (slot < c.execution.size() && c.execution[slot].strategyGuard != 0u))
      continue;
    if (cellChebyshev(a.ai.position, dest) <= 1 &&
        std::abs(a.ai.position.z - dest.z) <= 1)
      continue;
    if ((a.ai.behavior == 2 || a.ai.pending == 2) &&
        cellChebyshev(a.destination, dest) <= 2)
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
    if (actorBusyOrLocked(a) ||
        (slot < c.execution.size() && c.execution[slot].strategyGuard != 0u))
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
    e.isUndead = (other.ai.physical != 0u) ||
                 (other.ai.type < profile.native.types.size() &&
                  profile.native.types[other.ai.type].isUndead);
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
    member.isUndead = (a.ai.physical != 0u) ||
                      (a.ai.type < profile.native.types.size() &&
                       profile.native.types[a.ai.type].isUndead);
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

} // namespace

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
      if (wi >= c.native.worldObjects.size() || !c.native.worldObjects[wi].active ||
          (c.native.worldObjects[wi].owner == 2 &&
           c.native.worldObjects[wi].category == cs::NativeWorldObjectKind::manaArtifact &&
           c.native.worldObjects[wi].objectType == 19u &&
           c.native.worldObjects[wi].maximumHealth == 7u))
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
    const bool anyNear = std::any_of(
        members.begin(), members.end(), [&](unsigned sid) {
          const auto &m = c.world.creatures.at(sid);
          return living(m) && cellChebyshev(m.ai.position, pt) < 20u;
        });
    if (anyNear && !powerPointHeldByOtherFriendly(c, owner, members, pt))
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

} // namespace mnm::encounter::strategic_detail
