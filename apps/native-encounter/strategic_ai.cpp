#include "strategic_ai.hpp"
#include "spell_catalog.hpp"
#include "../../game/simulation/pe32_spell_ai_scoring.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_summon_score.hpp"
#include "../../reconstruction/creature-ai/owner_task_lifecycle.hpp"
#include "../../reconstruction/creature-ai/regional_danger.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_visibility.hpp"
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
  if (c.native.wizards) {
    for (const auto &pt : c.native.wizards->strategic.powerPoints) {
      if (isOnExactPowerPoint(a.ai.position, pt)) {
        out.onPowerPoint = true;
        break;
      }
    }
  }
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
    out.isIllusion = (maint.lifespan > 0);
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

struct ConcealedEvadePlan {
  m::Cell destination{};
  cs::NativeCampaignTailMetrics metrics{};
  unsigned detectorSlot = 0u;
  bool brokeSight = false;
};

std::optional<ConcealedEvadePlan> findConcealedEvadeDestination(
    cs::Continuation &c, const Profile &profile,
    cs::NativeCreatureGeometry &geometry, unsigned owner,
    const std::vector<unsigned> &members) {
  if (members.empty() || owner >= 8u)
    return std::nullopt;
  const auto &lead = c.world.creatures.at(members.front());
  if (!living(lead))
    return std::nullopt;
  const auto dims = c.world.dimensions;

  const m::AutonomousCreature *detector = nullptr;
  unsigned detectorDist = UINT32_MAX;
  for (const auto &other : c.world.creatures) {
    if (!living(other) || isAllied(c, int(owner), other.ai.owner))
      continue;
    const unsigned d = cellChebyshev(lead.ai.position, other.ai.position);
    if (d < detectorDist) {
      detectorDist = d;
      detector = &other;
    }
  }
  if (!detector)
    return std::nullopt;

  auto probeMetrics = [&](m::Cell dest) {
    return cs::probeNativeCampaignTailMetrics(
        c, profile.native, owner, members, dest, true, 150);
  };

  std::optional<ConcealedEvadePlan> best;
  bool bestExposed = true;
  int bestDanger = std::numeric_limits<int>::max();
  unsigned bestSep = 0u;
  int bestTravel = std::numeric_limits<int>::max();

  auto considerCell = [&](m::Cell targetCell, int standRadius) {
    auto stand = findStandNear(geometry, lead, targetCell, dims, standRadius);
    if (!stand || *stand == lead.ai.position)
      return;
    const auto metrics = probeMetrics(*stand);
    if (!metrics.reachable)
      return;
    const bool exposed = cellObservedByAnyHostile(c, profile, owner, *stand);
    const unsigned rawSep = cellChebyshev(*stand, detector->ai.position);
    const unsigned sep = std::min(rawSep, 16u);
    const int danger = metrics.destDanger;
    const int travel = metrics.travel;
    bool better = !best.has_value();
    if (!better) {
      if (exposed != bestExposed)
        better = !exposed;
      else if (danger != bestDanger)
        better = danger < bestDanger;
      else if (sep != bestSep)
        better = sep > bestSep;
      else
        better = travel < bestTravel;
    }
    if (better) {
      bestExposed = exposed;
      bestDanger = danger;
      bestSep = sep;
      bestTravel = travel;
      best = ConcealedEvadePlan{*stand, metrics, detector->ai.slot, !exposed};
    }
  };

  // 1. Search connected and nearby navigation regions (Chaos.exe 0x437ce0..0x4387ef).
  if (lead.region >= 0 && unsigned(lead.region) < c.native.regions.size()) {
    const auto &leadType = profile.native.types.at(lead.ai.type);
    const reconstruction::CreatureAcceptanceState accState{
        int(lead.ai.slot + 1u), int(lead.ai.type), int(lead.flag104),
        int(lead.ai.behavior), std::uint8_t(lead.block723),
        std::clamp(leadType.width, 0, 2), leadType.height,
        leadType.movementKind};
    const auto movParams = reconstruction::creature_movement_parameters(accState);
    for (const auto &edge :
         c.native.regions[unsigned(lead.region)].connections) {
      if (!m::regionConnectionAdmitted(edge, movParams) ||
          edge.destination < 0 ||
          unsigned(edge.destination) >= c.native.regions.size())
        continue;
      considerCell(c.native.regions[unsigned(edge.destination)].position, 3);
    }
  }
  for (std::size_t ri = 0; ri < c.native.regions.size(); ++ri) {
    const auto &r = c.native.regions[ri];
    const unsigned dLead = cellChebyshev(lead.ai.position, r.position);
    if (dLead < 3u || dLead > 16u)
      continue;
    considerCell(r.position, 3);
  }

  // 2. Search local tactical cover offsets away from and perpendicular to detector.
  const int ax = (lead.ai.position.x >= detector->ai.position.x) ? 1 : -1;
  const int ay = (lead.ai.position.y >= detector->ai.position.y) ? 1 : -1;
  const std::array<std::pair<int, int>, 7> dirs{{
      {ax, ay}, {ax, 0}, {0, ay}, {ax, -ay}, {-ax, ay}, {-ax, 0}, {0, -ay},
  }};
  for (int radius : {5, 8, 12}) {
    for (const auto &[dx, dy] : dirs) {
      const m::Cell cand{
          std::clamp(lead.ai.position.x + dx * radius, 1,
                     std::max(1, dims.x - 2)),
          std::clamp(lead.ai.position.y + dy * radius, 1,
                     std::max(1, dims.y - 2)),
          lead.ai.position.z};
      considerCell(cand, 3);
    }
  }
  return best;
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
    if (ord.targetIndex >= strat.items.size() || !strat.items[ord.targetIndex].active)
      done = true;
  } else if (!done && ord.kind == 8) {
    if (ord.targetIndex >= strat.powerPoints.size())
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

bool membersOverlap(const std::vector<unsigned> &a,
                    const std::vector<unsigned> &b) {
  for (unsigned slot : a) {
    if (std::find(b.begin(), b.end(), slot) != b.end())
      return true;
  }
  return false;
}

std::vector<cs::NativeStrategicCandidate> evaluateStrategicCandidatesForMembers(
    cs::Continuation &c, const Profile &profile, unsigned owner,
    const std::vector<unsigned> &members, bool wizardOnly) {
  std::vector<cs::NativeStrategicCandidate> out;
  if (!c.native.wizards || !c.native.wizards->strategic.enabled ||
      members.empty() || owner >= 8u || c.world.human.at(owner) ||
      c.environment.ownerController.at(owner) < 0)
    return out;
  auto &ws = *c.native.wizards;
  const auto &strat = ws.strategic;
  const auto &lead = c.world.creatures.at(members.front());
  if (!living(lead))
    return out;

  cs::NativeCreatureGeometry geometry(c, profile.native);
  const auto dims = c.world.dimensions;
  const auto stationedPi = findStationedPoP(c, strat, members);

  const auto *wizCtrl = findOwnerWizardConst(c, int(owner));
  const bool hasSb = wizCtrl && wizCtrl->spellbook.enabled;
  const auto armySnap = buildAiArmySnapshot(c, int(owner), wizCtrl);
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
        c, profile.native, owner, members, dest, dangerPenalty, expansionCap);
  };
  auto powerPointClaimedByOther = [&](unsigned ptIdx) {
    return std::any_of(strat.orders.begin(), strat.orders.end(), [&](const auto &o) {
      return !o.complete && ws.tick < o.expires && o.owner == owner &&
             o.kind == 8 && o.targetIndex == ptIdx &&
             !membersOverlap(o.members, members);
    });
  };
  auto itemClaimedByOther = [&](unsigned itemIdx) {
    return std::any_of(strat.orders.begin(), strat.orders.end(), [&](const auto &o) {
      return !o.complete && ws.tick < o.expires && o.owner == owner &&
             o.kind == 9 && o.targetIndex == itemIdx &&
             !membersOverlap(o.members, members);
    });
  };
  auto emit = [&](unsigned kind, unsigned targetIndex, m::Cell dest, int travel,
                  float score, bool emergency = false) {
    if (!std::isfinite(score))
      return;
    if (!emergency && score <= -1.0f)
      return;
    cs::NativeStrategicCandidate cand;
    cand.kind = kind;
    cand.targetIndex = targetIndex;
    cand.destination = dest;
    cand.duration = int(campaignStrategicTaskDuration(kind, travel, ws.random));
    cand.score = std::clamp(score, -1.0f, 1.0f);
    cand.emergency = emergency;
    out.push_back(cand);
  };

  // --- Kind 13: Emergency AoE Hazard Escape ---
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
      const auto metrics = probeMetrics(escape, wizardOnly, 100);
      const auto brainScore = cs::scoreNativeCampaignTask(
          c, profile.native, 13u, owner, members, escape,
          {int(lead.ai.health), int(lead.ai.maximumHealth), metrics.travel,
           metrics.destDanger, metrics.startRisk, 0},
          100);
      emit(13u, 0u, escape, metrics.travel,
           std::max(brainScore.value_or(0.90f), 0.85f), true);
      return out;
    }
  }

  // --- Kind 13: Friendly Totem of Life ---
  if (!wizardOnly && lead.ai.health * 4u < lead.ai.maximumHealth * 3u) {
    std::optional<unsigned> bestTotem;
    unsigned bestDist = 20u;
    for (unsigned ei = 0; ei < ws.effects.size(); ++ei) {
      const auto &e = ws.effects[ei];
      if (!e.active || e.spell != 69 || !e.extended ||
          !isAllied(c, int(owner), int(e.extended->owner)))
        continue;
      const unsigned d = cellChebyshev(lead.ai.position, e.extended->aim);
      if (d > 2u && d < bestDist) {
        bestDist = d;
        bestTotem = ei;
      }
    }
    if (bestTotem) {
      const m::Cell totemPos = ws.effects[*bestTotem].extended->aim;
      const auto metrics = probeMetrics(totemPos, false, 100);
      if (metrics.reachable) {
        const auto brainScore = cs::scoreNativeCampaignTask(
            c, profile.native, 13u, owner, members, totemPos,
            {int(lead.ai.health), int(lead.ai.maximumHealth), metrics.travel,
             metrics.destDanger, metrics.startRisk, 0},
            100);
        emit(13u, *bestTotem, totemPos, metrics.travel,
             brainScore.value_or(0.70f), false);
      }
    }
  }

  // --- Kind 10: Evade Detection (Chaos.exe 0x437ce0 / 0x438828 / 0x438a00 / 0x40ee06) ---
  // Standalone sight-breaking / concealment task for evasive wizards and squads
  // (works even at 100% HP when detected by a hostile or within enemy sight range).
  const bool wizardLockedInMelee =
      wizardOnly && (lead.ai.engaged || lead.ai.behavior == 3 ||
                     lead.ai.behavior == 8 || lead.ai.behavior == 9);
  if (pEvade > 0 && !stationedPi && !wizardLockedInMelee) {
    const bool anyDetected = std::any_of(
        members.begin(), members.end(), [&](unsigned slot) {
          return isActorDetectedByHostile(c, profile, slot, owner);
        });
    bool hostileClosing = false;
    if (!anyDetected && lead.specialVision == 0u) {
      for (const auto &other : c.world.creatures) {
        if (!living(other) || isAllied(c, int(owner), other.ai.owner))
          continue;
        if (cellChebyshev(lead.ai.position, other.ai.position) <= 12u) {
          hostileClosing = true;
          break;
        }
      }
    }
    if (anyDetected || hostileClosing) {
      if (auto evadePlan = findConcealedEvadeDestination(
              c, profile, geometry, owner, members)) {
        const auto brainScore = cs::scoreNativeCampaignTask(
            c, profile.native, 10u, owner, members, evadePlan->destination,
            {evadePlan->metrics.travel, evadePlan->metrics.destDanger,
             evadePlan->metrics.startRisk, 0},
            pEvade, {evadePlan->detectorSlot});
        float score = brainScore.value_or(evadePlan->brokeSight ? 0.86f : 0.72f);
        if (evadePlan->brokeSight)
          score = std::clamp(score + 0.15f, -0.99f, 0.99f);
        const bool urgentEvade = anyDetected && (wizardOnly || pEvade >= 100);
        emit(10u, evadePlan->detectorSlot, evadePlan->destination,
             evadePlan->metrics.travel, score, urgentEvade);
      }
    }
  }

  // --- Kind 12: Retreat when injured/threatened (Retreat weight, decoupled from EvadeDetection) ---
  const unsigned retreatPct =
      pRetreat <= 0
          ? 0u
          : static_cast<unsigned>(std::clamp(18 + pRetreat / 6, 20, 60));
  if (!wizardLockedInMelee && retreatPct > 0u &&
      lead.ai.health * 100u < lead.ai.maximumHealth * retreatPct) {
    const m::AutonomousCreature *threat = nullptr;
    unsigned nearDist = 9u;
    for (const auto &other : c.world.creatures) {
      if (!living(other) || isAllied(c, int(owner), other.ai.owner))
        continue;
      const unsigned d = cellChebyshev(lead.ai.position, other.ai.position);
      if (d < nearDist) {
        nearDist = d;
        threat = &other;
      }
    }
    if (threat) {
      const int rx =
          lead.ai.position.x + (lead.ai.position.x >= threat->ai.position.x ? 7 : -7);
      const int ry =
          lead.ai.position.y + (lead.ai.position.y >= threat->ai.position.y ? 7 : -7);
      const m::Cell safe{std::clamp(rx, 1, std::max(1, dims.x - 2)),
                         std::clamp(ry, 1, std::max(1, dims.y - 2)),
                         lead.ai.position.z};
      std::optional<m::Cell> retreatStand =
          findStandNear(geometry, lead, safe, dims, 4);
      cs::NativeCampaignTailMetrics retreatMetrics;
      if (retreatStand) {
        retreatMetrics = probeMetrics(*retreatStand, true, 150);
        if (!retreatMetrics.reachable)
          retreatStand.reset();
      }
      if (!retreatStand && lead.region >= 0 &&
          unsigned(lead.region) < c.native.regions.size()) {
        const auto &leadType = profile.native.types.at(lead.ai.type);
        const reconstruction::CreatureAcceptanceState accState{
            int(lead.ai.slot + 1u), int(lead.ai.type), int(lead.flag104),
            int(lead.ai.behavior), std::uint8_t(lead.block723),
            std::clamp(leadType.width, 0, 2), leadType.height,
            leadType.movementKind};
        const auto movParams =
            reconstruction::creature_movement_parameters(accState);
        int bestRisk = std::numeric_limits<int>::max();
        unsigned bestThreatDist = 0u;
        for (const auto &edge :
             c.native.regions[unsigned(lead.region)].connections) {
          if (!m::regionConnectionAdmitted(edge, movParams) ||
              edge.destination < 0 ||
              unsigned(edge.destination) >= c.native.regions.size())
            continue;
          const auto &nr = c.native.regions[unsigned(edge.destination)];
          const int rRisk = c.native.regionalDanger
                                ? m::regionDanger(lead, nr,
                                                  c.native.regionalRiskPowers)
                                : 0;
          const unsigned dThreat =
              cellChebyshev(nr.position, threat->ai.position);
          if (rRisk < bestRisk ||
              (rRisk == bestRisk && dThreat > bestThreatDist)) {
            if (auto candStand =
                    findStandNear(geometry, lead, nr.position, dims, 3)) {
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
            c, profile.native, 12u, owner, members, *retreatStand,
            {retreatMetrics.travel, retreatMetrics.destDanger,
             retreatMetrics.startRisk, 0},
            pRetreat, {threat->ai.slot});
        const bool critical =
            lead.ai.health * 100u < lead.ai.maximumHealth * 35u;
        emit(12u, threat->ai.slot, *retreatStand, retreatMetrics.travel,
             brainScore.value_or(0.85f), critical);
      }
    }
  }
  if (wizardOnly)
    return out;

  // --- Kind 14: Guard Wizard when commander is threatened ---
  if (pProtect > 0 && wizCtrl) {
    const auto &wiz = c.world.creatures.at(wizCtrl->actor);
    if (living(wiz)) {
      std::optional<unsigned> attacker;
      unsigned bestDist =
          5u + static_cast<unsigned>(std::clamp(pProtect / 30, 1, 7));
      for (const auto &other : c.world.creatures) {
        if (!living(other) || isAllied(c, int(owner), other.ai.owner))
          continue;
        const unsigned d = cellChebyshev(wiz.ai.position, other.ai.position);
        if (d < bestDist && other.ai.visible[owner]) {
          bestDist = d;
          attacker = other.ai.slot;
        }
      }
      if (attacker) {
        const auto metrics = probeMetrics(wiz.ai.position, false, 120);
        if (metrics.reachable) {
          const auto brainScore = cs::scoreNativeCampaignTask(
              c, profile.native, 14u, owner, members, wiz.ai.position,
              {metrics.nearestObsRadius, metrics.obsRadius, metrics.travel,
               metrics.destDanger, metrics.startRisk, 0},
              pProtect, {*attacker});
          emit(14u, *attacker, wiz.ai.position, metrics.travel,
               brainScore.value_or(0.80f), false);
        }
      }
    }
  }

  // Don't interrupt a squad actively engaged in melee for passive tasks.
  if (lead.ai.engaged || lead.ai.behavior == 3)
    return out;

  // --- Kind 8: Occupy Power Point ---
  if (pOccupy > 0 && !strat.powerPoints.empty()) {
    for (unsigned pi = 0; pi < strat.powerPoints.size(); ++pi) {
      if (stationedPi && pi != *stationedPi)
        continue;
      if (powerPointClaimedByOther(pi))
        continue;
      const auto &pt = strat.powerPoints[pi];
      const bool friendlyHeldByOther =
          powerPointHeldByOtherFriendly(c, owner, members, pt);
      bool enemyHeld = false;
      for (const auto &a : c.world.creatures) {
        if (!living(a) || isAllied(c, int(owner), a.ai.owner))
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
        const auto metrics = probeMetrics(pt, false, 250);
        if (!metrics.reachable)
          continue;
        const auto brainScore = cs::scoreNativeCampaignTask(
            c, profile.native, 8u, owner, members, pt,
            {metrics.nearestObsRadius, metrics.obsRadius, metrics.travel,
             metrics.destDanger, metrics.startRisk, 0},
            pOccupy);
        const float contestBonus = enemyHeld ? 1.15f : 1.0f;
        const float fallbackScore = std::clamp(
            ((float(pOccupy) * contestBonus) / (1.0f + 0.10f * float(d))) / 150.0f,
            0.01f, 0.99f);
        emit(8u, pi, pt, metrics.travel, brainScore.value_or(fallbackScore),
             false);
      }
    }
  }

  // --- Kind 9: Collect active Map Item (Mana Shard / Ingredient / Talisman / Food) ---
  if (!stationedPi && (pCollect > 0 || pFood > 0) && !strat.items.empty()) {
    const bool injured = lead.ai.health * 5u < lead.ai.maximumHealth * 4u;
    for (unsigned ii = 0; ii < strat.items.size(); ++ii) {
      const auto &item = strat.items[ii];
      if (!item.active || itemClaimedByOther(ii))
        continue;
      const bool isFood = item.kind == cs::NativeMapItemKind::food;
      const int weight = isFood ? pFood : pCollect;
      if (weight <= 0)
        continue;
      if (isFood && lead.ai.health >= lead.ai.maximumHealth)
        continue;
      const unsigned d = cellChebyshev(lead.ai.position, item.position);
      if (d < 24u) {
        const auto metrics = probeMetrics(item.position, !isFood, 250);
        if (!metrics.reachable)
          continue;
        const std::vector<unsigned> itemScorerMembers =
            (!isFood && wizCtrl && living(c.world.creatures.at(wizCtrl->actor)))
                ? std::vector<unsigned>{wizCtrl->actor}
                : members;
        const auto brainScore = !isFood
            ? cs::scoreNativeCampaignTask(
                  c, profile.native, 9u, owner, itemScorerMembers,
                  item.position,
                  {metrics.travel, metrics.destDanger, metrics.startRisk, 0},
                  weight)
            : cs::scoreNativeCampaignTask(
                  c, profile.native, 13u, owner, members, item.position,
                  {int(lead.ai.health), int(lead.ai.maximumHealth),
                   metrics.travel, metrics.destDanger, metrics.startRisk, 0},
                  weight);
        const float needBoost = (isFood && injured) ? 1.35f : 1.0f;
        const float fallbackScore = std::clamp(
            ((float(weight) * needBoost) / (1.0f + 0.10f * float(d))) / 150.0f,
            0.01f, 0.99f);
        emit(9u, ii, item.position, metrics.travel,
             brainScore.value_or(fallbackScore), false);
      }
    }
  }

  // --- Kind 11: Scout unexplored regions when no enemies are sighted ---
  if (!stationedPi && pScout > 0 && !c.native.regions.empty()) {
    bool anyEnemyVisible = false;
    for (const auto &other : c.world.creatures) {
      if (living(other) && !isAllied(c, int(owner), other.ai.owner) &&
          other.ai.visible[owner]) {
        anyEnemyVisible = true;
        break;
      }
    }
    if (!anyEnemyVisible) {
      std::vector<unsigned> localRegions;
      for (unsigned ri = 0; ri < c.native.regions.size(); ++ri) {
        const unsigned d =
            cellChebyshev(lead.ai.position, c.native.regions[ri].position);
        if (d >= 3u && d <= 16u)
          localRegions.push_back(ri);
      }
      const unsigned rval = unsigned(m::nextRandom(ws.random));
      const unsigned regionIdx =
          !localRegions.empty()
              ? localRegions[rval % localRegions.size()]
              : (rval % unsigned(c.native.regions.size()));
      const m::Cell goal = c.native.regions[regionIdx].position;
      if (auto stand = findStandNear(geometry, lead, goal, dims, 4)) {
        const auto metrics = probeMetrics(*stand, false, 120);
        if (metrics.reachable) {
          const auto brainScore = cs::scoreNativeCampaignTask(
              c, profile.native, 11u, owner, members, *stand,
              {metrics.travel, metrics.destDanger, metrics.startRisk, 0}, pScout);
          const float fallbackScore =
              std::clamp((float(pScout) * 0.40f) / 150.0f, 0.01f, 0.99f);
          emit(11u, regionIdx, *stand, metrics.travel,
               brainScore.value_or(fallbackScore), false);
        }
      }
    }
  }

  // --- Kind 7: Cautious Attack (Chaos.exe 0x004330c0 / 0x00433cd0) ---
  if (!stationedPi && pCautious > 0) {
    std::vector<game::Pe32AiClusterUnit> visibleEnemyUnits;
    for (const auto &other : c.world.creatures) {
      if (!living(other) || isAllied(c, int(owner), other.ai.owner) ||
          !other.ai.visible[owner])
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
        const int spreadSqrt =
            cl.spread > 0 ? int(std::sqrt(double(cl.spread))) : 0;
        const auto brainScore = cs::scoreNativeCampaignTask(
            c, profile.native, 7u, owner, members, clCenter,
            {spreadSqrt, metrics.travel, metrics.destDanger,
             metrics.startRisk, 0},
            pCautious, cl.members);
        const float fallbackScore = std::clamp(
            (float(pCautious) / (1.0f + 0.08f * float(d))) / 140.0f, 0.01f, 0.99f);
        emit(7u, cl.members.front(), clCenter, metrics.travel,
             brainScore.value_or(fallbackScore), false);
      }
    }
  }
  return out;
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

void advanceStrategicWorldAndWizards(cs::Continuation &c, const Profile &profile,
                                     m::OwnedCreatureCommands &commands,
                                     const cs::NativeConsequences &fx) {
  if (!c.native.wizards)
    return;
  auto &ws = *c.native.wizards;
  auto &strat = ws.strategic;

  // 1. Always process map item pickup first (for both human & AI actors).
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

  // 3. Maintain and execute standalone AI wizard defensive orders (source >= 0x8000u).
  //    Wizard roots belong to the wizard task bank rather than ownerSources planners.
  for (auto it = strat.orders.begin(); it != strat.orders.end();) {
    if (it->source < 0x8000u) {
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

  for (const auto &ctrl : ws.controllers) {
    if (ctrl.actor >= c.world.creatures.size())
      continue;
    const auto &w = c.world.creatures[ctrl.actor];
    if (!living(w) || w.ai.owner < 0 || w.ai.owner >= 8 ||
        c.world.human.at(unsigned(w.ai.owner)) ||
        c.environment.ownerController.at(unsigned(w.ai.owner)) < 0)
      continue;
    const unsigned wizSrc = 0x8000u + ctrl.actor;
    const auto cands = evaluateStrategicCandidatesForMembers(
        c, profile, unsigned(w.ai.owner), {ctrl.actor}, true);
    if (cands.empty())
      continue;
    const auto bestIt = std::max_element(
        cands.begin(), cands.end(),
        [](const auto &a, const auto &b) { return a.score < b.score; });
    auto existingIt = std::find_if(
        strat.orders.begin(), strat.orders.end(), [&](const auto &o) {
          return !o.complete && ws.tick < o.expires && o.source == wizSrc;
        });
    if (existingIt != strat.orders.end()) {
      if (existingIt->kind == bestIt->kind)
        continue;
      if (!bestIt->emergency) {
        m::OwnerPreviousTask prev;
        prev.started = int(existingIt->started);
        prev.expires =
            std::max(int(existingIt->started) + 1, int(existingIt->expires));
        prev.value = std::clamp(existingIt->score, -1.0f, 1.0f);
        prev.completed = existingIt->complete;
        m::OwnerReplacementPolicy policy;
        if (c.native.regionalDanger) {
          policy.ownerAvailable = true;
          policy.ownerNumerator = std::clamp(
              int(c.native.regionalDanger->state.dangerTotals.at(
                  unsigned(w.ai.owner))),
              0, 1000000);
          policy.ownerDenominator = std::max(
              0, int(c.native.regionalDanger->state.deductionTotals.at(
                     unsigned(w.ai.owner))));
        }
        if (!m::replaceOwnerTask(bestIt->score, &prev,
                                 std::max(int(ws.tick), prev.started), policy))
          continue;
      }
    }
    const unsigned serial = 0x80000000u + ws.tick * 16u + ctrl.actor + 1u;
    installStrategicOrderRecord(c, profile, commands, wizSrc,
                                unsigned(w.ai.owner), {ctrl.actor}, serial,
                                *bestIt);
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
  };

  services.cleanup = [&c, &profile](std::vector<unsigned> &completedSerials,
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
        prev.value = std::clamp(ord.score, -1.0f, 1.0f);
        prev.completed = ord.complete;
        return prev;
      }
    }
    return std::nullopt;
  };

  return services;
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
    if (isStrategicOrderInvalidOrDone(c, profile, ws, *it)) {
      it = strat.orders.erase(it);
      continue;
    }
    (void)executeStrategicOrderTick(c, profile, commands, *it);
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
    case 10: ++strat.kind10Installs; break;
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

    // --- Kind 10: Evade Detection (standalone sight-breaking / concealment task) ---
    const bool wizardLockedInMelee =
        src.wizardOnly && (lead.ai.engaged || lead.ai.behavior == 3 ||
                           lead.ai.behavior == 8 || lead.ai.behavior == 9);
    if (pEvade > 0 && !stationedPi && !wizardLockedInMelee) {
      const bool anyDetected = std::any_of(
          src.members.begin(), src.members.end(), [&](unsigned slot) {
            return isActorDetectedByHostile(c, profile, slot, src.owner);
          });
      if (anyDetected) {
        if (auto evadePlan = findConcealedEvadeDestination(
                c, profile, geometry, src.owner, src.members)) {
          const auto brainScore = cs::scoreNativeCampaignTask(
              c, profile.native, 10u, src.owner, src.members,
              evadePlan->destination,
              {evadePlan->metrics.travel, evadePlan->metrics.destDanger,
               evadePlan->metrics.startRisk, 0},
              pEvade, {evadePlan->detectorSlot});
          float score = brainScore.value_or(evadePlan->brokeSight ? 0.86f : 0.72f);
          if (evadePlan->brokeSight)
            score = std::clamp(score + 0.15f, -0.99f, 0.99f);
          const bool urgentEvade = src.wizardOnly || pEvade >= 100;
          if (canReplaceExistingTask(src, 10u, score, false, urgentEvade)) {
            const unsigned dur = campaignStrategicTaskDuration(
                10u, evadePlan->metrics.travel, ws.random);
            installOrder(src, 10u, evadePlan->detectorSlot,
                         evadePlan->destination, dur, score);
            continue;
          }
        }
      }
    }

    // --- Kind 12: Retreat when injured/threatened (Retreat weight) ---
    const unsigned retreatPct =
        pRetreat <= 0
            ? 0u
            : static_cast<unsigned>(std::clamp(18 + pRetreat / 6, 20, 60));
    if (!wizardLockedInMelee && retreatPct > 0u &&
        lead.ai.health * 100u < lead.ai.maximumHealth * retreatPct) {
      const m::AutonomousCreature *threat = nullptr;
      unsigned nearDist = 9u;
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
              pRetreat, {threat->ai.slot});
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

NativeBlastEstimate evaluateNativeBlastTarget(
    const cs::Continuation &c, const Profile &profile, int casterOwner,
    cs::model::Cell center, unsigned radius, int initialPower,
    int falloffPerTile, bool fireDamage, bool affectAllies,
    bool affectWizards, unsigned excludeSlot) {
  NativeBlastEstimate out{};
  if (initialPower <= 0 || radius == 0u)
    return out;
  const auto wave = propagateNativeBlastWave(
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

  std::vector<game::Pe32ManaInventorySlot> manaInv;
  manaInv.reserve(wizard.inventory.size());
  for (const auto &item : wizard.inventory) {
    manaInv.push_back({item.kind, item.magnitude * item.count,
                       item.available != 0 && item.count != 0});
  }
  const std::int32_t effectiveManaFp8 =
      game::pe32EffectiveManaWithSpritesFp8(s.admission.resource.at(v.actor), manaInv);

  std::optional<cs::NativeWizardPlan> best;
  std::optional<cs::NativeWizardPlan> runnerUp;
  auto consider = [&](unsigned spell, unsigned target, m::Cell aim, float score,
                      int summonWait = 0) {
    const float clamped = std::clamp(score, -1.0f, 1.0f);
    cs::NativeWizardPlan p;
    p.spell = spell;
    p.target = target;
    p.stand = wizard.ai.position;
    p.aim = aim;
    p.score = clamped;
    p.summonWait = summonWait;
    if (!best || clamped > best->score) {
      if (best)
        runnerUp = best;
      best = p;
    } else if (!runnerUp || clamped > runnerUp->score) {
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

  // Exact PE32 0x0040B420 / 0x0040EBA0 / 0x0040EC70 / 0x0040F1B0 shared context.
  const std::uint32_t undeadMask = buildUndeadSpeciesMask(profile);
  const auto strengthMods = buildStrengthModifiers(s, profile);
  const auto &aiSlots = profile.aiDecisionProfile.pe32Slots;
  const auto hostileEnemySpells = buildHostileEnemySpells(c, s, owner);

  std::vector<std::optional<game::Pe32AiCreatureMetrics>> metricsCache(
      c.world.creatures.size());
  auto metricsOf = [&](unsigned slot) -> const game::Pe32AiCreatureMetrics & {
    auto &entry = metricsCache.at(slot);
    if (!entry)
      entry = buildLiveCreatureMetrics(c, profile, slot);
    return *entry;
  };
  const auto &casterMetrics = metricsOf(v.actor);

  std::vector<game::Pe32AiCreatureMetrics> friendlyMetrics;
  friendlyMetrics.reserve(allies.size());
  std::int32_t ownedManaGain = 0;
  for (unsigned aid : allies) {
    if (c.world.creatures[aid].ai.owner == owner) {
      const auto &fm = metricsOf(aid);
      friendlyMetrics.push_back(fm);
      if (fm.onPowerPoint)
        ownedManaGain += 33;
    }
  }
  std::vector<game::Pe32AiCreatureMetrics> enemyMetrics;
  std::vector<game::Pe32AiCreatureMetrics> threatMetrics;
  enemyMetrics.reserve(enemies.size());
  for (unsigned eid : enemies) {
    const auto &e = c.world.creatures[eid];
    const auto &em = metricsOf(eid);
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

  game::Pe32AiGroupEvalContext groupCtx;
  groupCtx.undeadSpeciesMask = undeadMask;
  groupCtx.waCreatureCount = std::int32_t(ownedCombatCount);
  groupCtx.waManaGain = ownedManaGain;
  groupCtx.waWizardHealth = std::int32_t(wizard.ai.health);
  groupCtx.manaGainPerPop = 33;
  groupCtx.mods = strengthMods;

  auto localEnemyDangerAt = [&](m::Cell cell) -> std::int32_t {
    std::int32_t local = 0;
    for (unsigned eid : enemies) {
      const auto &e = c.world.creatures[eid];
      const unsigned d = cellChebyshev(cell, e.ai.position);
      if (d <= 4u) {
        const std::int32_t proximity = std::int32_t(5u - d);
        local += proximity * std::max<std::int32_t>(50, std::int32_t(e.ai.health));
      }
    }
    return local;
  };
  auto dangerForActor = [&](const m::AutonomousCreature &actor) -> std::int32_t {
    std::int32_t reg = 0;
    if (c.native.regionalDanger && actor.region >= 0 &&
        unsigned(actor.region) < c.native.regions.size()) {
      reg = m::regionDanger(actor, c.native.regions[unsigned(actor.region)],
                            c.native.regionalRiskPowers);
    }
    return std::max(reg, localEnemyDangerAt(actor.ai.position));
  };
  auto dangerNearCell = [&](m::Cell cell) -> std::int32_t {
    std::int32_t reg = 0;
    if (c.native.regionalDanger && !c.native.regions.empty()) {
      std::size_t bestIdx = 0u;
      unsigned bestD = UINT32_MAX;
      for (std::size_t i = 0u; i < c.native.regions.size(); ++i) {
        const unsigned d = cellChebyshev(c.native.regions[i].position, cell);
        if (d < bestD) {
          bestD = d;
          bestIdx = i;
        }
      }
      reg = m::regionDanger(wizard, c.native.regions[bestIdx],
                            c.native.regionalRiskPowers);
    }
    return std::max(reg, localEnemyDangerAt(cell));
  };
  const std::int32_t casterDanger = dangerForActor(wizard);

  auto collectMetricsNear = [&](const std::vector<unsigned> &slots, m::Cell center,
                                unsigned radius,
                                std::optional<unsigned> excludeSlot = std::nullopt) {
    std::vector<game::Pe32AiCreatureMetrics> out;
    for (unsigned sid : slots) {
      if (excludeSlot && sid == *excludeSlot)
        continue;
      if (withinRadius(c.world.creatures[sid].ai.position, center, radius))
        out.push_back(metricsOf(sid));
    }
    return out;
  };
  auto collectBlastExposedMetrics =
      [&](const std::vector<unsigned> &slots, m::Cell center, unsigned radius,
          const game::Pe32BlastWaveGrid &wave,
          std::optional<unsigned> excludeSlot = std::nullopt) {
        std::vector<game::Pe32AiCreatureMetrics> out;
        const auto dims = c.world.dimensions;
        for (unsigned sid : slots) {
          if (excludeSlot && sid == *excludeSlot)
            continue;
          const auto pos = c.world.creatures[sid].ai.position;
          if (!withinRadius(pos, center, radius))
            continue;
          const int dx = game::pe32TorusSignedDelta(pos.x, center.x, dims.x);
          const int dy = game::pe32TorusSignedDelta(pos.y, center.y, dims.y);
          const int dz = pos.z - center.z;
          if (std::abs(dx) <= 9 && std::abs(dy) <= 9 && std::abs(dz) <= 9 &&
              wave.atOffset(dx, dy, dz) <= 0) {
            continue;
          }
          out.push_back(metricsOf(sid));
        }
        return out;
      };
  auto threatsForAlly = [&](unsigned aid, unsigned radius) {
    std::vector<game::Pe32AiCreatureMetrics> out;
    const auto &a = c.world.creatures[aid];
    for (unsigned eid : enemies) {
      const auto &e = c.world.creatures[eid];
      const bool targetingA = (e.ai.target == int(aid));
      if (targetingA || withinRadius(e.ai.position, a.ai.position, radius))
        out.push_back(metricsOf(eid));
    }
    return out;
  };
  auto makeCastCommon = [&](unsigned spellId, unsigned /*spatialDist*/) {
    game::Pe32AiSpellCastCommon cc;
    cc.manaFp8 = effectiveManaFp8;
    // Exact 0x0040EC70 (-126 SC_MANA_DELAY): ticks until mana/cooldown ready (0 when readyNow).
    cc.castRange = 0;
    cc.spellManaCost = spellId < s.admission.spells.size()
                           ? std::int32_t(s.admission.spells[spellId].cost)
                           : 0;
    cc.castCount = 1;
    cc.spellPriorP = spellAiAdjustment(profile, spellId);
    return cc;
  };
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

  // Exact PE32 personality preference weights (0x0040EE3C) from WZD AI weights +
  // CampaignDifficulty aggression offset.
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
  const int offPref = std::clamp(wAgg, 0, 200);
  const int defPref = std::clamp(std::max(wProtect, wCaut), 0, 200);
  const int evadePref = std::clamp(std::max(wEvade, wRetreat), 0, 200);
  auto biased = [](double pe32Score, int prefPct) -> float {
    return float(game::pe32AiApplyPersonalityBias(pe32Score, prefPct));
  };

  // Precompute closest enemy & whether wizard is under direct pressure.
  unsigned closestEnemyDist = UINT32_MAX;
  m::Cell closestEnemyPos = wizard.ai.position;
  for (unsigned eid : enemies) {
    const unsigned d = cellChebyshev(wizard.ai.position, c.world.creatures[eid].ai.position);
    if (d < closestEnemyDist) {
      closestEnemyDist = d;
      closestEnemyPos = c.world.creatures[eid].ai.position;
    }
  }
  const bool wizardPressured = closestEnemyDist <= 6u || wizard.ai.engaged != 0u;
  const auto wizardThreats = threatsForAlly(v.actor, 6u);
  const auto wizardAreaAllies = collectMetricsNear(allies, wizard.ai.position, 8u);
  const auto wizardAreaEnemies = collectMetricsNear(enemies, wizard.ai.position, 8u);
  const std::int32_t spellIronSkinPct =
      (74u < s.spellMeta.size() && s.spellMeta[74u].strength > 0)
          ? s.spellMeta[74u].strength
          : 50;

  // 1. Emergency Wizard Survival: Self-Cure (41), Teleport (55), Invisibility (85)
  const unsigned cureMag =
      41u < s.spells.size() ? unsigned(std::max(1, s.spells[41].magnitude)) : 100u;
  if (readyNow(41) && !hasPendingTargetedSpell(s, 41, v.actor)) {
    const auto &wMaint = c.maintenance.at(v.actor);
    const bool statusUrgent = (wMaint.status8d5 > 0u || wMaint.status114 > 0u);
    const bool criticalSelf = wizard.ai.health * 2u < wizard.ai.maximumHealth;
    const std::int32_t missingSelf = std::max<std::int32_t>(
        0, std::int32_t(wizard.ai.maximumHealth) - std::int32_t(wizard.ai.health));
    game::Pe32AiCureInput ci;
    ci.target = casterMetrics;
    ci.maxHealth = std::int32_t(wizard.ai.maximumHealth);
    ci.healing = std::int32_t(cureMag);
    ci.recentDamage = std::min<std::int32_t>(
        missingSelf, std::int32_t(wizard.ai.maximumHealth / 4u));
    ci.curePriority = statusUrgent;
    ci.threats = wizardThreats;
    ci.ctx = groupCtx;
    ci.cast = makeCastCommon(41u, 0u);
    const auto ev = game::pe32AiScoreCure(ci, aiSlots);
    if (ev.admissible) {
      // Emergency self-save (<50% HP) must not be suppressed below neutral defense preference.
      const int pref = criticalSelf ? std::max(defPref, 100) : defPref;
      consider(41u, v.actor, wizard.ai.position, biased(ev.finalScore, pref));
    }
  }

  // Exact PE32 Teleport gate (owner_campaign_teleport.cpp):
  // Teleport (55) accelerates an active move/retreat order (behavior == 2) with
  // travel distance > 4; when stationary without a move order, only emergency-teleport
  // if critically wounded (< 25% HP) with no Cure ready and an adjacent attacker.
  if (readyNow(55)) {
    std::optional<m::Cell> tpDest;
    std::int32_t tpBonuses = 0;
    if (wizard.ai.behavior == 2 && !(wizard.destination == wizard.ai.position) &&
        cellChebyshev(wizard.ai.position, wizard.destination) > 4u) {
      m::Cell dest = wizard.destination;
      if (adjustTeleportDestination(c, profile, v.actor, dest) &&
          inRangeCell(55, dest)) {
        tpDest = dest;
        // Exact owner_campaign_teleport.cpp:62 three bonuses:
        // (1) active retreat/move order, (2) distressed/wounded, (3) nearby hostile pressure.
        tpBonuses = 1;
        if (wizard.ai.health < wizard.ai.maximumHealth)
          ++tpBonuses;
        if (wizardPressured)
          ++tpBonuses;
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
        tpDest = escape;
        tpBonuses = 2;
      }
    }
    if (tpDest) {
      const unsigned dist = cellChebyshev(wizard.ai.position, *tpDest);
      game::Pe32AiTeleportInput ti;
      ti.casterHealth = std::int32_t(wizard.ai.health);
      ti.casterMaxHealth = std::int32_t(std::max(1u, wizard.ai.maximumHealth));
      // Exact owner_campaign_teleport.cpp:17 distance_metric(2*dx, 2*dy, dz).
      ti.travelDistance = std::int32_t(dist * 2u);
      ti.departureDanger = casterDanger;
      ti.destinationDanger = dangerNearCell(*tpDest);
      ti.bonusCount = tpBonuses;
      ti.directThreats = wizardThreats;
      ti.areaAllies = wizardAreaAllies;
      ti.areaEnemies = wizardAreaEnemies;
      ti.ctx = groupCtx;
      ti.cast = makeCastCommon(55u, dist);
      const auto ev = game::pe32AiScoreTeleport(ti, aiSlots);
      if (ev.admissible) {
        const int tpPref =
            (wizard.ai.behavior == 2 && wizardPressured)
                ? std::max(evadePref, 145)
                : std::max(evadePref, 100);
        consider(55u, v.actor, *tpDest, biased(ev.finalScore, tpPref));
      }
    }
  }

  if (!enemies.empty()) {
    const bool woundedWiz = wizard.ai.health * 3u < wizard.ai.maximumHealth * 2u;
    const bool wantsInvis =
        (wEvade >= 60 && closestEnemyDist <= 8u) ||
        (woundedWiz && closestEnemyDist <= 6u);
    if (readyNow(85) && wantsInvis && wizard.specialVision == 0 &&
        !hasPendingTargetedSpell(s, 85, v.actor)) {
      game::Pe32AiAllyBuffInput bi;
      bi.target = casterMetrics;
      bi.targetIsCaster = true;
      bi.regionalDanger = casterDanger;
      bi.threats = wizardThreats;
      bi.areaAllies = wizardAreaAllies;
      bi.areaEnemies = wizardAreaEnemies;
      bi.ctx = groupCtx;
      bi.cast = makeCastCommon(85u, 0u);
      const auto ev = game::pe32AiScoreInvisibility(bi, aiSlots);
      if (ev.admissible) {
        const int invisPref = woundedWiz ? evadePref : wEvade;
        consider(85u, v.actor, wizard.ai.position, biased(ev.finalScore, invisPref));
      }
    }
  }

  // 2. Ally Healing & Disenchant (41 Cure, 69 Totem of Life, 43 Disenchant)
  unsigned hurtAllies = 0;
  for (unsigned aid : allies) {
    const auto &a = c.world.creatures[aid];
    const auto &maint = c.maintenance.at(aid);
    if (a.ai.health < a.ai.maximumHealth || maint.status8d5 > 0 || maint.status114 > 0)
      ++hurtAllies;
    if (aid == v.actor)
      continue; // Self-Cure already evaluated above.
    if (readyNow(41) && inRangeCell(41, a.ai.position) && !a.block7c &&
        !hasPendingTargetedSpell(s, 41, aid)) {
      game::Pe32AiCureInput ci;
      ci.target = metricsOf(aid);
      ci.maxHealth = std::int32_t(a.ai.maximumHealth);
      ci.healing = std::int32_t(cureMag);
      ci.curePriority = (maint.status8d5 > 0u || maint.status114 > 0u);
      ci.threats = threatsForAlly(aid, 5u);
      ci.ctx = groupCtx;
      ci.cast = makeCastCommon(41u, cellChebyshev(wizard.ai.position, a.ai.position));
      const auto ev = game::pe32AiScoreCure(ci, aiSlots);
      if (ev.admissible)
        consider(41u, aid, a.ai.position, biased(ev.finalScore, defPref));
    }
  }

  // Exact PE32 0x00413940 hierarchical ally clustering + owner_campaign_summon_effects.cpp
  // for Totem of Life (69, 0x0045F1C2).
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
    const unsigned totemRad =
        (69u < s.spellMeta.size() && s.spellMeta[69u].radius > 0u) ? s.spellMeta[69u].radius : 6u;
    auto evalTotemOfLifeAt = [&](m::Cell pos) {
      if (!inRangeCell(69, pos) ||
          hasActiveEffectForSpell(s, 69, unsigned(owner), pos, 8u))
        return;
      std::int32_t healBenefit = 0;
      for (unsigned aid : allies) {
        const auto &a = c.world.creatures[aid];
        if (!withinRadius(a.ai.position, pos, totemRad))
          continue;
        const auto &maint = c.maintenance.at(aid);
        const bool isWiz = m::isWizardKind(a.ai.kind);
        if (a.ai.health < a.ai.maximumHealth) {
          const auto miss = std::int32_t(a.ai.maximumHealth - a.ai.health);
          healBenefit += isWiz ? miss : (miss / 2);
        }
        if (maint.status8d5 > 0u || maint.status114 > 0u)
          healBenefit += isWiz ? 20 : 10;
      }
      game::Pe32AiTotemInput ti;
      ti.kind = game::Pe32AiTotemSpellKind::totemOfLife;
      ti.regionalPlacement = false;
      ti.casterDanger = casterDanger;
      ti.totemHealingBenefit = healBenefit;
      ti.maxMana = std::int32_t(v.maximumMana);
      for (const auto &ef : s.effects) {
        if (!ef.active || !ef.extended ||
            !withinRadius(ef.extended->aim, pos, totemRad))
          continue;
        const bool alliedEf = isAllied(c, owner, int(ef.extended->owner));
        if (ef.spell == 92u) ti.overlapLorelei = true;
        else if (ef.spell == 70u && alliedEf) ti.overlapAlliedGuardian = true;
        else if (ef.spell == 70u && !alliedEf) ti.overlapEnemyGuardian = true;
        else if (ef.spell == 65u) ti.overlapPestilence = true;
      }
      ti.affectedAllies = collectMetricsNear(allies, pos, totemRad);
      ti.affectedEnemies = collectMetricsNear(enemies, pos, totemRad);
      ti.ctx = groupCtx;
      ti.cast = makeCastCommon(69u, cellChebyshev(wizard.ai.position, pos));
      const auto ev = game::pe32AiScoreTotemEffect(ti, aiSlots);
      if (ev.admissible)
        consider(69u, v.actor, pos, biased(ev.finalScore, defPref));
    };
    bool evaluatedCluster = false;
    for (const auto &cl : allyClusters) {
      const m::Cell pos{cl.centroid.x, cl.centroid.y, cl.centroid.z};
      if (inRangeCell(69, pos) &&
          !hasActiveEffectForSpell(s, 69, unsigned(owner), pos, 8u)) {
        evalTotemOfLifeAt(pos);
        evaluatedCluster = true;
      }
    }
    if (!evaluatedCluster)
      evalTotemOfLifeAt(wizard.ai.position);
  }

  // Exact PE32 Disenchant (43, owner_campaign_terrain_spells.cpp).
  if (readyNow(43)) {
    const unsigned disRad =
        (43u < s.spellMeta.size() && s.spellMeta[43u].radius > 0u) ? s.spellMeta[43u].radius : 4u;
    const unsigned disStr =
        (43u < s.spellMeta.size() && s.spellMeta[43u].strength > 0)
            ? unsigned(s.spellMeta[43u].strength)
            : 40u;
    auto evalDisenchantAt = [&](unsigned targetSlot, m::Cell aim,
                                std::optional<unsigned> primaryEnemy,
                                std::int32_t effectBonus) {
      if (!inRangeCell(43, aim))
        return;
      std::int32_t net = effectBonus;
      auto statusVal = [&](unsigned sid) -> std::int32_t {
        const auto &a = c.world.creatures[sid];
        const auto &am = c.maintenance.at(sid);
        const auto &ae = c.execution.at(sid);
        const auto mr = unsigned(std::max(0, metricsOf(sid).magicResist));
        const unsigned pct = game::pe32SpellResistChancePct(disStr, mr);
        std::int32_t val = 0;
        if (ae.mitigation90 > 0u) val += std::int32_t((pct * 30u) / 100u);
        if (am.timer94 > 0u) val += std::int32_t((pct * 25u) / 100u);
        if (am.status77c > 0u) val += std::int32_t((pct * 20u) / 100u);
        if (am.status821 > 0u || am.status8c5 > 0u) val += std::int32_t((pct * 20u) / 100u);
        if (a.specialVision > 0u) val += std::int32_t((pct * 20u) / 100u);
        if (am.status778 > 0u || am.status114 > 0u) val -= std::int32_t((pct * 20u) / 100u);
        return val;
      };
      for (unsigned eid : enemies) {
        const auto &e = c.world.creatures[eid];
        if (!withinRadius(e.ai.position, aim, disRad))
          continue;
        if (c.maintenance.at(eid).lifespan > 0)
          net += std::int32_t(e.ai.health);
        net += 2 * statusVal(eid);
      }
      for (unsigned aid : allies) {
        const auto &a = c.world.creatures[aid];
        if (!withinRadius(a.ai.position, aim, disRad))
          continue;
        if (c.maintenance.at(aid).lifespan > 0)
          net -= std::int32_t(a.ai.health);
        else
          net -= 2 * statusVal(aid);
      }
      game::Pe32AiAreaSpellInput ai;
      ai.caster = casterMetrics;
      if (primaryEnemy)
        ai.primaryTarget = metricsOf(*primaryEnemy);
      ai.netImpact = net;
      ai.contextAllies = wizardAreaAllies;
      ai.contextEnemies = enemyMetrics;
      ai.ctx = groupCtx;
      ai.cast = makeCastCommon(43u, cellChebyshev(wizard.ai.position, aim));
      const auto ev = game::pe32AiScoreTerrainSpell(false, ai, aiSlots);
      if (ev.admissible)
        consider(43u, targetSlot, aim, biased(ev.finalScore, defPref));
    };
    for (const auto &ef : s.effects) {
      if (!ef.active || !ef.extended || isAllied(c, owner, int(ef.extended->owner)))
        continue;
      if (ef.extended->kind == cs::NativeExtendedEffectKind::totem ||
          ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone ||
          ef.extended->kind == cs::NativeExtendedEffectKind::bombardment) {
        evalDisenchantAt(v.actor, ef.extended->aim, std::nullopt, 60);
      }
    }
    for (unsigned eid : enemies) {
      const auto &e = c.world.creatures[eid];
      const auto &em = c.maintenance.at(eid);
      const auto &ee = c.execution.at(eid);
      if (ee.mitigation90 > 0 || em.timer94 > 0 || em.status77c > 0 || em.lifespan > 0)
        evalDisenchantAt(eid, e.ai.position, eid, 0);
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
      const unsigned allyDist = cellChebyshev(wizard.ai.position, a.ai.position);
      const auto &allyMetrics = metricsOf(aid);
      const auto allyThreats = threatsForAlly(aid, 6u);
      const auto allyAreaAllies = collectMetricsNear(allies, a.ai.position, 8u);
      const auto allyAreaEnemies = collectMetricsNear(enemies, a.ai.position, 8u);
      const auto &effAreaEnemies =
          allyAreaEnemies.empty() ? enemyMetrics : allyAreaEnemies;

      auto makeAllyBuffInput = [&](unsigned spellId) {
        game::Pe32AiAllyBuffInput bi;
        bi.target = allyMetrics;
        bi.targetIsCaster = (aid == v.actor);
        bi.regionalDanger = dangerForActor(a);
        bi.threats = allyThreats;
        bi.areaAllies = allyAreaAllies;
        bi.areaEnemies = effAreaEnemies;
        bi.defenseRemainingRatio = ae.mitigation90 > 0u ? 0.5 : 0.0;
        bi.secondaryRemainingRatio = am.status821 > 0u ? 0.5 : 0.0;
        bi.attackTaskActive = (a.ai.engaged != 0u || a.ai.behavior == 3u || !allyThreats.empty());
        bi.ctx = groupCtx;
        bi.cast = makeCastCommon(spellId, allyDist);
        return bi;
      };

      if (readyNow(74) && ae.mitigation90 == 0 && inRangeCell(74, a.ai.position) &&
          !hasPendingTargetedSpell(s, 74, aid)) {
        const auto ev = game::pe32AiScoreIronSkin(makeAllyBuffInput(74u), aiSlots);
        if (ev.admissible)
          consider(74u, aid, a.ai.position, biased(ev.finalScore, defPref));
      }
      if (combatAlly && readyNow(42) && am.timer94 == 0 &&
          inRangeCell(42, a.ai.position) && !hasPendingTargetedSpell(s, 42, aid)) {
        const auto ev = game::pe32AiScoreBloodLust(makeAllyBuffInput(42u), aiSlots);
        if (ev.admissible)
          consider(42u, aid, a.ai.position, biased(ev.finalScore, offPref));
      }
      if (combatAlly && readyNow(82) && am.status77c == 0 &&
          inRangeCell(82, a.ai.position) && !hasPendingTargetedSpell(s, 82, aid)) {
        game::Pe32AiHasteInput hi;
        hi.isSelfMoveHaste = (aid == v.actor && wizard.ai.behavior == 2);
        hi.travelDistance =
            hi.isSelfMoveHaste
                ? std::int32_t(cellChebyshev(wizard.ai.position, wizard.destination))
                : std::int32_t(std::max<unsigned>(4u, closestEnemyDist == UINT32_MAX ? 6u : closestEnemyDist));
        hi.bonusCount = wizardPressured ? 1 : 0;
        hi.targetGroup = {allyMetrics};
        hi.enemyGroup = effAreaEnemies;
        hi.ctx = groupCtx;
        hi.cast = makeCastCommon(82u, allyDist);
        const auto ev = game::pe32AiScoreHaste(hi, aiSlots);
        if (ev.admissible)
          consider(82u, aid, a.ai.position, biased(ev.finalScore, defPref));
      }
      if (combatAlly && readyNow(83) && am.status821 == 0 &&
          inRangeCell(83, a.ai.position) && !hasPendingTargetedSpell(s, 83, aid)) {
        const auto ev = game::pe32AiScoreExcalibur(makeAllyBuffInput(83u), aiSlots);
        if (ev.admissible)
          consider(83u, aid, a.ai.position, biased(ev.finalScore, offPref));
      }
      if (readyNow(78) && am.status8c5 == 0 && inRangeCell(78, a.ai.position) &&
          !hasPendingTargetedSpell(s, 78, aid)) {
        const auto ev = game::pe32AiScoreScythianBow(makeAllyBuffInput(78u), aiSlots);
        if (ev.admissible)
          consider(78u, aid, a.ai.position, biased(ev.finalScore, defPref));
      }
      if (readyNow(84) && am.flight809 == 0 && inRangeCell(84, a.ai.position) &&
          !hasPendingTargetedSpell(s, 84, aid)) {
        const auto ev = game::pe32AiScoreOrnithopter(makeAllyBuffInput(84u), aiSlots);
        if (ev.admissible)
          consider(84u, aid, a.ai.position, biased(ev.finalScore, defPref));
      }
    }
  }

  // 4. Offensive Spells, Crowd Control, Lightning, AoE, Hazards, Totems, Terrain
  for (unsigned eid : enemies) {
    const auto &e = c.world.creatures[eid];
    const auto &em = c.maintenance.at(eid);
    const auto &ee = c.execution.at(eid);
    const auto &eMetrics = metricsOf(eid);
    const unsigned dist = cellChebyshev(wizard.ai.position, e.ai.position);
    const bool enemyWizard = m::isWizardKind(e.ai.kind);

    const auto nearEnemies = collectMetricsNear(enemies, e.ai.position, 4u);
    const auto nearAllies = collectMetricsNear(allies, e.ai.position, 4u);

    // Control / Debuffs (54 Subversion, 46 Gorgon Stare, 44 Earthbind, 80 Levitate, 50 Lure)
    if (!enemyWizard && readyNow(54) && inRangeCell(54, e.ai.position) &&
        !hasPendingTargetedSpell(s, 54, eid) &&
        ownedCombatCount < v.spellbook.controlLimit) {
      const auto &subvThreats = threatMetrics.empty() ? enemyMetrics : threatMetrics;
      const auto prof = scoreCreatureProfile(eMetrics, 0.0, subvThreats);
      game::Pe32AiTargetDebuffInput di;
      di.caster = casterMetrics;
      di.target = eMetrics;
      di.distance = std::int32_t(dist);
      di.areaAllies = wizardAreaAllies;
      di.areaEnemies = enemyMetrics;
      di.creatureProfileScore = prof.finalScore;
      di.spellStrength = (54u < s.spellMeta.size() && s.spellMeta[54u].strength > 0)
                             ? s.spellMeta[54u].strength
                             : 30;
      di.statusBonusValue =
          (ee.mitigation90 > 0u ? 20 : 0) + (em.timer94 > 0u ? 15 : 0);
      di.maxMana = std::int32_t(v.maximumMana);
      di.ctx = groupCtx;
      di.cast = makeCastCommon(54u, dist);
      const auto ev = game::pe32AiScoreSubversion(di, aiSlots);
      if (ev.admissible)
        consider(54u, eid, e.ai.position, biased(ev.finalScore, offPref));
    }
    if (!enemyWizard && readyNow(46) && em.status114 == 0 &&
        inRangeCell(46, e.ai.position) && !hasPendingTargetedSpell(s, 46, eid)) {
      const std::int32_t gorgonDmg =
          (46u < s.spells.size() && s.spells[46u].magnitude > 0)
              ? s.spells[46u].magnitude
              : 25;
      game::Pe32AiTargetDebuffInput di;
      di.caster = casterMetrics;
      di.target = eMetrics;
      di.distance = std::int32_t(dist);
      di.expectedDamage = gorgonDmg;
      di.areaEnemies = enemyMetrics;
      di.ctx = groupCtx;
      di.cast = makeCastCommon(46u, dist);
      const auto ev = game::pe32AiScoreGorgonStare(di, aiSlots);
      if (ev.admissible)
        consider(46u, eid, e.ai.position, biased(ev.finalScore, offPref));
    }
    if (readyNow(44) && (e.flag104 || e.ai.flying || em.status819 > 0) &&
        inRangeCell(44, e.ai.position) && !hasPendingTargetedSpell(s, 44, eid)) {
      // Exact height drop damage estimate (tiles above ground z=2, ~15 dmg/tile above 2).
      const std::int32_t dropTiles = std::max<std::int32_t>(0, e.ai.position.z - 2);
      const std::int32_t dropDmg = dropTiles > 1 ? dropTiles * 15 : 0;
      game::Pe32AiTargetDebuffInput di;
      di.caster = casterMetrics;
      di.target = eMetrics;
      di.distance = std::int32_t(dist);
      di.targetAirborne = (dropTiles > 0 || em.status819 > 0);
      di.expectedDamage = dropDmg;
      di.areaEnemies = enemyMetrics;
      di.ctx = groupCtx;
      di.cast = makeCastCommon(44u, dist);
      const auto ev = game::pe32AiScoreEarthbind(di, aiSlots);
      if (ev.admissible)
        consider(44u, eid, e.ai.position, biased(ev.finalScore, offPref));
    }
    if (!enemyWizard && readyNow(80) && em.status819 == 0 && !e.block723 &&
        inRangeCell(80, e.ai.position) && !hasPendingTargetedSpell(s, 80, eid)) {
      game::Pe32AiTargetDebuffInput di;
      di.caster = casterMetrics;
      di.target = eMetrics;
      di.distance = std::int32_t(dist);
      di.expectedDamage = 60; // Exact drop damage from z+6 lift
      di.pressured = wizardPressured;
      di.areaAllies = nearAllies;
      di.areaEnemies = nearEnemies;
      di.ctx = groupCtx;
      di.cast = makeCastCommon(80u, dist);
      const auto ev = game::pe32AiScoreLevitate(di, aiSlots);
      if (ev.admissible)
        consider(80u, eid, e.ai.position, biased(ev.finalScore, offPref));
    }
    if (!enemyWizard && readyNow(50) && em.status780 == 0 &&
        inRangeCell(50, e.ai.position) && !hasPendingTargetedSpell(s, 50, eid)) {
      game::Pe32AiTargetDebuffInput di;
      di.caster = casterMetrics;
      di.target = eMetrics;
      di.distance = std::int32_t(dist);
      di.pressured = wizardPressured;
      di.areaAllies = collectMetricsNear(allies, e.ai.position, 10u);
      di.areaEnemies = collectMetricsNear(enemies, e.ai.position, 10u);
      di.ctx = groupCtx;
      di.cast = makeCastCommon(50u, dist);
      const auto ev = game::pe32AiScoreLure(di, aiSlots);
      if (ev.admissible)
        consider(50u, eid, e.ai.position, biased(ev.finalScore, offPref));
    }

    // Chain Lightning (87, owner_campaign_bolts.cpp predictChain)
    if (readyNow(87) && inRangeCell(87, e.ai.position)) {
      const std::int32_t baseDmg =
          (87u < s.spells.size() && s.spells[87u].magnitude > 0)
              ? s.spells[87u].magnitude
              : 45;
      const std::int32_t decay = std::max<std::int32_t>(1, baseDmg / 4);
      const std::int32_t maxHops = std::min<std::int32_t>(baseDmg / decay, 8);
      std::vector<unsigned> seen{v.actor};
      std::optional<unsigned> cur = eid;
      std::int32_t power = baseDmg;
      std::int32_t netDmg = 0;
      std::int32_t wizHits = 0;
      std::int32_t affHits = 0;
      const std::int32_t cost87 =
          87u < s.admission.spells.size() ? std::int32_t(s.admission.spells[87u].cost) : 0;
      for (std::int32_t hop = 0; hop < maxHops && cur && power > 0; ++hop, power -= decay) {
        const auto &act = c.world.creatures[*cur];
        const bool isAlly = isAllied(c, owner, act.ai.owner);
        const bool isWiz = m::isWizardKind(act.ai.kind);
        std::int32_t dmg = power;
        if (*cur < c.execution.size() && c.execution[*cur].mitigation90 > 0u)
          dmg = (dmg * std::max<std::int32_t>(0, 100 - spellIronSkinPct)) / 100;
        const std::int32_t hp = std::int32_t(act.ai.health);
        if (isAlly) {
          netDmg -= (dmg < hp ? dmg : hp * 4);
        } else if (isWiz && dmg > 0) {
          ++wizHits;
          if ((effectiveManaFp8 >> 8) >= (hp / dmg) * cost87)
            ++affHits;
          netDmg += dmg;
        } else {
          netDmg += std::min(dmg, hp * 2);
        }
        seen.push_back(*cur);
        // Nearest unseen creature within bounce range 6 tiles.
        std::optional<unsigned> nextSlot;
        unsigned bestHopD = 7u;
        for (const auto &other : c.world.creatures) {
          if (!living(other) || !other.ai.visible[unsigned(owner)])
            continue;
          if (std::find(seen.begin(), seen.end(), other.ai.slot) != seen.end())
            continue;
          const unsigned hd = cellChebyshev(act.ai.position, other.ai.position);
          if (hd < bestHopD) {
            bestHopD = hd;
            nextSlot = other.ai.slot;
          }
        }
        cur = nextSlot;
      }
      game::Pe32AiBoltInput bi;
      bi.caster = casterMetrics;
      bi.target = eMetrics;
      bi.baseDamage = baseDmg;
      bi.netDamage = netDmg;
      bi.wizardHits = wizHits;
      bi.affordableHits = affHits;
      bi.protectionPct = spellIronSkinPct;
      bi.contextAllies = wizardAreaAllies;
      bi.contextEnemies = enemyMetrics;
      bi.ctx = groupCtx;
      bi.cast = makeCastCommon(87u, dist);
      const auto ev = game::pe32AiScoreChainLightning(bi, aiSlots);
      if (ev.admissible)
        consider(87u, eid, e.ai.position, biased(ev.finalScore, offPref));
    }

    // Lightning (72, owner_campaign_lightning.cpp)
    if (readyNow(72) && inRangeCell(72, e.ai.position)) {
      const std::int32_t baseDmg =
          (72u < s.spells.size() && s.spells[72u].magnitude > 0)
              ? s.spells[72u].magnitude
              : 40;
      game::Pe32AiBoltInput bi;
      bi.caster = casterMetrics;
      bi.target = eMetrics;
      bi.baseDamage = baseDmg;
      bi.protectionPct = spellIronSkinPct;
      bi.targetProtected = (ee.mitigation90 > 0u);
      bi.contextAllies = wizardAreaAllies;
      bi.contextEnemies = enemyMetrics;
      bi.ctx = groupCtx;
      bi.cast = makeCastCommon(72u, dist);
      const auto ev = game::pe32AiScoreLightning(bi, aiSlots);
      if (ev.admissible)
        consider(72u, eid, e.ai.position, biased(ev.finalScore, offPref));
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
      const std::int32_t baseDmg =
          (projSpell < s.spells.size() && s.spells[projSpell].magnitude > 0)
              ? s.spells[projSpell].magnitude
              : (projSpell == 73u ? 18 : 30);
      if (projSpell == 71u) {
        game::Pe32AiBoltInput bi;
        bi.caster = casterMetrics;
        bi.target = eMetrics;
        bi.baseDamage = baseDmg;
        bi.protectionPct = spellIronSkinPct;
        bi.contextAllies = wizardAreaAllies;
        bi.contextEnemies = enemyMetrics;
        bi.ctx = groupCtx;
        bi.cast = makeCastCommon(71u, dist);
        const auto ev = game::pe32AiScoreFireball(bi, aiSlots);
        if (ev.admissible)
          consider(71u, eid, e.ai.position, biased(ev.finalScore, offPref));
      } else if (projSpell == 73u) {
        game::Pe32AiBoltInput bi;
        bi.caster = casterMetrics;
        bi.target = eMetrics;
        bi.baseDamage = baseDmg;
        bi.netDamage = std::min(baseDmg, std::int32_t(e.ai.health * 2u));
        bi.wizardHits = enemyWizard ? 1 : 0;
        bi.contextAllies = wizardAreaAllies;
        bi.contextEnemies = enemyMetrics;
        bi.ctx = groupCtx;
        bi.cast = makeCastCommon(73u, dist);
        const auto ev = game::pe32AiScoreMagicSphere(bi, aiSlots);
        if (ev.admissible)
          consider(73u, eid, e.ai.position, biased(ev.finalScore, offPref));
      } else {
        // Super Fireball (62 / 89, owner_campaign_fire_spells.cpp + 0x0049f6e0/0x0049f7e0
        // 3D terrain-attenuated blast wave).
        const unsigned sfRad =
            (projSpell < s.spellMeta.size() && s.spellMeta[projSpell].radius > 0u)
                ? s.spellMeta[projSpell].radius
                : 4u;
        const std::int32_t falloff =
            std::max<std::int32_t>(1, baseDmg / std::int32_t(std::max(1u, sfRad)));
        const auto wave = propagateNativeBlastWave(
            c, profile, e.ai.position, baseDmg, falloff, false);
        const auto dims = c.world.dimensions;
        auto waveDmgAt = [&](m::Cell pos) -> std::int32_t {
          const int dx = game::pe32TorusSignedDelta(pos.x, e.ai.position.x, dims.x);
          const int dy = game::pe32TorusSignedDelta(pos.y, e.ai.position.y, dims.y);
          const int dz = pos.z - e.ai.position.z;
          if (std::abs(dx) <= 9 && std::abs(dy) <= 9 && std::abs(dz) <= 9)
            return wave.atOffset(dx, dy, dz);
          return 0;
        };
        std::int32_t netImpact = 0;
        for (unsigned oeid : enemies) {
          const auto &oe = c.world.creatures[oeid];
          if (cellChebyshev(oe.ai.position, e.ai.position) > sfRad)
            continue;
          const std::int32_t dmg = waveDmgAt(oe.ai.position);
          if (dmg <= 0)
            continue;
          const std::int32_t hp = std::int32_t(oe.ai.health);
          netImpact += (hp < dmg) ? (2 * hp) : dmg;
        }
        for (unsigned aid : allies) {
          const auto &a = c.world.creatures[aid];
          if (cellChebyshev(a.ai.position, e.ai.position) > sfRad)
            continue;
          const std::int32_t dmg = waveDmgAt(a.ai.position);
          if (dmg <= 0)
            continue;
          const std::int32_t hp = std::int32_t(a.ai.health);
          if (aid == v.actor) {
            netImpact -= dmg * ((hp / 2 <= dmg) ? 200 : 20);
          } else {
            netImpact -= (hp < dmg) ? (2 * hp) : dmg;
          }
        }
        game::Pe32AiAreaSpellInput ai;
        ai.caster = casterMetrics;
        ai.primaryTarget = eMetrics;
        ai.netImpact = netImpact;
        ai.contextAllies = wizardAreaAllies;
        ai.contextEnemies = enemyMetrics;
        ai.ctx = groupCtx;
        ai.cast = makeCastCommon(projSpell, dist);
        const auto ev = game::pe32AiScoreSuperFireball(ai, aiSlots);
        if (ev.admissible)
          consider(projSpell, eid, e.ai.position, biased(ev.finalScore, offPref));
      }
    }

    // Bombardment, Persistent AoE, Hazards, & Terrain-Modifying Spells
    // (33 Gooey Blob, 35 Tangle Vine, 68 Sloth are handled by dedicated PE32 brain1
    // spatial aimers 0x00414180 / 0x00412630 right below.)
    for (unsigned aoeSpell : {34u, 88u, 58u, 65u, 75u, 76u, 77u, 81u, 38u}) {
      if (!readyNow(aoeSpell) || !inRangeCell(aoeSpell, e.ai.position))
        continue;
      if (hasActiveEffectForSpell(s, aoeSpell, unsigned(owner), e.ai.position, 4u))
        continue;
      if (aoeSpell == 81u && enemyWizard)
        continue;
      const unsigned rad =
          (aoeSpell < s.spellMeta.size() && s.spellMeta[aoeSpell].radius > 0u)
              ? s.spellMeta[aoeSpell].radius
              : 4u;
      // Self-safety gate matching owner_campaign_bombardment / fire / pestilence / tornado:
      if ((aoeSpell == 34u || aoeSpell == 88u || aoeSpell == 58u ||
           aoeSpell == 65u || aoeSpell == 75u) &&
          withinRadius(wizard.ai.position, e.ai.position, rad + 1u)) {
        continue;
      }
      // Meteor Shower (34) filters affected enemies/allies through Chaos.exe
      // 0x004571c0 -> 0x0049f6e0/0x0049f7e0 3D blast-wave attenuation so allies
      // behind solid walls do not block casts and wall-shielded enemies are excluded.
      std::vector<game::Pe32AiCreatureMetrics> affEnemies;
      std::vector<game::Pe32AiCreatureMetrics> affAllies;
      if (aoeSpell == 34u) {
        const std::int32_t mDmg =
            (34u < s.spellMeta.size() && s.spellMeta[34u].damage > 0)
                ? s.spellMeta[34u].damage
                : 80;
        const auto wave =
            propagateNativeBlastWave(c, profile, e.ai.position, mDmg, 10, false);
        affEnemies = collectBlastExposedMetrics(enemies, e.ai.position, rad, wave);
        affAllies = collectBlastExposedMetrics(allies, e.ai.position, rad, wave);
      } else {
        affEnemies = collectMetricsNear(enemies, e.ai.position, rad);
        affAllies = collectMetricsNear(allies, e.ai.position, rad);
      }
      if (affEnemies.empty())
        continue;

      game::Pe32AiAreaSpellInput ai;
      ai.caster = casterMetrics;
      ai.primaryTarget = eMetrics;
      ai.distance = std::int32_t(dist);
      ai.pressured = wizardPressured;
      ai.knowsCure = v.learned[41u];
      ai.maxMana = std::int32_t(v.maximumMana);
      ai.affectedAllies = affAllies;
      ai.affectedEnemies = affEnemies;
      ai.contextAllies = wizardAreaAllies;
      ai.contextEnemies = enemyMetrics;
      ai.ctx = groupCtx;
      ai.cast = makeCastCommon(aoeSpell, dist);

      game::Pe32AiSpellEvalResult ev{};
      if (aoeSpell == 34u || aoeSpell == 88u) {
        const std::int32_t dmg =
            (aoeSpell < s.spells.size() && s.spells[aoeSpell].magnitude > 0)
                ? s.spells[aoeSpell].magnitude
                : 35;
        std::int32_t effNet = 0;
        for (const auto &ef : s.effects) {
          if (!ef.active || !ef.extended ||
              (ef.spell != 69u && ef.spell != 70u) ||
              !withinRadius(ef.extended->aim, e.ai.position, rad))
            continue;
          const std::int32_t wDmg = (3 * dmg) / 2;
          effNet += isAllied(c, owner, int(ef.extended->owner)) ? -wDmg : wDmg;
        }
        ai.netImpact = effNet;
        ev = game::pe32AiScoreBombardment(aoeSpell == 34u, ai, aiSlots);
      } else if (aoeSpell == 58u) {
        const std::int32_t fireVal =
            (58u < s.spells.size() && s.spells[58u].magnitude > 0)
                ? s.spells[58u].magnitude
                : 25;
        std::int32_t net = 0;
        std::int32_t wizHits = 0;
        for (const auto &ae : affEnemies) {
          net += fireVal;
          if (ae.isWizard) ++wizHits;
        }
        for (const auto &aa : affAllies) {
          (void)aa;
          net -= (3 * fireVal) / 2;
        }
        ai.netImpact = net;
        ai.wizardHits = wizHits;
        ev = game::pe32AiScoreFire(ai, aiSlots);
      } else if (aoeSpell == 65u) {
        ev = game::pe32AiScorePestilence(ai, aiSlots);
      } else if (aoeSpell == 81u) {
        const unsigned power =
            (81u < s.spellMeta.size() && s.spellMeta[81u].strength > 0)
                ? unsigned(s.spellMeta[81u].strength)
                : 40u;
        std::int32_t benefit = 0;
        for (const auto &ae : affEnemies) {
          if (ae.isWizard)
            continue;
          const unsigned pct =
              game::pe32SpellResistChancePct(power, unsigned(std::max(0, ae.magicResist)));
          benefit += std::int32_t((pct * unsigned(std::max(0, ae.health))) / 100u);
        }
        ai.netImpact = benefit;
        ev = game::pe32AiScoreJudgement(ai, aiSlots);
      } else if (aoeSpell == 38u) {
        const unsigned power =
            (38u < s.spellMeta.size() && s.spellMeta[38u].strength > 0)
                ? unsigned(s.spellMeta[38u].strength)
                : 40u;
        std::int32_t net = 0;
        for (const auto &ae : affEnemies) {
          if (ae.isWizard)
            continue;
          const unsigned pct =
              game::pe32SpellResistChancePct(power, unsigned(std::max(0, ae.magicResist)));
          net += std::int32_t((pct * unsigned(std::max(0, ae.health))) / 100u);
        }
        for (const auto &aa : affAllies) {
          if (aa.isWizard)
            continue;
          const unsigned pct =
              game::pe32SpellResistChancePct(power, unsigned(std::max(0, aa.magicResist)));
          net -= std::int32_t((pct * unsigned(std::max(0, aa.health))) / 100u);
        }
        ai.netImpact = net;
        ev = game::pe32AiScoreTerrainSpell(true, ai, aiSlots);
      } else if (aoeSpell == 76u) {
        ev = game::pe32AiScoreTerror(ai, aiSlots);
      } else if (aoeSpell == 77u) {
        ev = game::pe32AiScoreMagicMist(ai, aiSlots);
      } else if (aoeSpell == 75u) {
        ev = game::pe32AiScoreTornado(ai, aiSlots);
      }
      if (ev.admissible)
        consider(aoeSpell, eid, e.ai.position, biased(ev.finalScore, offPref));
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

    // 0x00414180: Gooey Blob (33) & Tangle Vine (35) chokepoint corridor scanner +
    // exact owner_campaign_entangling.cpp factor scoring.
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

        std::vector<game::Pe32AiCreatureMetrics> clMetrics;
        clMetrics.reserve(cl.members.size());
        for (unsigned mid : cl.members)
          clMetrics.push_back(metricsOf(mid));

        for (unsigned entSpell : {33u, 35u}) {
          if (!readyNow(entSpell) || !inRangeCell(entSpell, targetAim))
            continue;
          if (entSpell == 35u && wizardPressured)
            continue; // owner_campaign_entangling.cpp:159 Tangle Vine skips if pressured.
          if (alliesNearCell(targetAim, 3u) > 0u)
            continue;
          if (hasActiveEffectForSpell(s, entSpell, unsigned(owner), targetAim, 4u))
            continue;
          game::Pe32AiAreaSpellInput ai;
          ai.caster = casterMetrics;
          ai.affectedEnemies = clMetrics;
          ai.contextEnemies = enemyMetrics;
          ai.ctx = groupCtx;
          ai.cast = makeCastCommon(entSpell, cellChebyshev(wizard.ai.position, targetAim));
          const auto ev = game::pe32AiScoreEntangling(ai, aiSlots);
          if (ev.admissible)
            consider(entSpell, cl.members.front(), targetAim,
                     biased(ev.finalScore, offPref));
        }
      }
    }

    // 0x00412630: Sloth (68) exact +-60 deg 3D forward-cone AoE target collector +
    // exact owner_campaign_ground_effects.cpp factor scoring.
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
        std::vector<game::Pe32AiCreatureMetrics> hitEnemyMetrics;
        hitEnemyMetrics.reserve(hitEnemies.size());
        for (unsigned sid : hitEnemies)
          hitEnemyMetrics.push_back(metricsOf(sid));
        std::vector<game::Pe32AiCreatureMetrics> hitAllyMetrics;
        hitAllyMetrics.reserve(hitAllies.size());
        for (unsigned sid : hitAllies)
          hitAllyMetrics.push_back(metricsOf(sid));

        const unsigned dist = cellChebyshev(wizard.ai.position, e.ai.position);
        game::Pe32AiAreaSpellInput ai;
        ai.caster = casterMetrics;
        ai.distance = std::int32_t(dist);
        ai.pressured = wizardPressured;
        ai.affectedAllies = std::move(hitAllyMetrics);
        ai.affectedEnemies = std::move(hitEnemyMetrics);
        ai.contextAllies = wizardAreaAllies;
        ai.contextEnemies = enemyMetrics;
        ai.ctx = groupCtx;
        ai.cast = makeCastCommon(68u, dist);
        const auto ev = game::pe32AiScoreSloth(ai, aiSlots);
        if (ev.admissible)
          consider(68u, eid, e.ai.position, biased(ev.finalScore, offPref));
      }
    }

    // 0x00413940: Guardian (70), Totem of Fear (91), Lorelei (92) cluster centroid placement +
    // exact owner_campaign_summon_effects.cpp factor scoring.
    const bool hasLoreleiFollowup =
        v.learned[34u] || v.learned[58u] || v.learned[62u] ||
        v.learned[75u] || v.learned[88u];
    for (unsigned totemSpell : {70u, 91u, 92u}) {
      if (!readyNow(totemSpell))
        continue;
      const unsigned tRad =
          (totemSpell < s.spellMeta.size() && s.spellMeta[totemSpell].radius > 0u)
              ? s.spellMeta[totemSpell].radius
              : 6u;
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
        if (totemSpell == 92u && withinRadius(wizard.ai.position, placeCell, tRad))
          continue; // owner_campaign_summon_effects.cpp:251 Lorelei avoids caster radius.
        if (hasActiveEffectForSpell(s, totemSpell, unsigned(owner), placeCell, 6u))
          continue;
        game::Pe32AiTotemInput ti;
        ti.kind = static_cast<game::Pe32AiTotemSpellKind>(totemSpell);
        ti.regionalPlacement = true;
        ti.casterDanger = casterDanger;
        ti.maxMana = std::int32_t(v.maximumMana);
        ti.hasFollowupSpell = hasLoreleiFollowup;
        ti.pressured = wizardPressured;
        for (const auto &ef : s.effects) {
          if (!ef.active || !ef.extended ||
              !withinRadius(ef.extended->aim, placeCell, tRad))
            continue;
          const bool alliedEf = isAllied(c, owner, int(ef.extended->owner));
          if (ef.spell == 92u) ti.overlapLorelei = true;
          else if (ef.spell == 70u && alliedEf) ti.overlapAlliedGuardian = true;
          else if (ef.spell == 70u && !alliedEf) ti.overlapEnemyGuardian = true;
          else if (ef.spell == 65u) ti.overlapPestilence = true;
        }
        ti.affectedAllies = collectMetricsNear(allies, placeCell, tRad);
        ti.affectedEnemies = collectMetricsNear(enemies, placeCell, tRad);
        ti.ctx = groupCtx;
        ti.cast = makeCastCommon(totemSpell, cellChebyshev(wizard.ai.position, placeCell));
        const auto ev = game::pe32AiScoreTotemEffect(ti, aiSlots);
        if (ev.admissible)
          consider(totemSpell, v.actor, placeCell, biased(ev.finalScore, defPref));
      }
    }
  }

  // 5. Sacrifice Spells (79 Lucifer's Farewell, 90 Creature Explode, 60 Unsummon)
  if ((readyNow(79) || readyNow(90)) && !enemies.empty()) {
    for (unsigned sacSpell : {79u, 90u}) {
      if (!readyNow(sacSpell))
        continue;
      const unsigned blastRad =
          (sacSpell < s.spellMeta.size() && s.spellMeta[sacSpell].radius > 0u)
              ? s.spellMeta[sacSpell].radius
              : 3u;
      const std::int32_t baseDmg =
          (sacSpell < s.spells.size() && s.spells[sacSpell].magnitude > 0)
              ? s.spells[sacSpell].magnitude
              : (sacSpell == 90u ? 60 : 50);
      for (unsigned aid : allies) {
        const auto &a = c.world.creatures[aid];
        if (m::isWizardKind(a.ai.kind) || a.ai.owner != owner ||
            !inRangeCell(sacSpell, a.ai.position))
          continue;
        const auto wave =
            propagateNativeBlastWave(c, profile, a.ai.position, baseDmg, 10, false);
        const auto colEnemies =
            collectBlastExposedMetrics(enemies, a.ai.position, blastRad, wave);
        if (colEnemies.empty())
          continue;
        game::Pe32AiLucifersFarewellInput li;
        li.target = metricsOf(aid);
        li.baseDamage = baseDmg;
        li.healthScale = 1;
        li.ironSkinPct = spellIronSkinPct;
        li.collateralEnemies = colEnemies;
        li.collateralAllies =
            collectBlastExposedMetrics(allies, a.ai.position, blastRad, wave, aid);
        li.threats = threatsForAlly(aid, 5u);
        li.ctx = groupCtx;
        li.cast = makeCastCommon(sacSpell, cellChebyshev(wizard.ai.position, a.ai.position));
        const auto ev = game::pe32AiScoreLucifersFarewell(li, aiSlots);
        if (ev.admissible)
          consider(sacSpell, aid, a.ai.position, biased(ev.finalScore, offPref));
      }
    }
  }
  if (readyNow(60) && ownedCombatCount >= 2 &&
      (effectiveManaFp8 >> 8) * 2 < int(v.maximumMana)) {
    for (unsigned aid : allies) {
      const auto &a = c.world.creatures[aid];
      if (m::isWizardKind(a.ai.kind) || a.ai.owner != owner || a.block7c)
        continue;
      const auto &ae = c.execution.at(aid);
      if (ae.mitigation90 > 0u)
        continue;
      game::Pe32AiUnsummonInput ui;
      ui.maxMana = std::int32_t(v.maximumMana);
      ui.casterDanger = casterDanger;
      ui.targetDistance = std::int32_t(cellChebyshev(wizard.ai.position, a.ai.position));
      ui.targetHoldingOrIdle = (a.ai.behavior == 0u || a.ai.behavior == 6u);
      ui.ownedGroup = friendlyMetrics;
      ui.enemyGroup = enemyMetrics;
      ui.ctx = groupCtx;
      ui.cast = makeCastCommon(60u, cellChebyshev(wizard.ai.position, a.ai.position));
      const auto ev = game::pe32AiScoreUnsummon(ui, aiSlots);
      if (ev.admissible)
        consider(60u, aid, a.ai.position, float(ev.finalScore));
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
          consider(bestSp, v.actor, wizard.ai.position, bestSpScore, 0);
        }
      }
      // Exact PE32 Kind-26 Raise Dead (0x004496E4 / 0x00449B9F -> 0x0040F1B0, w=55)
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
        if (rdSp) {
          const double summonBase = game::pe32AiComputeSummonBaseScore(
              friendlyMetrics, enemyMetrics, undeadMask, aiSlots, strengthMods);
          const auto prof = scoreCreatureProfile(
              buildSpeciesCandidateMetrics(*rdSp, true), summonBase, threatMetrics);
          const double castVal =
              applySpellCastCostAndPrior(prof.finalScore, 55.0, 52u, rdDist);
          consider(52u, v.actor, rdAim, float(castVal));
        }
      }
      // Exact PE32 Kind-57 Illusion (owner_campaign_actor_utility.cpp:74..89 -> 0x0040F1B0):
      // compare all eligible non-wizard allies in range and clone the strongest combat ally.
      if (!enemies.empty() && readyNow(86) && allies.size() >= 2) {
        const double summonBase = game::pe32AiComputeSummonBaseScore(
            friendlyMetrics, enemyMetrics, undeadMask, aiSlots, strengthMods);
        const auto &illThreats = threatMetrics.empty() ? enemyMetrics : threatMetrics;
        for (unsigned aid : allies) {
          const auto &a = c.world.creatures[aid];
          if (m::isWizardKind(a.ai.kind) || !inRangeCell(86, a.ai.position))
            continue;
          const unsigned dist = cellChebyshev(wizard.ai.position, a.ai.position);
          const auto prof = scoreCreatureProfile(metricsOf(aid), summonBase, illThreats);
          game::Pe32AiIllusionInput ii;
          ii.creatureProfileScore = prof.finalScore;
          ii.ownedGroup = friendlyMetrics;
          ii.enemyGroup = enemyMetrics;
          ii.ctx = groupCtx;
          ii.cast = makeCastCommon(86u, dist);
          const auto ev = game::pe32AiScoreIllusion(ii, aiSlots);
          if (ev.admissible)
            consider(86u, aid, a.ai.position, float(ev.finalScore));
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
