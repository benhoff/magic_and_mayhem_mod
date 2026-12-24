#include "strategic_ai_internal.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_summon_score.hpp"
#include "../../reconstruction/creature-ai/regional_danger.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::strategic_detail {
namespace {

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

game::Pe32AiStrengthModifiers
buildStrengthModifiers(const cs::NativeWizardState &s, const Profile &profile) {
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

game::Pe32AiCreatureMetrics
buildLiveCreatureMetrics(const cs::Continuation &c, const Profile &profile,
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
  out.isIllusion = (a.block7c != 0u);
  out.stunnedOrBlocked = out.isIllusion;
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
    // Exact Chaos.exe +0x7C illusion flag (0x0040B570/0x40B594/0x40B6C5/0x40B8B2/0x40C6C6):
    // native Illusion sets maint.lifespan > 0 without block723 (Bury sets block723 = 1).
    out.isIllusion = (a.block7c != 0u) || (maint.lifespan > 0 && a.block723 == 0u);
    out.stunnedOrBlocked = out.isIllusion;
    out.bloodlust = (a.ai.bloodLust || maint.timer94 > 0u);
    // Exact Chaos.exe 0x0051fb10 / 0x0051fb30 / 0x0052a150 / 0x00520620:
    // Haste is +0x778 (status778), Sloth is +0x77c (status77c).
    out.hasted = (maint.status778 > 0u);
    out.slowed = (maint.status77c > 0u);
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

game::Pe32AiCreatureMetrics
buildSpeciesCandidateMetrics(const LoadedSpecies &sp, bool forceUndead = false) {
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

std::vector<game::Pe32AiEnemySpellCounters>
buildHostileEnemySpells(const cs::Continuation &c,
                        const cs::NativeWizardState &s, int owner) {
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

// 1. Emergency Wizard Survival: Self-Cure (41), Teleport (55)
void evaluateWizardSurvivalSpells(WizardTacticalContext &ctx, unsigned cureMag) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &wizard = ctx.wizard;

  // Exact Chaos.exe 0x00446210 (TaskKind19::NextCureCandidate):
  // exclude illusions (+0x7c) and Lucifer's Farewell (+0x78c); recentDamage is
  // poison (+0x8d5); curePriority (+50) is non-undead Pestilence (+0x114 && +0xf8 == 0).
  const auto &wMaint = c.maintenance.at(v.actor);
  if (ctx.readyNow(41) && !wizard.block7c && wMaint.status78c == 0u &&
      !hasPendingTargetedSpell(s, 41, v.actor)) {
    const auto &wMetrics = ctx.casterMetrics();
    const bool criticalSelf = wizard.ai.health * 2u < wizard.ai.maximumHealth;
    game::Pe32AiCureInput ci;
    ci.target = wMetrics;
    ci.maxHealth = std::int32_t(wizard.ai.maximumHealth);
    ci.healing = std::int32_t(cureMag);
    ci.recentDamage = std::int32_t(wMaint.status8d5);
    ci.curePriority = (wMaint.status114 > 0u && !wMetrics.isUndead);
    ci.threats = ctx.wizardThreats;
    ci.ctx = ctx.groupCtx;
    ci.cast = ctx.makeCastCommon(41u, 0u);
    const auto ev = game::pe32AiScoreCure(ci, ctx.aiSlots);
    if (ev.admissible) {
      // Emergency self-save (<50% HP) must not be suppressed below neutral defense preference.
      const int pref = criticalSelf ? std::max(ctx.defPref, 100) : ctx.defPref;
      ctx.consider(41u, v.actor, wizard.ai.position,
                   WizardTacticalContext::biased(ev.finalScore, pref));
    }
  }

  // Exact Chaos.exe 0x004511a0 (Task28_Teleport::NextCandidate, owner_campaign_teleport.cpp):
  // - Motion mode guard (0x54de10): reject when action is 9 or 10.
  // - Requires active move order (behavior == 2, dest != pos) with wrapped
  //   octMetric3(2*dx, 2*dy, dz) > 4.
  // - 3 exact urgency bonuses: activeTaskKind in {1, 12}, forced move (+0xde3),
  //   and entangled (behavior == 6).
  // - Area allies/enemies collected within max(SPELL[93..95].Range).
  const bool teleportMotionAdmitted =
      wizard.ai.action != 9u && wizard.ai.action != 10u;
  if (ctx.readyNow(55) && teleportMotionAdmitted) {
    const auto dims = c.world.dimensions;
    const bool wrapToroidal = ctx.profile.navigationSeal.empty();
    std::optional<m::Cell> tpDest;
    std::int32_t tpTravel = 0;
    std::int32_t tpBonuses = 0;
    if (wizard.ai.behavior == 2u && !(wizard.destination == wizard.ai.position)) {
      m::Cell dest = wizard.destination;
      if (adjustTeleportDestination(c, ctx.profile, v.actor, dest) &&
          ctx.inRangeCell(55, dest)) {
        const std::int32_t travel =
            pe32WrappedTravelMetric(wizard.ai.position, dest, dims, wrapToroidal);
        if (travel > 4) {
          tpDest = dest;
          tpTravel = travel;
          const unsigned activeKind =
              activeTaskKindForActor(c, s, ctx.owner, v.actor);
          if (activeKind == 1u || activeKind == 12u)
            ++tpBonuses;
          if (wizard.blockDE3 != 0u)
            ++tpBonuses;
          if (wizard.ai.behavior == 6u)
            ++tpBonuses;
        }
      }
    }
    if (tpDest) {
      const unsigned obsRange = pe32ObservedAttackRange(s);
      const auto tpAreaAllies = ctx.collectPe32ObsGroup(
          ctx.allies, wizard.ai.position, obsRange,
          game::pe32AiObsFilterForStrictOwnedIn3DRange());
      const auto tpAreaEnemies = ctx.collectPe32ObsGroup(
          ctx.enemies, wizard.ai.position, obsRange,
          game::pe32AiObsFilterForHostilesIn3DRange());
      const unsigned dist = cellChebyshev(wizard.ai.position, *tpDest);
      game::Pe32AiTeleportInput ti;
      ti.caster = ctx.casterMetrics();
      ti.casterHealth = std::int32_t(wizard.ai.health);
      ti.casterMaxHealth = std::int32_t(std::max(1u, wizard.ai.maximumHealth));
      ti.travelDistance = tpTravel;
      ti.departureDanger = ctx.casterDanger;
      ti.destinationDanger = ctx.dangerNearCell(*tpDest);
      ti.bonusCount = tpBonuses;
      ti.directThreats = ctx.wizardThreats;
      ti.areaAllies = tpAreaAllies;
      ti.areaEnemies = tpAreaEnemies;
      ti.ctx = ctx.groupCtx;
      ti.cast = ctx.makeCastCommon(55u, dist);
      const auto ev = game::pe32AiScoreTeleport(ti, ctx.aiSlots);
      if (ev.admissible) {
        const int tpPref =
            (wizard.ai.behavior == 2 && ctx.wizardPressured)
                ? std::max(ctx.evadePref, 145)
                : std::max(ctx.evadePref, 100);
        ctx.consider(55u, v.actor, *tpDest,
                     WizardTacticalContext::biased(ev.finalScore, tpPref));
      }
    }
  }
}

// 2. Ally Healing & Disenchant (41 Cure, 69 Totem of Life, 43 Disenchant)
void evaluateWizardHealingAndDisenchant(WizardTacticalContext &ctx,
                                        unsigned cureMag) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &wizard = ctx.wizard;

  unsigned hurtAllies = 0;
  for (unsigned aid : ctx.allies) {
    const auto &a = c.world.creatures[aid];
    const auto &maint = c.maintenance.at(aid);
    if (a.ai.health < a.ai.maximumHealth || maint.status8d5 > 0 || maint.status114 > 0)
      ++hurtAllies;
    if (aid == v.actor)
      continue; // Self-Cure already evaluated above.
    // Exact Chaos.exe 0x0044627b / 0x004462c0: exclude +0x7c and +0x78c (Lucifer's Farewell),
    // pass poison (status8d5) as recentDamage and non-undead Pestilence (status114 && !isUndead)
    // as curePriority.
    if (ctx.readyNow(41) && !a.block7c && maint.status78c == 0u &&
        !hasPendingTargetedSpell(s, 41, aid)) {
      if (const auto st = ctx.resolveSpellStand(41u, aid, a.ai.position, false, true, 0u, 50);
          st.found) {
        const unsigned castDist = cellChebyshev(st.stand, a.ai.position);
        const auto &aMetrics = ctx.metricsOf(aid);
        game::Pe32AiCureInput ci;
        ci.target = aMetrics;
        ci.maxHealth = std::int32_t(a.ai.maximumHealth);
        ci.healing = std::int32_t(cureMag);
        ci.recentDamage = std::int32_t(maint.status8d5);
        ci.curePriority = (maint.status114 > 0u && !aMetrics.isUndead);
        ci.threats = ctx.threatsForAlly(aid, 5u);
        ci.ctx = ctx.groupCtx;
        ci.cast = ctx.makeCastCommon(41u, castDist, st.travelTicks);
        const auto ev = game::pe32AiScoreCure(ci, ctx.aiSlots);
        if (ev.admissible)
          ctx.consider(41u, aid, a.ai.position,
                       WizardTacticalContext::biased(ev.finalScore, ctx.defPref),
                       st.travelTicks, st.stand);
      }
    }
  }

  // Exact PE32 0x00413940 hierarchical ally clustering + owner_campaign_summon_effects.cpp
  // for Totem of Life (69, 0x0045F1C2): PrepareTotemOfLife always evaluates
  // ownedObservations(owner) clusters (no hurtAllies >= 2 gate in Chaos.exe).
  if (ctx.readyNow(69) && (hurtAllies >= 2u || s.economy.originalRules)) {
    std::vector<game::Pe32AiClusterUnit> allyUnits;
    allyUnits.reserve(ctx.allies.size());
    for (unsigned aid : ctx.allies) {
      const auto &a = c.world.creatures[aid];
      const auto &maint = c.maintenance.at(aid);
      const int missingHp = int(a.ai.maximumHealth > a.ai.health
                                    ? (a.ai.maximumHealth - a.ai.health)
                                    : 0u) +
                            ((maint.status8d5 > 0u || maint.status114 > 0u) ? 40 : 0);
      if (hurtAllies >= 2u) {
        if (missingHp <= 0)
          continue;
      } else if (a.ai.owner != ctx.owner) {
        continue;
      }
      const bool flier = a.flag104 != 0u || a.ai.flying != 0u ||
                         (a.ai.type < ctx.profile.native.types.size() &&
                          ctx.profile.native.types[a.ai.type].canFly);
      const int reg =
          (a.region >= 0 && std::size_t(a.region) < c.native.regions.size())
              ? a.region
              : -1;
      allyUnits.push_back({aid, a.ai.position.x, a.ai.position.y, a.ai.position.z,
                           flier, std::max(1, missingHp), reg});
    }
    const auto allyClusters = clusterOwnerUnitsLive(c, ctx.profile, allyUnits);
    const unsigned totemRad =
        (69u < s.spellMeta.size() && s.spellMeta[69u].radius > 0u)
            ? s.spellMeta[69u].radius
            : 6u;
    auto evalTotemOfLifeAt = [&](m::Cell rawPos) {
      const m::Cell pos = ctx.findTotemHazardCell(rawPos, 69u);
      if (hasActiveEffectForSpell(s, 69, unsigned(ctx.owner), pos, 8u))
        return;
      const auto st = ctx.resolveSpellStand(69u, v.actor, pos, false, true, 0u, 50);
      if (!st.found)
        return;
      std::int32_t healBenefit = 0;
      for (unsigned aid : ctx.allies) {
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
      ti.casterDanger = ctx.casterDanger;
      ti.totemHealingBenefit = healBenefit;
      ti.maxMana = std::int32_t(v.maximumMana);
      for (const auto &ef : s.effects) {
        if (!ef.active || !ef.extended ||
            !withinRadius(ef.extended->aim, pos, totemRad))
          continue;
        const bool alliedEf = isAllied(c, ctx.owner, int(ef.extended->owner));
        if (ef.spell == 92u) ti.overlapLorelei = true;
        else if (ef.spell == 70u && alliedEf) ti.overlapAlliedGuardian = true;
        else if (ef.spell == 70u && !alliedEf) ti.overlapEnemyGuardian = true;
        else if (ef.spell == 65u) ti.overlapPestilence = true;
      }
      ti.affectedAllies = ctx.collectPe32ObsGroup(
          ctx.allies, pos, totemRad, game::pe32AiObsFilterForTotem(true));
      ti.affectedEnemies = ctx.collectPe32ObsGroup(
          ctx.enemies, pos, totemRad, game::pe32AiObsFilterForTotem(false));
      ti.ctx = ctx.groupCtx;
      ti.cast = ctx.makeCastCommon(69u, cellChebyshev(st.stand, pos), st.travelTicks);
      const auto ev = game::pe32AiScoreTotemEffect(ti, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(69u, v.actor, pos,
                     s.economy.originalRules
                         ? float(ev.finalScore)
                         : WizardTacticalContext::biased(ev.finalScore, ctx.defPref),
                     st.travelTicks, st.stand);
    };
    bool evaluatedCluster = false;
    for (const auto &cl : allyClusters) {
      const m::Cell pos{cl.centroid.x, cl.centroid.y, cl.centroid.z};
      if (!hasActiveEffectForSpell(s, 69, unsigned(ctx.owner), pos, 8u)) {
        evalTotemOfLifeAt(pos);
        evaluatedCluster = true;
      }
    }
    if (!evaluatedCluster)
      evalTotemOfLifeAt(wizard.ai.position);
  }

  // Exact PE32 Disenchant (43, 0x004571c0 / owner_campaign_terrain_spells.cpp).
  if (ctx.readyNow(43)) {
    const unsigned disPower =
        (43u < s.spellMeta.size() && s.spellMeta[43u].damage > 0)
            ? unsigned(s.spellMeta[43u].damage)
            : ((43u < s.spellMeta.size() && s.spellMeta[43u].strength > 0)
                   ? unsigned(s.spellMeta[43u].strength)
                   : 40u);
    const unsigned disFalloff =
        (43u < s.spells.size() && s.spells[43u].duration > 0)
            ? unsigned(s.spells[43u].duration)
            : 0u;
    const unsigned fallbackRad =
        (43u < s.spellMeta.size() && s.spellMeta[43u].radius > 0u)
            ? s.spellMeta[43u].radius
            : 4u;
    // Exact 0x00457253..0x0045726f: radius = min(SPELL[43].Damage / SPELL[43].Duration, 9).
    const unsigned disRad =
        disFalloff > 0u ? std::min<unsigned>(disPower / disFalloff, 9u)
                        : std::min<unsigned>(fallbackRad, 9u);
    const unsigned disStr =
        (43u < s.spellMeta.size() && s.spellMeta[43u].strength > 0)
            ? unsigned(s.spellMeta[43u].strength)
            : disPower;
    auto spellCostWeight = [&](unsigned spId, unsigned fallback) -> unsigned {
      if (spId < s.admission.spells.size() && s.admission.spells[spId].cost > 0u)
        return s.admission.spells[spId].cost;
      return fallback;
    };
    // Exact 0x0045787f..0x00457896: min(8 * counter, 32)% enemy illusion suspicion weight.
    unsigned observedEnemyIllusions = 0u;
    for (unsigned eid : ctx.enemies) {
      const auto &e = c.world.creatures[eid];
      const auto &em = c.maintenance.at(eid);
      if (e.block7c != 0u || (em.lifespan > 0 && e.block723 == 0u))
        ++observedEnemyIllusions;
    }
    const unsigned enemyHpPct = std::min<unsigned>(8u * observedEnemyIllusions, 32u);
    auto evalDisenchantAt = [&](unsigned targetSlot, m::Cell aim,
                                std::optional<unsigned> primaryEnemy,
                                std::int32_t effectBonus) {
      const auto st = ctx.resolveSpellStand(43u, targetSlot, aim, false, true, 0u, 50);
      if (!st.found)
        return;
      std::int32_t net = effectBonus;
      // Exact 0x004578d3..0x00457a7b status value weighted by SPELL[id].ManaCost:
      // + IronSkin(74), Invisibility(85), BloodLust(42), Haste(82),
      //   Overlay 1=Excalibur(83)/2=ScythianBow(78)/3=Ornithopter(84)
      // - Sloth(68), Earthbind(44), Lure(50), GorgonStare(46), Levitate(80).
      auto statusVal = [&](unsigned sid) -> std::int32_t {
        const auto &a = c.world.creatures[sid];
        const auto &am = c.maintenance.at(sid);
        const auto &ae = c.execution.at(sid);
        const auto mr = unsigned(std::max(0, ctx.metricsOf(sid).magicResist));
        const unsigned pct = game::pe32SpellResistChancePct(disStr, mr);
        std::int32_t val = 0;
        if (ae.mitigation90 > 0u)
          val += std::int32_t((pct * spellCostWeight(74u, 25u)) / 100u);
        if (a.specialVision > 0u)
          val += std::int32_t((pct * spellCostWeight(85u, 30u)) / 100u);
        if (am.timer94 > 0u)
          val += std::int32_t((pct * spellCostWeight(42u, 20u)) / 100u);
        if (am.status778 > 0u)
          val += std::int32_t((pct * spellCostWeight(82u, 20u)) / 100u);
        if (a.animationKind == 1u || am.status821 > 0u)
          val += std::int32_t((pct * spellCostWeight(83u, 35u)) / 100u);
        else if (a.animationKind == 2u || am.status8c5 > 0u)
          val += std::int32_t((pct * spellCostWeight(78u, 35u)) / 100u);
        else if (a.animationKind == 3u || am.flight809 > 0u)
          val += std::int32_t((pct * spellCostWeight(84u, 30u)) / 100u);
        if (am.status77c > 0u)
          val -= std::int32_t((pct * spellCostWeight(68u, 20u)) / 100u);
        if (am.flight110 > 0u)
          val -= std::int32_t((pct * spellCostWeight(44u, 20u)) / 100u);
        if (am.status780 > 0u)
          val -= std::int32_t((pct * spellCostWeight(50u, 25u)) / 100u);
        if (am.status114 > 0u)
          val -= std::int32_t((pct * spellCostWeight(46u, 30u)) / 100u);
        return val;
      };
      for (unsigned eid : ctx.enemies) {
        const auto &e = c.world.creatures[eid];
        if (!withinRadius(e.ai.position, aim, disRad))
          continue;
        if (enemyHpPct > 0u)
          net += std::int32_t((e.ai.health * enemyHpPct) / 100u);
        net += 2 * statusVal(eid);
      }
      for (unsigned aid : ctx.allies) {
        const auto &a = c.world.creatures[aid];
        const auto &am = c.maintenance.at(aid);
        if (!withinRadius(a.ai.position, aim, disRad))
          continue;
        const bool alliedIllusion = (a.block7c != 0u) || (am.lifespan > 0 && a.block723 == 0u);
        if (alliedIllusion)
          net -= std::int32_t(a.ai.health);
        else
          net -= 2 * statusVal(aid);
      }
      game::Pe32AiAreaSpellInput ai;
      ai.caster = ctx.casterMetrics();
      if (primaryEnemy)
        ai.primaryTarget = ctx.metricsOf(*primaryEnemy);
      ai.netImpact = net;
      ai.contextAllies = ctx.wizardAreaAllies;
      ai.contextEnemies = ctx.enemyMetrics;
      ai.ctx = ctx.groupCtx;
      ai.cast = ctx.makeCastCommon(43u, cellChebyshev(st.stand, aim), st.travelTicks);
      const auto ev = game::pe32AiScoreTerrainSpell(false, ai, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(43u, targetSlot, aim,
                     WizardTacticalContext::biased(ev.finalScore, ctx.defPref),
                     st.travelTicks, st.stand);
    };
    for (const auto &ef : s.effects) {
      if (!ef.active || !ef.extended || isAllied(c, ctx.owner, int(ef.extended->owner)))
        continue;
      if (ef.extended->kind == cs::NativeExtendedEffectKind::totem ||
          ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone ||
          ef.extended->kind == cs::NativeExtendedEffectKind::bombardment) {
        evalDisenchantAt(v.actor, ef.extended->aim, std::nullopt, 60);
      }
    }
    for (unsigned eid : ctx.enemies) {
      const auto &e = c.world.creatures[eid];
      const auto &em = c.maintenance.at(eid);
      const auto &ee = c.execution.at(eid);
      if (ee.mitigation90 > 0 || em.timer94 > 0 || em.status778 > 0 || em.lifespan > 0)
        evalDisenchantAt(eid, e.ai.position, eid, 0);
    }
  }
}

// 3. Ally Buffs (74 Iron Skin, 85 Invisibility, 42 Blood Lust, 82 Self/Group Haste,
//    83 Excalibur, 78 Scythian Bow, 84 Ornithopter)
void evaluateWizardAllyBuffs(WizardTacticalContext &ctx) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &wizard = ctx.wizard;
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  const unsigned obsRange = pe32ObservedAttackRange(s);
  const unsigned obsRange78 = pe32ObservedAttackRange(s, 78u);

  for (unsigned aid : ctx.allies) {
    const auto &a = c.world.creatures[aid];
    if (a.block7c)
      continue;
    const auto &am = c.maintenance.at(aid);
    const auto &ae = c.execution.at(aid);
    const bool combatAlly = isCombatCreature(a.ai.type);
    const unsigned overlayMode = pe32OverlayMode(a, am);
    const auto &allyMetrics = ctx.metricsOf(aid);
    const auto allyThreats = ctx.threatsForAlly(aid, 6u);
    // Exact PE32 observation range max(SPELL[93..95].Range) without global fallback:
    const auto allyAreaAllies = ctx.collectPe32ObsGroup(
        ctx.allies, a.ai.position, obsRange,
        game::pe32AiObsFilterForStrictOwnedIn3DRange());
    const auto allyAreaEnemies = ctx.collectPe32ObsGroup(
        ctx.enemies, a.ai.position, obsRange,
        game::pe32AiObsFilterForHostilesIn3DRange());

    auto makeAllyBuffInput = [&](unsigned spellId, unsigned castDist, int delayTicks,
                                 const std::vector<game::Pe32AiCreatureMetrics> &areaAllies,
                                 const std::vector<game::Pe32AiCreatureMetrics> &areaEnemies) {
      game::Pe32AiAllyBuffInput bi;
      bi.target = allyMetrics;
      bi.targetIsCaster = (aid == v.actor);
      bi.regionalDanger = ctx.dangerForActor(a);
      bi.threats = allyThreats;
      bi.areaAllies = areaAllies;
      bi.areaEnemies = areaEnemies;
      const double ironDur =
          (s.spells.size() > 74u && s.spells[74].duration > 0) ? double(s.spells[74].duration) : 0.0;
      const double hasteDur =
          (s.spells.size() > 82u && s.spells[82].duration > 0) ? double(s.spells[82].duration) : 0.0;
      bi.defenseRemainingRatio =
          ae.mitigation90 > 0u
              ? (ironDur > 0.0 ? std::clamp(double(ae.mitigation90) / ironDur, 0.0, 1.0) : 0.5)
              : 0.0;
      // Exact Chaos.exe 0x0045cd19: Blood Lust secondary seed uses Haste (+0x778 = status778), not Excalibur (+0x821).
      bi.secondaryRemainingRatio =
          am.status778 > 0u
              ? (hasteDur > 0.0 ? std::clamp(double(am.status778) / hasteDur, 0.0, 1.0) : 0.5)
              : 0.0;
      // Exact Chaos.exe 0x0045ce50 (TaskKind52::NextBloodLustCandidate):
      // unthreatened ally flips seed from -0.6 to +0.6 iff caster's active task is Kind 6.
      bi.attackTaskActive =
          (activeTaskKindForActor(c, s, ctx.owner, v.actor) == 6u);
      bi.ctx = ctx.groupCtx;
      bi.cast = ctx.makeCastCommon(spellId, castDist, delayTicks);
      return bi;
    };

    // Exact Chaos.exe 0x0044f460 (TaskKind39 Iron Skin 74):
    // requires nearby opponents within max(SPELL[93..95].Range) (no global fallback).
    if (ctx.readyNow(74) && ae.mitigation90 == 0 && !allyAreaEnemies.empty() &&
        !hasPendingTargetedSpell(s, 74, aid)) {
      if (const auto st = ctx.resolveSpellStand(74u, aid, a.ai.position, false, true, 0u, 50);
          st.found) {
        const auto ev = game::pe32AiScoreIronSkin(
            makeAllyBuffInput(74u, cellChebyshev(st.stand, a.ai.position),
                              st.travelTicks, allyAreaAllies, allyAreaEnemies),
            ctx.aiSlots);
        if (ev.admissible)
          ctx.consider(74u, aid, a.ai.position,
                       WizardTacticalContext::biased(ev.finalScore, ctx.defPref),
                       st.travelTicks, st.stand);
      }
    }

    // Exact Chaos.exe 0x0045b690 (TaskKind51 Invisibility 85):
    // admits ANY moving (behavior == 2) non-invisible ally without +0x7c or +0x78c,
    // using max(SPELL[93..95].Range) for empty-threat area observation.
    if (ctx.readyNow(85) && am.status78c == 0u && a.ai.behavior == 2u &&
        a.specialVision == 0u && !hasPendingTargetedSpell(s, 85, aid)) {
      if (const auto st = ctx.resolveSpellStand(85u, aid, a.ai.position, false, true, 0u, 50);
          st.found) {
        const auto ev = game::pe32AiScoreInvisibility(
            makeAllyBuffInput(85u, cellChebyshev(st.stand, a.ai.position),
                              st.travelTicks, allyAreaAllies, allyAreaEnemies),
            ctx.aiSlots);
        if (ev.admissible) {
          const bool woundedTarget = a.ai.health * 3u < a.ai.maximumHealth * 2u;
          const int invisPref = woundedTarget ? ctx.evadePref : ctx.wEvade;
          ctx.consider(85u, aid, a.ai.position,
                       WizardTacticalContext::biased(ev.finalScore, invisPref),
                       st.travelTicks, st.stand);
        }
      }
    }

    if (!ctx.enemies.empty() && combatAlly && ctx.readyNow(42) && am.timer94 == 0 &&
        !hasPendingTargetedSpell(s, 42, aid)) {
      if (const auto st = ctx.resolveSpellStand(42u, aid, a.ai.position, false, true, 0u, 50);
          st.found) {
        const auto ev = game::pe32AiScoreBloodLust(
            makeAllyBuffInput(42u, cellChebyshev(st.stand, a.ai.position),
                              st.travelTicks, allyAreaAllies, allyAreaEnemies),
            ctx.aiSlots);
        if (ev.admissible)
          ctx.consider(42u, aid, a.ai.position,
                       WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                       st.travelTicks, st.stand);
      }
    }

    // Exact Chaos.exe 0x0045d4d0 (TaskKind53 Self Haste 82, owner_campaign_movement_spells.cpp):
    // - Moving unhasted caster (aid == v.actor, behavior == 2, dest != pos, status778 == 0).
    // - excess = octMetric3(2*dx, 2*dy, dz) - max(SPELL[93..95].Range); reject if <= 0.
    // - Up to 2 independent bonuses: activeTaskKind in {1, 12} and (+0x668 || engaged).
    // - Area fold runs only when local enemies within obsRange are non-empty.
    if (aid == v.actor && wizard.ai.behavior == 2u &&
        !(wizard.destination == wizard.ai.position) && ctx.readyNow(82) &&
        am.status778 == 0u && !hasPendingTargetedSpell(s, 82, aid)) {
      const std::int32_t travel =
          pe32WrappedTravelMetric(wizard.ai.position, wizard.destination, dims, wrapToroidal);
      const std::int32_t excess = travel - std::int32_t(obsRange);
      if (excess > 0) {
        const unsigned activeKind = activeTaskKindForActor(c, s, ctx.owner, v.actor);
        const std::int32_t bonuses =
            std::int32_t(activeKind == 1u || activeKind == 12u) +
            std::int32_t(wizard.ai.incoming != 0u || wizard.ai.engaged != 0u);
        game::Pe32AiHasteInput hi;
        hi.isSelfMoveHaste = true;
        hi.travelDistance = excess;
        hi.bonusCount = bonuses;
        hi.targetGroup = allyAreaAllies.empty()
                             ? std::vector<game::Pe32AiCreatureMetrics>{allyMetrics}
                             : allyAreaAllies;
        hi.enemyGroup = allyAreaEnemies;
        hi.ctx = ctx.groupCtx;
        hi.cast = ctx.makeCastCommon(82u, 0u, 0);
        const auto ev = game::pe32AiScoreHaste(hi, ctx.aiSlots);
        if (ev.admissible)
          ctx.consider(82u, aid, a.ai.position,
                       WizardTacticalContext::biased(ev.finalScore, ctx.defPref),
                       0, wizard.ai.position);
      }
    }

    // Exact Chaos.exe 0x0044fbb0 (TaskKind42 Excalibur 83):
    // admits all allies including wizards, excluding existing overlay (0x51fef0 != 0)
    // and Lucifer's Farewell (+0x78c != 0).
    if (!ctx.enemies.empty() && ctx.readyNow(83) && overlayMode == 0u &&
        am.status78c == 0u && !hasPendingTargetedSpell(s, 83, aid)) {
      if (const auto st = ctx.resolveSpellStand(83u, aid, a.ai.position, false, true, 0u, 50);
          st.found) {
        const auto ev = game::pe32AiScoreExcalibur(
            makeAllyBuffInput(83u, cellChebyshev(st.stand, a.ai.position),
                              st.travelTicks, allyAreaAllies, allyAreaEnemies),
            ctx.aiSlots);
        if (ev.admissible)
          ctx.consider(83u, aid, a.ai.position,
                       WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                       st.travelTicks, st.stand);
      }
    }

    // Exact Chaos.exe 0x004502b0 (TaskKind43 Scythian Bow 78):
    // excludes overlay (0x51fef0 != 0) and +0x78c, and uses max(r93, r94, r95, r78)
    // without global fallback when local opponents are empty.
    if (!ctx.enemies.empty() && ctx.readyNow(78) && overlayMode == 0u &&
        am.status78c == 0u && !hasPendingTargetedSpell(s, 78, aid)) {
      if (const auto st = ctx.resolveSpellStand(78u, aid, a.ai.position, false, true, 0u, 50);
          st.found) {
        const auto area78Allies =
            obsRange78 == obsRange
                ? allyAreaAllies
                : ctx.collectPe32ObsGroup(ctx.allies, a.ai.position, obsRange78,
                                          game::pe32AiObsFilterForStrictOwnedIn3DRange());
        const auto area78Enemies =
            obsRange78 == obsRange
                ? allyAreaEnemies
                : ctx.collectPe32ObsGroup(ctx.enemies, a.ai.position, obsRange78,
                                          game::pe32AiObsFilterForHostilesIn3DRange());
        const auto ev = game::pe32AiScoreScythianBow(
            makeAllyBuffInput(78u, cellChebyshev(st.stand, a.ai.position),
                              st.travelTicks, area78Allies, area78Enemies),
            ctx.aiSlots);
        if (ev.admissible)
          ctx.consider(78u, aid, a.ai.position,
                       WizardTacticalContext::biased(ev.finalScore, ctx.defPref),
                       st.travelTicks, st.stand);
      }
    }

    // Exact Chaos.exe 0x00450970 (TaskKind48 Ornithopter 84):
    // excludes existing overlay (0x51fef0 != 0), +0x78c, already-flying (+0x104 / canFly),
    // species 22 (Spying Eye), stationary non-caster (behavior != 2 && aid != caster),
    // and blocked overhead tile (x, y, z+1).
    const bool alreadyFlying84 =
        a.flag104 != 0u || a.ai.flying != 0u ||
        (a.ai.type < ctx.profile.native.types.size() &&
         ctx.profile.native.types[a.ai.type].canFly);
    if (!ctx.enemies.empty() && ctx.readyNow(84) && overlayMode == 0u &&
        am.status78c == 0u && !alreadyFlying84 && a.ai.type != 22u &&
        (a.ai.behavior == 2u || aid == v.actor) &&
        hasClearOverheadCell(c, a) && !hasPendingTargetedSpell(s, 84, aid)) {
      if (const auto st = ctx.resolveSpellStand(84u, aid, a.ai.position, false, true, 0u, 50);
          st.found) {
        const auto ev = game::pe32AiScoreOrnithopter(
            makeAllyBuffInput(84u, cellChebyshev(st.stand, a.ai.position),
                              st.travelTicks, allyAreaAllies, allyAreaEnemies),
            ctx.aiSlots);
        if (ev.admissible)
          ctx.consider(84u, aid, a.ai.position,
                       WizardTacticalContext::biased(ev.finalScore, ctx.defPref),
                       st.travelTicks, st.stand);
      }
    }
  }

  // Exact Chaos.exe 0x0045db60 (TaskKind54 Group Haste 82, owner_campaign_group_haste.cpp):
  // - Evaluates per root owner source group (all-or-nothing: any unhurried member that is
  //   not moving, has destination == wizard.position, or is out of Spell 82 range rejects
  //   that group).
  // - Counts alreadyHurried for every eligible member with status778 > 0 (regardless of stance).
  // - Subtracts max(SPELL[93..95].Range), NOT a.rangedDistance.
  if (ctx.readyNow(82)) {
    std::vector<std::vector<unsigned>> candidateGroups;
    if (c.native.ownerSources) {
      for (const auto &sp : c.native.ownerSources->planners) {
        if (!sp.planner || int(sp.planner->owner) != ctx.owner)
          continue;
        std::vector<unsigned> members = sp.planner->members;
        if (members.empty() && sp.planner->actor < c.world.creatures.size())
          members.push_back(sp.planner->actor);
        if (!members.empty())
          candidateGroups.push_back(std::move(members));
      }
    }
    if (candidateGroups.empty()) {
      for (const auto &ord : s.strategic.orders) {
        if (!ord.complete && int(ord.owner) == ctx.owner && !ord.members.empty())
          candidateGroups.push_back(ord.members);
      }
    }
    if (candidateGroups.empty()) {
      // Direct fixture fallback without pre-installed ownerSources: split into
      // non-wizard squad and full owned army so a stationary wizard does not
      // veto a moving escort group while still honoring all-or-nothing inside each group.
      std::vector<unsigned> nonWizardOwned;
      std::vector<unsigned> allOwned;
      for (unsigned aid : ctx.allies) {
        if (c.world.creatures[aid].ai.owner != ctx.owner)
          continue;
        allOwned.push_back(aid);
        if (aid != v.actor)
          nonWizardOwned.push_back(aid);
      }
      if (!nonWizardOwned.empty())
        candidateGroups.push_back(std::move(nonWizardOwned));
      if (allOwned.size() >= 2u)
        candidateGroups.push_back(std::move(allOwned));
    }

    const unsigned hRange = unsigned(std::max(1, s.spells.at(82u).range));
    for (const auto &groupSlots : candidateGroups) {
      std::int32_t alreadyHurried = 0;
      std::int32_t unhurriedCount = 0;
      bool includesCaster = false;
      bool groupRejected = false;
      std::int32_t totalTravelMetric = 0;
      std::vector<game::Pe32AiCreatureMetrics> groupMembers;
      unsigned bestGroupTarget = UINT32_MAX;
      std::int32_t bestMemberTravel = -1;
      m::Cell bestGroupPos{};

      for (unsigned aid : groupSlots) {
        if (aid >= c.world.creatures.size())
          continue;
        const auto &a = c.world.creatures[aid];
        if (!living(a) || a.ai.owner != ctx.owner || a.block7c)
          continue;
        const auto &am = c.maintenance.at(aid);
        groupMembers.push_back(ctx.metricsOf(aid));
        if (am.status778 > 0u) {
          ++alreadyHurried;
          continue;
        }
        if (a.ai.behavior != 2u || a.destination == wizard.ai.position ||
            hasPendingTargetedSpell(s, 82u, aid) ||
            unsigned(m::creatureDistance(wizard.ai.position, a.ai.position, dims)) >
                hRange * 2u) {
          groupRejected = true;
          break;
        }
        const std::int32_t travel =
            pe32WrappedTravelMetric(a.ai.position, a.destination, dims, wrapToroidal);
        ++unhurriedCount;
        if (aid == v.actor)
          includesCaster = true;
        totalTravelMetric += travel;
        const std::int32_t rankTravel = travel + (aid == v.actor ? 0 : 1000);
        if (rankTravel > bestMemberTravel) {
          bestMemberTravel = rankTravel;
          bestGroupTarget = aid;
          bestGroupPos = a.ai.position;
        }
      }

      if (groupRejected || bestGroupTarget == UINT32_MAX || unhurriedCount <= 0 ||
          (includesCaster && unhurriedCount == 1))
        continue;

      const int multiWait = ctx.waitFn(v.actor, 82u, unsigned(unhurriedCount));
      if (multiWait < 0 || multiWait > WizardTacticalContext::kMaxManaWaitTicks)
        continue;

      game::Pe32AiGroupHasteInput ghi;
      ghi.alreadyHurried = alreadyHurried;
      ghi.unhurriedCount = unhurriedCount;
      ghi.includesCaster = includesCaster;
      ghi.totalTravelMetric = totalTravelMetric;
      ghi.maxRange = std::int32_t(obsRange);
      ghi.groupMembers = std::move(groupMembers);
      ghi.enemyGroup = ctx.enemyMetrics;
      ghi.ctx = ctx.groupCtx;
      ghi.cast = ctx.makeCastCommon(
          82u, cellChebyshev(wizard.ai.position, bestGroupPos), multiWait);
      const auto ev = game::pe32AiScoreGroupHaste(ghi, ctx.aiSlots);
      if (ev.admissible) {
        ctx.consider(82u, bestGroupTarget, bestGroupPos,
                     WizardTacticalContext::biased(ev.finalScore, ctx.defPref),
                     multiWait, wizard.ai.position);
      }
    }
  }
}

// 5. Sacrifice Spells (79 Lucifer's Farewell, 90 Creature Explode, 60 Unsummon)
void evaluateWizardSacrificeSpells(WizardTacticalContext &ctx) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &wizard = ctx.wizard;

  if ((ctx.readyNow(79) || ctx.readyNow(90)) && !ctx.enemies.empty()) {
    for (unsigned sacSpell : {79u, 90u}) {
      if (!ctx.readyNow(sacSpell))
        continue;
      const unsigned blastRad =
          (sacSpell < s.spellMeta.size() && s.spellMeta[sacSpell].radius > 0u)
              ? s.spellMeta[sacSpell].radius
              : 3u;
      const std::int32_t baseDmg =
          (sacSpell < s.spells.size() && s.spells[sacSpell].magnitude > 0)
              ? s.spells[sacSpell].magnitude
              : (sacSpell == 90u ? 60 : 50);
      for (unsigned aid : ctx.allies) {
        const auto &a = c.world.creatures[aid];
        if (m::isWizardKind(a.ai.kind) || a.ai.owner != ctx.owner)
          continue;
        const auto wave = propagateNativeBlastWave(
            c, ctx.profile, a.ai.position, baseDmg, 10, false);
        const auto colEnemies =
            ctx.collectBlastExposedMetrics(ctx.enemies, a.ai.position, blastRad, wave);
        if (colEnemies.empty())
          continue;
        const auto st = ctx.resolveSpellStand(sacSpell, aid, a.ai.position, false, true, 0u, 50);
        if (!st.found)
          continue;
        game::Pe32AiLucifersFarewellInput li;
        li.target = ctx.metricsOf(aid);
        li.baseDamage = baseDmg;
        li.healthScale = 1;
        li.ironSkinPct = ctx.spellIronSkinPct;
        li.collateralEnemies = colEnemies;
        li.collateralAllies =
            ctx.collectBlastExposedMetrics(ctx.allies, a.ai.position, blastRad, wave, aid);
        li.threats = ctx.threatsForAlly(aid, 5u);
        li.ctx = ctx.groupCtx;
        li.cast = ctx.makeCastCommon(sacSpell, cellChebyshev(st.stand, a.ai.position),
                                     st.travelTicks);
        const auto ev = game::pe32AiScoreLucifersFarewell(li, ctx.aiSlots);
        if (ev.admissible)
          ctx.consider(sacSpell, aid, a.ai.position,
                       WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                       st.travelTicks, st.stand);
      }
    }
  }

  if (ctx.readyNow(60) && ctx.ownedCombatCount >= 2 &&
      (ctx.effectiveManaFp8 >> 8) * 2 < int(v.maximumMana)) {
    for (unsigned aid : ctx.allies) {
      const auto &a = c.world.creatures[aid];
      if (m::isWizardKind(a.ai.kind) || a.ai.owner != ctx.owner || a.block7c)
        continue;
      const auto &ae = c.execution.at(aid);
      if (ae.mitigation90 > 0u)
        continue;
      game::Pe32AiUnsummonInput ui;
      ui.maxMana = std::int32_t(v.maximumMana);
      ui.casterDanger = ctx.casterDanger;
      ui.targetDistance =
          std::int32_t(cellChebyshev(wizard.ai.position, a.ai.position));
      ui.targetHoldingOrIdle = (a.ai.behavior == 0u || a.ai.behavior == 6u);
      ui.ownedGroup = ctx.friendlyMetrics;
      ui.enemyGroup = ctx.enemyMetrics;
      ui.ctx = ctx.groupCtx;
      ui.cast = ctx.makeCastCommon(60u, cellChebyshev(wizard.ai.position, a.ai.position));
      const auto ev = game::pe32AiScoreUnsummon(ui, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(60u, aid, a.ai.position, float(ev.finalScore));
    }
  }
}

// 6. Summoning (all 23 dynamic species, 52 Raise Dead, 86 Illusion)
void evaluateWizardSummonSpells(WizardTacticalContext &ctx) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &wizard = ctx.wizard;

  // Exact Chaos.exe brain1 Kind-15 (0x4420d0 / 0x4422a0 / 0x4426d0):
  //  - Does NOT require visible enemies; proactively builds army up to capacity - 2
  //    when unthreatened, unlocking the remaining 2 slots under danger (ratio >= 0.2
  //    or nearby enemy within 10 tiles).
  const unsigned summonCap = v.spellbook.enabled ? v.spellbook.controlLimit : 4u;
  double dangerRatio = 0.0;
  if (c.native.regionalDanger && ctx.owner >= 0 && ctx.owner < 8) {
    const auto &st = c.native.regionalDanger->state;
    dangerRatio = double(st.dangerTotals.at(unsigned(ctx.owner))) /
                  double(st.deductionTotals.at(unsigned(ctx.owner)) + 1);
  }
  bool nearbyEnemyThreat = false;
  for (unsigned eid : ctx.enemies) {
    if (cellChebyshev(wizard.ai.position, c.world.creatures[eid].ai.position) <= 10u) {
      nearbyEnemyThreat = true;
      break;
    }
  }
  const bool capacityAdmitted =
      ctx.ownedCombatCount < summonCap &&
      (ctx.ownedCombatCount + 2u < summonCap || dangerRatio >= 0.2 ||
       nearbyEnemyThreat || (summonCap <= 2u && !ctx.enemies.empty()));
  if (!capacityAdmitted || ctx.profile.dynamicSpecies.empty())
    return;

  unsigned freeSlots = 0;
  for (const auto &member : c.world.creatures)
    if (cs::nativeWorldSummonAvailable(c, member.ai.slot))
      ++freeSlots;
  if (freeSlots == 0)
    return;

  std::vector<unsigned> learnedSpecies;
  for (unsigned sp : allCreatureSpecies())
    // Exact Chaos.exe 0x004420d0 (prepareCampaignSummonTask): Kind 15
    // restricts combat summons to species 1..21 and 23 (skipping 22 Spying Eye,
    // which is evaluated by Kind 16 below).
    if (sp != 22u && v.learned[sp] && ctx.profile.dynamicSpecies.count(sp) != 0)
      learnedSpecies.push_back(sp);
  if (!learnedSpecies.empty()) {
    std::vector<unsigned> friendlySpecies;
    for (unsigned aid : ctx.allies) {
      const auto &a = c.world.creatures[aid];
      if (a.ai.owner == ctx.owner && isCombatCreature(a.ai.type))
        friendlySpecies.push_back(a.ai.type);
    }
    constexpr double capacityWeight = 0x1.999999999999ap-3; // 0.2 (0x5c5b90)
    const double capBonus =
        capacityWeight -
        m::campaign_summon::scoreProduct(double(ctx.ownedCombatCount),
                                         capacityWeight) /
            double(std::max(1u, summonCap));
    // Exact PE32 Kind-15 PrepareSummon (0x0044220F) + AiScoreCreatureProfile (0x0040F1B0)
    // + Kind-15 capacity/diversity/hostile-mirror + AiScoreSpellCast (0x0040EC70, w=55).
    const double summonBaseScore = game::pe32AiComputeSummonBaseScore(
        ctx.friendlyMetrics, ctx.enemyMetrics, ctx.undeadMask, ctx.aiSlots,
        ctx.strengthMods);
    const unsigned start = (s.summons + v.actor) % unsigned(learnedSpecies.size());
    unsigned bestSp = 0u;
    int bestSpWait = 0;
    float bestSpScore = -2.0f;
    for (unsigned k = 0; k < learnedSpecies.size(); ++k) {
      const unsigned cand = learnedSpecies[(start + k) % learnedSpecies.size()];
      const int w = ctx.spellWaitOf(cand);
      if (w < 0 || w > WizardTacticalContext::kMaxManaWaitTicks)
        continue;
      // Exact Chaos.exe Kind-15 Summon planning cost (owner_campaign_summon.cpp:146).
      ctx.brainCostUnits += 2;
      const auto &candSpecies = ctx.profile.dynamicSpecies.at(cand);
      const auto prof = ctx.scoreCreatureProfile(
          buildSpeciesCandidateMetrics(candSpecies), summonBaseScore,
          ctx.threatMetrics);
      const std::size_t matching = std::size_t(
          std::count(friendlySpecies.begin(), friendlySpecies.end(), cand));
      float spScore = m::campaign_summon::clampScore(prof.finalScore + capBonus);
      spScore = m::campaign_summon::groupScore(
          spScore, friendlySpecies.size(), matching, learnedSpecies.size());
      // Exact Chaos.exe 0x0044256f (owner_campaign_summon.cpp:20):
      // apply the -0.25 hostile mirror penalty ONLY when a visible hostile of
      // the candidate species is a King (rank == 2).
      const bool seenHostileKingSame = std::any_of(
          ctx.enemies.begin(), ctx.enemies.end(), [&](unsigned eid) {
            return c.world.creatures[eid].ai.type == cand &&
                   ctx.metricsOf(eid).rank == 2;
          });
      if (seenHostileKingSame)
        spScore = m::campaign_summon::enemyPenalty(spScore);
      const float finalCandScore = float(
          ctx.applySpellCastCostAndPrior(double(spScore), 55.0, cand, unsigned(w)));
      if (finalCandScore > bestSpScore) {
        bestSpScore = finalCandScore;
        bestSp = cand;
        bestSpWait = w;
      }
    }
    if (bestSp != 0u) {
      // Exact Chaos.exe Kind 15 (0x004426d0 -> 0x00442827 / 0x00442adf / 0x00442db0 ->
      // 0x00417350 StepOneCellTowardCreature): step from nearest visible hostile (or
      // midpoint) toward the wizard along unoccupied air cells to place the summon
      // between the threat and wizard within summon range.
      m::Cell summonAim = wizard.ai.position;
      if (!ctx.enemies.empty()) {
        const auto dims = c.world.dimensions;
        auto isStandableAir = [&](m::Cell q) -> bool {
          if (q.x < 0 || q.x >= dims.x || q.y < 0 || q.y >= dims.y ||
              q.z < 1 || q.z >= dims.z)
            return false;
          const std::size_t belowIdx =
              (std::size_t(q.z - 1) * std::size_t(dims.y) + std::size_t(q.y)) *
                  std::size_t(dims.x) +
              std::size_t(q.x);
          if (belowIdx >= c.native.cells.size())
            return false;
          const auto bk = c.native.cells[belowIdx].kind;
          return bk != 0u && bk < ctx.profile.native.terrain.size() &&
                 ctx.profile.native.terrain[bk].classification_94 == 0x10 &&
                 (ctx.profile.native.terrain[bk].flags_b0 & 0x08u) != 0u;
        };
        auto trySteppedAim = [&](m::Cell start) -> std::optional<m::Cell> {
          m::Cell cur = start;
          for (int step = 0; step < 6; ++step) {
            const auto next =
                stepOneCellTowardCreature(c, ctx.profile, cur, wizard.ai.position);
            if (!next)
              break;
            cur = *next;
            if (cur == wizard.ai.position)
              break;
            if (ctx.inRangeCell(bestSp, cur) && isStandableAir(cur))
              return cur;
          }
          return std::nullopt;
        };
        if (const auto fromEnemy = trySteppedAim(ctx.closestEnemyPos)) {
          summonAim = *fromEnemy;
        } else {
          const m::Cell mid{(ctx.closestEnemyPos.x + wizard.ai.position.x) / 2,
                            (ctx.closestEnemyPos.y + wizard.ai.position.y) / 2,
                            (ctx.closestEnemyPos.z + wizard.ai.position.z) / 2};
          if (const auto fromMid = trySteppedAim(mid))
            summonAim = *fromMid;
        }
      }
      ctx.consider(bestSp, v.actor, summonAim, bestSpScore, bestSpWait);
    }
  }

  // Exact Chaos.exe 0x00449020 (TaskKind26::PrepareRaiseDead, owner_campaign_scout_raise.cpp):
  // - Requires control-limit headroom (used < limit).
  // - Requires either an active registered corpse OR a graveyard tile within
  //   SPELL[52].Range / 2 (shr ebx, 1 at 0x004491f6); never falls back to wizard.position.
  if (ctx.readyNow(52) && ctx.ownedCombatCount < summonCap) {
    const unsigned rdRange = unsigned(std::max(1, s.spells.at(52).range));
    std::optional<m::Cell> rdTarget =
        findNearestRegisteredCorpse(c, wizard.ai.position, rdRange);
    if (!rdTarget) {
      const auto dims = c.world.dimensions;
      const bool wrapToroidal = ctx.profile.navigationSeal.empty();
      auto isGraveyardTile = [&](std::int32_t x, std::int32_t y, std::int32_t z) -> bool {
        const auto info = ctx.probeCellForAi(x, y, z);
        return info.tileId != 0u &&
               (info.flagsB0 & game::kPe32TerrainFlagGraveyard) != 0u;
      };
      const auto graveCache = game::pe32AiBuildGraveyardCache(
          {dims.x, dims.y, dims.z}, isGraveyardTile);
      game::Pe32AiGridCell nearestGrave{};
      const int graveSearchRange = std::max(1, int(rdRange / 2u));
      if (game::pe32AiHasGraveyardInRange(
              graveCache,
              {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z},
              graveSearchRange, {dims.x, dims.y, dims.z}, wrapToroidal,
              isGraveyardTile, &nearestGrave)) {
        rdTarget = m::Cell{nearestGrave.x, nearestGrave.y, nearestGrave.z};
      }
    }
    if (rdTarget) {
      const m::Cell rdAim = *rdTarget;
      const auto st = ctx.resolveSpellStand(52u, v.actor, rdAim, false, true, 0u, 50);
      const LoadedSpecies *rdSp = nullptr;
      for (unsigned undeadId : {11u, 14u, 13u}) { // Skeleton, Zombie, Wraith
        if (const auto it = ctx.profile.dynamicSpecies.find(undeadId);
            it != ctx.profile.dynamicSpecies.end()) {
          rdSp = &it->second;
          break;
        }
      }
      if (!rdSp && !ctx.profile.dynamicSpecies.empty())
        rdSp = &ctx.profile.dynamicSpecies.begin()->second;
      if (st.found && rdSp) {
        // Exact Chaos.exe Kind-26 Raise Dead planning cost (owner_campaign_scout_raise.cpp:265).
        ctx.brainCostUnits += 1;
        const double summonBase = game::pe32AiComputeSummonBaseScore(
            ctx.friendlyMetrics, ctx.enemyMetrics, ctx.undeadMask, ctx.aiSlots,
            ctx.strengthMods);
        const auto prof = ctx.scoreCreatureProfile(
            buildSpeciesCandidateMetrics(*rdSp, true), summonBase, ctx.threatMetrics);
        const int rdDelay = std::max(st.travelTicks, std::max(0, ctx.spellWaitOf(52u)));
        const double castVal = ctx.applySpellCastCostAndPrior(
            prof.finalScore, 55.0, 52u, unsigned(std::max(0, rdDelay)));
        ctx.consider(52u, v.actor, rdAim, float(castVal), rdDelay, st.stand);
      }
    }
  }

  // Exact Chaos.exe 0x0045DC90..0x0045E3A9 (TaskKind57::PrepareIllusion / NextCandidate,
  // owner_campaign_actor_utility.cpp):
  // - Requires 3-slot capacity headroom (used + 2 < limit).
  // - Scans strict-owned allies (0x00410EF1) and visible hostiles within SPELL[86].Range
  //   (0x0045DD4E / 0x0045E124) and visible to caster->owner (0x0045E092).
  // - Allows cloning wizards when fewer than 2 allied wizard illusions currently exist (0x0045DEED).
  // - Subtracts 0.33 per hostile active wizard observed with SPELL_43 Disenchant (0x0045E363).
  if (ctx.readyNow(86) && ctx.ownedCombatCount + 2u < summonCap) {
    unsigned existingWizardIllusions = 0u;
    for (unsigned aid : ctx.allies) {
      const auto &a = c.world.creatures[aid];
      if (a.ai.owner != ctx.owner || !m::isWizardKind(a.ai.kind))
        continue;
      const auto &am = c.maintenance.at(aid);
      const bool isIllusion = (a.block7c != 0u) || (am.lifespan > 0 && a.block723 == 0u);
      if (isIllusion)
        ++existingWizardIllusions;
    }
    const bool includeWizards = existingWizardIllusions < 2u;
    std::int32_t disenchantHostileCount = 0;
    if (ctx.owner >= 0 && ctx.owner < 8 && 43u < s.admission.spells.size()) {
      for (unsigned eo = 0u; eo < 8u; ++eo) {
        if (isAllied(c, ctx.owner, int(eo)) || !findOwnerWizardConst(c, int(eo)))
          continue;
        if (s.admission.spells[43u].observed[unsigned(ctx.owner)][eo] != 0u)
          ++disenchantHostileCount;
      }
    }
    const unsigned illRange = ctx.spellRangeOf(86u);
    const auto dims = c.world.dimensions;
    const double summonBase = game::pe32AiComputeSummonBaseScore(
        ctx.friendlyMetrics, ctx.enemyMetrics, ctx.undeadMask, ctx.aiSlots,
        ctx.strengthMods);
    const auto &illThreats =
        ctx.threatMetrics.empty() ? ctx.enemyMetrics : ctx.threatMetrics;
    std::vector<unsigned> illCandidates;
    illCandidates.reserve(ctx.allies.size() + ctx.enemies.size());
    for (unsigned aid : ctx.allies) {
      const auto &a = c.world.creatures[aid];
      if (a.ai.owner != ctx.owner)
        continue;
      if (unsigned(m::creatureDistance(wizard.ai.position, a.ai.position, dims)) >
          illRange * 2u)
        continue;
      if (aid != v.actor && ctx.owner >= 0 && ctx.owner < 8 &&
          a.ai.visible[unsigned(ctx.owner)] == 0u)
        continue;
      illCandidates.push_back(aid);
    }
    for (unsigned eid : ctx.enemies) {
      const auto &e = c.world.creatures[eid];
      if (unsigned(m::creatureDistance(wizard.ai.position, e.ai.position, dims)) >
          illRange * 2u)
        continue;
      illCandidates.push_back(eid);
    }
    for (unsigned cid : illCandidates) {
      const auto &cand = c.world.creatures[cid];
      if (cand.block7c != 0u)
        continue;
      if (!includeWizards && m::isWizardKind(cand.ai.kind))
        continue;
      const auto st = ctx.resolveSpellStand(86u, cid, cand.ai.position, false, true, 0u, 50);
      if (!st.found)
        continue;
      // Exact Chaos.exe 0x0045E2AD (owner_campaign_actor_utility.cpp:179): -1 budget per candidate.
      ctx.brainCostUnits += 1;
      const unsigned castDist = cellChebyshev(st.stand, cand.ai.position);
      const auto prof =
          ctx.scoreCreatureProfile(ctx.metricsOf(cid), summonBase, illThreats);
      game::Pe32AiIllusionInput ii;
      ii.creatureProfileScore = prof.finalScore;
      ii.disenchantHostileCount = disenchantHostileCount;
      ii.ownedGroup = ctx.friendlyMetrics;
      ii.enemyGroup = ctx.enemyMetrics;
      ii.ctx = ctx.groupCtx;
      ii.cast = ctx.makeCastCommon(86u, castDist, st.travelTicks);
      const auto ev = game::pe32AiScoreIllusion(ii, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(86u, cid, cand.ai.position, float(ev.finalScore),
                     st.travelTicks, st.stand);
    }
  }
}

// 7. Exact PE32 Kind-16 Spying Eye (spell 22, owner_campaign_scout_raise.cpp / 0x00442860)
void evaluateWizardSpyingEye(WizardTacticalContext &ctx) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &wizard = ctx.wizard;
  if (!v.learned[22u] || ctx.profile.dynamicSpecies.count(22u) == 0 ||
      !ctx.readyNow(22u))
    return;

  const unsigned summonCap = v.spellbook.enabled ? v.spellbook.controlLimit : 4u;
  std::int32_t existingEyes = 0;
  std::int32_t otherOwned = 0;
  std::vector<m::Cell> existingEyePositions;
  for (unsigned aid : ctx.allies) {
    const auto &a = c.world.creatures[aid];
    if (a.ai.owner != ctx.owner)
      continue;
    if (a.ai.type == 22u) {
      ++existingEyes;
      existingEyePositions.push_back(a.ai.position);
    } else {
      ++otherOwned;
    }
  }
  unsigned freeSlotsEye = 0u;
  for (const auto &member : c.world.creatures)
    if (cs::nativeWorldSummonAvailable(c, member.ai.slot))
      ++freeSlotsEye;
  if (freeSlotsEye == 0u ||
      !game::pe32AiSpyingEyeAdmits(std::int32_t(ctx.ownedCombatCount),
                                   std::int32_t(summonCap),
                                   existingEyes, otherOwned))
    return;

  const auto dims = c.world.dimensions;
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  auto wrapAxis = [&](int vCoord, int span) -> int {
    if (!wrapToroidal || span <= 0)
      return vCoord;
    int r = vCoord % span;
    return r < 0 ? r + span : r;
  };
  auto isSolidCell = [&](int x, int y, int z) -> bool {
    const int wx = wrapAxis(x, dims.x);
    const int wy = wrapAxis(y, dims.y);
    if (wx < 0 || wx >= dims.x || wy < 0 || wy >= dims.y || z < 0 || z >= dims.z)
      return true;
    const std::size_t idx = std::size_t((z * dims.y + wy) * dims.x + wx);
    if (idx >= c.native.cells.size())
      return true;
    const unsigned t = c.native.cells[idx].kind;
    if (t == 0u || t >= ctx.profile.native.terrain.size())
      return false;
    return ctx.profile.native.terrain[t].classification_94 != 0;
  };
  auto isVoxelSolidEye = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                             std::int32_t vx, std::int32_t vy, std::int32_t vz) -> bool {
    const int wx = wrapAxis(tx, dims.x);
    const int wy = wrapAxis(ty, dims.y);
    if (tz < 0 || tz >= dims.z || wx < 0 || wx >= dims.x || wy < 0 || wy >= dims.y)
      return true;
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(dims.y) + std::size_t(wy)) * std::size_t(dims.x) +
        std::size_t(wx);
    if (idx >= c.native.cells.size())
      return true;
    const unsigned kind = c.native.cells[idx].kind;
    if (kind == 0u || kind >= ctx.profile.native.terrain.size())
      return false;
    const auto byteVal = std::to_integer<std::uint8_t>(
        ctx.profile.native.terrain[kind].unknown_00[std::size_t(vy + vz * 8)]);
    return (byteVal & static_cast<std::uint8_t>(1u << vx)) != 0u;
  };
  auto clearSightLine = [&](m::Cell a, m::Cell b, std::int32_t maxSubRange) -> bool {
    const game::Pe32IntVec3 subStart{a.x * 32 + 16, a.y * 32 + 16, a.z * 16 + 8};
    const game::Pe32IntVec3 subEnd{b.x * 32 + 16, b.y * 32 + 16, b.z * 16 + 8};
    return game::pe32TraceLineOfSightQuarterSub(
        subStart, subEnd, maxSubRange, dims.x, dims.y, isVoxelSolidEye, {}, wrapToroidal);
  };
  // Exact Chaos.exe 0x004536ad (owner_campaign_scout_raise.cpp:132-133):
  // skip if any hostile already stands in unobstructed sight within caster VIEW_RANGE << 5.
  const std::int32_t casterSightTiles =
      pe32SpeciesViewRange(c, ctx.profile, wizard.ai.type, 12);
  const std::int32_t casterSightSub = std::max<std::int32_t>(32, casterSightTiles * 32);
  const std::int32_t eyeSightTiles =
      pe32SpeciesViewRange(c, ctx.profile, 22u, 12);
  const std::int32_t eyeSightSub = std::max<std::int32_t>(32, eyeSightTiles * 32);
  const m::Cell wizTop{wizard.ai.position.x, wizard.ai.position.y,
                       std::min(dims.z - 1, wizard.ai.position.z +
                                                std::max(1, int(wizard.height)) - 1)};
  for (unsigned eid : ctx.enemies) {
    const auto &e = c.world.creatures[eid];
    const m::Cell eTop{e.ai.position.x, e.ai.position.y,
                       std::min(dims.z - 1, e.ai.position.z +
                                                std::max(1, int(e.height)) - 1)};
    if (clearSightLine(wizTop, eTop, casterSightSub))
      return;
  }

  const int eyeRange = std::max(1, int(s.spells.at(22u).range));
  const int stride = std::max(1, (eyeRange * 2) / 5);
  int probes = 0;
  double bestEyeScore = -2.0;
  m::Cell bestEyeAim = wizard.ai.position;
  bool hasEyeCandidate = false;
  constexpr int kSampleDirs[8][2] = {
      {0, -1}, {1, -1}, {1, 0}, {1, 1},
      {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}};
  for (int ox = -eyeRange; ox <= eyeRange && probes < 30; ox += stride) {
    for (int oy = -eyeRange; oy <= eyeRange && probes < 30; oy += stride) {
      if (ox == 0 && oy == 0)
        continue;
      // Exact Chaos.exe 0x004536f0 / 0x00453708: toroidal X/Y wrap on open realms.
      const int cx = wrapToroidal ? wrapAxis(wizard.ai.position.x + ox, dims.x)
                                  : (wizard.ai.position.x + ox);
      const int cy = wrapToroidal ? wrapAxis(wizard.ai.position.y + oy, dims.y)
                                  : (wizard.ai.position.y + oy);
      if (!wrapToroidal &&
          (cx < 1 || cx >= dims.x - 1 || cy < 1 || cy >= dims.y - 1))
        continue;
      int groundZ = -1;
      for (int z = 1; z < dims.z - 1; ++z) {
        if (!isSolidCell(cx, cy, z) && isSolidCell(cx, cy, z - 1)) {
          groundZ = z;
          break;
        }
      }
      if (groundZ < 0)
        continue;
      m::Cell aim{cx, cy, groundZ};
      if (unsigned(m::creatureDistance(wizard.ai.position, aim, dims)) >
          unsigned(eyeRange) * 2u)
        continue;
      // Exact upperEyeAim (owner_campaign_scout_raise.cpp:34-49): prefer
      // elevated open perch above a solid run when present.
      bool elevated = false;
      for (int uz = aim.z + 1; uz < dims.z - 1; ++uz) {
        if (!isSolidCell(cx, cy, uz))
          continue;
        while (uz < dims.z - 1 && isSolidCell(cx, cy, uz))
          ++uz;
        if (uz < dims.z - 1 && !isSolidCell(cx, cy, uz)) {
          aim.z = uz;
          elevated = true;
        }
        break;
      }
      bool coveredByExistingEye = false;
      for (const auto &ep : existingEyePositions) {
        if (clearSightLine(ep, aim, eyeSightSub)) {
          coveredByExistingEye = true;
          break;
        }
      }
      if (coveredByExistingEye)
        continue;
      ++probes;
      std::int32_t visibleSamples = 0;
      const m::Cell eyeTop{aim.x, aim.y, std::min(dims.z - 1, aim.z + 1)};
      for (const int rad : {4, 8}) {
        for (const auto &d : kSampleDirs) {
          const int sx = wrapToroidal
                             ? wrapAxis(aim.x + d[0] * rad, dims.x)
                             : std::clamp(aim.x + d[0] * rad, 1, std::max(1, dims.x - 2));
          const int sy = wrapToroidal
                             ? wrapAxis(aim.y + d[1] * rad, dims.y)
                             : std::clamp(aim.y + d[1] * rad, 1, std::max(1, dims.y - 2));
          const int sz = std::clamp(aim.z + 1, 1, std::max(1, dims.z - 2));
          if (clearSightLine({sx, sy, sz}, eyeTop, eyeSightSub))
            ++visibleSamples;
        }
      }
      std::int32_t restrictedDirs = 0;
      if (!elevated) {
        for (const auto &d : kSampleDirs) {
          if (isSolidCell(aim.x + d[0], aim.y + d[1], aim.z))
            ++restrictedDirs;
        }
      }
      game::Pe32AiSpyingEyeInput sei;
      sei.aimZ = aim.z;
      sei.elevated = elevated;
      sei.visibleSightSamples = visibleSamples;
      sei.restrictedDirs = restrictedDirs;
      sei.ownedGroup = ctx.friendlyMetrics;
      sei.enemyGroup = ctx.enemyMetrics;
      sei.ctx = ctx.groupCtx;
      sei.cast = ctx.makeCastCommon(22u, cellChebyshev(wizard.ai.position, aim), 0);
      const auto ev = game::pe32AiScoreSpyingEye(sei, ctx.aiSlots);
      if (ev.admissible && (!hasEyeCandidate || ev.finalScore > bestEyeScore)) {
        hasEyeCandidate = true;
        bestEyeScore = ev.finalScore;
        bestEyeAim = aim;
      }
    }
  }
  if (hasEyeCandidate) {
    const int w22 = std::max(0, ctx.spellWaitOf(22u));
    ctx.consider(22u, v.actor, bestEyeAim, float(bestEyeScore),
                 w22, wizard.ai.position);
  }
}

} // namespace

WizardTacticalContext::WizardTacticalContext(
    const cs::Continuation &cIn, const Profile &profileIn,
    const cs::NativeWizardController &vIn,
    const std::function<int(unsigned actor, unsigned spell, unsigned count)> &waitFnIn,
    const std::function<bool(unsigned source, unsigned target)> &clearShotFnIn)
    : c(cIn), profile(profileIn), v(vIn), s(*cIn.native.wizards),
      wizard(cIn.world.creatures.at(vIn.actor)), owner(wizard.ai.owner),
      waitFn(waitFnIn), clearShotFn(clearShotFnIn),
      aiSlots(profileIn.aiDecisionProfile.pe32Slots),
      metricsCache(cIn.world.creatures.size()) {
  cachedSpellWait.fill(-2);
  std::vector<game::Pe32ManaInventorySlot> manaInv;
  manaInv.reserve(wizard.inventory.size());
  for (const auto &item : wizard.inventory) {
    manaInv.push_back({item.kind, item.magnitude * item.count,
                       item.available != 0 && item.count != 0});
  }
  effectiveManaFp8 = game::pe32EffectiveManaWithSpritesFp8(
      s.admission.resource.at(v.actor), manaInv);

  wizardCanStepToStand =
      !wizard.block7c && !wizard.block71c && !wizard.block723 &&
      !wizard.blockDE3 && !wizard.ai.engaged && wizard.ai.behavior != 3u;
  wizardMotionSpeed =
      wizard.ai.type < profile.native.types.size() &&
              profile.native.types[wizard.ai.type].scalar.type_3c > 0
          ? int(profile.native.types[wizard.ai.type].scalar.type_3c)
          : 720;

  // Gather living allies & visible enemies.
  for (const auto &a : c.world.creatures) {
    if (!living(a))
      continue;
    if (isAllied(c, owner, a.ai.owner)) {
      allies.push_back(a.ai.slot);
      if (a.ai.owner == owner && isCombatCreature(a.ai.type))
        ++ownedCombatCount;
    } else if (a.ai.visible[unsigned(owner)] && a.ai.type != 27u) {
      // Exact PE32 0x0040F9E0: exclude Hermes (species 0x1b = 27) from hostile AI targets;
      // invisibility (+0x8c specialVision) is already gated by visible[owner] (0x00508ca0),
      // so detected invisible units and attacking Wraiths remain targetable (incl. Subversion +0x8c).
      enemies.push_back(a.ai.slot);
    }
  }

  // Exact PE32 0x0040B420 / 0x0040EBA0 / 0x0040EC70 / 0x0040F1B0 shared context.
  undeadMask = buildUndeadSpeciesMask(profile);
  strengthMods = buildStrengthModifiers(s, profile);
  hostileEnemySpells = buildHostileEnemySpells(c, s, owner);

  (void)metricsOf(v.actor);
  friendlyMetrics.reserve(allies.size());
  ownedManaGain = 0;
  for (unsigned aid : allies) {
    if (c.world.creatures[aid].ai.owner == owner) {
      const auto &fm = metricsOf(aid);
      friendlyMetrics.push_back(fm);
      if (fm.onPowerPoint)
        ownedManaGain += 33;
    }
  }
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

  casterDanger = dangerForActor(wizard);

  groupCtx.undeadSpeciesMask = undeadMask;
  groupCtx.waCreatureCount = std::int32_t(ownedCombatCount);
  groupCtx.waMana = std::int32_t(s.admission.resource.at(v.actor) >> 8);
  groupCtx.waMaxMana = std::int32_t(v.maximumMana);
  groupCtx.waManaGain = ownedManaGain;
  groupCtx.waWizardDanger = casterDanger;
  groupCtx.waWizardHealth = std::int32_t(wizard.ai.health);
  groupCtx.waWizardMaxHealth = std::int32_t(wizard.ai.maximumHealth);
  groupCtx.manaGainPerPop = 33;
  groupCtx.mods = strengthMods;

  // Exact PE32 personality preference weights (0x0040EE3C) from WZD AI weights +
  // CampaignDifficulty aggression offset.
  const bool enemyAi = !isAllied(c, 0, owner);
  const int aggOffset =
      enemyAi ? profile.aiDecisionProfile.difficulty.aiAggressionOffset : 0;
  const int wAgg = std::max(
      0, (v.spellbook.enabled ? std::max(0, v.spellbook.aggressiveAttack) : 100) +
             aggOffset);
  const int wCaut = v.spellbook.enabled ? std::max(0, v.spellbook.cautiousAttack) : 0;
  wEvade = v.spellbook.enabled ? std::max(0, v.spellbook.evadeDetection) : 0;
  const int wRetreat = v.spellbook.enabled ? std::max(0, v.spellbook.retreat) : 100;
  const int wProtect = v.spellbook.enabled ? std::max(0, v.spellbook.protectWizard) : 90;
  offPref = std::clamp(wAgg, 0, 200);
  defPref = std::clamp(std::max(wProtect, wCaut), 0, 200);
  evadePref = std::clamp(std::max(wEvade, wRetreat), 0, 200);

  closestEnemyPos = wizard.ai.position;
  for (unsigned eid : enemies) {
    const unsigned d = cellChebyshev(wizard.ai.position, c.world.creatures[eid].ai.position);
    if (d < closestEnemyDist) {
      closestEnemyDist = d;
      closestEnemyPos = c.world.creatures[eid].ai.position;
    }
  }
  wizardPressured = closestEnemyDist <= 6u || wizard.ai.engaged != 0u;
  wizardThreats = threatsForAlly(v.actor, 6u);
  wizardAreaAllies = collectMetricsNear(allies, wizard.ai.position, 8u);
  wizardAreaEnemies = collectMetricsNear(enemies, wizard.ai.position, 8u);
  spellIronSkinPct =
      (74u < s.spellMeta.size() && s.spellMeta[74u].strength > 0)
          ? s.spellMeta[74u].strength
          : 50;

  // Active Totem of Life (69) / Guardian (70) catalog for 0x00414BC0 fallback targeting.
  for (const auto &ef : s.effects) {
    if (!ef.active || !ef.extended || (ef.spell != 69u && ef.spell != 70u))
      continue;
    activeTotemEntries.push_back({
        ef.spell,
        isAllied(c, owner, int(ef.extended->owner)),
        {ef.extended->aim.x, ef.extended->aim.y, ef.extended->aim.z},
    });
  }
  // Route-aware caster state for 0x00414CC0 caster-in-effect hazard guard.
  casterRouteState = {
      {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z},
      {wizard.destination.x, wizard.destination.y, wizard.destination.z},
      wizard.ai.behavior,
      false,
      0u,
      {}};
  if (v.actor < c.execution.size()) {
    const auto &ex = c.execution[v.actor];
    for (const auto &ord : ex.orders) {
      if (ord.kind == 2u) {
        casterRouteState.hasRegionalRoute = true;
        casterRouteState.routeWaypoints.push_back(
            {ord.destination.x, ord.destination.y, ord.destination.z});
      }
    }
  }
}

int WizardTacticalContext::spellWaitOf(unsigned spell) const {
  if (spell >= 104u || !v.learned[spell])
    return INT_MAX;
  int &entry = cachedSpellWait[spell];
  if (entry == -2)
    entry = waitFn(v.actor, spell, 1);
  return entry;
}

void WizardTacticalContext::consider(unsigned spell, unsigned target,
                                     m::Cell aim, float score, int summonWait,
                                     std::optional<m::Cell> customStand) {
  const float clamped = std::clamp(score, -1.0f, 1.0f);
  // Exact Chaos.exe Brain 1 per-evaluated-candidate notional planning cost
  // (Summon/RaiseDead/Illusion/SpyingEye account for their own exact costs at evaluation time).
  if (spell == 73u) {
    brainCostUnits += 2; // owner_campaign_wizard.cpp:86
  } else if (spell == 33u || spell == 34u || spell == 35u || spell == 38u ||
             spell == 44u || spell == 46u || spell == 50u || spell == 54u ||
             spell == 58u || spell == 60u || spell == 62u || spell == 65u ||
             spell == 69u || spell == 70u || spell == 71u || spell == 72u ||
             spell == 75u || spell == 76u || spell == 77u || spell == 80u ||
             spell == 81u || spell == 87u || spell == 88u || spell == 89u ||
             spell == 91u || spell == 92u) {
    brainCostUnits += 1;
  }
  const int manaW = spell < 104u ? std::max(0, spellWaitOf(spell)) : 0;
  cs::NativeWizardPlan p;
  p.spell = spell;
  p.target = target;
  p.stand = customStand.value_or(wizard.ai.position);
  p.aim = aim;
  p.score = clamped;
  p.summonWait = std::max(std::max(0, summonWait), manaW < INT_MAX ? manaW : 0);
  if (!best || clamped > best->score) {
    if (best)
      runnerUp = best;
    best = p;
  } else if (!runnerUp || clamped > runnerUp->score) {
    runnerUp = p;
  }
}

bool WizardTacticalContext::readyNow(unsigned spell) const {
  const int w = spellWaitOf(spell);
  return w >= 0 && w <= kMaxManaWaitTicks;
}

unsigned WizardTacticalContext::spellRangeOf(unsigned spell) const {
  return unsigned(std::max(1, s.spells.at(spell).range));
}

bool WizardTacticalContext::inRangeCell(unsigned spell, m::Cell targetPos) const {
  return cellChebyshev(wizard.ai.position, targetPos) <= spellRangeOf(spell);
}

ResolvedStand WizardTacticalContext::resolveSpellStand(
    unsigned spell, unsigned targetSlot, m::Cell aimCell, bool requireClearShot,
    bool currentClearShot, unsigned minSelfSafetyRadius, int grant) {
  const auto dims = c.world.dimensions;
  const unsigned rng = spellRangeOf(spell);
  const unsigned curOctDist =
      unsigned(m::creatureDistance(wizard.ai.position, aimCell, dims));
  const bool curSafe =
      minSelfSafetyRadius == 0u ||
      !withinRadius(wizard.ai.position, aimCell, minSelfSafetyRadius);
  if (curOctDist <= rng * 2u && curSafe && (!requireClearShot || currentClearShot))
    return {true, wizard.ai.position, 0};

  constexpr unsigned kMaxStandRadius = 5u;
  if (!wizardCanStepToStand || standSearchBudget <= 0 ||
      curOctDist > (rng + kMaxStandRadius) * 2u + kMaxStandRadius) {
    return {};
  }
  if (!standGeom)
    standGeom.emplace(const_cast<cs::Continuation &>(c), profile.native);

  const bool ballistic = game::pe32IsBallisticCreatureSpell(spell);
  const int cappedGrant = std::min(grant, standSearchBudget);
  game::Pe32AiStandSearchInput sin;
  sin.start = {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z};
  sin.mapWidth = dims.x;
  sin.mapHeight = dims.y;
  sin.mapDepth = dims.z;
  sin.maxExpansions = cappedGrant;
  sin.maxRadiusTiles = int(kMaxStandRadius);
  sin.motionSpeed = wizardMotionSpeed;
  sin.wrapXY = false;

  auto canCastFrom = [&](game::Pe32AiGridCell cand) -> bool {
    const m::Cell cell{cand.x, cand.y, cand.z};
    if (unsigned(m::creatureDistance(cell, aimCell, dims)) > rng * 2u)
      return false;
    if (minSelfSafetyRadius > 0u && withinRadius(cell, aimCell, minSelfSafetyRadius))
      return false;
    if (!requireClearShot)
      return true;
    if (cell == wizard.ai.position)
      return currentClearShot;
    const int dir =
        game::pe32AiCompassDirection8(aimCell.x - cell.x, aimCell.y - cell.y);
    m::Cell muzzleOff{};
    if (spell == 73u)
      muzzleOff = s.admission.muzzle.at(wizard.ai.type).at(unsigned(dir & 7));
    else
      muzzleOff = profile.native.types.at(wizard.ai.type).muzzleOffsets.at(unsigned(dir & 7));
    const std::array<std::int32_t, 3> originSub{
        cell.x * 32 + wizard.aimXY + muzzleOff.x,
        cell.y * 32 + wizard.aimXY + muzzleOff.y,
        cell.z * 16 + wizard.aimZ + muzzleOff.z};
    return hasClearProjectileShotFrom(c, profile, v.actor, targetSlot, spell,
                                      originSub, ballistic);
  };
  auto expandNeighbors = [&](game::Pe32AiGridCell from,
                             std::vector<game::Pe32AiStandNeighbor> &out) {
    constexpr int kDirs[8][3] = {
        {0, -1, 10}, {1, 0, 10}, {0, 1, 10}, {-1, 0, 10},
        {1, -1, 14}, {1, 1, 14}, {-1, 1, 14}, {-1, -1, 14}};
    const m::Cell fromCell{from.x, from.y, from.z};
    for (const auto &d : kDirs) {
      const int nx = from.x + d[0];
      const int ny = from.y + d[1];
      if (nx < 1 || nx >= dims.x - 1 || ny < 1 || ny >= dims.y - 1)
        continue;
      for (int dz : {0, 1, -1}) {
        const int nz = from.z + dz;
        if (nz < 1 || nz >= dims.z - 1)
          continue;
        const m::Cell q{nx, ny, nz};
        unsigned cat = 0u;
        if (standGeom->move(wizard, fromCell, q, cat)) {
          out.push_back({{nx, ny, nz}, d[2]});
          break;
        }
      }
    }
  };

  // Exact Chaos.exe 0x0042ed60 (1-2KB #43 G01/G03/G04/G05/G07):
  // Multi-tick resumable stand search with R250 swap-pop neighbor shuffle,
  // relaxation-time canCastFrom, open-top optimality bound, non-pop budget pause,
  // and predecessor path reconstruction.
  struct ResumableStandSlot {
    std::array<std::uint32_t, 2> stamp{};
    unsigned tick = 0u;
    unsigned spell = 0u;
    unsigned targetSlot = UINT32_MAX;
    m::Cell start{};
    m::Cell aim{};
    bool requireClearShot = false;
    unsigned minSelfSafetyRadius = 0u;
    game::Pe32AiStandSearchState state;
    m::RandomState rng{};
  };
  static thread_local std::unordered_map<unsigned, ResumableStandSlot> sResumableSlots;
  auto &slot = sResumableSlots[v.actor];
  const bool canResume =
      slot.state.initialized &&
      slot.stamp == c.native.profileStamp &&
      c.native.tick > slot.tick && c.native.tick <= slot.tick + 4u &&
      slot.spell == spell && slot.targetSlot == targetSlot &&
      slot.start == wizard.ai.position && slot.aim == aimCell &&
      slot.requireClearShot == requireClearShot &&
      slot.minSelfSafetyRadius == minSelfSafetyRadius;
  if (!canResume) {
    slot.state.reset();
    slot.stamp = c.native.profileStamp;
    slot.spell = spell;
    slot.targetSlot = targetSlot;
    slot.start = wizard.ai.position;
    slot.aim = aimCell;
    slot.requireClearShot = requireClearShot;
    slot.minSelfSafetyRadius = minSelfSafetyRadius;
    const std::uint32_t seed =
        (v.actor * 2654435761u) ^ (spell * 40503u) ^ (targetSlot * 1140071481u) ^
        std::uint32_t((wizard.ai.position.z * dims.y + wizard.ai.position.y) * dims.x +
                      wizard.ai.position.x);
    slot.rng = m::seedRandom(seed);
  }
  slot.tick = c.native.tick;
  std::int32_t sliceBudget = cappedGrant;
  const auto res = game::pe32AiAdvanceSpellCastStand(
      slot.state, sin, sliceBudget, canCastFrom, expandNeighbors,
      [&]() { return m::nextRandom(slot.rng); });
  standSearchBudget = std::max(0, standSearchBudget - res.expanded);
  if (res.expanded > 0)
    brainCostUnits += (res.expanded + 5) / 6; // Exact 0x0042efaa (~6 expansions/unit, 40/tick)
  if (res.paused) {
    // Keep slot.state.initialized == true to resume on the next tick from the unpopped top node.
    return {};
  }
  if (!res.found)
    return {};
  return {true, m::Cell{res.stand.x, res.stand.y, res.stand.z}, res.travelTicks};
}

const game::Pe32AiCreatureMetrics &
WizardTacticalContext::metricsOf(unsigned slot) {
  auto &entry = metricsCache.at(slot);
  if (!entry)
    entry = buildLiveCreatureMetrics(c, profile, slot);
  return *entry;
}

std::int32_t WizardTacticalContext::localEnemyDangerAt(m::Cell cell) const {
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
}

std::int32_t
WizardTacticalContext::dangerForActor(const m::AutonomousCreature &actor) const {
  std::int32_t reg = 0;
  if (c.native.regionalDanger && actor.region >= 0 &&
      unsigned(actor.region) < c.native.regions.size()) {
    reg = m::regionDanger(actor, c.native.regions[unsigned(actor.region)],
                          c.native.regionalRiskPowers);
  }
  return std::max(reg, localEnemyDangerAt(actor.ai.position));
}

std::int32_t WizardTacticalContext::dangerNearCell(m::Cell cell) const {
  std::int32_t reg = 0;
  if (c.native.regionalDanger && !c.native.regions.empty()) {
    std::int32_t bestIdx = -1;
    unsigned bestD = 16u;
    for (std::size_t i = 0u; i < c.native.regions.size(); ++i) {
      const unsigned d = cellChebyshev(c.native.regions[i].position, cell);
      if (d < bestD) {
        bestD = d;
        bestIdx = static_cast<std::int32_t>(i);
      }
    }
    // Exact PE32 0x00523360: returns sentinel 50 (0x32) when no region covers cell.
    reg = game::pe32AiTeleportDestinationDanger(
        bestIdx, static_cast<std::int32_t>(c.native.regions.size()),
        [&](std::int32_t idx) -> std::int32_t {
          return m::regionDanger(wizard, c.native.regions[std::size_t(idx)],
                                 c.native.regionalRiskPowers);
        });
  }
  return std::max(reg, localEnemyDangerAt(cell));
}

std::vector<game::Pe32AiCreatureMetrics>
WizardTacticalContext::collectMetricsNear(const std::vector<unsigned> &slots,
                                          m::Cell center, unsigned radius,
                                          std::optional<unsigned> excludeSlot) {
  std::vector<game::Pe32AiCreatureMetrics> out;
  for (unsigned sid : slots) {
    if (excludeSlot && sid == *excludeSlot)
      continue;
    if (withinRadius(c.world.creatures[sid].ai.position, center, radius))
      out.push_back(metricsOf(sid));
  }
  return out;
}

game::Pe32AiTotemCellInfo
WizardTacticalContext::probeCellForAi(std::int32_t x, std::int32_t y,
                                      std::int32_t z) const {
  const auto dims = c.world.dimensions;
  game::Pe32AiTotemCellInfo info;
  if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
    return info;
  const std::size_t idx =
      (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
      std::size_t(x);
  if (idx >= c.native.cells.size())
    return info;
  const auto &cell = c.native.cells[idx];
  info.tileId = cell.kind;
  info.creatureOccupant = cell.occupant;
  info.itemOccupant = 0xffffu;
  if (cell.kind < profile.native.terrain.size()) {
    info.flagsB0 = profile.native.terrain[cell.kind].flags_b0;
    info.classification94 = profile.native.terrain[cell.kind].classification_94;
  }
  return info;
}

std::vector<game::Pe32AiCreatureMetrics>
WizardTacticalContext::collectPe32ObsGroup(
    const std::vector<unsigned> &slots, m::Cell center, unsigned radius,
    const game::Pe32AiObsGroupFilter &filter,
    std::optional<unsigned> excludeSlot) {
  // Exact PE32 Section B + Group 4 observation-group collectors (0x00419920 +
  // 0x0040f9e0..0x00412cc0, 0x00522610 open-sky) with 3D squared distance,
  // strict-owner, undead/non-undead, Hermes, status/behavior, and 0x004e14a0 voxel LOS.
  std::vector<game::Pe32AiCreatureMetrics> out;
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty();
  const game::Pe32AiGridCell mapDims{dims.x, dims.y, dims.z};
  const game::Pe32AiGridCell aimCell{center.x, center.y, center.z};
  auto isVoxelSolid = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                          std::int32_t vx, std::int32_t vy, std::int32_t vz) -> bool {
    if (tz < 0 || tz >= dims.z || tx < 0 || tx >= dims.x || ty < 0 || ty >= dims.y)
      return true;
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(dims.y) + std::size_t(ty)) * std::size_t(dims.x) +
        std::size_t(tx);
    if (idx >= c.native.cells.size())
      return true;
    const unsigned kind = c.native.cells[idx].kind;
    if (kind == 0u || kind >= profile.native.terrain.size())
      return false;
    const auto byteVal = std::to_integer<std::uint8_t>(
        profile.native.terrain[kind].unknown_00[std::size_t(vy + vz * 8)]);
    return (byteVal & static_cast<std::uint8_t>(1u << vx)) != 0u;
  };
  // Exact Chaos.exe 0x00410500/0x00411e70 (Lure) vs 0x00410860/0x004121c0/0x00411790/0x00412cc0:
  // Lure traces LOS up to CreatureDef[cand.species].VIEW_RANGE << 5;
  // Magic Mist & Totem trace LOS up to radius << 5 (no +32 subcell slack).
  const std::int32_t defaultSubRange = std::max<std::int32_t>(32, int(radius) * 32);
  auto probeFn = [this](std::int32_t x, std::int32_t y, std::int32_t z) {
    return probeCellForAi(x, y, z);
  };
  for (unsigned sid : slots) {
    const auto &cr = c.world.creatures[sid];
    const auto &cm = c.maintenance.at(sid);
    std::int32_t maxSubRange = defaultSubRange;
    if (filter.useCandidateViewRangeLos) {
      const std::int32_t viewTiles = pe32SpeciesViewRange(
          c, profile, cr.ai.type, std::max<std::int32_t>(1, int(radius)));
      maxSubRange = std::max<std::int32_t>(32, viewTiles * 32);
    }
    auto hasClearLos = [&](game::Pe32AiGridCell fromCell,
                           game::Pe32AiGridCell toCell) -> bool {
      const game::Pe32IntVec3 subStart{fromCell.x * 32 + 16, fromCell.y * 32 + 16,
                                       fromCell.z * 16 + 8};
      const game::Pe32IntVec3 subEnd{toCell.x * 32 + 16, toCell.y * 32 + 16,
                                     toCell.z * 16 + 8};
      return game::pe32TraceLineOfSightQuarterSub(
          subStart, subEnd, maxSubRange, dims.x, dims.y, isVoxelSolid, {},
          wrapToroidal);
    };
    game::Pe32AiObsCandidateState csState;
    csState.alive = living(cr);
    csState.visibleToOwner =
        owner >= 0 && owner < 8 && cr.ai.visible[unsigned(owner)] > 0;
    csState.isAlliedToOwner = isAllied(c, owner, cr.ai.owner);
    csState.isStrictOwnedByOwner = (cr.ai.owner == owner);
    csState.isSameAsTarget = excludeSlot && sid == *excludeSlot;
    csState.isWizard = m::isWizardKind(cr.ai.kind);
    csState.isHermes = (cr.ai.type == 27u);
    csState.isUndead =
        (cr.ai.type < profile.native.types.size() &&
         profile.native.types[cr.ai.type].isUndead);
    csState.hasBehavior6 = cr.ai.behavior == 6u;
    csState.hasFlag784 = cm.status780 != 0u;
    csState.hasFlag798 = cm.status819 != 0u;
    csState.hasFlagDE3 = cr.blockDE3 != 0u;
    csState.creatureHeight = std::max<std::int32_t>(1, int(cr.height));
    csState.position = {cr.ai.position.x, cr.ai.position.y, cr.ai.position.z};
    if (filter.requireOpenSky) {
      csState.hasOpenSky = game::pe32AiHasOpenSky(
          csState.position, csState.creatureHeight, dims.z, probeFn);
    }
    if (game::pe32AiMatchesObsGroupFilter(filter, csState, aimCell, int(radius),
                                          mapDims, wrapToroidal, hasClearLos)) {
      out.push_back(metricsOf(sid));
    }
  }
  return out;
}

