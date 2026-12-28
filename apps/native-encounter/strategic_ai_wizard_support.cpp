#include "strategic_ai_internal.hpp"
#include "../../game/simulation/pe32_spell_ai_offense.hpp"
#include "../../reconstruction/creature-ai/regional_danger.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::strategic_detail {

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
    const unsigned wMaxHp = std::max(1u, wizard.ai.maximumHealth);
    const unsigned wMissing = wMaxHp > wizard.ai.health ? (wMaxHp - wizard.ai.health) : 0u;
    const int wEffHp = int(wizard.ai.health) - int(wMaint.status8d5 / 2u);
    const bool wCritical = wEffHp < int(wMaxHp / 2u);
    const bool wCureAdmitted =
        s.economy.originalRules
            ? (wCritical || wMissing >= cureMag)
            : (wMissing > 0u || wMaint.status8d5 > 0u || wMaint.status114 > 0u);
    if (wCureAdmitted) {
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
                     ctx.biased(ev.finalScore, pref));
      }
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
    if (isPe32MoveOrderBehavior(wizard.ai.behavior) &&
        !(wizard.destination == wizard.ai.position)) {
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
                     ctx.biased(ev.finalScore, tpPref));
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
    // Exact Chaos.exe 0x004461a4..0x0044630d (TaskKind19::NextCureCandidate):
    // gate ownership on Creature+0x95a (canCastOnAllies -> 0x40f9e0 vs 0x40f910),
    // exclude +0x7c and +0x78c (Lucifer's Farewell), gate on (critical ||
    // missingHp >= cureMag), and check current-tile castability (0x40ad00; Cure
    // never calls 0x40b130 stand search).
    const bool cureCanTargetAlly =
        !s.economy.originalRules || a.ai.owner == ctx.owner || v.canCastOnAllies;
    if (cureCanTargetAlly && ctx.readyNow(41) && !a.block7c && maint.status78c == 0u &&
        !hasPendingTargetedSpell(s, 41, aid)) {
      const unsigned aMaxHp = std::max(1u, a.ai.maximumHealth);
      const unsigned aMissing = aMaxHp > a.ai.health ? (aMaxHp - a.ai.health) : 0u;
      const int aEffHp = int(a.ai.health) - int(maint.status8d5 / 2u);
      const bool aCritical = aEffHp < int(aMaxHp / 2u);
      const bool aCureAdmitted =
          s.economy.originalRules
              ? (aCritical || aMissing >= cureMag)
              : (aMissing > 0u || maint.status8d5 > 0u || maint.status114 > 0u);
      const int cureStandGrant = s.economy.originalRules ? 0 : 50;
      if (aCureAdmitted) {
        if (const auto st = ctx.resolveSpellStand(41u, aid, a.ai.position, false, true, 0u, cureStandGrant);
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
                         ctx.biased(ev.finalScore, ctx.defPref),
                         st.travelTicks, st.stand);
        }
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
                     ctx.biased(ev.finalScore, ctx.defPref),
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
                     ctx.biased(ev.finalScore, ctx.defPref),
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

    // Exact Chaos.exe 0x0044f3f4..0x0045cad4 (Creature+0x95a CanCastOnAllies):
    // all 6 ally-buff tasks (74, 85, 42, 83, 78, 84) iterate strictly owned
    // creatures (0x40f910) when canCastOnAllies==false, or all allies (0x40f9e0)
    // when true, and check current-tile castability only (0x40ad00, never 0x40b130).
    const bool allyBuffCanTarget =
        !s.economy.originalRules || a.ai.owner == ctx.owner || v.canCastOnAllies;
    const int allyBuffStandGrant = s.economy.originalRules ? 0 : 50;

    // Exact Chaos.exe 0x0044f460 (TaskKind39 Iron Skin 74):
    // requires nearby opponents within max(SPELL[93..95].Range) (no global fallback).
    if (allyBuffCanTarget && ctx.readyNow(74) && ae.mitigation90 == 0 &&
        !allyAreaEnemies.empty() && !hasPendingTargetedSpell(s, 74, aid)) {
      if (const auto st = ctx.resolveSpellStand(74u, aid, a.ai.position, false, true, 0u, allyBuffStandGrant);
          st.found) {
        const auto ev = game::pe32AiScoreIronSkin(
            makeAllyBuffInput(74u, cellChebyshev(st.stand, a.ai.position),
                              st.travelTicks, allyAreaAllies, allyAreaEnemies),
            ctx.aiSlots);
        if (ev.admissible)
          ctx.consider(74u, aid, a.ai.position,
                       ctx.biased(ev.finalScore, ctx.defPref),
                       st.travelTicks, st.stand);
      }
    }

    // Exact Chaos.exe 0x0045b690 (TaskKind51 Invisibility 85):
    // admits ANY moving (behavior == 2) non-invisible ally without +0x7c or +0x78c,
    // using max(SPELL[93..95].Range) for empty-threat area observation.
    if (allyBuffCanTarget && ctx.readyNow(85) && am.status78c == 0u &&
        a.ai.behavior == 2u && a.specialVision == 0u &&
        !hasPendingTargetedSpell(s, 85, aid)) {
      if (const auto st = ctx.resolveSpellStand(85u, aid, a.ai.position, false, true, 0u, allyBuffStandGrant);
          st.found) {
        const auto ev = game::pe32AiScoreInvisibility(
            makeAllyBuffInput(85u, cellChebyshev(st.stand, a.ai.position),
                              st.travelTicks, allyAreaAllies, allyAreaEnemies),
            ctx.aiSlots);
        if (ev.admissible) {
          const bool woundedTarget = a.ai.health * 3u < a.ai.maximumHealth * 2u;
          const int invisPref = woundedTarget ? ctx.evadePref : ctx.wEvade;
          ctx.consider(85u, aid, a.ai.position,
                       ctx.biased(ev.finalScore, invisPref),
                       st.travelTicks, st.stand);
        }
      }
    }

    // Exact Chaos.exe 0x0045cac0..0x0045cb02 (Blood Lust 42): iterates eligible
    // combat creatures without requiring visible enemies (pe32AiScoreBloodLust
    // scores the empty-threat branch with -0.6/+0.6 plus target HTH/LRC metrics).
    if (allyBuffCanTarget && combatAlly && ctx.readyNow(42) && am.timer94 == 0 &&
        !hasPendingTargetedSpell(s, 42, aid)) {
      if (const auto st = ctx.resolveSpellStand(42u, aid, a.ai.position, false, true, 0u, allyBuffStandGrant);
          st.found) {
        const auto ev = game::pe32AiScoreBloodLust(
            makeAllyBuffInput(42u, cellChebyshev(st.stand, a.ai.position),
                              st.travelTicks, allyAreaAllies, allyAreaEnemies),
            ctx.aiSlots);
        if (ev.admissible)
          ctx.consider(42u, aid, a.ai.position,
                       ctx.biased(ev.finalScore, ctx.offPref),
                       st.travelTicks, st.stand);
      }
    }

    // Exact Chaos.exe 0x0045d4d0 (TaskKind53 Self Haste 82, owner_campaign_movement_spells.cpp):
    // - Moving unhasted caster (0x00520790 GetCurrentOrder == 2: behavior in {2, 11, 13},
    //   dest != pos, status778 == 0).
    // - excess = octMetric3(2*dx, 2*dy, dz) - max(SPELL[93..95].Range); reject if <= 0.
    // - Up to 2 independent bonuses: activeTaskKind in {1, 12} and (+0x668 || engaged).
    // - Area fold runs only when local enemies within obsRange are non-empty.
    if (aid == v.actor && isPe32MoveOrderBehavior(wizard.ai.behavior) &&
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
                       ctx.biased(ev.finalScore, ctx.defPref),
                       0, wizard.ai.position);
      }
    }

    // Exact Chaos.exe 0x0044fbb0 (TaskKind42 Excalibur 83):
    // iterates strictly owned allies (0x0040f951: a.owner == caster.owner),
    // excluding existing overlay (0x51fef0 != 0) and Lucifer's Farewell (+0x78c != 0).
    // Even when enemies are absent, 0x0044fffe -> 0x00450014 still calls
    // AiScoreSpellCast(0x53) with w=0.0, score=0.0 -> (p-1)/(p+1) = 0.0,
    // which beats negative duplicate-summon scores and ManaReserve at high mana.
    if (allyBuffCanTarget && ctx.readyNow(83) && overlayMode == 0u &&
        am.status78c == 0u && !hasPendingTargetedSpell(s, 83, aid)) {
      if (!s.economy.originalRules && ctx.enemies.empty()) {
        ctx.brainCostUnits += 1;
      } else if (const auto st = ctx.resolveSpellStand(83u, aid, a.ai.position, false, true, 0u, allyBuffStandGrant);
                 st.found) {
        const auto ev = game::pe32AiScoreExcalibur(
            makeAllyBuffInput(83u, cellChebyshev(st.stand, a.ai.position),
                              st.travelTicks, allyAreaAllies, allyAreaEnemies),
            ctx.aiSlots);
        if (ev.admissible)
          ctx.consider(83u, aid, a.ai.position,
                       ctx.biased(ev.finalScore, ctx.offPref),
                       st.travelTicks, st.stand);
      }
    }

    // Exact Chaos.exe 0x004502b0 (TaskKind43 Scythian Bow 78):
    // iterates strictly owned allies (0x0040f951: a.owner == caster.owner),
    // excludes overlay (0x51fef0 != 0) and +0x78c, and uses max(r93, r94, r95, r78)
    // without global fallback when local opponents are empty; 0x004506ec -> 0x00450702
    // still calls AiScoreSpellCast(0x4e) with w=0.0, score=0.0 when enemies are absent.
    if (allyBuffCanTarget && ctx.readyNow(78) && overlayMode == 0u &&
        am.status78c == 0u && !hasPendingTargetedSpell(s, 78, aid)) {
      if (!s.economy.originalRules && ctx.enemies.empty()) {
        ctx.brainCostUnits += 1;
      } else if (const auto st = ctx.resolveSpellStand(78u, aid, a.ai.position, false, true, 0u, allyBuffStandGrant);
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
                       ctx.biased(ev.finalScore, ctx.defPref),
                       st.travelTicks, st.stand);
      }
    }

    // Exact Chaos.exe 0x00450970 (TaskKind48 Ornithopter 84):
    // iterates strictly owned allies (0x0040f951: a.owner == caster.owner),
    // excludes existing overlay (0x51fef0 != 0), +0x78c, already-flying (+0x104 / canFly),
    // species 22 (Spying Eye), stationary non-caster (behavior != 2 && aid != caster),
    // and blocked overhead tile (x, y, z+1). Even when enemies are absent,
    // 0x00450dba -> 0x00450e25 still calls AiScoreSpellCast(0x54) (with self seed
    // {0.5, 2.0} for caster or {0.0, 0.0} for a moving ally).
    const bool alreadyFlying84 =
        a.flag104 != 0u || a.ai.flying != 0u ||
        (a.ai.type < ctx.profile.native.types.size() &&
         ctx.profile.native.types[a.ai.type].canFly);
    if (allyBuffCanTarget && ctx.readyNow(84) && overlayMode == 0u &&
        am.status78c == 0u && !alreadyFlying84 && a.ai.type != 22u &&
        (a.ai.behavior == 2u || aid == v.actor) &&
        hasClearOverheadCell(c, a) && !hasPendingTargetedSpell(s, 84, aid)) {
      if (!s.economy.originalRules && ctx.enemies.empty()) {
        ctx.brainCostUnits += 1;
      } else if (const auto st = ctx.resolveSpellStand(84u, aid, a.ai.position, false, true, 0u, allyBuffStandGrant);
                 st.found) {
        const auto ev = game::pe32AiScoreOrnithopter(
            makeAllyBuffInput(84u, cellChebyshev(st.stand, a.ai.position),
                              st.travelTicks, allyAreaAllies, allyAreaEnemies),
            ctx.aiSlots);
        if (ev.admissible)
          ctx.consider(84u, aid, a.ai.position,
                       ctx.biased(ev.finalScore, ctx.defPref),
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
      // Exact Chaos.exe 0x0045db60 G02: require available mode-3 root group (parent == null).
      if (c.native.ownerSources->storage.sources.mode == 3u) {
        const auto &graph = c.native.ownerSources->storage.sources.graph;
        const bool wizardMoving =
            isPe32MoveOrderBehavior(wizard.ai.behavior) &&
            !(wizard.destination == wizard.ai.position) && !wizard.block7c;
        for (const auto &sp : c.native.ownerSources->planners) {
          if (!sp.planner || int(sp.planner->owner) != ctx.owner)
            continue;
          if (sp.source < graph.size() && graph[sp.source].parent.has_value())
            continue;
          std::vector<unsigned> members = sp.planner->members;
          if (members.empty() && sp.planner->actor < c.world.creatures.size())
            members.push_back(sp.planner->actor);
          if (!members.empty()) {
            // In Chaos.exe, the wizard belongs to its own ownerSources root group;
            // since native ownerSources tracks non-wizard squads separately, also
            // evaluate {wizard} U members when the wizard itself is moving.
            if (wizardMoving &&
                std::find(members.begin(), members.end(), v.actor) == members.end()) {
              std::vector<unsigned> withWizard;
              withWizard.reserve(members.size() + 1u);
              withWizard.push_back(v.actor);
              withWizard.insert(withWizard.end(), members.begin(), members.end());
              candidateGroups.push_back(std::move(withWizard));
            }
            candidateGroups.push_back(std::move(members));
          }
        }
      }
    } else {
      for (const auto &ord : s.strategic.orders) {
        if (!ord.complete && int(ord.owner) == ctx.owner && !ord.members.empty())
          candidateGroups.push_back(ord.members);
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
        if (!isPe32MoveOrderBehavior(a.ai.behavior) ||
            a.destination == wizard.ai.position ||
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
        // Exact owner_campaign_group_haste.cpp:95-100: targets are queued in group
        // order (wizard first when present in the group, matching Greek_R1 Odysseus
        // casting Haste on self at t=48 then Bat at t=59).
        const std::int32_t rankTravel = travel + (aid == v.actor ? 10000 : 1000);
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
                     ctx.biased(ev.finalScore, ctx.defPref),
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
        bool anyEnemyInBlastRadius = false;
        for (unsigned eid : ctx.enemies) {
          if (withinRadius(c.world.creatures[eid].ai.position, a.ai.position,
                           blastRad)) {
            anyEnemyInBlastRadius = true;
            break;
          }
        }
        if (!anyEnemyInBlastRadius)
          continue;
        const auto wave = propagateNativeBlastWaveCached(
            c, ctx.profile, a.ai.position, baseDmg, 10, false);
        const auto colEnemies =
            ctx.collectBlastExposedMetrics(ctx.enemies, a.ai.position, blastRad, wave);
        if (colEnemies.empty())
          continue;
        const int sacStandGrant = s.economy.originalRules ? 0 : 50;
        const auto st = ctx.resolveSpellStand(sacSpell, aid, a.ai.position, false, true, 0u, sacStandGrant);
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
                       ctx.biased(ev.finalScore, ctx.offPref),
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

} // namespace mnm::encounter::strategic_detail
