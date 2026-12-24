#include "wizards_internal.hpp"
#include "spell_catalog.hpp"
#include "strategic_ai.hpp"
#include "species.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_summon.hpp"
#include "../../reconstruction/creature-ai/wizard_spell_control.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_wizards.hpp"
#include <algorithm>
#include <climits>

namespace mnm::encounter::detail {

int WizardFrame::measureSpellAnimationFrames(unsigned asset, unsigned seq,
                                             const char *label) const {
  r::NoCdAnimationController player(sequence(asset, seq));
  player.start();
  unsigned frames = 0;
  do {
    need(frames < 65536, label);
    ++frames;
  } while (player.tick() == 0);
  return int(frames) + 5;
}

void WizardFrame::installSelectedPlan(cs::NativeWizardController &v,
                                      cs::NativeWizardPlan p, int life,
                                      float score, bool weighted) {
  auto &serial = !s.mixed ? s.nextSerial
                          : c.native.ownerSources
                                ? c.native.ownerSources->nextSerial
                                : c.native.ownerPlanner->nextSerial;
  const auto installed =
      m::installOwnerTask(serial, int(s.tick), life, score, weighted, {});
  if (s.mixed)
    increment(s.nextSerial);
  p.serial = installed.serial;
  p.started = unsigned(installed.task.started);
  p.expires = unsigned(installed.task.expires);
  if (!cs::isSummonSpell(p.spell))
    p.summonWait = 0;
  v.active = p;
}

void WizardFrame::finishWizardSelection(cs::NativeWizardController &v) {
  v.best.reset();
  v.candidate.reset();
  v.cursor = 0;
  v.selection = {};
  v.nextThink = s.tick + aiThinkDelay(c.world.creatures.at(v.actor).ai.owner);
}

void WizardFrame::competeWithStrategicDefense(
    cs::NativeWizardController &v, std::optional<cs::NativeWizardPlan> &chosen) {
  const auto &wizard = c.world.creatures.at(v.actor);
  bool hasOwnedSquad = false;
  for (const auto &other : c.world.creatures) {
    if (other.ai.slot != v.actor && living(other) &&
        other.ai.owner == wizard.ai.owner && !m::isWizardKind(other.ai.kind)) {
      hasOwnedSquad = true;
      break;
    }
  }
  const auto bestDefense = evaluateBestWizardStrategicDefense(
      c, profile, v.actor, !chosen.has_value() && !hasOwnedSquad);
  unsigned activeDefKind = 0u;
  float activeDefScore = -1.0f;
  const bool hasActiveDef = hasActiveWizardStrategicDefense(
      c, v.actor, &activeDefKind, &activeDefScore);
  if (bestDefense && bestDefense->kind == 13u && bestDefense->emergency) {
    // Emergency Kind 13 AoE hazard escape: only an immediate in-place
    // survival spell (Teleport / Cure / Iron Skin / Invisibility) with
    // equal or higher score may cast before escaping the hazard.
    const bool inPlaceSurvival =
        chosen && chosen->stand == wizard.ai.position &&
        (chosen->spell == 55u || chosen->spell == 41u ||
         chosen->spell == 74u || chosen->spell == 85u) &&
        std::clamp(chosen->score, -1.0f, 1.0f) >= bestDefense->score;
    if (!inPlaceSurvival) {
      (void)installWizardStrategicDefense(c, profile, commands, v.actor,
                                          *bestDefense);
      chosen.reset();
    }
  } else if (chosen && !(chosen->stand == wizard.ai.position)) {
    // Walk-to-stand spell competes directly for the wizard's movement
    // against Kind 10 EvadeDetection / Kind 12 Retreat / Kind 13 defense.
    const float spellScore = std::clamp(chosen->score, -1.0f, 1.0f);
    if (bestDefense && bestDefense->score > spellScore) {
      (void)installWizardStrategicDefense(c, profile, commands, v.actor,
                                          *bestDefense);
      chosen.reset();
    } else if (hasActiveDef && activeDefScore >= spellScore) {
      chosen.reset();
    } else if (hasActiveDef) {
      // Higher-scoring brain1 stand-walk supersedes lower-priority defense
      // so the wizard walks cleanly to p.stand without destination fighting.
      cancelWizardStrategicDefense(c, v.actor);
    }
  } else if (!chosen && bestDefense) {
    (void)installWizardStrategicDefense(c, profile, commands, v.actor,
                                        *bestDefense);
  }
}

int WizardFrame::computeFullTacticalPlanLifetime(
    const cs::NativeWizardController &v, const cs::NativeWizardPlan &p) {
  // Match exact PE32 Chaos.exe brain1 spell task lifetimes so bosses pace
  // casts realistically (~20-37 ticks) rather than dumping mana every 2-3 ticks.
  auto cureAnimFrames = [&](unsigned asset, unsigned seq) -> int {
    if (asset < profile.native.animation.size() &&
        seq + 1u < profile.native.animation[asset].starts.size()) {
      return measureSpellAnimationFrames(asset, seq,
                                         "wizard spell animation duration");
    }
    return 36;
  };
  if (cs::isSummonSpell(p.spell) && p.spell != 22u)
    return m::campaignSummonLifetime({p.spell, p.summonWait}, s.random);
  if (p.spell == 22u) {
    // Exact owner_campaign_scout_raise.cpp:189 installCampaignSpyingEyeLifetime: wait + 30.
    return std::max(0, p.summonWait) + 30;
  }
  if (p.spell == 41u)
    return cureAnimFrames(s.cureAsset, s.cureSequence) + std::max(0, p.summonWait);
  if (p.spell == 42u) {
    return cureAnimFrames(s.bloodLustAsset, s.bloodLustSequence) +
           std::max(0, p.summonWait);
  }
  if (p.spell == 55u) {
    // owner_campaign_teleport.cpp installCampaignTeleportLifetime: wait + 25.
    return std::max(1, p.summonWait) + 25;
  }
  if (p.spell == 85u) {
    // owner_campaign_status.cpp installCampaignStatusLifetime (~32 ticks).
    return std::max(0, p.summonWait) + 32;
  }
  if (p.spell == 82u) {
    // Exact Kind-54 Group Haste (owner_campaign_group_haste.cpp:139):
    // use 10-tick inter-cast cooldown when another moving unhurried ally is in range,
    // else single-target Kind-53 enchant lifetime (~20 ticks).
    bool moreMovingUnhurried = false;
    const auto &wizRef = c.world.creatures.at(v.actor);
    const unsigned hRng = unsigned(std::max(1, s.spells.at(82u).range));
    for (unsigned oid = 0; oid < c.world.creatures.size(); ++oid) {
      if (oid == p.target)
        continue;
      const auto &other = c.world.creatures[oid];
      if (!living(other) || other.ai.owner != wizRef.ai.owner ||
          other.ai.behavior != 2u || other.block7c)
        continue;
      if (oid < c.maintenance.size() && c.maintenance[oid].status778 == 0u &&
          unsigned(m::creatureDistance(wizRef.ai.position, other.ai.position,
                                       c.world.dimensions)) <= hRng * 2u) {
        moreMovingUnhurried = true;
        break;
      }
    }
    return std::max(0, p.summonWait) + (moreMovingUnhurried ? 10 : 20);
  }
  if (p.spell == 74u || p.spell == 78u || p.spell == 83u || p.spell == 84u) {
    // owner_campaign_enchant.cpp installCampaignEnchantLifetime (~20 ticks).
    return std::max(0, p.summonWait) + 20;
  }
  if (p.spell == 69u || p.spell == 70u || p.spell == 91u || p.spell == 92u) {
    // owner_campaign_summon_effects.cpp / totems (~36 ticks, matches Wine Gurgurant).
    return std::max(0, p.summonWait) + 36;
  }
  if (p.spell == 34u || p.spell == 88u) {
    // owner_campaign_bombardment.cpp (~20 ticks).
    return std::max(0, p.summonWait) + 20;
  }
  if (p.spell == 62u || p.spell == 71u || p.spell == 72u || p.spell == 73u ||
      p.spell == 87u || p.spell == 89u) {
    const int dur = p.spell < s.spells.size() ? int(s.spells[p.spell].duration) : 16;
    return std::max(18, dur / 2 + 12) + std::max(0, p.summonWait);
  }
  // Area / hazard / control / terrain / utility spells (owner_campaign_area.cpp: wait + 30).
  return std::max(0, p.summonWait) + 30;
}

void WizardFrame::queueStandWalkAndResume(cs::NativeWizardController &v,
                                          const cs::NativeWizardPlan &p,
                                          int &life) {
  auto &wizard = c.world.creatures.at(v.actor);
  // Exact PE32 brain1 installCampaign*Lifetime (owner_campaign_bolts.cpp,
  // owner_campaign_wizard.cpp, owner_campaign_area.cpp): snapshot prior order,
  // moveToStand, and queue prior order restoration in execution.orders (CMD1-persisted)
  // using the exact non-cycling two-leg queue [standLeg, resume] (queuedFlag = 0).
  life = std::max(life, std::max(1, p.summonWait) + 40);
  const bool wasMoving = wizard.ai.behavior == 2u &&
                         !(wizard.destination == wizard.ai.position) &&
                         !(wizard.destination == p.stand);
  const m::Cell prevDest = wizard.destination;
  const bool wasAttacking =
      wizard.ai.behavior == 3u && wizard.ai.target >= 0;
  const int prevTarget = wizard.ai.target;
  commands.move(wizard, p.stand);
  if ((wasMoving || wasAttacking) && v.actor < c.execution.size()) {
    auto &exec = c.execution[v.actor];
    if (exec.orders.empty()) {
      m::CreatureOrder standLeg;
      standLeg.kind = 2u;
      standLeg.serial = exec.nextOrderSerial++;
      standLeg.destination = p.stand;
      standLeg.referenceDestination = p.stand;
      m::CreatureOrder resume;
      resume.kind = wasMoving ? 2u : 3u;
      resume.serial = exec.nextOrderSerial++;
      if (wasMoving) {
        resume.destination = prevDest;
        resume.referenceDestination = prevDest;
      } else {
        resume.target = prevTarget;
      }
      exec.orders.push_back(standLeg);
      exec.orders.push_back(resume);
      exec.orderCursor = standLeg.serial;
      exec.queuedCount = 2u;
      exec.queuedFlag = 0u;
    }
  }
}

void WizardFrame::selectFullTacticalWizardPlan(cs::NativeWizardController &v,
                                               int &budget) {
  if (budget <= 0)
    return;
  int brainCostUnits = 0;
  auto chosen = selectFullWizardTacticalPlan(
      c, profile, v,
      [&](unsigned a, unsigned sp, unsigned cnt) { return wait(a, sp, cnt); },
      [&](unsigned src, unsigned tgt) { return clearShot(src, tgt); },
      &brainCostUnits);
  // Exact Chaos.exe Brain 1 multi-tick notional planning budget:
  // chaos.cfg AI_timelimit = 30 -> 15 for Brain 1 (0x0046b5e3) -> 7 planning units/tick
  // (0x00415c40). When a wizard's Brain 1 sweep consumes >= 7 planning units, the owner
  // brain retains the wizard on pendingRoots for 1 + brainCostUnits / 7 ticks before
  // installing the winning task.
  const auto &selWizard = c.world.creatures.at(v.actor);
  const bool pe32Brain1Budget =
      s.economy.originalRules && c.native.ownerSources.has_value() &&
      s.controllers.size() > 1u && selWizard.ai.owner >= 0 &&
      selWizard.ai.owner < 8 && !c.world.human.at(unsigned(selWizard.ai.owner));
  if (pe32Brain1Budget && brainCostUnits >= 7) {
    const int maxRetainTicks =
        std::max(1, int(std::min<std::size_t>(c.world.creatures.size(), 8u)));
    const int requiredTicks =
        std::clamp(1 + brainCostUnits / 7, 1, maxRetainTicks);
    if (int(v.cursor) + 1 < requiredTicks) {
      ++v.cursor;
      budget = 0;
      return;
    }
  }
  --budget;
  increment(s.decisions);
  if (s.strategic.enabled)
    competeWithStrategicDefense(v, chosen);
  if (chosen) {
    auto p = *chosen;
    int life = computeFullTacticalPlanLifetime(v, p);
    if (!(p.stand == c.world.creatures.at(v.actor).ai.position))
      queueStandWalkAndResume(v, p, life);
    p.score = std::clamp(p.score, -1.0f, 1.0f);
    installSelectedPlan(v, p, life, p.score, false);
  }
  finishWizardSelection(v);
}

std::optional<cs::NativeWizardPlan> WizardFrame::evaluateLegacyDynamicSummon(
    const cs::NativeWizardController &v, const m::AutonomousCreature &wizard,
    cs::NativeWizardPlan base) {
  unsigned population = 0, enemies = 0, freeSlots = 0;
  for (const auto &member : c.world.creatures) {
    if (member.ai.owner == wizard.ai.owner && isCombatCreature(member.ai.type))
      population += living(member);
    else if (member.ai.owner != wizard.ai.owner && living(member))
      ++enemies;
    if (cs::nativeWorldSummonAvailable(c, member.ai.slot))
      ++freeSlots;
  }
  if (!enemies || !freeSlots || population >= 4u)
    return std::nullopt;
  std::vector<unsigned> learnedSpecies;
  for (unsigned sp : allCreatureSpecies()) {
    if (v.learned[sp] && profile.dynamicSpecies.count(sp) != 0)
      learnedSpecies.push_back(sp);
  }
  if (learnedSpecies.empty())
    return std::nullopt;
  const unsigned start = (s.summons + v.actor) % unsigned(learnedSpecies.size());
  unsigned chosen = 0;
  int bestWait = INT_MAX;
  for (unsigned k = 0; k < learnedSpecies.size(); ++k) {
    const unsigned candidate = learnedSpecies[(start + k) % learnedSpecies.size()];
    const int w = wait(v.actor, candidate, 1);
    if (w < bestWait) {
      bestWait = w;
      chosen = candidate;
      if (w == 0)
        break;
    }
  }
  if (!chosen || bestWait == INT_MAX)
    return std::nullopt;
  base.spell = chosen;
  base.score = .8f;
  if (s.mixed)
    base.summonWait = bestWait;
  return base;
}

std::optional<cs::NativeWizardPlan> WizardFrame::evaluateLegacyClassicSummon(
    const m::AutonomousCreature &wizard, cs::NativeWizardPlan base,
    bool canFaun, int ready, int faunReady) const {
  unsigned population = 0, enemies = 0, freeCroc = 0, freeFaun = 0;
  for (const auto &member : c.world.creatures) {
    if (member.ai.owner == wizard.ai.owner && isCombatCreature(member.ai.type)) {
      population += living(member);
      if (cs::nativeWorldSummonAvailable(c, member.ai.slot)) {
        if (member.ai.type == 17)
          ++freeCroc;
        else if (member.ai.type == 19)
          ++freeFaun;
      }
    } else if (living(member))
      ++enemies;
  }
  const unsigned cap = canFaun ? 4u : 3u;
  if (!enemies || population >= cap)
    return std::nullopt;
  const bool pickCroc = freeCroc && ready != INT_MAX;
  const bool pickFaun = canFaun && freeFaun && faunReady != INT_MAX;
  if (!pickCroc && !pickFaun)
    return std::nullopt;
  if (pickFaun && (!pickCroc || (faunReady < ready))) {
    base.spell = 19;
    base.score = .78f;
    if (s.mixed)
      base.summonWait = faunReady;
  } else {
    base.spell = 17;
    base.score = .8f;
    if (s.mixed)
      base.summonWait = ready;
  }
  return base;
}

std::optional<float> WizardFrame::evaluateLegacyWizardCandidate(
    cs::NativeWizardController &v, unsigned family, int &remaining) {
  if (family == 0) {
    if (v.cursor++)
      return std::nullopt;
    return -1.f;
  }
  if (s.mixed && family == cs::MixedHostile)
    return std::nullopt;
  const unsigned cure = s.mixed ? unsigned(cs::MixedCure) : 1u;
  const unsigned sphere = s.mixed ? unsigned(cs::MixedSphere) : 2u;
  const unsigned spell = family == cure ? 41 : family == sphere ? 73 : 17;
  const bool dynamicSummon =
      family != cure && family != sphere && !profile.dynamicSpecies.empty();
  const bool canBloodLust = family == cure && v.learned[42] && wait(v.actor, 42, 1) == 0;
  const bool canFaun = family != cure && family != sphere && !dynamicSummon && v.learned[19];
  if (!dynamicSummon && !v.learned[spell] && !canBloodLust && !canFaun)
    return std::nullopt;
  const int ready = (!dynamicSummon && v.learned[spell]) ? wait(v.actor, spell, 1) : INT_MAX;
  const int faunReady = canFaun ? wait(v.actor, 19, 1) : INT_MAX;
  if (!dynamicSummon && ready == INT_MAX && !canBloodLust && faunReady == INT_MAX)
    return std::nullopt;
  while (remaining > 0 && v.cursor < c.world.creatures.size()) {
    const unsigned id = v.cursor++;
    --remaining;
    const auto &a = c.world.creatures.at(id);
    const auto &wizard = c.world.creatures.at(v.actor);
    if (!living(a))
      continue;
    const bool allied = c.world.relation.at(unsigned(wizard.ai.owner))
                            .at(unsigned(a.ai.owner)) != 0;
    cs::NativeWizardPlan p;
    p.spell = spell;
    p.target = id;
    p.stand = wizard.ai.position;
    p.aim = a.ai.position;
    if (spell == 41) {
      const bool undeadTarget = profile.native.types.at(a.ai.type).isUndead;
      const bool needsCure = ready != INT_MAX && allied && !undeadTarget && !a.block7c &&
          a.ai.health < a.ai.maximumHealth &&
          (a.ai.health < a.ai.maximumHealth / 2 ||
           a.ai.maximumHealth - a.ai.health >= unsigned(s.spells[41].magnitude));
      if (needsCure) {
        p.score =
            m::isWizardKind(a.ai.kind) && a.ai.health < a.ai.maximumHealth / 2
                ? 1.f
                : std::min(.95f, float(a.ai.maximumHealth - a.ai.health) /
                                     float(a.ai.maximumHealth));
      } else if (canBloodLust && allied && isCombatCreature(a.ai.type) &&
                 !a.block7c && !c.maintenance.at(id).timer94 &&
                 !hasPendingBloodLust(id) && inRange(v.actor, 42, id)) {
        p.spell = 42;
        p.score = .72f;
      } else {
        continue;
      }
    } else if (spell == 73) {
      if (allied || !clearShot(v.actor, id))
        continue;
      p.score = .45f + .25f / (1.f + float(distance(v.actor, id)));
    } else if (dynamicSummon) {
      if (id != v.actor)
        continue;
      const auto plan = evaluateLegacyDynamicSummon(v, wizard, p);
      if (!plan)
        continue;
      p = *plan;
    } else {
      if (id != v.actor)
        continue;
      const auto plan =
          evaluateLegacyClassicSummon(wizard, p, canFaun, ready, faunReady);
      if (!plan)
        continue;
      p = *plan;
    }
    v.candidate = p;
    return p.score;
  }
  return std::nullopt;
}

int WizardFrame::computeLegacyPlanLifetime(const cs::NativeWizardPlan &p) {
  int life = 10;
  if (s.mixed && cs::isSummonSpell(p.spell))
    life = m::campaignSummonLifetime({p.spell, p.summonWait}, s.random);
  if (p.spell == 73) {
    const auto &target = c.world.creatures.at(p.target);
    life = (unsigned(target.aimZ) - unsigned(target.finePosition.z) +
            unsigned(c.world.dimensions.z) * 16u) /
               12u +
           unsigned(s.spells[73].duration) / 2u + 5u;
  } else if (p.spell == 41 || p.spell == 42) {
    life = measureSpellAnimationFrames(
        p.spell == 41 ? s.cureAsset : s.bloodLustAsset,
        p.spell == 41 ? s.cureSequence : s.bloodLustSequence,
        p.spell == 41 ? "wizard Cure animation duration"
                      : "wizard Blood Lust animation duration");
  }
  return life;
}

void WizardFrame::select(cs::NativeWizardController &v, int &budget) {
  if (v.pendingCast)
    return;
  // Stage S6 full spellbook tactical AI when extended spell metadata is present.
  // Compete brain1 spell plans head-to-head against wizard strategic defense /
  // evasion movement (Kinds 10 / 12 / 13) in one unified wizard brain decision.
  if (!s.spellMeta.empty()) {
    selectFullTacticalWizardPlan(v, budget);
    return;
  }
  m::OwnerTaskSelectionServices lower;
  lower.root = true;
  lower.count = s.mixed ? unsigned(cs::MixedEvaluatorCount) : 4u;
  lower.prepare = [&](unsigned) {
    v.cursor = 0;
    v.candidate.reset();
  };
  lower.next = [&](unsigned family, int &remaining) -> std::optional<float> {
    return evaluateLegacyWizardCandidate(v, family, remaining);
  };
  lower.save = [&](unsigned family) {
    if (family)
      v.best = v.candidate;
    else
      v.best.reset();
  };
  lower.finish = [] {};
  m::advanceOwnerTaskSelection(v.selection, budget, s.random, lower);
  if (v.selection.reset) {
    increment(s.decisions);
    if (v.best) {
      const int life = computeLegacyPlanLifetime(*v.best);
      installSelectedPlan(v, *v.best, life, v.selection.value,
                          v.selection.weighted);
    }
    finishWizardSelection(v);
  }
}

bool WizardFrame::execute(cs::NativeWizardController &v) {
  auto &p = *v.active;
  auto &wizard = c.world.creatures.at(v.actor);
  auto restoreQueuedWizardOrder = [&]() {
    if (v.actor >= c.execution.size())
      return;
    auto &exec = c.execution[v.actor];
    // Only manually pop & dispatch if our [standLeg, resume] pair has not
    // already been advanced by advanceOrders() on stand arrival.
    if (exec.orders.size() != 2u || exec.queuedFlag != 0u ||
        exec.orders.front().kind != 2u ||
        !(exec.orders.front().destination == p.stand))
      return;
    const auto saved = exec.orders.back();
    exec.orders.clear();
    exec.orderCursor.reset();
    exec.queuedCount = 0u;
    exec.queuedFlag = 0u;
    if (saved.kind == 2u && !(wizard.ai.position == saved.destination)) {
      commands.move(wizard, saved.destination);
    } else if (saved.kind == 3u && saved.target >= 0 &&
               unsigned(saved.target) < c.world.creatures.size() &&
               living(c.world.creatures[unsigned(saved.target)])) {
      commands.target(wizard, saved.target);
    }
  };

  // Exact PE32 brain1 move-to-stand execution (0x0042ed60 -> moveToStand -> atStand -> cast -> restoreOrder):
  // Summon spells cast at the wizard's current position (owner_campaign_summon.cpp)
  // and never lock onto a fixed stand tile.
  if (!s.spellMeta.empty() && !p.issued && !cs::isSummonSpell(p.spell)) {
    const bool isGround = cs::spellTargetsGround(p.spell);
    const bool actorTargeted = !isGround && p.target < c.world.creatures.size();
    if (actorTargeted && !living(c.world.creatures[p.target])) {
      restoreQueuedWizardOrder();
      return false;
    }
    if (!(wizard.ai.position == p.stand)) {
      // If the wizard drifted 1 tile (e.g., during autonomy beh=11 or post-cast
      // defensive movement) for an in-place cast that is STILL in range & clear
      // shot from its current tile, cast from here instead of walking backward.
      const m::Cell aimCell =
          (actorTargeted && p.target < c.world.creatures.size())
              ? c.world.creatures[p.target].ai.position
              : p.aim;
      const unsigned rng = unsigned(std::max(1, s.spells.at(p.spell).range));
      const unsigned curDist = unsigned(
          m::creatureDistance(wizard.ai.position, aimCell, c.world.dimensions));
      const bool needsLos =
          (p.spell == 71u || p.spell == 73u || p.spell == 89u) && actorTargeted;
      const bool hasQueuedStandMove =
          v.actor < c.execution.size() &&
          c.execution[v.actor].orders.size() == 2u &&
          c.execution[v.actor].queuedFlag == 0u &&
          c.execution[v.actor].orders.front().destination == p.stand;
      if (!hasQueuedStandMove &&
          !(wizard.ai.behavior == 2u && wizard.destination == p.stand) &&
          curDist <= rng * 2u && (!needsLos || clearShot(v.actor, p.target))) {
        p.stand = wizard.ai.position;
      }
    }
    if (!(wizard.ai.position == p.stand)) {
      if (actorTargeted && p.target != v.actor) {
        const unsigned rng = unsigned(std::max(1, s.spells.at(p.spell).range));
        const unsigned standDist = unsigned(m::creatureDistance(
            p.stand, c.world.creatures[p.target].ai.position,
            c.world.dimensions));
        if (standDist > rng * 2u) {
          restoreQueuedWizardOrder();
          return false;
        }
      }
      const bool autonomousRetreat =
          wizard.ai.behavior == 11u && wizard.substate == 2u;
      if (wizard.ai.behavior != 1u && wizard.ai.behavior != 2u &&
          !autonomousRetreat) {
        restoreQueuedWizardOrder();
        return false;
      }
      if (!wizard.ai.motion &&
          !(wizard.ai.behavior == 2u && wizard.destination == p.stand)) {
        commands.move(wizard, p.stand);
      }
      return true;
    }
    if (wizard.ai.action == 2u && wizard.ai.behavior == 2u &&
        wizard.destination == p.stand)
      return true;
    if ((p.spell == 71u || p.spell == 73u || p.spell == 89u) &&
        actorTargeted && !clearShot(v.actor, p.target)) {
      restoreQueuedWizardOrder();
      return false;
    }
  }
  if (!s.spellMeta.empty() && !p.issued &&
      (cs::isSummonSpell(p.spell) || wizard.ai.position == p.stand) &&
      wizard.ai.behavior == 2u && !(wizard.destination == p.stand) &&
      wait(v.actor, p.spell, 1) == 0) {
    // Cancel leftover retreat/evasion walk so the wizard finishes its current
    // micro-step and casts instead of fleeing until the spell task expires.
    commands.clear(wizard);
    commands.reset(wizard);
  }

  m::WizardTargetTaskServices lower;
  lower.wait = [&](unsigned a, unsigned spell, unsigned count) {
    return wait(a, spell, count);
  };
  lower.useMana = [&](unsigned a) { useMana(a); };
  lower.prepare = [&](unsigned a, unsigned spell, unsigned target) {
    return prepare(a, spell, target);
  };
  lower.cast = [&](unsigned a, unsigned spell, unsigned target) {
    castSpell(a, spell, target, c.world.creatures.at(target).ai.position);
  };
  lower.blocked = [](unsigned) { return false; };
  bool continuing = true;
  if (p.spell == 41 || p.spell == 42) {
    m::WizardTargetTask task{p.spell, v.actor, p.target, p.issued};
    continuing = m::executeWizardTargetTask(
        task, c.world, s.admission.resource, costs, lower);
    const bool justIssued = !p.issued && task.issued;
    p.issued = task.issued;
    if (!s.spellMeta.empty() && justIssued)
      restoreQueuedWizardOrder();
  } else if (p.spell == 73) {
    m::WizardProjectileTask task{
        {73, v.actor, p.target, p.issued}, p.stand, {0, 0, p.stand}};
    continuing = m::executeWizardProjectileTask(
        task, c.world, s.admission.resource, costs, lower,
        [&](unsigned actor, const auto &after) {
          auto &a = c.world.creatures.at(actor);
          if (after.command == 2 && !(a.ai.position == after.destination) &&
              !a.ai.motion)
            commands.move(a, after.destination);
        });
    const bool justIssued = !p.issued && task.cast.issued;
    p.issued = task.cast.issued;
    if (!s.spellMeta.empty() && (justIssued || !continuing))
      restoreQueuedWizardOrder();
  } else if (s.mixed && cs::isSummonSpell(p.spell) && p.spell != 22u && !p.issued) {
    m::CampaignSummonTask task;
    task.caster = v.actor;
    task.winner = m::CampaignSummonChoice{p.spell, p.summonWait};
    m::CampaignSummonExecutionState execution;
    m::CampaignSummonExecutionServices summonServices;
    summonServices.actor = [&](unsigned slot) {
      const auto &a = c.world.creatures.at(slot);
      m::CampaignSummonActor row;
      row.position = a.ai.position;
      row.finePosition = a.finePosition;
      row.manaFixed = s.admission.resource.at(slot);
      // This encounter's summon provider places the creature near its caster.
      row.castAtCaster = true;
      return row;
    };
    summonServices.wait = [&](unsigned a, unsigned spell, unsigned count) {
      const int ready = wait(a, spell, count);
      return ready ? ready : prepare(a, spell, a);
    };
    summonServices.cost = [&](unsigned spell) { return costs.at(spell); };
    summonServices.useManaItem = [&](unsigned a) { useMana(a); };
    summonServices.submit = [&](const m::CampaignSummonCast &cast) {
      const m::Cell summonDest =
          !s.spellMeta.empty() ? p.aim : c.world.creatures[v.actor].ai.position;
      castSpell(cast.caster, cast.spell, v.actor, summonDest);
    };
    continuing = m::executeCampaignSummonTask(task, execution, int(s.tick),
                                              summonServices);
    p.issued = task.issued;
    if (!s.spellMeta.empty() && p.issued && s.tick > p.started && p.expires > p.started) {
      const unsigned plannedLife = p.expires - p.started;
      p.expires = std::max(p.expires, s.tick + plannedLife);
    }
    if (c.native.ownerSources && !s.spellMeta.empty() && p.issued)
      cs::updateNativeWorldPlannerSources(c);
  } else if (!p.issued) {
    const unsigned ready = unsigned(wait(v.actor, p.spell, 1));
    if (ready == 0) {
      if (s.admission.resource.at(v.actor) < costs.at(p.spell) * 256u)
        useMana(v.actor);
      const bool isGround = cs::spellTargetsGround(p.spell);
      const unsigned prepTarget =
          (cs::isSummonSpell(p.spell) || isGround) ? v.actor : p.target;
      if (prepare(v.actor, p.spell, prepTarget) == 0) {
        const m::Cell aim =
            (!isGround && !cs::isSummonSpell(p.spell) &&
             p.target < c.world.creatures.size())
                ? c.world.creatures.at(p.target).ai.position
                : p.aim;
        castSpell(v.actor, p.spell, p.target, aim);
        if (!v.pendingCast)
          restoreQueuedWizardOrder();
        if (c.native.ownerSources && !s.spellMeta.empty())
          cs::updateNativeWorldPlannerSources(c);
        p.issued = true;
        // If caster animation/prepare delayed execution past p.started, preserve
        // the full post-cast PE32 task lifetime so consecutive casts stay paced.
        if (!s.spellMeta.empty() && s.tick > p.started && p.expires > p.started) {
          const unsigned plannedLife = p.expires - p.started;
          p.expires = std::max(p.expires, s.tick + plannedLife);
        }
        // Exact Chaos.exe brain1 spell task execution (owner_campaign_wizard.cpp,
        // owner_campaign_summon.cpp, owner_campaign_teleport.cpp, etc.):
        // execute returns true after issuing so the spell task holds until its
        // PE32 expires tick, preventing multi-spell-per-second mana dumps.
        continuing = !s.spellMeta.empty();
      }
    }
  } else if (!s.spellMeta.empty() && p.issued) {
    // Hold issued brain1 task until v.active->expires is retired by cleanupMixedWizards().
    return true;
  }
  const bool holdIssuedFullSpell = !s.spellMeta.empty() && p.issued;
  return continuing && (holdIssuedFullSpell || (!cs::isSummonSpell(p.spell) || !p.issued)) &&
         (holdIssuedFullSpell || (!(!s.spellMeta.empty()) || !p.issued));
}

void WizardFrame::retire(cs::NativeWizardController &v) {
  if (!s.spellMeta.empty() && v.active && !v.pendingCast &&
      v.actor < c.world.creatures.size() && living(c.world.creatures[v.actor]) &&
      v.actor < c.execution.size()) {
    auto &wizard = c.world.creatures[v.actor];
    auto &exec = c.execution[v.actor];
    const bool hasUnpoppedPair =
        exec.orders.size() == 2u && exec.queuedFlag == 0u &&
        exec.orders.front().kind == 2u &&
        exec.orders.front().destination == v.active->stand;
    const bool hasPausedResume =
        wizard.ai.behavior == 1u && exec.orders.size() == 1u &&
        exec.queuedFlag == 0u;
    if (hasUnpoppedPair || hasPausedResume) {
      const auto saved = exec.orders.back();
      exec.orders.clear();
      exec.orderCursor.reset();
      exec.queuedCount = 0u;
      exec.queuedFlag = 0u;
      if (saved.kind == 2u && !(wizard.ai.position == saved.destination)) {
        commands.move(wizard, saved.destination);
      } else if (saved.kind == 3u && saved.target >= 0 &&
                 unsigned(saved.target) < c.world.creatures.size() &&
                 living(c.world.creatures[unsigned(saved.target)])) {
        commands.target(wizard, saved.target);
      }
    }
  }
  v.active.reset();
  v.executionComplete = false;
  increment(s.retirements);
}

void WizardFrame::clearSelection(cs::NativeWizardController &v) {
  v.best.reset();
  v.candidate.reset();
  v.selection = {};
  v.cursor = 0;
}

void WizardFrame::maintainWizardStrategicDefense(cs::NativeWizardController &v) {
  if (!s.strategic.enabled || v.actor >= c.world.creatures.size())
    return;
  const auto &w = c.world.creatures[v.actor];
  if (!living(w) || w.ai.owner < 0 || w.ai.owner >= 8 ||
      c.world.human.at(unsigned(w.ai.owner)) ||
      c.environment.ownerController.at(unsigned(w.ai.owner)) < 0) {
    cancelWizardStrategicDefense(c, v.actor);
    return;
  }

  bool walkingToSpellStand =
      v.active && !v.active->issued && !(w.ai.position == v.active->stand);

  // 1. Emergency Kind 13 AoE hazard override: if the wizard is standing inside
  //    a hostile AoE hazard and not mid-windup, abort any unissued walk-to-stand
  //    spell so the wizard escapes immediately instead of walking through fire.
  if (!v.pendingCast && wizardNeedsEmergencyHazardEscape(c, v.actor)) {
    if (const auto emerg =
            evaluateBestWizardStrategicDefense(c, profile, v.actor);
        emerg && emerg->emergency) {
      if (walkingToSpellStand) {
        if (v.actor < c.execution.size()) {
          auto &exec = c.execution[v.actor];
          if (exec.orders.size() == 2u && exec.queuedFlag == 0u &&
              exec.orders.front().kind == 2u &&
              exec.orders.front().destination == v.active->stand) {
            exec.orders.clear();
            exec.orderCursor.reset();
            exec.queuedCount = 0u;
          }
        }
        v.active.reset();
        v.executionComplete = false;
        increment(s.retirements);
        walkingToSpellStand = false;
      }
      (void)installWizardStrategicDefense(c, profile, commands, v.actor, *emerg);
    }
  }

  // 2. Maintain and execute any active wizard defensive/evasion order, pausing
  //    movement while casting windup, walking to a higher-priority brain1 stand,
  //    or stopping to execute an affordable unissued in-place spell.
  const bool hasReadyUnissuedSpell =
      v.active && !v.active->issued &&
      v.active->spell < s.admission.spells.size() &&
      v.actor < s.admission.resource.size() &&
      s.admission.resource[v.actor] >=
          s.admission.spells[v.active->spell].cost * 256u;
  const bool pauseMovementForCast =
      v.pendingCast.has_value() || walkingToSpellStand || hasReadyUnissuedSpell;
  cleanupAndExecuteWizardStrategicDefense(c, profile, commands, v.actor,
                                          pauseMovementForCast);

  // 3. When the wizard is not about to run unified select() on this tick (e.g.,
  //    during a post-cast pacing hold v.active->issued or before v.nextThink),
  //    still re-evaluate Kind 10 / 12 / 13 defense on cadence so bosses react
  //    to threats/detection between casts.
  if (!pauseMovementForCast && (v.active.has_value() || s.tick < v.nextThink)) {
    const unsigned cadence = std::max(
        1u, unsigned(profile.aiDecisionProfile.effectiveCadenceTicks(4u)));
    if (s.tick % cadence == (1u % cadence)) {
      if (const auto def =
              evaluateBestWizardStrategicDefense(c, profile, v.actor)) {
        (void)installWizardStrategicDefense(c, profile, commands, v.actor, *def);
      }
    }
  }
}

void WizardFrame::tickWizardScriptedActions(cs::NativeWizardController &v) {
  // Exact Chaos.exe 0x00592e42..0x00592e60 (1-2KB #07 G07): advance valid
  // .wzd ACTION_01..10 scripted wizard action countdowns for living AI wizards.
  if (v.actor >= profile.wizardScriptedActions.size() ||
      v.actor >= c.world.creatures.size())
    return;
  const auto &actions = profile.wizardScriptedActions[v.actor];
  if (actions.empty())
    return;
  auto &wiz = c.world.creatures[v.actor];
  if (!living(wiz) || wiz.ai.owner < 0 || wiz.ai.owner >= 8 ||
      c.world.human.at(unsigned(wiz.ai.owner)))
    return;
  const auto dims = c.world.dimensions;
  for (const auto &act : actions) {
    if (!act.valid || act.slot < 1u || act.slot > v.scriptedActionTimers.size())
      continue;
    auto &rt = v.scriptedActionTimers[act.slot - 1u];
    if (!rt.valid || rt.completed || rt.remainingActions == 0)
      continue;
    if (act.dependency >= 1 && act.dependency <= int(v.scriptedActionTimers.size())) {
      if (!v.scriptedActionTimers[unsigned(act.dependency - 1)].completed)
        continue;
    }
    if (act.beginTime > 0 && int(s.tick) < act.beginTime * 17)
      continue;
    if (act.endTime > 0 && int(s.tick) > act.endTime * 17) {
      rt.completed = true;
      continue;
    }
    if (act.health > 0 && int(wiz.ai.health) > act.health)
      continue;
    if (act.mana > 0 && v.actor < s.admission.resource.size() &&
        int(s.admission.resource[v.actor] >> 8) < act.mana)
      continue;
    if (rt.countdownTicks > 0) {
      --rt.countdownTicks;
      continue;
    }
    bool executed = false;
    if (act.spellType > 0 && act.spellType < 104 && !v.pendingCast) {
      const unsigned spell = unsigned(act.spellType);
      m::Cell aimCell = wiz.ai.position;
      if (act.xTargetPosition != 0 || act.yTargetPosition != 0) {
        aimCell = {std::clamp(act.xTargetPosition, 0, std::max(0, dims.x - 1)),
                   std::clamp(act.yTargetPosition, 0, std::max(0, dims.y - 1)),
                   std::clamp(act.zTargetPosition, 0, std::max(0, dims.z - 1))};
      }
      unsigned targetSlot = v.actor;
      if (act.spellTargetId >= 0 &&
          unsigned(act.spellTargetId) < c.world.creatures.size() &&
          living(c.world.creatures[unsigned(act.spellTargetId)])) {
        targetSlot = unsigned(act.spellTargetId);
        if (act.xTargetPosition == 0 && act.yTargetPosition == 0)
          aimCell = c.world.creatures[targetSlot].ai.position;
      }
      const unsigned castsBefore = s.casts;
      castSpellImmediate(v.actor, spell, targetSlot, aimCell);
      if (s.casts > castsBefore) {
        executed = true;
      }
    } else if (act.xPosition != 0 || act.yPosition != 0) {
      const m::Cell dest{std::clamp(act.xPosition, 0, std::max(0, dims.x - 1)),
                         std::clamp(act.yPosition, 0, std::max(0, dims.y - 1)),
                         std::clamp(act.zPosition, 0, std::max(0, dims.z - 1))};
      if (!(wiz.ai.position == dest))
        commands.move(wiz, dest);
      executed = true;
    }
    if (executed) {
      rt.countdownTicks = std::max(1, act.waitingTimeTicks);
      if (rt.remainingActions > 0) {
        --rt.remainingActions;
        if (rt.remainingActions == 0)
          rt.completed = true;
      }
      break;
    }
  }
}

void WizardFrame::cleanupMixedWizards() {
  for (auto &v : s.controllers) {
    const bool alive = living(c.world.creatures.at(v.actor));
    if (!alive)
      clearSelection(v);
    if (alive)
      tickWizardScriptedActions(v);
    if (!v.active) {
      maintainWizardStrategicDefense(v);
      continue;
    }
    m::OwnerPreviousTask task;
    task.started = int(v.active->started);
    task.expires = int(v.active->expires);
    task.value = v.active->score;
    if (!alive || m::retireOwnerTask(task, v.executionComplete, int(s.tick), {})) {
      const bool finished = v.executionComplete;
      retire(v);
      if (finished)
        v.nextThink = s.tick + aiThinkDelay(c.world.creatures.at(v.actor).ai.owner);
    }
    maintainWizardStrategicDefense(v);
  }
}

void WizardFrame::planMixedWizard(unsigned actor, int &budget) {
  auto &v = controller(actor);
  const auto &a = c.world.creatures.at(actor);
  if (!v.active && s.tick >= v.nextThink && living(a) &&
      !c.world.human.at(unsigned(a.ai.owner)))
    select(v, budget);
}

std::vector<unsigned> WizardFrame::mixedWizardTasks() const {
  std::vector<unsigned> tasks;
  for (const auto &v : s.controllers)
    if (v.active)
      tasks.push_back(v.active->serial);
  return tasks;
}

void WizardFrame::executeMixedWizard(unsigned serial, int &budget) {
  for (auto &v : s.controllers)
    if (v.active && v.active->serial == serial && !v.executionComplete &&
        s.tick < v.active->expires && living(c.world.creatures.at(v.actor))) {
      --budget;
      v.executionComplete = !execute(v);
      return;
    }
}

void WizardFrame::runMixed() {
  if (c.native.ownerSources) {
    cs::NativeWizardSourceServices wizard{
        [&] { cleanupMixedWizards(); },
        [&](unsigned actor, int &budget) { planMixedWizard(actor, budget); },
        [&] { return mixedWizardTasks(); },
        [&](unsigned serial, int &budget) { executeMixedWizard(serial, budget); },
        std::nullopt};
    if (s.strategic.enabled)
      wizard.strategic =
          buildNativeStrategicSourceServices(c, profile, commands, fx);
    cs::updateNativeOwnerBrain(c, profile.native, commands, fx.verifyOwnerTask, &wizard);
    return;
  }
  auto &planner = *c.native.ownerPlanner;
  auto &mixed = *s.mixed;
  auto *summons = c.native.mixedSummonSources
                      ? &*c.native.mixedSummonSources
                      : nullptr;
  auto ordinary = [&](unsigned source) -> cs::NativeOwnerPlanner * {
    if (source == planner.actor)
      return &planner;
    if (summons)
      for (auto &summon : *summons)
        if (summon.actor == source)
          return &summon;
    return nullptr;
  };
  auto visit = [&](cs::NativeOwnerTaskVisit request) {
    cs::updateNativeOwnerGroupPlanner(c, profile.native, commands, nullptr,
                                      !request.plan, &request);
    return request.continuing;
  };
  m::OwnerSourceStorage roots;
  roots.pendingRoots = std::move(mixed.pendingRoots);
  m::OwnerBrainDriverServices lower;
  lower.cleanup = [&] {
    cs::NativeOwnerTaskVisit cleanup;
    cleanup.cleanup = true;
    visit(cleanup);
    if (summons) {
      const auto retired = std::remove_if(summons->begin(), summons->end(), [&](auto &summon) {
        if (!living(c.world.creatures.at(summon.actor)) &&
            !c.native.worldSummonGenerations) {
          auto &pending = roots.pendingRoots;
          pending.erase(std::remove(pending.begin(), pending.end(), summon.actor),
                        pending.end());
          return true;
        }
        cleanup.summon = &summon;
        visit(cleanup);
        return false;
      });
      summons->erase(retired, summons->end());
    }
    cleanupMixedWizards();
  };
  lower.snapshot = [](bool) {}; // Evaluators own their saved sweep inputs.
  lower.sources = [&] {
    std::vector<unsigned> sources;
    if (summons)
      for (auto v = summons->rbegin(); v != summons->rend(); ++v)
        if (const auto &a = c.world.creatures.at(v->actor);
            living(a) && a.ai.owner >= 0 && a.ai.owner < 8 &&
            c.environment.ownerController.at(unsigned(a.ai.owner)) >= 0)
          sources.push_back(v->actor);
    for (auto v = s.controllers.rbegin(); v != s.controllers.rend(); ++v)
      if (const auto &a = c.world.creatures.at(v->actor);
          living(a) && !c.world.human.at(unsigned(a.ai.owner)))
        sources.push_back(v->actor);
    if (living(c.world.creatures.at(planner.actor)))
      sources.push_back(planner.actor);
    return sources;
  };
  lower.hasTask = [&](unsigned source) {
    const auto *p = ordinary(source);
    return p ? p->activeSerial != 0 : controller(source).active.has_value();
  };
  lower.plan = [&](unsigned source, bool, int &budget) {
    if (auto *p = ordinary(source)) {
      cs::NativeOwnerTaskVisit request;
      request.plan = true;
      request.budget = &budget;
      request.summon = p == &planner ? nullptr : p;
      visit(request);
    } else
      planMixedWizard(source, budget);
  };
  lower.tasks = [&] {
    auto tasks = mixedWizardTasks();
    if (planner.activeSerial)
      tasks.push_back(planner.activeSerial);
    if (summons)
      for (const auto &summon : *summons)
        if (summon.activeSerial && living(c.world.creatures.at(summon.actor)))
          tasks.push_back(summon.activeSerial);
    std::sort(tasks.begin(), tasks.end());
    return tasks;
  };
  lower.execute = [&](unsigned serial, int &budget) {
    auto *p = serial == planner.activeSerial ? &planner : nullptr;
    if (!p && summons)
      for (auto &summon : *summons)
        if (serial == summon.activeSerial) {
          p = &summon;
          break;
        }
    if (p) {
      auto &group = *p->grouped;
      if (!group.scheduler->executionComplete &&
          int(s.tick) < group.replanning->previous->expires) {
        cs::NativeOwnerTaskVisit request;
        request.execute = true;
        request.budget = &budget;
        request.verifier = &fx.verifyOwnerTask;
        request.summon = p == &planner ? nullptr : p;
        group.scheduler->executionComplete = !visit(request);
      }
      return;
    }
    executeMixedWizard(serial, budget);
  };
  // The native encounter supplies its former per-source planning allocations
  // to one count-mode driver. Wizard execution visits cost one host unit.
  const int total = 4 + 2 * int(s.planningAllocation * s.controllers.size());
  m::advanceOwnerBrainDriver(mixed.driver, roots, total, lower);
  mixed.pendingRoots = std::move(roots.pendingRoots);
}

} // namespace mnm::encounter::detail