m::Cell WizardTacticalContext::findTotemHazardCell(m::Cell targetPos,
                                                   unsigned spellId) const {
  // Exact PE32 0x00412fc0 27-offset 3D totem/hazard cell finder (headroom 6 or 7).
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty();
  auto probeFn = [this](std::int32_t x, std::int32_t y, std::int32_t z) {
    return probeCellForAi(x, y, z);
  };
  const auto found = game::pe32AiFindTotemHazardCell(
      {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z},
      {targetPos.x, targetPos.y, targetPos.z}, spellId,
      {dims.x, dims.y, dims.z}, wrapToroidal, probeFn);
  if (found.found)
    return {found.baseCell.x, found.baseCell.y, found.baseCell.z};
  return targetPos;
}

std::vector<game::Pe32AiCreatureMetrics>
WizardTacticalContext::collectBlastExposedMetrics(
    const std::vector<unsigned> &slots, m::Cell center, unsigned radius,
    const game::Pe32BlastWaveGrid &wave, std::optional<unsigned> excludeSlot) {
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
}

std::vector<game::Pe32AiCreatureMetrics>
WizardTacticalContext::threatsForAlly(unsigned aid, unsigned radius) {
  std::vector<game::Pe32AiCreatureMetrics> out;
  const auto &a = c.world.creatures[aid];
  for (unsigned eid : enemies) {
    const auto &e = c.world.creatures[eid];
    const bool targetingA = (e.ai.target == int(aid));
    if (targetingA || withinRadius(e.ai.position, a.ai.position, radius))
      out.push_back(metricsOf(eid));
  }
  return out;
}

