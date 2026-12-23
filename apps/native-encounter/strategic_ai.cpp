#include "strategic_ai.hpp"
#include "spell_catalog.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_summon_score.hpp"
#include "../../reconstruction/creature-ai/owner_task_lifecycle.hpp"
#include "../../reconstruction/creature-ai/regional_danger.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include <algorithm>
#include <climits>
#include <cmath>
#include <stdexcept>

namespace mnm::encounter {
namespace {
namespace m = cs::model;

bool living(const m::AutonomousCreature &a) {
  return a.ai.active && a.ai.health != 0;
}

bool isAllied(const cs::Continuation &c, int ownerA, int ownerB) {
  if (ownerA < 0 || ownerA >= 8 || ownerB < 0 || ownerB >= 8)
    return false;
  return c.world.relation[unsigned(ownerA)][unsigned(ownerB)] != 0;
}

unsigned cellChebyshev(m::Cell a, m::Cell b) {
  return unsigned(std::max(std::abs(a.x - b.x), std::abs(a.y - b.y)));
}

bool withinRadius(m::Cell a, m::Cell b, unsigned radius) {
  const int dx = a.x - b.x;
  const int dy = a.y - b.y;
  return dx * dx + dy * dy <= int(radius * radius) && std::abs(a.z - b.z) <= 3;
}

bool actorBusyOrLocked(const m::AutonomousCreature &a) {
  return !living(a) || a.ai.motion || a.mode || a.form || a.ai.behavior == 8 ||
         a.block7c || a.blockDE3 || a.block71c || a.block723;
}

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

cs::NativeWizardController *findOwnerWizard(cs::Continuation &c, int owner) {
  if (!c.native.wizards)
    return nullptr;
  for (auto &ctrl : c.native.wizards->controllers) {
    const auto &w = c.world.creatures.at(ctrl.actor);
    if (living(w) && w.ai.owner == owner)
      return &ctrl;
  }
  return nullptr;
}

const cs::NativeWizardController *findOwnerWizardConst(const cs::Continuation &c,
                                                       int owner) {
  if (!c.native.wizards)
    return nullptr;
  for (const auto &ctrl : c.native.wizards->controllers) {
    const auto &w = c.world.creatures.at(ctrl.actor);
    if (living(w) && w.ai.owner == owner)
      return &ctrl;
  }
  return nullptr;
}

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

bool isOnExactPowerPoint(m::Cell pos, m::Cell pt) {
  return pos.x == pt.x && pos.y == pt.y && std::abs(pos.z - pt.z) <= 1;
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

bool hasActiveEffectForSpell(const cs::NativeWizardState &s, unsigned spell,
                             unsigned owner, m::Cell near, unsigned radius) {
  for (const auto &e : s.effects) {
    if (!e.active || e.spell != spell || !e.extended)
      continue;
    if (e.extended->owner == owner && withinRadius(e.extended->aim, near, radius))
      return true;
  }
  return false;
}

bool hasPendingTargetedSpell(const cs::NativeWizardState &s, unsigned spell,
                             unsigned target) {
  for (const auto &e : s.effects) {
    if (!e.active || e.spell != spell)
      continue;
    if (e.extended && e.extended->target == target)
      return true;
    if (!e.extended && (spell == 41 || spell == 42) && e.cure.target == target)
      return true;
  }
  return false;
}

game::AiWizardArmySnapshot buildAiArmySnapshot(const cs::Continuation &c, int owner,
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

std::uint32_t buildUndeadSpeciesMask(const Profile &profile) {
  std::uint32_t mask = 0u;
  for (unsigned sp = 0; sp < 28u; ++sp) {
    bool undead = profile.native.types[sp].isUndead;
    if (!undead) {
      if (const auto it = profile.dynamicSpecies.find(sp);
          it != profile.dynamicSpecies.end())
        undead = it->second.isUndead;
    }
    if (undead)
      mask |= (1u << sp);
  }
  return mask;
}

game::Pe32AiStrengthModifiers buildStrengthModifiers(const cs::NativeWizardState &s,
                                                     const Profile &profile) {
  game::Pe32AiStrengthModifiers mods;
  mods.lordBonusPct = profile.pe32ManaSystemRules.lordBooster;
  mods.kingBonusPct = profile.pe32ManaSystemRules.kingBooster;
  if (s.spellMeta.size() > 74u && s.spellMeta[74u].strength > 0)
    mods.ironSkinPct = s.spellMeta[74u].strength;
  else
    mods.ironSkinPct = 66;
  if (s.spellMeta.size() > 83u && s.spellMeta[83u].damage > 0)
    mods.excaliburBonus = s.spellMeta[83u].damage;
  if (s.spellMeta.size() > 78u && s.spellMeta[78u].damage > 0)
    mods.scythianBowBonus = s.spellMeta[78u].damage;
  return mods;
}

game::Pe32AiCreatureMetrics buildLiveCreatureMetrics(const cs::Continuation &c,
                                                     const Profile &profile,
                                                     unsigned slot) {
  game::Pe32AiCreatureMetrics out;
  const auto &a = c.world.creatures.at(slot);
  const unsigned sp = a.ai.type < 28u ? a.ai.type : 0u;
  const auto &nt = profile.native.types.at(sp);
  out.species = sp;
  out.health = int(a.ai.health);
  out.maxSpeed = std::max(
      0, nt.scalar.type_3c > 0 ? int(nt.scalar.type_3c)
                               : std::max(0, nt.routeCostFactor));
  out.magicResist = int(nt.magicResist);
  out.bravery = a.ai.bravery;
  out.isUndead = nt.isUndead;
  out.canFly = nt.canFly || a.flag104 != 0u || a.ai.flying != 0u;
  out.isWizard = m::isWizardKind(a.ai.kind);
  out.stunnedOrBlocked = (a.block7c != 0u);
  if (const auto it = profile.dynamicSpecies.find(sp);
      it != profile.dynamicSpecies.end()) {
    out.intelligence = int(it->second.intelligence);
    out.hthRow = it->second.hth;
    out.lrcRow = it->second.lrc;
    if (out.bravery == 0)
      out.bravery = it->second.bravery;
  } else {
    out.intelligence = 50;
    out.hthRow = a.ai.hth;
    out.lrcRow = nt.lrc;
  }
  if (out.isWizard) {
    if (const auto *wizCtrl = findOwnerWizardConst(c, a.ai.owner)) {
      if (wizCtrl->spellbook.enabled) {
        out.magicResist = int(wizCtrl->spellbook.magicResistance);
        out.intelligence = int(wizCtrl->spellbook.intelligence);
      }
    }
  }
  if (slot < c.execution.size()) {
    const auto &exec = c.execution[slot];
    out.ironSkin = (exec.mitigation90 > 0u);
  }
  if (slot < c.maintenance.size()) {
    const auto &maint = c.maintenance[slot];
    out.bloodlust = (a.ai.bloodLust || maint.timer94 > 0u);
    // Note: pure-native handleHaste stores duration in status77c and handleSlothTarget
    // stores duration in status778 (whereas Chaos.exe 0x520620 checks +0x778/+0x77c).
    out.hasted = (maint.status77c > 0u);
    out.slowed = (maint.status778 > 0u);
    out.hasExcalibur = (maint.status821 > 0u);
    out.hasScythianBow = (maint.status8c5 > 0u);
  } else {
    out.bloodlust = a.ai.bloodLust;
  }
  if (slot < c.generations.size()) {
    out.rank = int(pe32CreatureRank(c, profile, game::Handle{slot, c.generations[slot]}));
  }
  return out;
}

game::Pe32AiCreatureMetrics buildSpeciesCandidateMetrics(const LoadedSpecies &sp,
                                                         bool forceUndead = false) {
  game::Pe32AiCreatureMetrics out;
  out.species = sp.type;
  out.health = int(sp.maximumHealth);
  out.maxSpeed = std::max(
      0, sp.nativeType.scalar.type_3c > 0
             ? int(sp.nativeType.scalar.type_3c)
             : std::max(0, sp.nativeType.routeCostFactor));
  out.magicResist = int(sp.magicResist);
  out.intelligence = int(sp.intelligence);
  out.bravery = sp.bravery;
  out.isUndead = forceUndead || sp.isUndead;
  out.canFly = sp.canFly;
  out.isWizard = false;
  out.hthRow = sp.hth;
  out.lrcRow = sp.lrc;
  return out;
}

std::vector<game::Pe32AiEnemySpellCounters> buildHostileEnemySpells(
    const cs::Continuation &c, const cs::NativeWizardState &s, int owner) {
  std::vector<game::Pe32AiEnemySpellCounters> out;
  if (owner < 0 || owner >= 8)
    return out;
  const unsigned uOwner = unsigned(owner);
  auto observed = [&](unsigned spellId, unsigned enemyOwner) -> bool {
    return spellId < s.admission.spells.size() &&
           s.admission.spells[spellId].observed[uOwner][enemyOwner] != 0u;
  };
  for (unsigned eo = 0; eo < 8u; ++eo) {
    if (isAllied(c, owner, int(eo)))
      continue;
    if (!findOwnerWizardConst(c, int(eo)))
      continue;
    game::Pe32AiEnemySpellCounters ec;
    ec.gooeyBlob = observed(33u, eo);
    ec.tangleVine = observed(35u, eo);
    ec.bury = observed(38u, eo);
    ec.earthbind = observed(44u, eo);
    ec.gorgonStare = observed(46u, eo);
    ec.subversion = observed(54u, eo);
    ec.judgement = observed(81u, eo);
    ec.lure = observed(50u, eo);
    ec.terror = observed(76u, eo);
    ec.magicMist = observed(77u, eo);
    ec.totemOfFear = observed(91u, eo);
    ec.lorelei = observed(92u, eo);
    ec.pestilence = observed(65u, eo);
    out.push_back(ec);
  }
  return out;
}

double spellAiAdjustment(const Profile &profile, unsigned spellId) {
  if (spellId < profile.spellCfg.size() && profile.spellCfg[spellId].loaded)
    return profile.spellCfg[spellId].aiAdjustment;
  return 1.0;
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
    if (living(wiz) && wiz.ai.health * 3u < wiz.ai.maximumHealth) {
      for (const auto &other : c.world.creatures) {
        if (!living(other) || isAllied(c, int(ord.owner), other.ai.owner))
          continue;
        if (cellChebyshev(wiz.ai.position, other.ai.position) <= 4u) {
          k7.wizardInDanger = true;
          break;
        }
      }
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
        e.targetIsRanged = (tt.ai.ranged != 0u || tt.rangedDistance > 0);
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
    game::Pe32AiKind7Member m;
    m.slot = slot;
    m.species = a.ai.type;
    m.isWizard = m::isWizardKind(a.ai.kind);
    m.isUndead = a.ai.type < profile.native.types.size() &&
                 profile.native.types[a.ai.type].isUndead;
    m.hasRangedAttack = (a.ai.ranged != 0u || a.rangedDistance > 0);
    m.isMeleeUnit = !m.hasRangedAttack;
    m.isBusy = actorBusyOrLocked(a);
    m.dirty = (a.ai.dirty932 != 0u);
    m.exceedsDanger = (a.ai.maximumHealth > 0u &&
                       a.ai.health * 4u < a.ai.maximumHealth &&
                       isActorInsideHostileHazard(c, slot, a.ai.position));
    m.x = a.ai.position.x;
    m.y = a.ai.position.y;
    m.z = a.ai.position.z;
    const int cv = (slot < c.execution.size() &&
                    c.execution[slot].combatValue[2] > 0)
                       ? c.execution[slot].combatValue[2]
                       : int(a.ai.maximumHealth);
    m.combatValue = std::max(1, cv);
    k7.members.push_back(m);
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

std::vector<game::Pe32AiGridCell> traceLineCells(m::Cell from, m::Cell to,
                                                 unsigned maxSteps = 16u) {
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

void advanceStrategicTaskFamilies(cs::Continuation &c, const Profile &profile,
                                  m::OwnedCreatureCommands &commands,
                                  const cs::NativeConsequences &fx) {
  if (!c.native.wizards)
    return;
  if (!c.native.wizards->strategic.enabled) {
    // Allow map items (e.g., campaign script-deployed ingredients and mana
    // shards) to be collected even when strategic AI planning is disabled.
    if (!c.native.wizards->strategic.items.empty())
      collectMapItems(c, fx);
    return;
  }
  auto &ws = *c.native.wizards;
  auto &strat = ws.strategic;

  // 1. Always process map item pickup first (for both human & AI actors).
  collectMapItems(c, fx);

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

  // 3. Retire completed/expired/dead strategic orders and execute continuing ones.
  for (auto it = strat.orders.begin(); it != strat.orders.end();) {
    auto &ord = *it;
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
      if (ord.targetIndex >= strat.items.size() || !strat.items[ord.targetIndex].active)
        done = true;
    } else if (!done && ord.kind == 8) {
      if (ord.targetIndex >= strat.powerPoints.size())
        done = true;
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
    if (done) {
      it = strat.orders.erase(it);
      continue;
    }
    // Execute active strategic order.
    if (ord.kind == 7) {
      executeKind7CautiousAttackOrder(c, profile, commands, ord);
    } else if (ord.kind == 14) {
      // Guard wizard: engage attacker if visible, else rally to wizard.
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
    } else {
      issueSquadMove(c, profile, commands, ord.members, ord.destination);
      // Mark arrival completion for scout (11) / retreat (12) / effect (13).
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
    ++it;
  }

  // Run strategic assignment on a difficulty-scaled cadence (ai.cfg + difficulty.cfg),
  // while allowing newly unassigned squads next to an unclaimed PoP to claim it immediately.
  const unsigned cadence =
      std::max(1u, unsigned(profile.aiDecisionProfile.effectiveCadenceTicks(4u)));
  const bool fullStrategicTick = (ws.tick % cadence == (1u % cadence));

  // Build list of candidate AI sources (each source root from ownerSources or individual AI units,
  // plus living AI wizard controllers for defensive Kind 12 Retreat / Kind 13 Hazard Escape).
  struct CandidateSource {
    unsigned id = 0;
    unsigned owner = 0;
    std::vector<unsigned> members;
    bool wizardOnly = false;
  };
  std::vector<CandidateSource> candidates;
  if (c.native.ownerSources) {
    for (const auto &row : c.native.ownerSources->planners) {
      if (!row.planner || row.planner->members.empty())
        continue;
      if (c.world.human.at(row.planner->owner) ||
          c.environment.ownerController.at(row.planner->owner) < 0)
        continue;
      const bool allWizards = std::all_of(
          row.planner->members.begin(), row.planner->members.end(),
          [&](unsigned slot) {
            return slot < c.world.creatures.size() &&
                   m::isWizardKind(c.world.creatures[slot].ai.kind);
          });
      candidates.push_back(
          {row.source, row.planner->owner, row.planner->members, allWizards});
    }
  } else {
    for (const auto &a : c.world.creatures) {
      if (!living(a) || !isCombatCreature(a.ai.type) ||
          c.world.human.at(unsigned(a.ai.owner)) ||
          c.environment.ownerController.at(unsigned(a.ai.owner)) < 0)
        continue;
      candidates.push_back({a.ai.slot, unsigned(a.ai.owner), {a.ai.slot}, false});
    }
  }
  for (const auto &ctrl : ws.controllers) {
    if (ctrl.actor >= c.world.creatures.size())
      continue;
    const auto &w = c.world.creatures[ctrl.actor];
    if (!living(w) || w.ai.owner < 0 || w.ai.owner >= 8 ||
        c.world.human.at(unsigned(w.ai.owner)) ||
        c.environment.ownerController.at(unsigned(w.ai.owner)) < 0)
      continue;
    const bool alreadyPresent = std::any_of(
        candidates.begin(), candidates.end(), [&](const CandidateSource &csSrc) {
          return std::find(csSrc.members.begin(), csSrc.members.end(), ctrl.actor) !=
                 csSrc.members.end();
        });
    if (!alreadyPresent) {
      candidates.push_back(
          {0x8000u + ctrl.actor, unsigned(w.ai.owner), {ctrl.actor}, true});
    }
  }

  auto findActiveOrder = [&](const CandidateSource &src) -> cs::NativeStrategicOrder * {
    for (auto &o : strat.orders) {
      if (o.complete || ws.tick >= o.expires)
        continue;
      if (o.source == src.id)
        return &o;
      for (unsigned m : src.members) {
        if (std::find(o.members.begin(), o.members.end(), m) != o.members.end())
          return &o;
      }
    }
    return nullptr;
  };
  auto findOwnerSourcePlanner = [&](unsigned sourceId) -> cs::NativeOwnerPlanner * {
    if (!c.native.ownerSources)
      return nullptr;
    for (auto &row : c.native.ownerSources->planners) {
      if (row.source == sourceId && row.planner)
        return &*row.planner;
    }
    return nullptr;
  };
  auto buildReplacementPolicy = [&](unsigned owner) -> m::OwnerReplacementPolicy {
    m::OwnerReplacementPolicy policy;
    if (c.native.regionalDanger && owner < 8u) {
      policy.ownerAvailable = true;
      policy.ownerNumerator = std::clamp(
          int(c.native.regionalDanger->state.dangerTotals.at(owner)), 0, 1000000);
      policy.ownerDenominator = std::max(
          0, int(c.native.regionalDanger->state.deductionTotals.at(owner)));
    }
    return policy;
  };
  auto canReplaceExistingTask = [&](const CandidateSource &src, unsigned candKind,
                                    float candScore, bool stationedOnPoP,
                                    bool emergencyOverride) -> bool {
    const float clampedScore = std::clamp(candScore, -1.0f, 1.0f);
    const auto policy = buildReplacementPolicy(src.owner);
    if (auto *existing = findActiveOrder(src)) {
      if (existing->kind == candKind)
        return false;
      // An active Kind 8 PoP claim (en route or stationed) is never superseded
      // by passive Kind 9 item collection or Kind 11 scouting.
      if (existing->kind == 8u && (candKind == 9u || candKind == 11u))
        return false;
      (void)stationedOnPoP;
      if (!emergencyOverride) {
        m::OwnerPreviousTask prev;
        prev.started = int(existing->started);
        prev.expires = std::max(int(existing->started) + 1, int(existing->expires));
        prev.value = std::clamp(existing->score, -1.0f, 1.0f);
        prev.completed = existing->complete;
        if (!m::replaceOwnerTask(clampedScore, &prev,
                                 std::max(int(ws.tick), prev.started), policy))
          return false;
      }
    }
    if (!emergencyOverride) {
      if (auto *planner = findOwnerSourcePlanner(src.id)) {
        if (planner->grouped && planner->grouped->replanning &&
            planner->grouped->replanning->previous) {
          const auto &prev = *planner->grouped->replanning->previous;
          if (!prev.completed && int(ws.tick) < prev.expires) {
            if (!m::replaceOwnerTask(clampedScore, &prev,
                                     std::max(int(ws.tick), prev.started), policy))
              return false;
          }
        }
      }
    }
    return true;
  };
  auto powerPointClaimed = [&](unsigned owner, unsigned ptIdx) {
    return std::any_of(strat.orders.begin(), strat.orders.end(), [&](const auto &o) {
      return !o.complete && ws.tick < o.expires &&
             o.owner == owner && o.kind == 8 && o.targetIndex == ptIdx;
    });
  };
  auto itemClaimed = [&](unsigned owner, unsigned itemIdx) {
    return std::any_of(strat.orders.begin(), strat.orders.end(), [&](const auto &o) {
      return !o.complete && ws.tick < o.expires &&
             o.owner == owner && o.kind == 9 && o.targetIndex == itemIdx;
    });
  };

  auto installOrder = [&](const CandidateSource &src, unsigned kind,
                          unsigned targetIndex, m::Cell dest, unsigned duration,
                          float score = 0.0f) {
    // Replace any prior strategic order for this source or its merged/split
    // members so each unit holds at most one unified brain0 task at a time.
    strat.orders.erase(
        std::remove_if(strat.orders.begin(), strat.orders.end(),
                       [&](const cs::NativeStrategicOrder &o) {
                         if (o.source == src.id)
                           return true;
                         for (unsigned m : src.members) {
                           if (std::find(o.members.begin(), o.members.end(), m) !=
                               o.members.end())
                             return true;
                         }
                         return false;
                       }),
        strat.orders.end());
    // Retire any superseded Kind 6 task on the unified ownerSources planner,
    // preserving ownerSources task lifecycle conservation and recipient invariants.
    if (auto *planner = findOwnerSourcePlanner(src.id)) {
      if (planner->grouped) {
        auto &os = *c.native.ownerSources;
        auto &g = *planner->grouped;
        if (planner->activeSerial != 0u) {
          const unsigned oldSerial = planner->activeSerial;
          if (os.driver) {
            auto &execQ = os.driver->execution;
            execQ.erase(std::remove(execQ.begin(), execQ.end(), oldSerial),
                        execQ.end());
          }
          ++os.retirements;
        }
        if (src.id < os.storage.sources.information.size()) {
          if (auto rec = os.storage.sources.information[src.id].recipient)
            m::unbindOwnerSourceTask(os.storage, *rec);
        }
        g.active.reset();
        g.fallbackActive = false;
        planner->active.reset();
        planner->activeSerial = 0;
        if (g.replanning)
          g.replanning->previous.reset();
        if (g.scheduler) {
          g.scheduler->pendingExecution = 0;
          g.scheduler->executionComplete = false;
        }
      }
    }
    if (strat.orders.size() >= 128)
      return;
    cs::NativeStrategicOrder ord;
    ord.source = src.id;
    ord.owner = src.owner;
    ord.kind = kind;
    ord.serial = ws.tick * 16u + unsigned(strat.orders.size()) + 1u;
    ord.started = ws.tick;
    ord.expires = ws.tick + std::max(1u, duration);
    ord.targetIndex = targetIndex;
    ord.destination = dest;
    ord.members = src.members;
    ord.score = std::clamp(score, -1.0f, 1.0f);
    strat.orders.push_back(ord);
    switch (kind) {
    case 7: ++strat.kind7Installs; break;
    case 8: ++strat.kind8Installs; break;
    case 9: ++strat.kind9Installs; break;
    case 11: ++strat.kind11Installs; break;
    case 12: ++strat.kind12Installs; break;
    case 13: ++strat.kind13Installs; break;
    case 14: ++strat.kind14Installs; break;
    default: break;
    }
    if (kind == 7) {
      executeKind7CautiousAttackOrder(c, profile, commands, strat.orders.back());
    } else if (kind == 14 && targetIndex < c.world.creatures.size() &&
        !isAllied(c, int(src.owner), c.world.creatures.at(targetIndex).ai.owner)) {
      for (unsigned slot : src.members) {
        auto &a = c.world.creatures.at(slot);
        if (!actorBusyOrLocked(a))
          commands.target(a, int(targetIndex));
      }
    } else if (kind == 8) {
      issuePowerPointMove(c, profile, commands, src.members, dest);
    } else {
      issueSquadMove(c, profile, commands, src.members, dest);
    }
  };

  cs::NativeCreatureGeometry geometry(c, profile.native);
  const auto dims = c.world.dimensions;

  auto squadStationedPoP = [&](const CandidateSource &src) -> std::optional<unsigned> {
    for (unsigned pi = 0; pi < strat.powerPoints.size(); ++pi) {
      const auto &pt = strat.powerPoints[pi];
      for (unsigned slot : src.members) {
        const auto &a = c.world.creatures.at(slot);
        if (living(a) && !m::isWizardKind(a.ai.kind) &&
            isOnExactPowerPoint(a.ai.position, pt))
          return pi;
      }
    }
    return std::nullopt;
  };
  auto powerPointHeldByOtherFriendly = [&](unsigned owner,
                                           const std::vector<unsigned> &srcMembers,
                                           m::Cell pt) -> bool {
    for (const auto &a : c.world.creatures) {
      if (!living(a) || !isAllied(c, int(owner), a.ai.owner) || m::isWizardKind(a.ai.kind))
        continue;
      if (std::find(srcMembers.begin(), srcMembers.end(), a.ai.slot) != srcMembers.end())
        continue;
      if (isOnExactPowerPoint(a.ai.position, pt))
        return true;
    }
    return false;
  };

  for (const auto &src : candidates) {
    const auto &lead = c.world.creatures.at(src.members.front());
    if (!living(lead))
      continue;
    const auto stationedPi = squadStationedPoP(src);
    if (!fullStrategicTick) {
      if (src.wizardOnly || findActiveOrder(src) != nullptr)
        continue;
      // Off-cadence fast path: immediately claim an adjacent PoP (d <= 2) or renew
      // an occupied PoP so newly summoned units next to a PoP take PoP duty before Kind 6 runs.
      const auto *wizFast = findOwnerWizardConst(c, int(src.owner));
      const int fastOccupy =
          (wizFast && wizFast->spellbook.enabled) ? std::max(0, wizFast->spellbook.occupyPowerPoint) : 120;
      if (fastOccupy > 0 && !lead.ai.engaged && lead.ai.behavior != 3 &&
          !strat.powerPoints.empty()) {
        const auto plannerActor =
            cs::nativeOwnerPlannerActor(c, profile.native, lead.ai.slot);
        if (stationedPi && !powerPointClaimed(src.owner, *stationedPi)) {
          const unsigned dur = campaignStrategicTaskDuration(8u, 0, ws.random);
          installOrder(src, 8u, *stationedPi, strat.powerPoints[*stationedPi], dur, 0.5f);
          continue;
        }
        for (unsigned pi = 0; pi < strat.powerPoints.size(); ++pi) {
          if (powerPointClaimed(src.owner, pi))
            continue;
          const auto &pt = strat.powerPoints[pi];
          const unsigned dPt = cellChebyshev(lead.ai.position, pt);
          if (dPt > 2u)
            continue;
          if (!powerPointHeldByOtherFriendly(src.owner, src.members, pt)) {
            const int travel = int(dPt) * 80 / std::max(1, plannerActor.speed);
            const unsigned dur = campaignStrategicTaskDuration(8u, travel, ws.random);
            installOrder(src, 8u, pi, pt, dur, 0.5f);
            break;
          }
        }
      }
      continue;
    }
    const auto *wizCtrl = findOwnerWizardConst(c, int(src.owner));
    const bool hasSb = wizCtrl && wizCtrl->spellbook.enabled;
    const auto armySnap = buildAiArmySnapshot(c, int(src.owner), wizCtrl);
    const auto aiPrio =
        game::evaluateStrategicPriorities(profile.aiDecisionProfile, armySnap);
    auto modulateWeight = [](int base, double curve) -> int {
      if (base <= 0)
        return 0;
      const double factor = std::clamp(0.85 + 0.30 * curve, 0.70, 1.35);
      return std::max(1, int(std::lround(double(base) * factor)));
    };
    const int pOccupy =
        modulateWeight(hasSb ? std::max(0, wizCtrl->spellbook.occupyPowerPoint) : 120,
                       aiPrio.capturePowerPointPriority);
    const int pCollect =
        modulateWeight(hasSb ? std::max(0, wizCtrl->spellbook.collectMana) : 120,
                       aiPrio.collectManaItemsPriority);
    const int pFood = hasSb ? std::max(0, wizCtrl->spellbook.collectFood) : 90;
    const int pScout =
        modulateWeight(hasSb ? std::max(0, wizCtrl->spellbook.scout) : 90,
                       aiPrio.scoutPriority);
    const int pRetreat =
        modulateWeight(hasSb ? std::max(0, wizCtrl->spellbook.retreat) : 100,
                       aiPrio.retreatWizardPriority);
    const int pProtect =
        modulateWeight(hasSb ? std::max(0, wizCtrl->spellbook.protectWizard) : 90,
                       aiPrio.defendWizardPriority);
    const int pEvade = hasSb ? std::max(0, wizCtrl->spellbook.evadeDetection) : 0;
    const int pCautious = hasSb ? std::max(0, wizCtrl->spellbook.cautiousAttack) : 0;

    auto probeMetrics = [&](m::Cell dest, bool dangerPenalty, int expansionCap) {
      return cs::probeNativeCampaignTailMetrics(
          c, profile.native, src.owner, src.members, dest, dangerPenalty,
          expansionCap);
    };

    // --- Kind 13: Effect Response (evacuate hostile AoE hazard or seek friendly Totem of Life) ---
    if (isActorInsideHostileHazard(c, lead.ai.slot, lead.ai.position)) {
      m::Cell escape = lead.ai.position;
      for (int dx : {-5, 5, 0}) {
        for (int dy : {-5, 5, 0}) {
          if (dx == 0 && dy == 0)
            continue;
          const m::Cell cand{
              std::clamp(lead.ai.position.x + dx, 1, std::max(1, dims.x - 2)),
              std::clamp(lead.ai.position.y + dy, 1, std::max(1, dims.y - 2)),
              lead.ai.position.z};
          if (!isActorInsideHostileHazard(c, lead.ai.slot, cand)) {
            if (auto stand = findStandNear(geometry, lead, cand, dims, 3)) {
              escape = *stand;
              break;
            }
          }
        }
      }
      if (!(escape == lead.ai.position)) {
        const auto metrics = probeMetrics(escape, src.wizardOnly, 100);
        const auto brainScore = cs::scoreNativeCampaignTask(
            c, profile.native, 13u, src.owner, src.members, escape,
            {int(lead.ai.health), int(lead.ai.maximumHealth), metrics.travel,
             metrics.destDanger, metrics.startRisk, 0},
            100);
        const float score = brainScore.value_or(0.90f);
        if (canReplaceExistingTask(src, 13u, score, stationedPi.has_value(), true)) {
          const unsigned dur = campaignStrategicTaskDuration(13u, metrics.travel, ws.random);
          installOrder(src, 13u, 0u, escape, dur, score);
          continue;
        }
      }
    }
    if (!src.wizardOnly && lead.ai.health * 4 < lead.ai.maximumHealth * 3) {
      std::optional<unsigned> bestTotem;
      unsigned bestDist = 20;
      for (unsigned ei = 0; ei < ws.effects.size(); ++ei) {
        const auto &e = ws.effects[ei];
        if (!e.active || e.spell != 69 || !e.extended ||
            !isAllied(c, int(src.owner), int(e.extended->owner)))
          continue;
        const unsigned d = cellChebyshev(lead.ai.position, e.extended->aim);
        if (d > 2 && d < bestDist) {
          bestDist = d;
          bestTotem = ei;
        }
      }
      if (bestTotem) {
        const m::Cell totemPos = ws.effects[*bestTotem].extended->aim;
        const auto metrics = probeMetrics(totemPos, false, 100);
        if (metrics.reachable) {
          const auto brainScore = cs::scoreNativeCampaignTask(
              c, profile.native, 13u, src.owner, src.members, totemPos,
              {int(lead.ai.health), int(lead.ai.maximumHealth), metrics.travel,
               metrics.destDanger, metrics.startRisk, 0},
              100);
          const float score = brainScore.value_or(0.70f);
          if ((!brainScore || *brainScore > -1.0f) &&
              canReplaceExistingTask(src, 13u, score, stationedPi.has_value(), false)) {
            const unsigned dur = campaignStrategicTaskDuration(13u, metrics.travel, ws.random);
            installOrder(src, 13u, *bestTotem, totemPos, dur, score);
            continue;
          }
        }
      }
    }

    // --- Kind 12: Retreat when injured/threatened (threshold scaled by WZD retreat & evadeDetection) ---
    const int effectiveRetreat = std::max(pRetreat, pEvade);
    const unsigned retreatPct =
        effectiveRetreat <= 0
            ? 0u
            : static_cast<unsigned>(std::clamp(18 + effectiveRetreat / 6, 20, 60));
    const bool wizardLockedInMelee =
        src.wizardOnly && (lead.ai.engaged || lead.ai.behavior == 3 ||
                           lead.ai.behavior == 8 || lead.ai.behavior == 9);
    if (!wizardLockedInMelee && retreatPct > 0u &&
        lead.ai.health * 100u < lead.ai.maximumHealth * retreatPct) {
      const m::AutonomousCreature *threat = nullptr;
      unsigned nearDist = pEvade > 0 ? 12u : 9u;
      for (const auto &other : c.world.creatures) {
        if (!living(other) || isAllied(c, int(src.owner), other.ai.owner))
          continue;
        const unsigned d = cellChebyshev(lead.ai.position, other.ai.position);
        if (d < nearDist) {
          nearDist = d;
          threat = &other;
        }
      }
      if (threat) {
        const int rx = lead.ai.position.x + (lead.ai.position.x >= threat->ai.position.x ? 7 : -7);
        const int ry = lead.ai.position.y + (lead.ai.position.y >= threat->ai.position.y ? 7 : -7);
        const m::Cell safe{std::clamp(rx, 1, std::max(1, dims.x - 2)),
                           std::clamp(ry, 1, std::max(1, dims.y - 2)),
                           lead.ai.position.z};
        std::optional<m::Cell> retreatStand = findStandNear(geometry, lead, safe, dims, 4);
        cs::NativeCampaignTailMetrics retreatMetrics;
        if (retreatStand) {
          retreatMetrics = probeMetrics(*retreatStand, true, 150);
          if (!retreatMetrics.reachable)
            retreatStand.reset();
        }
        // Fallback for walled/river maps (matching owner_campaign_candidates.cpp
        // collectRetreatRegions + safestRetreat): pick safest connected neighbor region.
        if (!retreatStand && lead.region >= 0 &&
            unsigned(lead.region) < c.native.regions.size()) {
          const auto &leadType = profile.native.types.at(lead.ai.type);
          const reconstruction::CreatureAcceptanceState accState{
              int(lead.ai.slot + 1u), int(lead.ai.type), int(lead.flag104),
              int(lead.ai.behavior), std::uint8_t(lead.block723),
              std::clamp(leadType.width, 0, 2), leadType.height,
              leadType.movementKind};
          const auto movParams = reconstruction::creature_movement_parameters(accState);
          int bestRisk = std::numeric_limits<int>::max();
          unsigned bestThreatDist = 0u;
          for (const auto &edge : c.native.regions[unsigned(lead.region)].connections) {
            if (!m::regionConnectionAdmitted(edge, movParams) ||
                edge.destination < 0 ||
                unsigned(edge.destination) >= c.native.regions.size())
              continue;
            const auto &nr = c.native.regions[unsigned(edge.destination)];
            const int rRisk = c.native.regionalDanger
                ? m::regionDanger(lead, nr, c.native.regionalRiskPowers)
                : 0;
            const unsigned dThreat = cellChebyshev(nr.position, threat->ai.position);
            if (rRisk < bestRisk || (rRisk == bestRisk && dThreat > bestThreatDist)) {
              if (auto candStand = findStandNear(geometry, lead, nr.position, dims, 3)) {
                const auto candMetrics = probeMetrics(*candStand, true, 150);
                if (candMetrics.reachable) {
                  bestRisk = rRisk;
                  bestThreatDist = dThreat;
                  retreatStand = *candStand;
                  retreatMetrics = candMetrics;
                }
              }
            }
          }
        }
        if (retreatStand && retreatMetrics.reachable) {
          const auto brainScore = cs::scoreNativeCampaignTask(
              c, profile.native, 12u, src.owner, src.members, *retreatStand,
              {retreatMetrics.travel, retreatMetrics.destDanger,
               retreatMetrics.startRisk, 0},
              effectiveRetreat, {threat->ai.slot});
          const float score = brainScore.value_or(0.85f);
          if ((!brainScore || *brainScore > -1.0f) &&
              canReplaceExistingTask(src, 12u, score, stationedPi.has_value(), false)) {
            const unsigned dur =
                campaignStrategicTaskDuration(12u, retreatMetrics.travel, ws.random);
            installOrder(src, 12u, threat->ai.slot, *retreatStand, dur, score);
            continue;
          }
        }
      }
    }
    if (src.wizardOnly)
      continue;

    // --- Kind 14: Guard Wizard when commander is threatened (radius scaled by WZD protectWizard) ---
    if (pProtect > 0 && wizCtrl) {
      const auto &wiz = c.world.creatures.at(wizCtrl->actor);
      if (living(wiz)) {
        std::optional<unsigned> attacker;
        unsigned bestDist = 5u + static_cast<unsigned>(std::clamp(pProtect / 30, 1, 7));
        for (const auto &other : c.world.creatures) {
          if (!living(other) || isAllied(c, int(src.owner), other.ai.owner))
            continue;
          const unsigned d = cellChebyshev(wiz.ai.position, other.ai.position);
          if (d < bestDist && other.ai.visible[src.owner]) {
            bestDist = d;
            attacker = other.ai.slot;
          }
        }
        if (attacker) {
          const auto metrics = probeMetrics(wiz.ai.position, false, 120);
          if (metrics.reachable) {
            const auto brainScore = cs::scoreNativeCampaignTask(
                c, profile.native, 14u, src.owner, src.members, wiz.ai.position,
                {metrics.nearestObsRadius, metrics.obsRadius, metrics.travel,
                 metrics.destDanger, metrics.startRisk, 0},
                pProtect, {*attacker});
            const float score = brainScore.value_or(0.80f);
            if ((!brainScore || *brainScore > -1.0f) &&
                canReplaceExistingTask(src, 14u, score, stationedPi.has_value(), false)) {
              const unsigned dur = campaignStrategicTaskDuration(14u, metrics.travel, ws.random);
              installOrder(src, 14u, *attacker, wiz.ai.position, dur, score);
              continue;
            }
          }
        }
      }
    }

    // Don't interrupt a squad currently actively engaged in melee for passive tasks.
    if (lead.ai.engaged || lead.ai.behavior == 3)
      continue;

    // Score-weighted selection across Kind 8 (Occupy PoP), Kind 9 (Collect Mana/Item/Food),
    // and Kind 11 (Scout) driven by real Brain.dat models (inferOwnerTask + ownerTaskValue)
    // and the wizard's .wzd personality weights (fallback threshold = -1.0f).
    struct StrategicChoice {
      unsigned kind = 0;
      unsigned targetIndex = 0;
      m::Cell dest{};
      int travel = 0;
      float score = -1.0f;
    };
    std::vector<StrategicChoice> choices;
    auto considerChoice = [&](unsigned kind, unsigned targetIdx, m::Cell dest,
                              int travel, float score) {
      if (score > -1.0f &&
          canReplaceExistingTask(src, kind, score, stationedPi.has_value(), false))
        choices.push_back(StrategicChoice{kind, targetIdx, dest, travel, score});
    };

    // --- Kind 8: Occupy unowned / contested / enemy Power Point ---
    if (pOccupy > 0 && !strat.powerPoints.empty()) {
      for (unsigned pi = 0; pi < strat.powerPoints.size(); ++pi) {
        if (stationedPi && pi != *stationedPi)
          continue; // Exact Chaos.exe 0x434500: stationed PoP holder only re-claims its own PoP.
        if (powerPointClaimed(src.owner, pi))
          continue;
        const auto &pt = strat.powerPoints[pi];
        const bool friendlyHeldByOther =
            powerPointHeldByOtherFriendly(src.owner, src.members, pt);
        bool enemyHeld = false;
        for (const auto &a : c.world.creatures) {
          if (!living(a) || isAllied(c, int(src.owner), a.ai.owner))
            continue;
          if (cellChebyshev(a.ai.position, pt) <= 1 &&
              std::abs(a.ai.position.z - pt.z) <= 1) {
            enemyHeld = true;
            break;
          }
        }
        if (friendlyHeldByOther && !enemyHeld)
          continue;
        const unsigned d = cellChebyshev(lead.ai.position, pt);
        if (d < 28u) {
          const auto metrics = probeMetrics(pt, src.wizardOnly, 250);
          if (!metrics.reachable)
            continue;
          const auto brainScore = cs::scoreNativeCampaignTask(
              c, profile.native, 8u, src.owner, src.members, pt,
              {metrics.nearestObsRadius, metrics.obsRadius, metrics.travel,
               metrics.destDanger, metrics.startRisk, 0},
              pOccupy);
          const float contestBonus = enemyHeld ? 1.15f : 1.0f;
          const float fallbackScore = std::clamp(
              ((float(pOccupy) * contestBonus) / (1.0f + 0.10f * float(d))) / 150.0f,
              0.01f, 0.99f);
          considerChoice(8u, pi, pt, metrics.travel, brainScore.value_or(fallbackScore));
        }
      }
    }

    // --- Kind 9: Collect active Map Item (Mana Shard / Ingredient / Talisman via collectMana,
    //             Food via collectFood) ---
    // Exact Chaos.exe offSpecialCells gate: a creature stationed on a PoP does not abandon it
    // for passive item collection or scouting.
    if (!stationedPi && (pCollect > 0 || pFood > 0) && !strat.items.empty()) {
      const bool injured = lead.ai.health * 5u < lead.ai.maximumHealth * 4u;
      for (unsigned ii = 0; ii < strat.items.size(); ++ii) {
        const auto &item = strat.items[ii];
        if (!item.active || itemClaimed(src.owner, ii))
          continue;
        const bool isFood = item.kind == cs::NativeMapItemKind::food;
        const int weight = isFood ? pFood : pCollect;
        if (weight <= 0)
          continue;
        if (isFood && lead.ai.health >= lead.ai.maximumHealth)
          continue; // Exact Chaos.exe 0x433b90: healthy units never seek food.
        const unsigned d = cellChebyshev(lead.ai.position, item.position);
        if (d < 24u) {
          const auto metrics = probeMetrics(item.position, !isFood, 250);
          if (!metrics.reachable)
            continue;
          // Exact Chaos.exe owner_campaign_candidates.cpp:74:
          // Kind 9 (dim=71) is trained on the owner's wizard collecting mana/artifacts;
          // Kind 13 (dim=73) is trained on injured creatures seeking food/heal effects.
          const std::vector<unsigned> itemScorerMembers =
              (!isFood && wizCtrl && living(c.world.creatures.at(wizCtrl->actor)))
                  ? std::vector<unsigned>{wizCtrl->actor}
                  : src.members;
          const auto brainScore = !isFood
              ? cs::scoreNativeCampaignTask(
                    c, profile.native, 9u, src.owner, itemScorerMembers,
                    item.position,
                    {metrics.travel, metrics.destDanger, metrics.startRisk, 0},
                    weight)
              : cs::scoreNativeCampaignTask(
                    c, profile.native, 13u, src.owner, src.members, item.position,
                    {int(lead.ai.health), int(lead.ai.maximumHealth),
                     metrics.travel, metrics.destDanger, metrics.startRisk, 0},
                    weight);
          const float needBoost = (isFood && injured) ? 1.35f : 1.0f;
          const float fallbackScore = std::clamp(
              ((float(weight) * needBoost) / (1.0f + 0.10f * float(d))) / 150.0f,
              0.01f, 0.99f);
          considerChoice(9u, ii, item.position, metrics.travel,
                         brainScore.value_or(fallbackScore));
        }
      }
    }

    // --- Kind 11: Scout unexplored regions when no enemies are sighted ---
    if (!stationedPi && pScout > 0 && !c.native.regions.empty()) {
      bool anyEnemyVisible = false;
      for (const auto &other : c.world.creatures) {
        if (living(other) && !isAllied(c, int(src.owner), other.ai.owner) &&
            other.ai.visible[src.owner]) {
          anyEnemyVisible = true;
          break;
        }
      }
      if (!anyEnemyVisible) {
        std::vector<unsigned> localRegions;
        for (unsigned ri = 0; ri < c.native.regions.size(); ++ri) {
          const unsigned d = cellChebyshev(lead.ai.position, c.native.regions[ri].position);
          if (d >= 3u && d <= 16u)
            localRegions.push_back(ri);
        }
        const unsigned rval = unsigned(m::nextRandom(ws.random));
        const unsigned regionIdx = !localRegions.empty()
                                       ? localRegions[rval % localRegions.size()]
                                       : (rval % unsigned(c.native.regions.size()));
        const m::Cell goal = c.native.regions[regionIdx].position;
        if (auto stand = findStandNear(geometry, lead, goal, dims, 4)) {
          const auto metrics = probeMetrics(*stand, false, 120);
          if (metrics.reachable) {
            const auto brainScore = cs::scoreNativeCampaignTask(
                c, profile.native, 11u, src.owner, src.members, *stand,
                {metrics.travel, metrics.destDanger, metrics.startRisk, 0}, pScout);
            const float fallbackScore =
                std::clamp((float(pScout) * 0.40f) / 150.0f, 0.01f, 0.99f);
            considerChoice(11u, regionIdx, *stand, metrics.travel,
                           brainScore.value_or(fallbackScore));
          }
        }
      }
    }

    // --- Kind 7: Cautious Attack (Chaos.exe 0x004330c0 / 0x00433cd0, CautiousAttack > 0) ---
    // Clusters visible enemies via exact 0x00413940 agglomerative clustering and scores
    // each target cluster with Brain.dat model 7 (67 prefix + 5 tail = 72 dims).
    if (!stationedPi && pCautious > 0) {
      std::vector<game::Pe32AiClusterUnit> visibleEnemyUnits;
      for (const auto &other : c.world.creatures) {
        if (!living(other) || isAllied(c, int(src.owner), other.ai.owner) ||
            !other.ai.visible[src.owner])
          continue;
        const bool flier = other.flag104 != 0u || other.ai.flying != 0u ||
                           (other.ai.type < profile.native.types.size() &&
                            profile.native.types[other.ai.type].canFly);
        visibleEnemyUnits.push_back({other.ai.slot, other.ai.position.x,
                                     other.ai.position.y, other.ai.position.z,
                                     flier, int(std::max(1u, other.ai.health))});
      }
      if (!visibleEnemyUnits.empty()) {
        const auto enemyClusters = game::pe32AiClusterOwnerUnits(visibleEnemyUnits);
        for (const auto &cl : enemyClusters) {
          const m::Cell clCenter{cl.centroid.x, cl.centroid.y, cl.centroid.z};
          const unsigned d = cellChebyshev(lead.ai.position, clCenter);
          if (d > 36u)
            continue;
          const auto metrics = probeMetrics(clCenter, false, 120);
          if (!metrics.reachable)
            continue;
          const int spreadSqrt = cl.spread > 0 ? int(std::sqrt(double(cl.spread))) : 0;
          const auto brainScore = cs::scoreNativeCampaignTask(
              c, profile.native, 7u, src.owner, src.members, clCenter,
              {spreadSqrt, metrics.travel, metrics.destDanger,
               metrics.startRisk, 0},
              pCautious, cl.members);
          const float fallbackScore = std::clamp(
              (float(pCautious) / (1.0f + 0.08f * float(d))) / 140.0f, 0.01f, 0.99f);
          considerChoice(7u, cl.members.front(), clCenter, metrics.travel,
                         brainScore.value_or(fallbackScore));
        }
      }
    }

    if (!choices.empty()) {
      std::stable_sort(choices.begin(), choices.end(),
                       [](const StrategicChoice &a, const StrategicChoice &b) {
                         return a.score > b.score;
                       });
      std::size_t picked = 0u;
      const std::uint32_t rollWord = deterministicAiRollSeed(c.seed, ws.tick, src.id);
      if (choices.size() > 1u &&
          game::pe32ShouldUseRandomAiDecision(
              rollWord, static_cast<std::uint32_t>(profile.difficulty),
              profile.pe32DifficultyTable)) {
        picked = 1u + (static_cast<std::size_t>(rollWord >> 8u) % (choices.size() - 1u));
      }
      const auto &choice = choices[picked];
      const unsigned dur =
          campaignStrategicTaskDuration(choice.kind, choice.travel, ws.random);
      installOrder(src, choice.kind, choice.targetIndex, choice.dest, dur,
                   choice.score);
    }
  }
}

std::optional<cs::NativeWizardPlan> selectFullWizardTacticalPlan(
    const cs::Continuation &c, const Profile &profile,
    const cs::NativeWizardController &v,
    const std::function<int(unsigned actor, unsigned spell, unsigned count)> &waitFn,
    const std::function<bool(unsigned source, unsigned target)> &clearShotFn) {
  const auto &s = *c.native.wizards;
  const auto &wizard = c.world.creatures.at(v.actor);
  if (!living(wizard))
    return std::nullopt;
  const int owner = wizard.ai.owner;

  const auto armySnap = buildAiArmySnapshot(c, owner, &v);
  std::vector<game::Pe32ManaInventorySlot> manaInv;
  manaInv.reserve(wizard.inventory.size());
  for (const auto &item : wizard.inventory) {
    manaInv.push_back({item.kind, item.magnitude * item.count,
                       item.available != 0 && item.count != 0});
  }
  const std::int32_t effectiveManaFp8 =
      game::pe32EffectiveManaWithSpritesFp8(s.admission.resource.at(v.actor), manaInv);
  const double currentManaWhole = double(effectiveManaFp8) / 256.0;

  std::optional<cs::NativeWizardPlan> best;
  std::optional<cs::NativeWizardPlan> runnerUp;
  auto consider = [&](unsigned spell, unsigned target, m::Cell aim, float score,
                      int summonWait = 0) {
    float adjusted = score;
    if (spell < s.admission.spells.size() && spell < s.spells.size()) {
      game::AiSpellCastCandidate cand;
      cand.spellId = spell;
      cand.spellCost = double(s.admission.spells[spell].cost);
      cand.manaRemainingAfterCast = currentManaWhole - cand.spellCost;
      cand.manaDelayTicks = double(std::max(0, summonWait));
      cand.rangeUsed = double(cellChebyshev(wizard.ai.position, aim));
      cand.expectedDeltaHealth = double(std::max(1, s.spells[spell].magnitude));
      cand.successChancePct = 100.0;
      if (spell < s.spellMeta.size() && target < c.world.creatures.size()) {
        const auto &meta = s.spellMeta[spell];
        if (meta.checkMR || meta.checkIT || meta.checkBR) {
          const auto &tCreature = c.world.creatures[target];
          const unsigned targetMr = tCreature.ai.type < profile.native.types.size()
                                        ? profile.native.types[tCreature.ai.type].magicResist
                                        : 0u;
          const unsigned str = unsigned(std::max(1, meta.strength > 0 ? meta.strength : 10));
          cand.successChancePct = double(game::pe32SpellResistChancePct(str, targetMr));
        }
      }
      cand.isDefensive = (spell == 41u || spell == 55u || spell == 69u ||
                          spell == 74u || spell == 85u);
      cand.isSummon = cs::isSummonSpell(spell) || spell == 52u || spell == 86u;
      if (cand.isSummon)
        cand.expectedDeltaHealth = 40.0;
      if (v.spellbook.enabled) {
        if (cand.isDefensive) {
          cand.personalityPreferencePct = std::max(0, v.spellbook.protectWizard);
        } else if (!cand.isSummon) {
          cand.personalityPreferencePct = std::max(0, v.spellbook.aggressiveAttack);
        }
      }
      const auto scEval =
          game::evaluateSpellCast(profile.aiDecisionProfile, cand, armySnap);
      if (scEval.admissible) {
        adjusted += std::clamp(float(scEval.totalScore) * 0.04f, -0.04f, 0.04f);
      }
    }
    cs::NativeWizardPlan p;
    p.spell = spell;
    p.target = target;
    p.stand = wizard.ai.position;
    p.aim = aim;
    p.score = adjusted;
    p.summonWait = summonWait;
    if (!best || adjusted > best->score) {
      if (best)
        runnerUp = best;
      best = p;
    } else if (!runnerUp || adjusted > runnerUp->score) {
      runnerUp = p;
    }
  };

  auto readyNow = [&](unsigned spell) -> bool {
    return spell < 104 && v.learned[spell] && waitFn(v.actor, spell, 1) == 0;
  };
  auto inRangeCell = [&](unsigned spell, m::Cell targetPos) -> bool {
    const unsigned rng = unsigned(std::max(1, s.spells.at(spell).range));
    return cellChebyshev(wizard.ai.position, targetPos) <= rng;
  };

  // Gather living allies & visible enemies.
  std::vector<unsigned> allies, enemies;
  unsigned ownedCombatCount = 0;
  for (const auto &a : c.world.creatures) {
    if (!living(a))
      continue;
    if (isAllied(c, owner, a.ai.owner)) {
      allies.push_back(a.ai.slot);
      if (a.ai.owner == owner && isCombatCreature(a.ai.type))
        ++ownedCombatCount;
    } else if (a.ai.visible[unsigned(owner)] && a.specialVision == 0) {
      enemies.push_back(a.ai.slot);
    }
  }

  // Exact PE32 0x0040F1B0 / 0x0044220F shared context for Summon (Kind 15),
  // Raise Dead (Kind 26), Subversion (Kind 27), and Illusion (Kind 57).
  const std::uint32_t undeadMask = buildUndeadSpeciesMask(profile);
  const auto strengthMods = buildStrengthModifiers(s, profile);
  const auto &aiSlots = profile.aiDecisionProfile.pe32Slots;
  const auto hostileEnemySpells = buildHostileEnemySpells(c, s, owner);

  std::vector<game::Pe32AiCreatureMetrics> friendlyMetrics;
  friendlyMetrics.reserve(allies.size());
  for (unsigned aid : allies) {
    if (c.world.creatures[aid].ai.owner == owner)
      friendlyMetrics.push_back(buildLiveCreatureMetrics(c, profile, aid));
  }
  std::vector<game::Pe32AiCreatureMetrics> enemyMetrics;
  std::vector<game::Pe32AiCreatureMetrics> threatMetrics;
  enemyMetrics.reserve(enemies.size());
  for (unsigned eid : enemies) {
    const auto &e = c.world.creatures[eid];
    const auto em = buildLiveCreatureMetrics(c, profile, eid);
    enemyMetrics.push_back(em);
    // Exact 0x0040FC40 threatGroup: visible hostile actively attacking/targeting
    // any creature in friendlyGroup (owned by caster's owner).
    const bool targetingFriendly =
        e.ai.target >= 0 && std::size_t(e.ai.target) < c.world.creatures.size() &&
        living(c.world.creatures[std::size_t(e.ai.target)]) &&
        c.world.creatures[std::size_t(e.ai.target)].ai.owner == owner;
    if (targetingFriendly ||
        ((e.ai.behavior == 3u || e.ai.engaged != 0u) &&
         std::any_of(allies.begin(), allies.end(), [&](unsigned aid) {
           return c.world.creatures[aid].ai.owner == owner &&
                  withinRadius(e.ai.position, c.world.creatures[aid].ai.position, 4u);
         }))) {
      threatMetrics.push_back(em);
    }
  }
  std::int32_t casterDanger = 0;
  if (c.native.regionalDanger && wizard.region >= 0 &&
      unsigned(wizard.region) < c.native.regions.size()) {
    casterDanger = m::regionDanger(wizard, c.native.regions[unsigned(wizard.region)],
                                   c.native.regionalRiskPowers);
  }
  auto scoreCreatureProfile = [&](const game::Pe32AiCreatureMetrics &cand,
                                  double baseScore,
                                  const std::vector<game::Pe32AiCreatureMetrics> &threats)
      -> game::Pe32AiCreatureProfileBreakdown {
    game::Pe32AiCreatureProfileInput pin;
    pin.candidate = cand;
    pin.friendlyGroup = friendlyMetrics;
    pin.enemyGroup = enemyMetrics;
    pin.threatGroup = threats;
    pin.casterDanger = casterDanger;
    pin.baseScore = baseScore;
    pin.undeadSpeciesMask = undeadMask;
    pin.hostileEnemySpells = hostileEnemySpells;
    pin.mods = strengthMods;
    return game::pe32AiScoreCreatureProfile(pin, aiSlots);
  };
  auto applySpellCastCostAndPrior = [&](double initialScore, double initialWeight,
                                        unsigned spellId, unsigned castRange) -> double {
    game::Pe32AiSpellCastInput cin;
    cin.initialScore = initialScore;
    cin.initialTotalWeight = initialWeight;
    cin.manaFp8 = effectiveManaFp8;
    cin.castRange = std::int32_t(castRange);
    cin.spellManaCost = spellId < s.admission.spells.size()
                            ? std::int32_t(s.admission.spells[spellId].cost)
                            : 0;
    cin.castCount = 1;
    cin.spellPriorP = spellAiAdjustment(profile, spellId);
    cin.applyJitter = false;
    return game::pe32AiScoreSpellCast(cin, aiSlots);
  };

  // Derive bounded personality multipliers from WZD AI weights + CampaignDifficulty aggression offset.
  const bool enemyAi = !isAllied(c, 0, owner);
  const int aggOffset =
      enemyAi ? profile.aiDecisionProfile.difficulty.aiAggressionOffset : 0;
  const int wAgg = std::max(
      0, (v.spellbook.enabled ? std::max(0, v.spellbook.aggressiveAttack) : 100) +
             aggOffset);
  const int wCaut = v.spellbook.enabled ? std::max(0, v.spellbook.cautiousAttack) : 0;
  const int wEvade = v.spellbook.enabled ? std::max(0, v.spellbook.evadeDetection) : 0;
  const int wRetreat = v.spellbook.enabled ? std::max(0, v.spellbook.retreat) : 100;
  const int wProtect = v.spellbook.enabled ? std::max(0, v.spellbook.protectWizard) : 90;
  const float offenseBias =
      std::clamp(0.60f + 0.004f * float(wAgg) - 0.002f * float(wCaut), 0.25f, 1.45f);
  const float defenseBias =
      std::clamp(0.73f + 0.003f * float(std::max(wProtect, wCaut)), 0.35f, 1.45f);
  const float evadeBias =
      std::clamp(0.60f + 0.004f * float(std::max(wEvade, wRetreat)), 0.25f, 1.50f);

  // 1. Emergency Wizard Survival: Self-Cure (41), Teleport (55), Invisibility (85)
  unsigned closestEnemyDist = UINT32_MAX;
  m::Cell closestEnemyPos = wizard.ai.position;
  for (unsigned eid : enemies) {
    const unsigned d = cellChebyshev(wizard.ai.position, c.world.creatures[eid].ai.position);
    if (d < closestEnemyDist) {
      closestEnemyDist = d;
      closestEnemyPos = c.world.creatures[eid].ai.position;
    }
  }
  const unsigned cureMag =
      41u < s.spells.size() ? unsigned(std::max(1, s.spells[41].magnitude)) : 100u;
  if (readyNow(41) && !hasPendingTargetedSpell(s, 41, v.actor)) {
    if (wizard.ai.health * 2u < wizard.ai.maximumHealth) {
      consider(41, v.actor, wizard.ai.position, 0.99f * defenseBias);
    } else if (closestEnemyDist <= 6u &&
               wizard.ai.health * 4u < wizard.ai.maximumHealth * 3u &&
               wizard.ai.maximumHealth - wizard.ai.health >= cureMag) {
      consider(41, v.actor, wizard.ai.position, 0.89f * defenseBias);
    }
  }
  // Exact PE32 Teleport gate (owner_campaign_teleport.cpp:36):
  // Teleport (55) accelerates an active move/retreat order (behavior == 2) with
  // travel distance > 4; when stationary without a move order, only emergency-teleport
  // if critically wounded (< 25% HP) with no Cure ready and an adjacent attacker.
  if (readyNow(55)) {
    if (wizard.ai.behavior == 2 && !(wizard.destination == wizard.ai.position) &&
        cellChebyshev(wizard.ai.position, wizard.destination) > 4u) {
      m::Cell dest = wizard.destination;
      if (adjustTeleportDestination(c, profile, v.actor, dest) &&
          inRangeCell(55, dest)) {
        const float urgency =
            (wizard.ai.health * 2u < wizard.ai.maximumHealth || closestEnemyDist <= 6u)
                ? 0.95f
                : 0.88f;
        consider(55, v.actor, dest, urgency * evadeBias);
      }
    } else if (!enemies.empty() && !readyNow(41) &&
               wizard.ai.health * 4u < wizard.ai.maximumHealth &&
               closestEnemyDist <= 3u) {
      const auto dims = c.world.dimensions;
      m::Cell escape{
          std::clamp(wizard.ai.position.x +
                         (wizard.ai.position.x >= closestEnemyPos.x ? 8 : -8),
                     1, std::max(1, dims.x - 2)),
          std::clamp(wizard.ai.position.y +
                         (wizard.ai.position.y >= closestEnemyPos.y ? 8 : -8),
                     1, std::max(1, dims.y - 2)),
          wizard.ai.position.z};
      if (adjustTeleportDestination(c, profile, v.actor, escape) &&
          inRangeCell(55, escape)) {
        consider(55, v.actor, escape, 0.94f * evadeBias);
      }
    }
  }
  if (!enemies.empty()) {
    const bool wantsInvis =
        (wEvade >= 60 && closestEnemyDist <= 8u) ||
        (wizard.ai.health * 3u < wizard.ai.maximumHealth * 2u && closestEnemyDist <= 6u);
    if (readyNow(85) && wantsInvis && wizard.specialVision == 0 &&
        !hasPendingTargetedSpell(s, 85, v.actor)) {
      consider(85, v.actor, wizard.ai.position, 0.91f * evadeBias);
    }
  }

  // 2. Ally Healing & Disenchant (41 Cure, 69 Totem of Life, 43 Disenchant)
  unsigned hurtAllies = 0;
  for (unsigned aid : allies) {
    const auto &a = c.world.creatures[aid];
    const auto &maint = c.maintenance.at(aid);
    if (a.ai.health < a.ai.maximumHealth || maint.status8d5 > 0 || maint.status114 > 0)
      ++hurtAllies;
    if (readyNow(41) && inRangeCell(41, a.ai.position) && !a.block7c &&
        !hasPendingTargetedSpell(s, 41, aid) &&
        (a.ai.health * 2 < a.ai.maximumHealth || maint.status8d5 > 0 ||
         maint.status114 > 0 ||
         a.ai.maximumHealth - a.ai.health >= unsigned(std::max(1, s.spells[41].magnitude)))) {
      const float urgency =
          (maint.status114 > 0 || maint.status8d5 > 0)
              ? 0.92f
              : std::min(0.95f, float(a.ai.maximumHealth - a.ai.health) /
                                    float(std::max(1u, a.ai.maximumHealth)));
      consider(41, aid, a.ai.position, urgency);
    }
  }
  // Exact PE32 0x00413940 hierarchical ally clustering for Totem of Life (69, 0x0045F1C2):
  // place at the centroid of the highest-healing-demand ally cluster in range (respecting
  // existing allied Totem exclusion radius), falling back to wizard position.
  if (readyNow(69) && hurtAllies >= 2) {
    std::vector<game::Pe32AiClusterUnit> allyUnits;
    allyUnits.reserve(allies.size());
    for (unsigned aid : allies) {
      const auto &a = c.world.creatures[aid];
      const auto &maint = c.maintenance.at(aid);
      const int missingHp = int(a.ai.maximumHealth > a.ai.health
                                    ? (a.ai.maximumHealth - a.ai.health)
                                    : 0u) +
                            ((maint.status8d5 > 0u || maint.status114 > 0u) ? 40 : 0);
      if (missingHp <= 0)
        continue;
      const bool flier = a.flag104 != 0u || a.ai.flying != 0u ||
                         (a.ai.type < profile.native.types.size() &&
                          profile.native.types[a.ai.type].canFly);
      allyUnits.push_back({aid, a.ai.position.x, a.ai.position.y, a.ai.position.z,
                           flier, missingHp});
    }
    const auto allyClusters = game::pe32AiClusterOwnerUnits(allyUnits);
    m::Cell bestTotemAim = wizard.ai.position;
    int bestDemand = -1;
    for (const auto &cl : allyClusters) {
      const m::Cell pos{cl.centroid.x, cl.centroid.y, cl.centroid.z};
      if (!inRangeCell(69, pos))
        continue;
      if (hasActiveEffectForSpell(s, 69, unsigned(owner), pos, 8u))
        continue;
      if (cl.totalWeight > bestDemand) {
        bestDemand = cl.totalWeight;
        bestTotemAim = pos;
      }
    }
    if (bestDemand > 0) {
      consider(69, v.actor, bestTotemAim, 0.88f);
    } else if (!hasActiveEffectForSpell(s, 69, unsigned(owner), wizard.ai.position, 8u)) {
      consider(69, v.actor, wizard.ai.position, 0.88f);
    }
  }
  if (readyNow(43)) {
    // Disenchant active hostile persistent effects or buffed enemies.
    for (const auto &e : s.effects) {
      if (!e.active || !e.extended || isAllied(c, owner, int(e.extended->owner)))
        continue;
      if ((e.extended->kind == cs::NativeExtendedEffectKind::totem ||
           e.extended->kind == cs::NativeExtendedEffectKind::persistentZone ||
           e.extended->kind == cs::NativeExtendedEffectKind::bombardment) &&
          inRangeCell(43, e.extended->aim)) {
        consider(43, v.actor, e.extended->aim, 0.87f);
      }
    }
    for (unsigned eid : enemies) {
      const auto &e = c.world.creatures[eid];
      const auto &em = c.maintenance.at(eid);
      const auto &ee = c.execution.at(eid);
      if (inRangeCell(43, e.ai.position) &&
          (ee.mitigation90 > 0 || em.timer94 > 0 || em.status77c > 0 ||
           em.lifespan > 0)) {
        consider(43, eid, e.ai.position, 0.84f);
      }
    }
  }

  // 3. Ally Buffs (74 Iron Skin, 42 Blood Lust, 82 Haste, 83 Excalibur, 78 Scythian Bow, 84 Ornithopter)
  if (!enemies.empty()) {
    for (unsigned aid : allies) {
      const auto &a = c.world.creatures[aid];
      if (a.block7c)
        continue;
      const auto &am = c.maintenance.at(aid);
      const auto &ae = c.execution.at(aid);
      const bool combatAlly = isCombatCreature(a.ai.type);
      if (readyNow(74) && ae.mitigation90 == 0 && inRangeCell(74, a.ai.position) &&
          !hasPendingTargetedSpell(s, 74, aid)) {
        const float base =
            (m::isWizardKind(a.ai.kind) && aid == v.actor && closestEnemyDist <= 6u)
                ? 0.92f
                : (m::isWizardKind(a.ai.kind) ? 0.78f : 0.74f);
        consider(74, aid, a.ai.position, base * defenseBias);
      }
      if (combatAlly && readyNow(42) && am.timer94 == 0 &&
          inRangeCell(42, a.ai.position) && !hasPendingTargetedSpell(s, 42, aid)) {
        consider(42, aid, a.ai.position, 0.73f * offenseBias);
      }
      if (combatAlly && readyNow(82) && am.status77c == 0 &&
          inRangeCell(82, a.ai.position) && !hasPendingTargetedSpell(s, 82, aid)) {
        consider(82, aid, a.ai.position, 0.71f * defenseBias);
      }
      if (combatAlly && readyNow(83) && am.status821 == 0 &&
          inRangeCell(83, a.ai.position) && !hasPendingTargetedSpell(s, 83, aid)) {
        consider(83, aid, a.ai.position, 0.70f * offenseBias);
      }
      if (readyNow(78) && am.status8c5 == 0 && inRangeCell(78, a.ai.position) &&
          !hasPendingTargetedSpell(s, 78, aid)) {
        consider(78, aid, a.ai.position, 0.66f * defenseBias);
      }
      if (readyNow(84) && am.flight809 == 0 && inRangeCell(84, a.ai.position) &&
          !hasPendingTargetedSpell(s, 84, aid)) {
        consider(84, aid, a.ai.position, 0.64f * defenseBias);
      }
    }
  }

  // 4. Offensive Spells, Crowd Control, Lightning, AoE, Hazards, Totems, Terrain
  for (unsigned eid : enemies) {
    const auto &e = c.world.creatures[eid];
    const auto &em = c.maintenance.at(eid);
    const unsigned dist = cellChebyshev(wizard.ai.position, e.ai.position);
    const bool enemyWizard = m::isWizardKind(e.ai.kind);

    // Count nearby enemies & allies around e.ai.position for AoE/cluster scoring.
    unsigned clusterEnemies = 0, clusterAllies = 0;
    for (unsigned other : enemies)
      if (withinRadius(c.world.creatures[other].ai.position, e.ai.position, 4u))
        ++clusterEnemies;
    for (unsigned ally : allies)
      if (withinRadius(c.world.creatures[ally].ai.position, e.ai.position, 3u))
        ++clusterAllies;

    // Control / Debuffs
    // Exact PE32 Kind-27 Subversion (0x0044B5E6 -> 0x0040F1B0): score candidate
    // enemy creature by its creature profile value, cast cost/prior, and MR resist
    // chance so the AI subverts stronger creatures over weak ones.
    if (!enemyWizard && readyNow(54) && inRangeCell(54, e.ai.position) &&
        !hasPendingTargetedSpell(s, 54, eid) &&
        ownedCombatCount < v.spellbook.controlLimit) {
      const auto candMetrics = buildLiveCreatureMetrics(c, profile, eid);
      const auto &subvThreats = threatMetrics.empty() ? enemyMetrics : threatMetrics;
      const auto prof = scoreCreatureProfile(candMetrics, 0.0, subvThreats);
      const double castVal = applySpellCastCostAndPrior(prof.finalScore, 50.0, 54u, dist);
      // Factor MR success chance softly into target preference while keeping strong
      // subvertible enemies ahead of weak ones.
      double resistFactor = 1.0;
      if (54u < s.spellMeta.size()) {
        const auto &meta = s.spellMeta[54u];
        if (meta.checkMR || meta.checkIT || meta.checkBR) {
          const unsigned str = unsigned(std::max(1, meta.strength > 0 ? meta.strength : 10));
          const unsigned pct = game::pe32SpellResistChancePct(
              str, unsigned(std::max(0, candMetrics.magicResist)));
          resistFactor = 0.50 + 0.50 * (double(pct) / 100.0);
        }
      }
      const float subvScore = std::clamp(
          0.74f + 0.18f * float(castVal * resistFactor), 0.60f, 0.93f);
      consider(54, eid, e.ai.position, subvScore);
    }
    if (!enemyWizard && readyNow(46) && em.status114 == 0 &&
        inRangeCell(46, e.ai.position) && !hasPendingTargetedSpell(s, 46, eid)) {
      consider(46, eid, e.ai.position, 0.81f);
    }
    if (readyNow(44) && (e.flag104 || e.ai.flying || em.status819 > 0) &&
        inRangeCell(44, e.ai.position) && !hasPendingTargetedSpell(s, 44, eid)) {
      consider(44, eid, e.ai.position, 0.83f);
    }
    if (!enemyWizard && readyNow(80) && em.status819 == 0 && !e.block723 &&
        inRangeCell(80, e.ai.position) && !hasPendingTargetedSpell(s, 80, eid)) {
      consider(80, eid, e.ai.position, 0.72f);
    }
    if (!enemyWizard && readyNow(50) && em.status780 == 0 &&
        inRangeCell(50, e.ai.position) && !hasPendingTargetedSpell(s, 50, eid)) {
      consider(50, eid, e.ai.position, 0.62f);
    }

    // Lightning & Chain Lightning
    if (readyNow(87) && inRangeCell(87, e.ai.position)) {
      const float chainScore = 0.76f + 0.06f * float(std::min(clusterEnemies, 3u)) -
                               0.08f * float(clusterAllies);
      consider(87, eid, e.ai.position, std::clamp(chainScore, 0.3f, 0.94f) * offenseBias);
    }
    if (readyNow(72) && inRangeCell(72, e.ai.position)) {
      consider(72, eid, e.ai.position, (enemyWizard ? 0.89f : 0.79f) * offenseBias);
    }

    // Direct Projectiles (Super Fireball 89/62, Fireball 71, Magic Sphere 73)
    std::optional<bool> clearShotCached;
    for (unsigned projSpell : {89u, 62u, 71u, 73u}) {
      if (!readyNow(projSpell) || !inRangeCell(projSpell, e.ai.position))
        continue;
      if (projSpell == 73 || projSpell == 71 || projSpell == 89) {
        if (!clearShotCached)
          clearShotCached = clearShotFn(v.actor, eid);
        if (!*clearShotCached)
          continue;
      }
      const float base = (projSpell == 89 || projSpell == 62) ? 0.77f
                         : projSpell == 71                    ? 0.68f
                                                              : 0.52f;
      const float sc = base + (enemyWizard ? 0.10f : 0.0f) +
                       0.18f / (1.0f + float(dist));
      consider(projSpell, eid, e.ai.position, std::min(0.92f, sc) * offenseBias);
    }

    // Bombardment, Persistent AoE, Hazards, & Terrain-Modifying Spells
    // (33 Gooey Blob, 35 Tangle Vine, 68 Sloth are handled by dedicated PE32 brain1
    // spatial aimers 0x00414180 / 0x00412630 right below.)
    if (clusterAllies == 0) {
      for (unsigned aoeSpell : {34u, 88u, 58u, 65u, 75u, 76u, 77u, 81u, 38u}) {
        if (!readyNow(aoeSpell) || !inRangeCell(aoeSpell, e.ai.position))
          continue;
        if (hasActiveEffectForSpell(s, aoeSpell, unsigned(owner), e.ai.position, 4u))
          continue;
        if (aoeSpell == 81 && enemyWizard)
          continue;
        const float base = (aoeSpell == 34 || aoeSpell == 88 || aoeSpell == 81) ? 0.78f
                           : (aoeSpell == 58 || aoeSpell == 65 || aoeSpell == 38) ? 0.74f
                                                                                  : 0.67f;
        const float bonus = 0.05f * float(std::min(clusterEnemies, 3u));
        consider(aoeSpell, eid, e.ai.position, std::min(0.90f, base + bonus) * offenseBias);
      }
    }
  }

  // 4b. PE32 Brain1 Tactical Spell-Aiming Helpers (0x00414180, 0x00413940, 0x00412630)
  if (!enemies.empty()) {
    // 0x00413940: Hierarchical enemy clustering for Gooey Blob/Tangle Vine approaches
    // and Guardian(70) / Totem of Fear(91) / Lorelei(92) cluster placement.
    std::vector<game::Pe32AiClusterUnit> enemyClusterUnits;
    enemyClusterUnits.reserve(enemies.size());
    for (unsigned eid : enemies) {
      const auto &e = c.world.creatures[eid];
      const bool flier = e.flag104 != 0u || e.ai.flying != 0u ||
                         (e.ai.type < profile.native.types.size() &&
                          profile.native.types[e.ai.type].canFly);
      enemyClusterUnits.push_back({eid, e.ai.position.x, e.ai.position.y,
                                   e.ai.position.z, flier,
                                   int(std::max(1u, e.ai.health))});
    }
    const auto enemyClusters = game::pe32AiClusterOwnerUnits(enemyClusterUnits);

    auto alliesNearCell = [&](m::Cell cell, unsigned radius) -> unsigned {
      unsigned count = 0u;
      for (unsigned aid : allies)
        if (withinRadius(c.world.creatures[aid].ai.position, cell, radius))
          ++count;
      return count;
    };

    // 0x00414180: Gooey Blob (33) & Tangle Vine (35) chokepoint corridor scanner.
    if (readyNow(33) || readyNow(35)) {
      auto &mutableC = const_cast<cs::Continuation &>(c);
      cs::NativeCreatureGeometry geom(mutableC, profile.native);
      m::AutonomousCreature probe = wizard;
      probe.width = 1u;
      probe.height = 1u;
      probe.movementKind = 0u;
      const auto dims = c.world.dimensions;
      auto stepPassable = [&](std::int32_t, std::int32_t, std::int32_t,
                              std::int32_t tx, std::int32_t ty, std::int32_t tz) -> bool {
        if (tx < 1 || tx >= dims.x - 1 || ty < 1 || ty >= dims.y - 1 ||
            tz < 1 || tz >= dims.z - 1)
          return false;
        const m::Cell q{tx, ty, tz};
        return geom.legal(probe, q) && geom.ground(probe, q);
      };

      for (const auto &cl : enemyClusters) {
        if (cl.canFly)
          continue; // Gooey Blob / Tangle Vine restrict ground units.
        const m::Cell clCell{cl.centroid.x, cl.centroid.y, cl.centroid.z};
        const auto approachPath = traceLineCells(clCell, wizard.ai.position, 16u);
        const auto choke = game::pe32AiFindChokepointAlongPath(
            approachPath, {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z},
            2, 8, stepPassable);
        const bool useChoke = choke.found && choke.corridorWidth <= 4;
        const m::Cell targetAim =
            useChoke ? m::Cell{choke.cell.x, choke.cell.y, choke.cell.z} : clCell;
        const float chokeBonus =
            useChoke ? (choke.corridorWidth <= 2 ? 0.08f : 0.04f) : 0.0f;
        const unsigned enemyCount = unsigned(cl.members.size());

        for (unsigned entSpell : {33u, 35u}) {
          if (!readyNow(entSpell) || !inRangeCell(entSpell, targetAim))
            continue;
          if (alliesNearCell(targetAim, 3u) > 0u)
            continue;
          if (hasActiveEffectForSpell(s, entSpell, unsigned(owner), targetAim, 4u))
            continue;
          const float sc =
              0.67f + 0.05f * float(std::min(enemyCount, 3u)) + chokeBonus;
          consider(entSpell, cl.members.front(), targetAim,
                   std::min(0.91f, sc) * offenseBias);
        }
      }
    }

    // 0x00412630: Sloth (68) exact +-60 deg 3D forward-cone AoE target collector.
    if (readyNow(68)) {
      const int slothRadius =
          int(68u < s.spellMeta.size() && s.spellMeta[68u].radius > 0u
                  ? s.spellMeta[68u].radius
                  : 5u);
      std::vector<game::Pe32AiSlothCandidate> enemySlothCands;
      enemySlothCands.reserve(enemies.size());
      for (unsigned eid : enemies) {
        const auto &e = c.world.creatures[eid];
        const bool alreadySlowed =
            eid < c.maintenance.size() && c.maintenance[eid].status778 > 0u;
        enemySlothCands.push_back(
            {eid, e.ai.position.x, e.ai.position.y, e.ai.position.z, alreadySlowed});
      }
      std::vector<game::Pe32AiSlothCandidate> allySlothCands;
      allySlothCands.reserve(allies.size());
      for (unsigned aid : allies) {
        if (aid == v.actor)
          continue;
        const auto &a = c.world.creatures[aid];
        const bool alreadySlowed =
            aid < c.maintenance.size() && c.maintenance[aid].status778 > 0u;
        allySlothCands.push_back(
            {aid, a.ai.position.x, a.ai.position.y, a.ai.position.z, alreadySlowed});
      }
      const game::Pe32AiGridCell casterCell{
          wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z};
      for (unsigned eid : enemies) {
        const auto &e = c.world.creatures[eid];
        if (!inRangeCell(68, e.ai.position))
          continue;
        if (hasActiveEffectForSpell(s, 68, unsigned(owner), e.ai.position, 4u))
          continue;
        const game::Pe32AiGridCell aimCell{
            e.ai.position.x, e.ai.position.y, e.ai.position.z};
        const auto hitEnemies = game::pe32AiCollectSlothConeTargets(
            casterCell, aimCell, slothRadius, enemySlothCands);
        if (hitEnemies.empty())
          continue;
        const auto hitAllies = game::pe32AiCollectSlothConeTargets(
            casterCell, aimCell, slothRadius, allySlothCands);
        if (!hitAllies.empty())
          continue;
        const float sc =
            0.67f + 0.06f * float(std::min<std::size_t>(hitEnemies.size(), 4u));
        consider(68, eid, e.ai.position, std::min(0.91f, sc) * offenseBias);
      }
    }

    // 0x00413940: Guardian (70), Totem of Fear (91), Lorelei (92) cluster centroid placement.
    for (unsigned totemSpell : {70u, 91u, 92u}) {
      if (!readyNow(totemSpell))
        continue;
      for (const auto &cl : enemyClusters) {
        const m::Cell clCell{cl.centroid.x, cl.centroid.y, cl.centroid.z};
        m::Cell placeCell = clCell;
        if (!inRangeCell(totemSpell, placeCell)) {
          placeCell = m::Cell{(wizard.ai.position.x + clCell.x) / 2,
                              (wizard.ai.position.y + clCell.y) / 2,
                              wizard.ai.position.z};
          if (!inRangeCell(totemSpell, placeCell))
            continue;
        }
        if (hasActiveEffectForSpell(s, totemSpell, unsigned(owner), placeCell, 6u))
          continue;
        const float clusterBoost =
            0.04f * float(std::min<std::size_t>(cl.members.size(), 4u));
        consider(totemSpell, v.actor, placeCell,
                 std::min(0.86f, 0.67f + clusterBoost) * defenseBias);
      }
    }
  }

  // 5. Sacrifice Spells (79 Lucifer's Farewell, 60 Unsummon)
  if (readyNow(79) && !enemies.empty()) {
    for (unsigned aid : allies) {
      const auto &a = c.world.creatures[aid];
      if (m::isWizardKind(a.ai.kind) || a.ai.owner != owner ||
          a.ai.health * 3 >= a.ai.maximumHealth || !inRangeCell(79, a.ai.position))
        continue;
      unsigned adjEnemies = 0;
      for (unsigned eid : enemies)
        if (withinRadius(c.world.creatures[eid].ai.position, a.ai.position, 3u))
          ++adjEnemies;
      if (adjEnemies >= 1)
        consider(79, aid, a.ai.position, 0.85f);
    }
  }
  if (readyNow(60) && ownedCombatCount >= 2 &&
      s.admission.resource.at(v.actor) * 4 < v.maximumMana * 256u) {
    for (unsigned aid : allies) {
      const auto &a = c.world.creatures[aid];
      if (!m::isWizardKind(a.ai.kind) && a.ai.owner == owner &&
          a.ai.health * 4 < a.ai.maximumHealth) {
        consider(60, aid, a.ai.position, 0.65f);
        break;
      }
    }
  }

  // 6. Summoning (all 23 dynamic species, 52 Raise Dead, 86 Illusion)
  // Exact Chaos.exe brain1 Kind-15 (0x4420d0 / 0x4422a0 / 0x4426d0):
  //  - Does NOT require visible enemies; proactively builds army up to capacity - 2
  //    when unthreatened, unlocking the remaining 2 slots under danger (ratio >= 0.2
  //    or nearby enemy within 10 tiles).
  //  - Scores all ready learned species with PE32 capacityWeight (0.2), groupScore
  //    species diversity, and -0.25 visible same-species hostile penalty.
  const unsigned summonCap =
      v.spellbook.enabled ? v.spellbook.controlLimit : 4u;
  double dangerRatio = 0.0;
  if (c.native.regionalDanger && owner >= 0 && owner < 8) {
    const auto &st = c.native.regionalDanger->state;
    dangerRatio = double(st.dangerTotals.at(unsigned(owner))) /
                  double(st.deductionTotals.at(unsigned(owner)) + 1);
  }
  bool nearbyEnemyThreat = false;
  for (unsigned eid : enemies) {
    if (cellChebyshev(wizard.ai.position, c.world.creatures[eid].ai.position) <= 10u) {
      nearbyEnemyThreat = true;
      break;
    }
  }
  const bool capacityAdmitted =
      ownedCombatCount < summonCap &&
      (ownedCombatCount + 2u < summonCap || dangerRatio >= 0.2 || nearbyEnemyThreat ||
       (summonCap <= 2u && !enemies.empty()));
  if (capacityAdmitted && !profile.dynamicSpecies.empty()) {
    unsigned freeSlots = 0;
    for (const auto &member : c.world.creatures)
      if (cs::nativeWorldSummonAvailable(c, member.ai.slot))
        ++freeSlots;
    if (freeSlots > 0) {
      std::vector<unsigned> learnedSpecies;
      for (unsigned sp : allCreatureSpecies())
        if (v.learned[sp] && profile.dynamicSpecies.count(sp) != 0)
          learnedSpecies.push_back(sp);
      if (!learnedSpecies.empty()) {
        std::vector<unsigned> friendlySpecies;
        for (unsigned aid : allies) {
          const auto &a = c.world.creatures[aid];
          if (a.ai.owner == owner && isCombatCreature(a.ai.type))
            friendlySpecies.push_back(a.ai.type);
        }
        constexpr double capacityWeight = 0x1.999999999999ap-3; // 0.2 (0x5c5b90)
        const double capBonus =
            capacityWeight -
            m::campaign_summon::scoreProduct(double(ownedCombatCount), capacityWeight) /
                double(std::max(1u, summonCap));
        // Exact PE32 Kind-15 PrepareSummon (0x0044220F) + AiScoreCreatureProfile (0x0040F1B0)
        // + Kind-15 capacity/diversity/hostile-mirror + AiScoreSpellCast (0x0040EC70, w=55).
        const double summonBaseScore = game::pe32AiComputeSummonBaseScore(
            friendlyMetrics, enemyMetrics, undeadMask, aiSlots, strengthMods);
        const unsigned start = (s.summons + v.actor) % unsigned(learnedSpecies.size());
        unsigned bestSp = 0u;
        float bestSpScore = -2.0f;
        for (unsigned k = 0; k < learnedSpecies.size(); ++k) {
          const unsigned cand = learnedSpecies[(start + k) % learnedSpecies.size()];
          const int w = waitFn(v.actor, cand, 1);
          if (w != 0)
            continue;
          const auto &candSpecies = profile.dynamicSpecies.at(cand);
          const auto prof = scoreCreatureProfile(
              buildSpeciesCandidateMetrics(candSpecies), summonBaseScore, threatMetrics);
          const std::size_t matching = std::size_t(
              std::count(friendlySpecies.begin(), friendlySpecies.end(), cand));
          float spScore = m::campaign_summon::clampScore(prof.finalScore + capBonus);
          spScore = m::campaign_summon::groupScore(
              spScore, friendlySpecies.size(), matching, learnedSpecies.size());
          const bool seenHostileSame = std::any_of(
              enemies.begin(), enemies.end(), [&](unsigned eid) {
                return c.world.creatures[eid].ai.type == cand;
              });
          if (seenHostileSame)
            spScore = m::campaign_summon::enemyPenalty(spScore);
          const float finalCandScore = float(
              applySpellCastCostAndPrior(double(spScore), 55.0, cand, 0u));
          if (finalCandScore > bestSpScore) {
            bestSpScore = finalCandScore;
            bestSp = cand;
          }
        }
        if (bestSp != 0u) {
          // Preserve strict monotonic ordering of the winning 0x0040F1B0+0x0040EC70
          // score while keeping tactical offensive/defensive casts ahead of summoning
          // when enemies are actually in range, matching live Chaos.exe priorities.
          const float mappedSummonScore =
              std::clamp(0.62f + 0.20f * bestSpScore, 0.45f, 0.82f);
          consider(bestSp, v.actor, wizard.ai.position, mappedSummonScore, 0);
        }
      }
      // Exact PE32 Kind-26 Raise Dead (0x004496E4 / 0x00449B9F -> 0x0040F1B0)
      if (!enemies.empty() && readyNow(52)) {
        const unsigned rdRange = unsigned(std::max(1, s.spells.at(52).range));
        const auto corpseCell =
            findNearestRegisteredCorpse(c, wizard.ai.position, rdRange);
        const m::Cell rdAim = corpseCell.value_or(wizard.ai.position);
        const unsigned rdDist = cellChebyshev(wizard.ai.position, rdAim);
        const LoadedSpecies *rdSp = nullptr;
        for (unsigned undeadId : {11u, 14u, 13u}) { // Skeleton, Zombie, Wraith
          if (const auto it = profile.dynamicSpecies.find(undeadId);
              it != profile.dynamicSpecies.end()) {
            rdSp = &it->second;
            break;
          }
        }
        if (!rdSp && !profile.dynamicSpecies.empty())
          rdSp = &profile.dynamicSpecies.begin()->second;
        float rdScore = 0.76f;
        if (rdSp) {
          const double summonBase = game::pe32AiComputeSummonBaseScore(
              friendlyMetrics, enemyMetrics, undeadMask, aiSlots, strengthMods);
          const auto prof = scoreCreatureProfile(
              buildSpeciesCandidateMetrics(*rdSp, true), summonBase, threatMetrics);
          const double castVal =
              applySpellCastCostAndPrior(prof.finalScore, 50.0, 52u, rdDist);
          rdScore = std::clamp(0.70f + 0.14f * float(castVal), 0.55f, 0.84f);
        }
        consider(52, v.actor, rdAim, rdScore);
      }
      // Exact PE32 Kind-57 Illusion (0x00461F6D -> 0x0040F1B0): compare all
      // eligible non-wizard allies in range and clone the strongest combat ally.
      if (!enemies.empty() && readyNow(86) && allies.size() >= 2) {
        const double summonBase = game::pe32AiComputeSummonBaseScore(
            friendlyMetrics, enemyMetrics, undeadMask, aiSlots, strengthMods);
        const auto &illThreats = threatMetrics.empty() ? enemyMetrics : threatMetrics;
        std::optional<unsigned> bestAid;
        m::Cell bestAim{};
        double bestIllVal = -2.0;
        for (unsigned aid : allies) {
          const auto &a = c.world.creatures[aid];
          if (m::isWizardKind(a.ai.kind) || !inRangeCell(86, a.ai.position))
            continue;
          const unsigned dist = cellChebyshev(wizard.ai.position, a.ai.position);
          const auto prof = scoreCreatureProfile(
              buildLiveCreatureMetrics(c, profile, aid), summonBase, illThreats);
          const double castVal =
              applySpellCastCostAndPrior(prof.finalScore, 50.0, 86u, dist);
          if (!bestAid || castVal > bestIllVal) {
            bestAid = aid;
            bestAim = a.ai.position;
            bestIllVal = castVal;
          }
        }
        if (bestAid) {
          const float illScore =
              std::clamp(0.66f + 0.14f * float(bestIllVal), 0.52f, 0.80f);
          consider(86, *bestAid, bestAim, illScore);
        }
      }
    }
  }

  if (best && runnerUp) {
    // Exact PE32 AIRandomness (0x00423a21..0x00423a5c): on Initiate (60%) / Apprentice (15%),
    // non-emergency casts may select the runner-up tactical branch; Adept/Wizard stay 100% optimal.
    const bool isEmergencySelfSave =
        best->target == v.actor &&
        (best->spell == 41u || best->spell == 55u || best->spell == 85u) &&
        wizard.ai.health * 2u < wizard.ai.maximumHealth;
    const std::uint32_t rollWord =
        deterministicAiRollSeed(c.seed, s.tick, v.actor ^ 0x55aau);
    if (!isEmergencySelfSave &&
        game::pe32ShouldUseRandomAiDecision(
            rollWord, static_cast<std::uint32_t>(profile.difficulty),
            profile.pe32DifficultyTable)) {
      best = runnerUp;
    }
  }
  if (best)
    best->score = std::clamp(best->score, -1.0f, 1.0f);
  return best;
}

} // namespace mnm::encounter
