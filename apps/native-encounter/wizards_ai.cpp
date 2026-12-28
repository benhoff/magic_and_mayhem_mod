#include "wizards_internal.hpp"
#include "spell_catalog.hpp"
#include "strategic_ai.hpp"
#include "species.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_summon.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_wizards.hpp"
#include <algorithm>
#include <climits>
#include <cmath>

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
  const int owner = c.world.creatures.at(v.actor).ai.owner;
  if (owner >= 0 && owner < 8)
    s.brain1UnitsPaid[unsigned(owner)] = 0;
  v.nextThink = s.tick + aiThinkDelay(owner);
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
  bool manaStarved = false;
  if (v.actor < s.admission.resource.size()) {
    const unsigned res = s.admission.resource.at(v.actor);
    if (res == 0u) {
      manaStarved = true;
    } else if (v.spellbook.enabled) {
      unsigned minCostFp8 = UINT32_MAX;
      for (unsigned sp = 0u; sp < v.spellbook.innateSpells.size() &&
                             sp < s.admission.spells.size();
           ++sp) {
        if (!v.spellbook.innateSpells[sp])
          continue;
        const unsigned cost = s.admission.spells[sp].cost;
        if (cost > 0u)
          minCostFp8 = std::min(minCostFp8, cost * 256u);
      }
      if (minCostFp8 != UINT32_MAX && res < minCostFp8)
        manaStarved = true;
    }
  }
  // Allow idle/mana-starved AI wizards to evaluate passive strategic movement
  // (OccupyPowerPoint / CollectMana / Scout) only after the 2-tick opening startup
  // cadence so out-of-mana bosses never freeze in place while preserving exact
  // opening ticks 1..2 (0x0046b598).
  const bool allowManaStarvedPassive = manaStarved && s.tick > 2u;
  const bool allowSoloPassive =
      !hasOwnedSquad && (!s.economy.originalRules || s.tick > 2u);
  const auto bestDefense = evaluateBestWizardStrategicDefense(
      c, profile, v.actor,
      !chosen.has_value() && (allowSoloPassive || allowManaStarvedPassive));
  unsigned activeDefKind = 0u;
  float activeDefScore = -1.0f;
  const bool hasActiveDef = hasActiveWizardStrategicDefense(
      c, v.actor, &activeDefKind, &activeDefScore);
  if (bestDefense && bestDefense->kind == 13u && bestDefense->emergency) {
    // Emergency Kind 13 AoE hazard escape: only an immediate in-place
    // survival spell (Teleport / Cure / Iron Skin / Invisibility) with
    // equal or higher score may cast before escaping the hazard. Under
    // originalRules, healthy bosses (>= 50% HP) standing on minor fire still
    // execute ready in-place spells rather than locking out casting for dozens
    // of ticks (matching Chaos.exe ChaosOverlord casting 79/42 while burning).
    const bool healthyInPlaceCast =
        s.economy.originalRules && chosen &&
        chosen->stand == wizard.ai.position &&
        wizard.ai.health * 2u >= wizard.ai.maximumHealth;
    const bool inPlaceSurvival =
        chosen && chosen->stand == wizard.ai.position &&
        (chosen->spell == 55u || chosen->spell == 41u ||
         chosen->spell == 74u || chosen->spell == 85u) &&
        std::clamp(chosen->score, -1.0f, 1.0f) >= bestDefense->score;
    if (!inPlaceSurvival && !healthyInPlaceCast) {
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
  if (cs::isSummonSpell(p.spell) && p.spell != 22u) {
    auto &brainRng = c.native.ownerSources
                         ? c.native.ownerSources->storage.sources.random
                         : s.random;
    return m::campaignSummonLifetime({p.spell, p.summonWait}, brainRng);
  }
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
    // Exact Kind-54 Group Haste (owner_campaign_group_haste.cpp:118):
    // lifetime = wait + targets.size() * 10 + 5 + delay (~10) when multiple
    // moving unhurried allies are in range; else single-target enchant (~20).
    unsigned movingUnhurriedCount = 1u;
    const auto &wizRef = c.world.creatures.at(v.actor);
    const unsigned hRng = unsigned(std::max(1, s.spells.at(82u).range));
    for (unsigned oid = 0; oid < c.world.creatures.size(); ++oid) {
      if (oid == p.target)
        continue;
      const auto &other = c.world.creatures[oid];
      const bool otherMoving =
          (other.ai.behavior == 2u || other.ai.behavior == 11u ||
           other.ai.behavior == 13u) &&
          !(other.destination == other.ai.position);
      if (!living(other) || other.ai.owner != wizRef.ai.owner ||
          !otherMoving || other.block7c)
        continue;
      if (oid < c.maintenance.size() && c.maintenance[oid].status778 == 0u &&
          unsigned(m::creatureDistance(wizRef.ai.position, other.ai.position,
                                       c.world.dimensions)) <= hRng * 2u) {
        ++movingUnhurriedCount;
      }
    }
    if (movingUnhurriedCount >= 2u)
      return std::max(0, p.summonWait) + int(movingUnhurriedCount) * 10 + 15;
    return std::max(0, p.summonWait) + 20;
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
  if (p.spell == 54u || p.spell == 46u) {
    // Exact Chaos.exe owner_campaign_control_spells.cpp:223 (installCampaignControlLifetime):
    // Subversion (54): flightTime(stand, target) + 15;
    // Gorgon Stare (46): flightTime(stand, target) + 8 + propagation (~18).
    unsigned flightTicks = 1u;
    if (p.target < c.world.creatures.size()) {
      const auto &tgt = c.world.creatures[p.target];
      const int spanX = std::max(1, c.world.dimensions.x * 32);
      const int spanY = std::max(1, c.world.dimensions.y * 32);
      const int dx = r::wrapped_difference(
          r::normalize_coordinate(p.stand.x * 32 + 16, spanX),
          r::normalize_coordinate(tgt.finePosition.x + int(tgt.aimXY), spanX),
          spanX);
      const int dy = r::wrapped_difference(
          r::normalize_coordinate(p.stand.y * 32 + 16, spanY),
          r::normalize_coordinate(tgt.finePosition.y + int(tgt.aimXY), spanY),
          spanY);
      const int dz = (p.stand.z * 16) - (tgt.finePosition.z + int(tgt.aimZ));
      const double dist = std::sqrt(double(dx * dx + dy * dy + dz * dz));
      const unsigned speed = 22u;
      flightTicks = unsigned(dist / double(speed));
    }
    const unsigned baseDelay = (p.spell == 46u) ? 18u : 15u;
    return std::max(0, p.summonWait) + int(flightTicks + baseDelay);
  }
  if (p.spell == 62u || p.spell == 71u || p.spell == 72u || p.spell == 73u ||
      p.spell == 87u || p.spell == 89u) {
    const int dur = p.spell < s.spells.size() ? int(s.spells[p.spell].duration) : 16;
    return std::max(18, dur / 2 + 12) + std::max(0, p.summonWait);
  }
  // Area / hazard / terrain / utility spells (owner_campaign_area.cpp: wait + 30).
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
  const auto &selWizard = c.world.creatures.at(v.actor);
  // Exact Chaos.exe 0x0046b598 / 0x0046a4b9: Tick 1 and the first tick after
  // LoadGame ([esi+0x100b0] == 1) run with unlimited bootstrap budget (0x7fffffff),
  // so ready AI wizards plan & cast immediately on that tick; steady-state
  // multi-tick Brain 1 retention applies on subsequent ticks.
  const bool pe32Brain1Budget =
      s.tick > 1u && !s.pe32Brain1Bootstrap && s.economy.originalRules &&
      c.native.ownerSources.has_value() && s.controllers.size() > 1u &&
      selWizard.ai.owner >= 0 && selWizard.ai.owner < 8 &&
      !c.world.human.at(unsigned(selWizard.ai.owner));
  int brainCostUnits = 0;
  m::RandomState *brainRng =
      c.native.ownerSources ? &c.native.ownerSources->storage.sources.random
                            : nullptr;
  // Exact Chaos.exe 0x0046b5d3 (AI_timelimit/2 = 15) + 0x00415c9d (7 planning
  // units/tick) + 0x0040b1e7 (min(*taskGrant, brain1Remaining)): cap steady-state
  // stand-search expansions to Brain 1's remaining per-tick budget (<= 7).
  const int standSearchCap =
      pe32Brain1Budget ? std::max(0, brain1UnitsLeft) : -1;
  // Save RNG before planning when Brain 1 multi-tick retention might defer
  // commit to a subsequent tick, so deferred ticks do not consume commit-tick
  // 0x006a29d8 draws early (matching Chaos.exe where deferred tasks evaluate
  // on the tick their budget completes).
  const std::optional<m::RandomState> savedBrainRng =
      (pe32Brain1Budget && brainRng != nullptr)
          ? std::optional<m::RandomState>(*brainRng)
          : std::nullopt;
  auto chosen = selectFullWizardTacticalPlan(
      c, profile, v,
      [&](unsigned a, unsigned sp, unsigned cnt) { return wait(a, sp, cnt); },
      [&](unsigned src, unsigned tgt) { return clearShot(src, tgt); },
      &brainCostUnits, brainRng, standSearchCap);
  // Exact Chaos.exe Brain 1 multi-tick notional planning budget:
  // chaos.cfg AI_timelimit = 30 -> 15 for Brain 1 (0x0046b5e3) -> 7 planning units/tick
  // (0x00415c40). When a wizard's Brain 1 sweep consumes >= 7 planning units, the owner
  // brain retains the wizard on pendingRoots for 1 + brainCostUnits / 7 ticks before
  // installing the winning task.
  if (pe32Brain1Budget) {
    // Exact Chaos.exe 0x00415c40: Brain 1 shares a 7-unit planning budget per tick
    // across ready AI wizards (from Tick 2 onward; Tick 1 has unlimited bootstrap
    // budget 0x7fffffff at 0x0046b598). A cheap wizard (e.g. Ariadne, 3 units)
    // completes on the same tick and leaves its unused units for the next queued
    // wizard to begin scanning, while exceeding the remaining units retains the
    // wizard for the following tick.
    const int maxRetainTicks =
        std::max(1, int(std::min<std::size_t>(c.world.creatures.size(), 8u)));
    const int unitsNeeded = std::max(1, brainCostUnits);
    int &paidSoFar = s.brain1UnitsPaid[unsigned(selWizard.ai.owner)];
    if (v.cursor == 0u)
      paidSoFar = 0;
    else if (paidSoFar == 0)
      paidSoFar = int(v.cursor) * 7;
    const int unitsPaid = paidSoFar + brain1UnitsLeft;
    if (unitsPaid < unitsNeeded && int(v.cursor) + 1 < maxRetainTicks) {
      if (savedBrainRng && brainRng)
        *brainRng = *savedBrainRng;
      paidSoFar = unitsPaid;
      ++v.cursor;
      brain1UnitsLeft = 0;
      budget = 0;
      return;
    }
    const int remainingForThisWizard = std::max(1, unitsNeeded - paidSoFar);
    paidSoFar = 0;
    brain1UnitsLeft = std::max(0, brain1UnitsLeft - remainingForThisWizard);
    if (brain1UnitsLeft == 0)
      budget = 0;
  }
  v.best.reset();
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
  } else if (s.economy.originalRules && v.maximumMana > 0u &&
             !selWizard.block7c && selWizard.ai.owner >= 0 &&
             selWizard.ai.owner < 8 &&
             !c.world.human.at(unsigned(selWizard.ai.owner))) {
    // Exact Chaos.exe Brain 1 Kind-59 Mana Reserve (0x0044a0a0..0x0044a3d0,
    // vtable 0x005c550c): when no spell beats Kind 59 Mana Reserve, install the
    // 40-tick (0x0044a3c0: mov eax, 0x28) conservation hold task on Brain 1.
    cs::NativeWizardPlan hold;
    hold.spell = 0u;
    hold.target = v.actor;
    hold.stand = selWizard.ai.position;
    hold.aim = selWizard.ai.position;
    hold.score = 0.0f;
    hold.issued = true;
    installSelectedPlan(v, hold, 40, hold.score, false);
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
  if (s.mixed && cs::isSummonSpell(p.spell)) {
    auto &brainRng = c.native.ownerSources
                         ? c.native.ownerSources->storage.sources.random
                         : s.random;
    life = m::campaignSummonLifetime({p.spell, p.summonWait}, brainRng);
  }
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
  if (s.economy.originalRules && v.actor < c.world.creatures.size() &&
      c.world.creatures[v.actor].ai.action == 14u)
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
  auto &brainRng = c.native.ownerSources
                       ? c.native.ownerSources->storage.sources.random
                       : s.random;
  m::advanceOwnerTaskSelection(v.selection, budget, brainRng, lower);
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

} // namespace mnm::encounter::detail