game::Pe32AiSpellCastCommon
WizardTacticalContext::makeCastCommon(unsigned spellId, unsigned /*spatialDist*/,
                                      int delayTicks) const {
  game::Pe32AiSpellCastCommon cc;
  cc.manaFp8 = effectiveManaFp8;
  // Exact 0x0040EC70 (-126 SC_MANA_DELAY): max(mana wait ticks, stand travel ticks).
  const int manaW = spellId < 104u ? spellWaitOf(spellId) : 0;
  const int effManaW = (manaW >= 0 && manaW < INT_MAX) ? manaW : 0;
  cc.castRange = std::max(effManaW, std::max(0, delayTicks));
  cc.spellManaCost = spellId < s.admission.spells.size()
                         ? std::int32_t(s.admission.spells[spellId].cost)
                         : 0;
  cc.castCount = 1;
  cc.spellPriorP = spellAiAdjustment(profile, spellId);
  return cc;
}

game::Pe32AiCreatureProfileBreakdown
WizardTacticalContext::scoreCreatureProfile(
    const game::Pe32AiCreatureMetrics &cand, double baseScore,
    const std::vector<game::Pe32AiCreatureMetrics> &threats) const {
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
}

double WizardTacticalContext::applySpellCastCostAndPrior(
    double initialScore, double initialWeight, unsigned spellId,
    unsigned castRange) const {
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
}

} // namespace mnm::encounter::strategic_detail

namespace mnm::encounter {

std::optional<cs::NativeWizardPlan> selectFullWizardTacticalPlan(
    const cs::Continuation &c, const Profile &profile,
    const cs::NativeWizardController &v,
    const std::function<int(unsigned actor, unsigned spell, unsigned count)> &waitFn,
    const std::function<bool(unsigned source, unsigned target)> &clearShotFn,
    int *outBrainCostUnits) {
  using namespace strategic_detail;
  const auto &wizard = c.world.creatures.at(v.actor);
  if (!living(wizard)) {
    if (outBrainCostUnits)
      *outBrainCostUnits = 0;
    return std::nullopt;
  }

  WizardTacticalContext ctx(c, profile, v, waitFn, clearShotFn);
  const unsigned cureMag =
      41u < ctx.s.spells.size() ? unsigned(std::max(1, ctx.s.spells[41].magnitude)) : 100u;

  evaluateWizardSurvivalSpells(ctx, cureMag);
  evaluateWizardHealingAndDisenchant(ctx, cureMag);
  evaluateWizardAllyBuffs(ctx);
  evaluateWizardOffenseAndSpatialSpells(ctx);
  // Exact Chaos.exe Kind-35 Guardian / Kind-55 Totem of Fear (owner_campaign_summon_effects.cpp:254):
  // when enemies are absent, Prepare still probes the wizard's ownedObservations cluster.
  if (ctx.enemies.empty()) {
    if (ctx.readyNow(70))
      ctx.brainCostUnits += 1;
    if (ctx.readyNow(91))
      ctx.brainCostUnits += 1;
  }
  evaluateWizardSacrificeSpells(ctx);
  evaluateWizardSummonSpells(ctx);
  evaluateWizardSpyingEye(ctx);

  // Exact Chaos.exe Kind-59 Mana Reserve planning cost (owner_campaign_mana.cpp:192).
  if (v.maximumMana > 0u)
    ctx.brainCostUnits += 1;
  if (outBrainCostUnits)
    *outBrainCostUnits = ctx.brainCostUnits;

  // Exact PE32 Kind-59 Mana Reserve (owner_campaign_mana.cpp / 0x0044B6D0):
  // Competes as a "conserve mana" baseline against non-emergency spell candidates
  // so low-mana wizards hold mana rather than dumping it on low-value casts.
  if (ctx.best && v.maximumMana > 0u) {
    const bool isEmergencySelfSave =
        ctx.best->target == v.actor &&
        (ctx.best->spell == 41u || ctx.best->spell == 55u || ctx.best->spell == 85u) &&
        wizard.ai.health * 2u < wizard.ai.maximumHealth;
    if (!isEmergencySelfSave) {
      std::int32_t spriteReserve = 0;
      for (const auto &item : wizard.inventory) {
        if (item.available != 0 && item.count != 0 && item.kind == 19)
          spriteReserve += std::int32_t(item.magnitude * item.count);
      }
      const unsigned summonCap =
          v.spellbook.enabled ? v.spellbook.controlLimit : 4u;
      game::Pe32AiManaReserveInput mri;
      mri.manaFp8 = std::int32_t(ctx.s.admission.resource.at(v.actor));
      mri.manaSpritesReserve = spriteReserve;
      mri.maximumMana = std::int32_t(v.maximumMana);
      mri.activeProducers = ctx.ownedManaGain / 33;
      mri.producerRate = ctx.s.economy.originalRules
                             ? 1
                             : std::clamp<std::int32_t>(int(ctx.s.regenerationRate), 1, 4);
      mri.pressured = ctx.wizardPressured;
      mri.summonCount = std::int32_t(ctx.ownedCombatCount);
      mri.summonLimit = std::int32_t(summonCap);
      if (c.native.regionalDanger && ctx.owner >= 0 && ctx.owner < 8) {
        const auto &st = c.native.regionalDanger->state;
        mri.dangerTotal = std::int32_t(st.dangerTotals.at(unsigned(ctx.owner)));
        mri.deductionTotal = std::int32_t(st.deductionTotals.at(unsigned(ctx.owner)));
      }
      const float reserveScore = float(game::pe32AiScoreManaReserve(mri));
      if (ctx.best->score <= reserveScore)
        return std::nullopt;
      if (ctx.runnerUp && ctx.runnerUp->score <= reserveScore)
        ctx.runnerUp.reset();
    }
  }

  if (ctx.best && ctx.runnerUp) {
    // Exact PE32 AIRandomness (0x00423a21..0x00423a5c): on Initiate (60%) / Apprentice (15%),
    // non-emergency casts may select the runner-up tactical branch; Adept/Wizard stay 100% optimal.
    const bool isEmergencySelfSave =
        ctx.best->target == v.actor &&
        (ctx.best->spell == 41u || ctx.best->spell == 55u || ctx.best->spell == 85u) &&
        wizard.ai.health * 2u < wizard.ai.maximumHealth;
    const std::uint32_t rollWord =
        deterministicAiRollSeed(c.seed, ctx.s.tick, v.actor ^ 0x55aau);
    if (!isEmergencySelfSave &&
        game::pe32ShouldUseRandomAiDecision(
            rollWord, static_cast<std::uint32_t>(profile.difficulty),
            profile.pe32DifficultyTable)) {
      ctx.best = ctx.runnerUp;
    }
  }
  if (ctx.best)
    ctx.best->score = std::clamp(ctx.best->score, -1.0f, 1.0f);
  return ctx.best;
}

} // namespace mnm::encounter
