#include "strategic_ai_internal.hpp"
#include "../../game/simulation/pe32_spell_ai_offense.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::strategic_detail {
namespace {

// Control / Debuffs (54 Subversion, 46 Gorgon Stare, 44 Earthbind, 80 Levitate, 50 Lure)
void evaluateEnemyControlDebuffs(WizardTacticalContext &ctx, unsigned eid) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &e = c.world.creatures[eid];
  const auto &em = c.maintenance.at(eid);
  const auto &ee = c.execution.at(eid);
  const auto &eMetrics = ctx.metricsOf(eid);
  const bool enemyWizard = m::isWizardKind(e.ai.kind);

  if (!enemyWizard && ctx.readyNow(54) && !hasPendingTargetedSpell(s, 54, eid) &&
      ctx.ownedCombatCount < v.spellbook.controlLimit) {
    if (const auto st = ctx.resolveSpellStand(54u, eid, e.ai.position, false, true, 0u, 50);
        st.found) {
      const unsigned castDist = cellChebyshev(st.stand, e.ai.position);
      const auto &subvThreats =
          ctx.threatMetrics.empty() ? ctx.enemyMetrics : ctx.threatMetrics;
      const auto prof = ctx.scoreCreatureProfile(eMetrics, 0.0, subvThreats);
      const std::int32_t subvStr =
          (54u < s.spellMeta.size() && s.spellMeta[54u].strength > 0)
              ? s.spellMeta[54u].strength
              : 30;
      const std::int32_t subvChance = std::int32_t(game::pe32SpellResistChancePct(
          unsigned(std::max<std::int32_t>(1, subvStr)),
          unsigned(std::max<std::int32_t>(0, eMetrics.magicResist))));
      // Exact Chaos.exe 0x0044b4d6..0x0044b59d (TaskKind27::NextSubversionCandidate):
      // For each active status (+0x90 Iron Skin 74, +0x8c Invisibility 85,
      // +0x94 Blood Lust 42, +0x778 Haste 82) and 0x51fef0 overlay mode
      // (1=Excalibur 83, 2=Scythian Bow 78, 3=Ornithopter 84), add
      // 4 * (SPELL[spellId].ManaCost * chance) / 100.
      std::int32_t statusBonus = 0;
      auto addScaledSpellBonus = [&](unsigned spellId, std::int32_t fallbackCost) {
        const std::int32_t cost =
            spellId < s.admission.spells.size()
                ? std::int32_t(s.admission.spells[spellId].cost)
                : fallbackCost;
        statusBonus += (4 * cost * subvChance) / 100;
      };
      if (ee.mitigation90 > 0u)
        addScaledSpellBonus(74u, 20);
      if (e.specialVision > 0u)
        addScaledSpellBonus(85u, 20);
      if (em.timer94 > 0u)
        addScaledSpellBonus(42u, 20);
      if (em.status778 > 0u)
        addScaledSpellBonus(82u, 20);
      const unsigned ovMode = pe32OverlayMode(e, em);
      if (ovMode != 0u) {
        const unsigned ovSpell = ovMode == 1u ? 83u : (ovMode == 2u ? 78u : 84u);
        addScaledSpellBonus(ovSpell, 30);
      }
      game::Pe32AiTargetDebuffInput di;
      di.caster = ctx.casterMetrics();
      di.target = eMetrics;
      di.distance = std::int32_t(castDist);
      di.areaAllies = ctx.wizardAreaAllies;
      di.areaEnemies = ctx.enemyMetrics;
      di.creatureProfileScore = prof.finalScore;
      di.spellStrength = subvStr;
      di.statusBonusValue = statusBonus;
      di.maxMana = std::int32_t(v.maximumMana);
      di.ctx = ctx.groupCtx;
      di.cast = ctx.makeCastCommon(54u, castDist, st.travelTicks);
      const auto ev = game::pe32AiScoreSubversion(di, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(54u, eid, e.ai.position,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                     st.travelTicks, st.stand);
    }
  }
  if (!enemyWizard && ctx.readyNow(46) && em.status114 == 0 &&
      !hasPendingTargetedSpell(s, 46, eid)) {
    if (const auto st = ctx.resolveSpellStand(46u, eid, e.ai.position, false, true, 0u, 50);
        st.found) {
      const unsigned castDist = cellChebyshev(st.stand, e.ai.position);
      const std::int32_t gorgonDmg =
          (46u < s.spells.size() && s.spells[46u].magnitude > 0)
              ? s.spells[46u].magnitude
              : 25;
      game::Pe32AiTargetDebuffInput di;
      di.caster = ctx.casterMetrics();
      di.target = eMetrics;
      di.distance = std::int32_t(castDist);
      di.expectedDamage = gorgonDmg;
      di.areaEnemies = ctx.enemyMetrics;
      di.ctx = ctx.groupCtx;
      di.cast = ctx.makeCastCommon(46u, castDist, st.travelTicks);
      const auto ev = game::pe32AiScoreGorgonStare(di, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(46u, eid, e.ai.position,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                     st.travelTicks, st.stand);
    }
  }
  if (ctx.readyNow(44) && (e.flag104 || e.ai.flying || em.status819 > 0) &&
      !hasPendingTargetedSpell(s, 44, eid)) {
    if (const auto st = ctx.resolveSpellStand(44u, eid, e.ai.position, false, true, 0u, 50);
        st.found) {
      const unsigned castDist = cellChebyshev(st.stand, e.ai.position);
      // Exact height drop damage estimate (tiles above ground z=2, ~15 dmg/tile above 2).
      const std::int32_t dropTiles = std::max<std::int32_t>(0, e.ai.position.z - 2);
      const std::int32_t dropDmg = dropTiles > 1 ? dropTiles * 15 : 0;
      game::Pe32AiTargetDebuffInput di;
      di.caster = ctx.casterMetrics();
      di.target = eMetrics;
      di.distance = std::int32_t(castDist);
      di.targetAirborne = (dropTiles > 0 || em.status819 > 0);
      di.expectedDamage = dropDmg;
      di.areaEnemies = ctx.enemyMetrics;
      di.ctx = ctx.groupCtx;
      di.cast = ctx.makeCastCommon(44u, castDist, st.travelTicks);
      const auto ev = game::pe32AiScoreEarthbind(di, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(44u, eid, e.ai.position,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                     st.travelTicks, st.stand);
    }
  }
  // Exact Chaos.exe 0x0044c7a0 (Task45_Levitate::NextCandidate, owner_campaign_elevation.cpp):
  // - Requires clear overhead tile (x, y, z+1) (0x0044c8a5).
  // - Computes exact 0x00513c20 dropDamage(z+6, z) (0x0044ca6f).
  // - Collects radius-5 nearby non-levitating hostiles & strict-owned allies (0x0044cbc4).
  if (!enemyWizard && ctx.readyNow(80) && em.status819 == 0 && !e.block723 &&
      hasClearOverheadCell(c, e) && !hasPendingTargetedSpell(s, 80, eid)) {
    if (const auto st = ctx.resolveSpellStand(80u, eid, e.ai.position, false, true, 0u, 100);
        st.found) {
      const unsigned castDist = cellChebyshev(st.stand, e.ai.position);
      const std::int32_t dropDmg = computePe32DropDamage(
          c, ctx.profile, e, e.ai.position.z + 6, e.ai.position.z);
      game::Pe32AiTargetDebuffInput di;
      di.caster = ctx.casterMetrics();
      di.target = eMetrics;
      di.distance = std::int32_t(castDist);
      di.expectedDamage = dropDmg;
      di.pressured = ctx.wizardPressured;
      di.areaAllies = ctx.collectPe32ObsGroup(
          ctx.allies, e.ai.position, 5u,
          game::pe32AiObsFilterForStrictOwnedIn3DRange());
      di.areaEnemies = ctx.collectPe32ObsGroup(
          ctx.enemies, e.ai.position, 5u,
          game::pe32AiObsFilterForNonLevitatingHostiles());
      di.ctx = ctx.groupCtx;
      di.cast = ctx.makeCastCommon(80u, castDist, st.travelTicks);
      const auto ev = game::pe32AiScoreLevitate(di, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(80u, eid, e.ai.position,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                     st.travelTicks, st.stand);
    }
  }
  if (!enemyWizard && ctx.readyNow(50) && em.status780 == 0 &&
      !hasPendingTargetedSpell(s, 50, eid)) {
    if (const auto st = ctx.resolveSpellStand(50u, eid, e.ai.position, false, true, 0u, 100);
        st.found) {
      const unsigned castDist = cellChebyshev(st.stand, e.ai.position);
      // Exact Chaos.exe 0x00410500 / 0x00411e70: trace Lure LOS from target head
      // (target.z + target.height - 1) over radius 20 using candidate VIEW_RANGE << 5.
      auto lureAllyFilter = game::pe32AiObsFilterForLure(true);
      auto lureEnemyFilter = game::pe32AiObsFilterForLure(false);
      const std::int32_t targetHeadOffset = std::max<std::int32_t>(0, int(e.height) - 1);
      lureAllyFilter.aimLosZOffset = targetHeadOffset;
      lureEnemyFilter.aimLosZOffset = targetHeadOffset;
      game::Pe32AiTargetDebuffInput di;
      di.caster = ctx.casterMetrics();
      di.target = eMetrics;
      di.distance = std::int32_t(castDist);
      di.pressured = ctx.wizardPressured;
      di.areaAllies = ctx.collectPe32ObsGroup(
          ctx.allies, e.ai.position, 20u, lureAllyFilter, eid);
      di.areaEnemies = ctx.collectPe32ObsGroup(
          ctx.enemies, e.ai.position, 20u, lureEnemyFilter, eid);
      di.ctx = ctx.groupCtx;
      di.cast = ctx.makeCastCommon(50u, castDist, st.travelTicks);
      const auto ev = game::pe32AiScoreLure(di, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(50u, eid, e.ai.position,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                     st.travelTicks, st.stand);
    }
  }
}

// Chain Lightning (87) & Lightning (72)
void evaluateEnemyLightningSpells(WizardTacticalContext &ctx, unsigned eid) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &e = c.world.creatures[eid];
  const auto &ee = c.execution.at(eid);
  const auto &eMetrics = ctx.metricsOf(eid);
  const unsigned dist = cellChebyshev(ctx.wizard.ai.position, e.ai.position);

  if (ctx.readyNow(87)) {
    if (const auto st = ctx.resolveSpellStand(87u, eid, e.ai.position, false, true, 0u, 50);
        st.found) {
      const unsigned castDist = cellChebyshev(st.stand, e.ai.position);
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
        const bool isAlly = isAllied(c, ctx.owner, act.ai.owner);
        const bool isWiz = m::isWizardKind(act.ai.kind);
        std::int32_t dmg = power;
        if (*cur < c.execution.size() && c.execution[*cur].mitigation90 > 0u)
          dmg = (dmg * std::max<std::int32_t>(0, 100 - ctx.spellIronSkinPct)) / 100;
        const std::int32_t hp = std::int32_t(act.ai.health);
        if (isAlly) {
          netDmg -= (dmg < hp ? dmg : hp * 4);
        } else if (isWiz && dmg > 0) {
          ++wizHits;
          if ((ctx.effectiveManaFp8 >> 8) >= (hp / dmg) * cost87)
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
          if (!living(other) || !other.ai.visible[unsigned(ctx.owner)])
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
      bi.caster = ctx.casterMetrics();
      bi.target = eMetrics;
      bi.baseDamage = baseDmg;
      bi.netDamage = netDmg;
      bi.wizardHits = wizHits;
      bi.affordableHits = affHits;
      bi.protectionPct = ctx.spellIronSkinPct;
      bi.contextAllies = ctx.wizardAreaAllies;
      bi.contextEnemies = ctx.enemyMetrics;
      bi.ctx = ctx.groupCtx;
      bi.cast = ctx.makeCastCommon(87u, castDist, st.travelTicks);
      const auto ev = game::pe32AiScoreChainLightning(bi, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(87u, eid, e.ai.position,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                     st.travelTicks, st.stand);
    }
  }

  // Lightning (72, owner_campaign_lightning.cpp — direct cast without stand search,
  // guarded by exact PE32 0x00522610 / 0x004100B0 open-sky check).
  auto probeSky = [&ctx](std::int32_t x, std::int32_t y, std::int32_t z) {
    return ctx.probeCellForAi(x, y, z);
  };
  if (ctx.readyNow(72) && ctx.inRangeCell(72, e.ai.position) &&
      game::pe32AiHasOpenSky({e.ai.position.x, e.ai.position.y, e.ai.position.z},
                             std::max<std::int32_t>(1, int(e.height)),
                             c.world.dimensions.z, probeSky)) {
    const std::int32_t baseDmg =
        (72u < s.spells.size() && s.spells[72u].magnitude > 0)
            ? s.spells[72u].magnitude
            : 40;
    game::Pe32AiBoltInput bi;
    bi.caster = ctx.casterMetrics();
    bi.target = eMetrics;
    bi.baseDamage = baseDmg;
    bi.protectionPct = ctx.spellIronSkinPct;
    bi.targetProtected = (ee.mitigation90 > 0u);
    bi.targetPetrified = (e.mode == 1u);
    bi.petrifiedThreshold = game::kPe32PetrifyShatterThreshold;
    bi.contextAllies = ctx.wizardAreaAllies;
    bi.contextEnemies = ctx.enemyMetrics;
    bi.ctx = ctx.groupCtx;
    bi.cast = ctx.makeCastCommon(72u, dist);
    const auto ev = game::pe32AiScoreLightning(bi, ctx.aiSlots);
    if (ev.admissible)
      ctx.consider(72u, eid, e.ai.position,
                   WizardTacticalContext::biased(ev.finalScore, ctx.offPref));
  }
}

// Direct Projectiles (Super Fireball 89/62, Fireball 71, Magic Sphere 73)
void evaluateEnemyProjectiles(WizardTacticalContext &ctx, unsigned eid) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &e = c.world.creatures[eid];
  const auto &eMetrics = ctx.metricsOf(eid);
  const bool enemyWizard = m::isWizardKind(e.ai.kind);

  std::optional<bool> clearShotCached;
  for (unsigned projSpell : {89u, 62u, 71u, 73u}) {
    if (!ctx.readyNow(projSpell))
      continue;
    ctx.brainCostUnits += 1;
    const bool needsLos = (projSpell == 73u || projSpell == 71u || projSpell == 89u);
    bool curLos = true;
    if (needsLos) {
      if (!clearShotCached)
        clearShotCached = ctx.clearShotFn(v.actor, eid);
      curLos = *clearShotCached;
    }
    const int grant = projSpell == 73u ? 25 : (projSpell == 71u ? 100 : 50);
    const auto st =
        ctx.resolveSpellStand(projSpell, eid, e.ai.position, needsLos, curLos, 0u, grant);
    if (!st.found)
      continue;
    const unsigned castDist = cellChebyshev(st.stand, e.ai.position);
    const std::int32_t baseDmg =
        (projSpell < s.spells.size() && s.spells[projSpell].magnitude > 0)
            ? s.spells[projSpell].magnitude
            : (projSpell == 73u ? 18 : 30);
    if (projSpell == 71u) {
      game::Pe32AiBoltInput bi;
      bi.caster = ctx.casterMetrics();
      bi.target = eMetrics;
      bi.baseDamage = baseDmg;
      bi.protectionPct = ctx.spellIronSkinPct;
      bi.contextAllies = ctx.wizardAreaAllies;
      bi.contextEnemies = ctx.enemyMetrics;
      bi.ctx = ctx.groupCtx;
      bi.cast = ctx.makeCastCommon(71u, castDist, st.travelTicks);
      const auto ev = game::pe32AiScoreFireball(bi, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(71u, eid, e.ai.position,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                     st.travelTicks, st.stand);
    } else if (projSpell == 73u) {
      game::Pe32AiBoltInput bi;
      bi.caster = ctx.casterMetrics();
      bi.target = eMetrics;
      bi.baseDamage = baseDmg;
      bi.netDamage = std::min(baseDmg, std::int32_t(e.ai.health * 2u));
      bi.wizardHits = enemyWizard ? 1 : 0;
      bi.contextAllies = ctx.wizardAreaAllies;
      bi.contextEnemies = ctx.enemyMetrics;
      bi.ctx = ctx.groupCtx;
      bi.cast = ctx.makeCastCommon(73u, castDist, st.travelTicks);
      const auto ev = game::pe32AiScoreMagicSphere(bi, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(73u, eid, e.ai.position,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                     st.travelTicks, st.stand);
    } else {
      // Super Fireball (62 / 89, owner_campaign_fire_spells.cpp + 0x0049f6e0/0x0049f7e0
      // 3D terrain-attenuated blast wave).
      const unsigned sfRad =
          (projSpell < s.spellMeta.size() && s.spellMeta[projSpell].radius > 0u)
              ? s.spellMeta[projSpell].radius
              : 4u;
      const std::int32_t falloff =
          std::max<std::int32_t>(1, baseDmg / std::int32_t(std::max(1u, sfRad)));
      const auto wave = propagateNativeBlastWaveCached(
          c, ctx.profile, e.ai.position, baseDmg, falloff, false);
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
      for (unsigned oeid : ctx.enemies) {
        const auto &oe = c.world.creatures[oeid];
        if (cellChebyshev(oe.ai.position, e.ai.position) > sfRad)
          continue;
        const std::int32_t dmg = waveDmgAt(oe.ai.position);
        if (dmg <= 0)
          continue;
        const std::int32_t hp = std::int32_t(oe.ai.health);
        netImpact += (hp < dmg) ? (2 * hp) : dmg;
      }
      for (unsigned aid : ctx.allies) {
        const auto &a = c.world.creatures[aid];
        const m::Cell pos = (aid == v.actor) ? st.stand : a.ai.position;
        if (cellChebyshev(pos, e.ai.position) > sfRad)
          continue;
        const std::int32_t dmg = waveDmgAt(pos);
        if (dmg <= 0)
          continue;
        const std::int32_t hp = std::int32_t(a.ai.health);
        if (aid == v.actor) {
          netImpact -= dmg * ((hp / 2 <= dmg) ? 200 : 20);
        } else {
          netImpact -= (hp < dmg) ? (2 * hp) : dmg;
        }
      }
      const bool sfWrap = ctx.profile.navigationSeal.empty();
      const game::Pe32AiGridCell sfMapDims{dims.x, dims.y, dims.z};
      const std::int32_t sfHostileTotems = game::pe32AiCountTotemsInRange(
          ctx.activeTotemEntries,
          {e.ai.position.x, e.ai.position.y, e.ai.position.z}, int(sfRad),
          true, sfMapDims, sfWrap);
      const std::int32_t sfAlliedTotems = game::pe32AiCountTotemsInRange(
          ctx.activeTotemEntries,
          {e.ai.position.x, e.ai.position.y, e.ai.position.z}, int(sfRad),
          false, sfMapDims, sfWrap);
      netImpact += (sfHostileTotems - sfAlliedTotems) * baseDmg;
      game::Pe32AiAreaSpellInput ai;
      ai.caster = ctx.casterMetrics();
      ai.primaryTarget = eMetrics;
      ai.netImpact = netImpact;
      ai.contextAllies = ctx.wizardAreaAllies;
      ai.contextEnemies = ctx.enemyMetrics;
      ai.ctx = ctx.groupCtx;
      ai.cast = ctx.makeCastCommon(projSpell, castDist, st.travelTicks);
      const auto ev = game::pe32AiScoreSuperFireball(ai, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(projSpell, eid, e.ai.position,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                     st.travelTicks, st.stand);
    }
  }
}

// Bombardment, Persistent AoE, Hazards, & Terrain-Modifying Spells
// (34, 88, 58, 65, 75, 76, 77, 81, 38)
void evaluateEnemyAreaAndTerrainSpells(WizardTacticalContext &ctx, unsigned eid) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &e = c.world.creatures[eid];
  const auto &eMetrics = ctx.metricsOf(eid);
  const bool enemyWizard = m::isWizardKind(e.ai.kind);

  for (unsigned aoeSpell : {58u, 65u, 75u, 76u, 77u, 81u, 38u}) {
    if (!ctx.readyNow(aoeSpell))
      continue;
    ctx.brainCostUnits += 1;
    if (hasActiveEffectForSpell(
            s, aoeSpell, unsigned(ctx.owner), e.ai.position, 4u,
            ctx.profile.navigationSeal.empty() ? c.world.dimensions
                                               : m::Extent{0, 0, 0}))
      continue;
    if (aoeSpell == 81u && enemyWizard)
      continue;
    if (aoeSpell == 38u && e.block723 != 0u)
      continue;
    int buryPower = 35;
    int buryFalloff = 3;
    unsigned rad =
        (aoeSpell < s.spellMeta.size() && s.spellMeta[aoeSpell].radius > 0u)
            ? s.spellMeta[aoeSpell].radius
            : 4u;
    if (aoeSpell == 38u) {
      // Exact Chaos.exe 0x004558b0: Bury radius = min(power / falloff, 9) using
      // SPELL_38 Damage (35) and Duration (3) rather than Strength/Radius (0).
      if (38u < s.spellMeta.size() && s.spellMeta[38u].damage > 0)
        buryPower = s.spellMeta[38u].damage;
      if (38u < s.spells.size() && s.spells[38u].duration > 0)
        buryFalloff = s.spells[38u].duration;
      rad = std::min(unsigned(buryPower / std::max(1, buryFalloff)), 9u);
    }
    const bool selfHarming = (aoeSpell == 58u || aoeSpell == 65u || aoeSpell == 75u);
    const unsigned safetyRad = selfHarming ? (rad + 1u) : 0u;
    m::Cell aoeAim =
        (aoeSpell == 65u) ? ctx.findTotemHazardCell(e.ai.position, 65u) : e.ai.position;
    // Guard self-harming AoE/hazards with exact PE32 0x00414CC0 route-aware check.
    const auto dims = c.world.dimensions;
    const bool wrapToroidal = ctx.profile.navigationSeal.empty();
    const game::Pe32AiGridCell mapDims{dims.x, dims.y, dims.z};
    if (selfHarming &&
        game::pe32AiCasterWillEnterEffect(
            ctx.casterRouteState, {aoeAim.x, aoeAim.y, aoeAim.z}, int(safetyRad),
            mapDims, wrapToroidal)) {
      continue;
    }
    ResolvedStand st = ctx.resolveSpellStand(
        aoeSpell, eid, aoeAim, false, true, safetyRad, aoeSpell == 65u ? 100 : 50);
    if (!st.found && aoeSpell == 38u && !(aoeAim == ctx.wizard.ai.position)) {
      // Exact Chaos.exe 0x0045597b (Bury LOF_THROWCAST): when a tall undead
      // target (e.g. undead wizard, aimZ >= 16) occupies its own ground aimCell,
      // step aimCell 1 tile toward the caster so the ground-aim throw arc lands
      // in front of the target inside Bury's 3D blast radius.
      const int dx = ctx.wizard.ai.position.x - aoeAim.x;
      const int dy = ctx.wizard.ai.position.y - aoeAim.y;
      const m::Cell stepped{
          std::clamp(aoeAim.x + (dx > 0 ? 1 : (dx < 0 ? -1 : 0)), 0, std::max(0, dims.x - 1)),
          std::clamp(aoeAim.y + (dy > 0 ? 1 : (dy < 0 ? -1 : 0)), 0, std::max(0, dims.y - 1)),
          aoeAim.z};
      if (!(stepped == aoeAim)) {
        const ResolvedStand stStepped = ctx.resolveSpellStand(
            aoeSpell, eid, stepped, false, true, safetyRad, 50);
        if (stStepped.found) {
          aoeAim = stepped;
          st = stStepped;
        }
      }
    }
    if (!st.found)
      continue;
    const unsigned castDist =
        wrapToroidal ? cellChebyshevWrapped(st.stand, aoeAim, dims)
                     : cellChebyshev(st.stand, aoeAim);
    // Bury (38) filters affected enemies/allies through
    // Chaos.exe 0x004558b0 -> 0x0049f6e0/0x0049f7e0 3D blast-wave attenuation.
    // Group 4 collectors: 0x00410390/0x00411d20 non-undead (Pestilence 65),
    // 0x00410ea0/0x00412500 undead-only (Bury 38),
    // 0x0040ff50/0x00411ab0 3D range (Fire/Tornado/Judgement).
    std::vector<game::Pe32AiCreatureMetrics> affEnemies;
    std::vector<game::Pe32AiCreatureMetrics> affAllies;
    std::int32_t buryNetImpact = 0;
    if (aoeSpell == 65u) {
      affEnemies = ctx.collectPe32ObsGroup(
          ctx.enemies, aoeAim, rad, game::pe32AiObsFilterForPestilence(false));
      affAllies = ctx.collectPe32ObsGroup(
          ctx.allies, aoeAim, rad, game::pe32AiObsFilterForPestilence(true));
    } else if (aoeSpell == 38u) {
      // Exact Chaos.exe 0x004558b0: evaluate Bury 3D BlastWave exposure at each
      // undead target's center (x, y, z + (height >> 1)) with ignoreResistance=true,
      // skipping wizards, blocked targets (power <= 0), and already-buried/sinking
      // undead (block723 != 0).
      const auto wave = propagateNativeBlastWaveCached(
          c, ctx.profile, aoeAim, buryPower, buryFalloff, true);
      auto collectBuryExposed = [&](const std::vector<unsigned> &slots, bool allied,
                                    std::vector<game::Pe32AiCreatureMetrics> &out) {
        for (unsigned sid : slots) {
          const auto &cr = c.world.creatures[sid];
          if (!living(cr) || cr.ai.type == 27u)
            continue;
          if (cr.block723 != 0u)
            continue;
          if (allied) {
            if (cr.ai.owner != ctx.owner)
              continue;
          } else {
            if (ctx.owner < 0 || ctx.owner >= 8 || cr.ai.visible[unsigned(ctx.owner)] == 0)
              continue;
          }
          const bool isUndead =
              (cr.ai.physical != 0u) ||
              (cr.ai.type < ctx.profile.native.types.size() &&
               ctx.profile.native.types[cr.ai.type].isUndead);
          if (!isUndead)
            continue;
          if (!withinRadius(cr.ai.position, aoeAim, rad))
            continue;
          const int dx = wrapToroidal
                             ? game::pe32TorusSignedDelta(aoeAim.x, cr.ai.position.x, dims.x)
                             : (cr.ai.position.x - aoeAim.x);
          const int dy = wrapToroidal
                             ? game::pe32TorusSignedDelta(aoeAim.y, cr.ai.position.y, dims.y)
                             : (cr.ai.position.y - aoeAim.y);
          const int dz = (cr.ai.position.z + int(cr.height >> 1)) - aoeAim.z;
          const int exposedPower =
              (std::abs(dx) <= 9 && std::abs(dy) <= 9 && std::abs(dz) <= 9)
                  ? wave.atOffset(dx, dy, dz)
                  : 0;
          if (exposedPower <= 0)
            continue;
          const auto &cm = ctx.metricsOf(sid);
          out.push_back(cm);
          // Exact Chaos.exe 0x00410ea0 -> 0x00455e51: EVT Undead-flagged wizards
          // enter affectedOpponents (0x00410ea0 checks +0xf8 != 0) while 0x00455e51
          // excludes wizard kinds from the HP-damage accumulator.
          if (m::isWizardKind(cr.ai.kind))
            continue;
          const unsigned pct = game::pe32SpellResistChancePct(
              unsigned(exposedPower), unsigned(std::max(0, cm.magicResist)));
          const std::int32_t impact =
              std::int32_t((pct * unsigned(std::max(0, cm.health))) / 100u);
          buryNetImpact = allied ? (buryNetImpact - impact) : (buryNetImpact + impact);
        }
      };
      collectBuryExposed(ctx.enemies, false, affEnemies);
      collectBuryExposed(ctx.allies, true, affAllies);
    } else if (aoeSpell == 77u) {
      affEnemies = ctx.collectPe32ObsGroup(
          ctx.enemies, aoeAim, rad, game::pe32AiObsFilterForMagicMist(false));
      affAllies = ctx.collectPe32ObsGroup(
          ctx.allies, aoeAim, rad, game::pe32AiObsFilterForMagicMist(true));
    } else if (aoeSpell == 76u) {
      affEnemies = ctx.collectPe32ObsGroup(
          ctx.enemies, aoeAim, rad, game::pe32AiObsFilterForTerror());
      affAllies = ctx.collectMetricsNear(ctx.allies, aoeAim, rad);
    } else {
      affEnemies = ctx.collectPe32ObsGroup(
          ctx.enemies, aoeAim, rad, game::pe32AiObsFilterForHostilesIn3DRange());
      affAllies = ctx.collectPe32ObsGroup(
          ctx.allies, aoeAim, rad, game::pe32AiObsFilterForStrictOwnedIn3DRange());
    }
    if (affEnemies.empty())
      continue;

    game::Pe32AiAreaSpellInput ai;
    ai.caster = ctx.casterMetrics();
    ai.primaryTarget = eMetrics;
    ai.distance = std::int32_t(castDist);
    ai.pressured = ctx.wizardPressured;
    ai.knowsCure = v.learned[41u];
    ai.maxMana = std::int32_t(v.maximumMana);
    ai.affectedAllies = affAllies;
    ai.affectedEnemies = affEnemies;
    ai.contextAllies = ctx.wizardAreaAllies;
    ai.contextEnemies = ctx.enemyMetrics;
    ai.ctx = ctx.groupCtx;
    ai.cast = ctx.makeCastCommon(aoeSpell, castDist, st.travelTicks);

    game::Pe32AiSpellEvalResult ev{};
    if (aoeSpell == 58u) {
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
      ev = game::pe32AiScoreFire(ai, ctx.aiSlots);
    } else if (aoeSpell == 65u) {
      ev = game::pe32AiScorePestilence(ai, ctx.aiSlots);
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
      ev = game::pe32AiScoreJudgement(ai, ctx.aiSlots);
    } else if (aoeSpell == 38u) {
      ai.netImpact = buryNetImpact;
      ev = game::pe32AiScoreTerrainSpell(true, ai, ctx.aiSlots);
    } else if (aoeSpell == 76u) {
      ev = game::pe32AiScoreTerror(ai, ctx.aiSlots);
    } else if (aoeSpell == 77u) {
      ev = game::pe32AiScoreMagicMist(ai, ctx.aiSlots);
    } else if (aoeSpell == 75u) {
      ev = game::pe32AiScoreTornado(ai, ctx.aiSlots);
    }
    if (ev.admissible)
      ctx.consider(aoeSpell, eid, aoeAim,
                   WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                   st.travelTicks, st.stand);
  }
}

// 0x00414180: Gooey Blob (33) & Tangle Vine (35) chokepoint corridor scanner
void evaluateSpatialEntanglingSpells(
    WizardTacticalContext &ctx,
    const std::vector<game::Pe32AiUnitCluster> &enemyClusters) {
  if (!ctx.readyNow(33) && !ctx.readyNow(35))
    return;
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &wizard = ctx.wizard;

  auto &mutableC = const_cast<cs::Continuation &>(c);
  cs::NativeCreatureGeometry geom(mutableC, ctx.profile.native);
  m::AutonomousCreature probe = wizard;
  probe.width = 1u;
  probe.height = 1u;
  probe.movementKind = 0u;
  const auto dims = c.world.dimensions;
  auto stepPassable = [&](std::int32_t fx, std::int32_t fy, std::int32_t fz,
                          std::int32_t tx, std::int32_t ty, std::int32_t tz) -> bool {
    if (tx < 1 || tx >= dims.x - 1 || ty < 1 || ty >= dims.y - 1 ||
        tz < 1 || tz >= dims.z - 1)
      return false;
    // Exact Chaos.exe 0x00414546 -> 0x00514360 (1-2KB #11 G05): validate
    // directional step transition from (fx,fy,fz) to (tx,ty,tz) plus ground.
    unsigned cat = 0u;
    const m::Cell from{fx, fy, fz};
    const m::Cell to{tx, ty, tz};
    return geom.move(probe, from, to, cat) && geom.ground(probe, to);
  };
  auto alliesNearCell = [&](m::Cell cell, unsigned radius) -> unsigned {
    unsigned count = 0u;
    for (unsigned aid : ctx.allies)
      if (withinRadius(c.world.creatures[aid].ai.position, cell, radius))
        ++count;
    return count;
  };

  for (const auto &cl : enemyClusters) {
    if (cl.canFly)
      continue; // Gooey Blob / Tangle Vine restrict ground units.
    const m::Cell clCell{cl.centroid.x, cl.centroid.y, cl.centroid.z};
    const auto approachPath = traceLineCells(clCell, wizard.ai.position, 16u);
    const std::int32_t maxChokeWidth =
        std::max<std::int32_t>(2, (dims.x + dims.y) >> 1);
    const auto choke = game::pe32AiFindChokepointAlongPath(
        approachPath, {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z},
        2, maxChokeWidth, stepPassable,
        ctx.profile.navigationSeal.empty() ? dims.x : 0,
        ctx.profile.navigationSeal.empty() ? dims.y : 0);

    std::vector<game::Pe32AiCreatureMetrics> clMetrics;
    clMetrics.reserve(cl.members.size());
    for (unsigned mid : cl.members)
      clMetrics.push_back(ctx.metricsOf(mid));

    for (unsigned entSpell : {33u, 35u}) {
      if (!ctx.readyNow(entSpell))
        continue;
      if (entSpell == 35u && ctx.wizardPressured)
        continue; // owner_campaign_entangling.cpp:159 Tangle Vine skips if pressured.
      // Exact Chaos.exe 0x00443a06: compare choke corridorWidth against task.radius (default 4).
      const int entRadius =
          (entSpell < s.spellMeta.size() && s.spellMeta[entSpell].radius > 0u)
              ? int(s.spellMeta[entSpell].radius)
              : 4;
      const bool useChokeForSpell = choke.found && choke.corridorWidth <= entRadius;
      const m::Cell spellAim =
          useChokeForSpell ? m::Cell{choke.cell.x, choke.cell.y, choke.cell.z} : clCell;
      if (alliesNearCell(spellAim, 3u) > 0u)
        continue;
      // Exact Chaos.exe 0x00414cc0: reject if caster's own route would enter the entangling zone.
      game::Pe32AiCasterRouteState casterRoute{};
      casterRoute.position = {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z};
      casterRoute.destination = {wizard.destination.x, wizard.destination.y, wizard.destination.z};
      casterRoute.behavior = wizard.ai.behavior;
      if (game::pe32AiCasterWillEnterEffect(
              casterRoute, {spellAim.x, spellAim.y, spellAim.z}, entRadius,
              {dims.x, dims.y, dims.z}, ctx.profile.navigationSeal.empty()))
        continue;
      // Exact Chaos.exe 0x00443a06 separate ET 0x19 (active warming blob, r^2) vs
      // ET 0x1a (settled blob cell, dist <= 1) overlap check.
      bool overlapsExisting = false;
      for (const auto &ef : s.effects) {
        if (!ef.active || ef.spell != entSpell || !ef.extended)
          continue;
        const auto &eex = *ef.extended;
        const unsigned dx = cellChebyshev(eex.aim, spellAim);
        const bool warming = (eex.appliedCount == 0u);
        if (warming ? (int(dx) <= entRadius) : (dx <= 1u)) {
          overlapsExisting = true;
          break;
        }
      }
      if (overlapsExisting)
        continue;
      // Exact Chaos.exe 0x00443a06 blobOccupant: prefer actor-targeted stand search if an
      // enemy occupies spellAim directly.
      unsigned targetActor = cl.members.front();
      bool occupiedByEnemy = false;
      for (unsigned mid : cl.members) {
        const auto &mPos = c.world.creatures[mid].ai.position;
        if (mPos.x == spellAim.x && mPos.y == spellAim.y &&
            std::abs(mPos.z - spellAim.z) <= 1) {
          targetActor = mid;
          occupiedByEnemy = true;
          break;
        }
      }
      const auto st = ctx.resolveSpellStand(
          entSpell, targetActor, spellAim, occupiedByEnemy, true, 0u, 50);
      if (!st.found)
        continue;
      game::Pe32AiAreaSpellInput ai;
      ai.caster = ctx.casterMetrics();
      ai.affectedEnemies = clMetrics;
      ai.contextEnemies = ctx.enemyMetrics;
      ai.ctx = ctx.groupCtx;
      ai.cast = ctx.makeCastCommon(entSpell, cellChebyshev(st.stand, spellAim),
                                   st.travelTicks);
      const auto ev = game::pe32AiScoreEntangling(ai, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(entSpell, targetActor, spellAim,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                     st.travelTicks, st.stand);
    }
  }
}

// 0x00412630: Sloth (68) exact +-60 deg 3D forward-cone AoE target collector
void evaluateSpatialSlothSpell(WizardTacticalContext &ctx) {
  if (!ctx.readyNow(68))
    return;
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;

  const int slothRadius =
      int(68u < s.spellMeta.size() && s.spellMeta[68u].radius > 0u
              ? s.spellMeta[68u].radius
              : 5u);
  std::vector<game::Pe32AiSlothCandidate> enemySlothCands;
  enemySlothCands.reserve(ctx.enemies.size());
  for (unsigned eid : ctx.enemies) {
    const auto &e = c.world.creatures[eid];
    const bool alreadySlowed =
        eid < c.maintenance.size() && c.maintenance[eid].status77c > 0u;
    enemySlothCands.push_back(
        {eid, e.ai.position.x, e.ai.position.y, e.ai.position.z, alreadySlowed});
  }
  std::vector<game::Pe32AiSlothCandidate> allySlothCands;
  allySlothCands.reserve(ctx.allies.size());
  for (unsigned aid : ctx.allies) {
    if (aid == v.actor)
      continue;
    const auto &a = c.world.creatures[aid];
    const bool alreadySlowed =
        aid < c.maintenance.size() && c.maintenance[aid].status77c > 0u;
    allySlothCands.push_back(
        {aid, a.ai.position.x, a.ai.position.y, a.ai.position.z, alreadySlowed});
  }
  for (unsigned eid : ctx.enemies) {
    const auto &e = c.world.creatures[eid];
    if (hasActiveEffectForSpell(s, 68, unsigned(ctx.owner), e.ai.position, 4u))
      continue;
    const auto st = ctx.resolveSpellStand(68u, eid, e.ai.position, false, true, 0u, 50);
    if (!st.found)
      continue;
    const game::Pe32AiGridCell standCell{st.stand.x, st.stand.y, st.stand.z};
    const game::Pe32AiGridCell aimCell{
        e.ai.position.x, e.ai.position.y, e.ai.position.z};
    const int wrapW = ctx.profile.navigationSeal.empty() ? c.world.dimensions.x : 0;
    const int wrapH = ctx.profile.navigationSeal.empty() ? c.world.dimensions.y : 0;
    const auto hitEnemies = game::pe32AiCollectSlothConeTargets(
        standCell, aimCell, slothRadius, enemySlothCands, wrapW, wrapH);
    if (hitEnemies.empty())
      continue;
    const auto hitAllies = game::pe32AiCollectSlothConeTargets(
        standCell, aimCell, slothRadius, allySlothCands, wrapW, wrapH);
    std::vector<game::Pe32AiCreatureMetrics> hitEnemyMetrics;
    hitEnemyMetrics.reserve(hitEnemies.size());
    for (unsigned sid : hitEnemies)
      hitEnemyMetrics.push_back(ctx.metricsOf(sid));
    std::vector<game::Pe32AiCreatureMetrics> hitAllyMetrics;
    hitAllyMetrics.reserve(hitAllies.size());
    for (unsigned sid : hitAllies)
      hitAllyMetrics.push_back(ctx.metricsOf(sid));

    const unsigned castDist = cellChebyshev(st.stand, e.ai.position);
    game::Pe32AiAreaSpellInput ai;
    ai.caster = ctx.casterMetrics();
    ai.distance = std::int32_t(castDist);
    ai.pressured = ctx.wizardPressured;
    ai.affectedAllies = std::move(hitAllyMetrics);
    ai.affectedEnemies = std::move(hitEnemyMetrics);
    ai.contextAllies = ctx.wizardAreaAllies;
    ai.contextEnemies = ctx.enemyMetrics;
    ai.ctx = ctx.groupCtx;
    ai.cast = ctx.makeCastCommon(68u, castDist, st.travelTicks);
    const auto ev = game::pe32AiScoreSloth(ai, ctx.aiSlots);
    if (ev.admissible)
      ctx.consider(68u, eid, e.ai.position,
                   WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                   st.travelTicks, st.stand);
  }
}

// 0x00413940: Guardian (70), Totem of Fear (91), Lorelei (92) cluster centroid placement
void evaluateSpatialOffensiveTotems(
    WizardTacticalContext &ctx,
    const std::vector<game::Pe32AiUnitCluster> &enemyClusters) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &wizard = ctx.wizard;

  const bool hasLoreleiFollowup =
      v.learned[34u] || v.learned[58u] || v.learned[62u] ||
      v.learned[75u] || v.learned[88u];
  for (unsigned totemSpell : {70u, 91u, 92u}) {
    if (!ctx.readyNow(totemSpell))
      continue;
    const unsigned tRad =
        (totemSpell < s.spellMeta.size() && s.spellMeta[totemSpell].radius > 0u)
            ? s.spellMeta[totemSpell].radius
            : 6u;
    for (const auto &cl : enemyClusters) {
      const m::Cell clCell{cl.centroid.x, cl.centroid.y, cl.centroid.z};
      m::Cell placeCell = ctx.findTotemHazardCell(clCell, totemSpell);
      const unsigned safetyRad = totemSpell == 92u ? tRad : 0u;
      ResolvedStand st = ctx.resolveSpellStand(
          totemSpell, v.actor, placeCell, false, true, safetyRad, 50);
      if (!st.found) {
        placeCell = ctx.findTotemHazardCell(
            m::Cell{(wizard.ai.position.x + clCell.x) / 2,
                    (wizard.ai.position.y + clCell.y) / 2,
                    wizard.ai.position.z},
            totemSpell);
        st = ctx.resolveSpellStand(
            totemSpell, v.actor, placeCell, false, true, safetyRad, 50);
        if (!st.found)
          continue;
      }
      if (hasActiveEffectForSpell(s, totemSpell, unsigned(ctx.owner), placeCell, 6u))
        continue;
      game::Pe32AiTotemInput ti;
      ti.kind = static_cast<game::Pe32AiTotemSpellKind>(totemSpell);
      ti.regionalPlacement = true;
      ti.casterDanger = ctx.casterDanger;
      ti.maxMana = std::int32_t(v.maximumMana);
      ti.hasFollowupSpell = hasLoreleiFollowup;
      ti.pressured = ctx.wizardPressured;
      for (const auto &ef : s.effects) {
        if (!ef.active || !ef.extended ||
            !withinRadius(ef.extended->aim, placeCell, tRad))
          continue;
        const bool alliedEf = isAllied(c, ctx.owner, int(ef.extended->owner));
        if (ef.spell == 92u) ti.overlapLorelei = true;
        else if (ef.spell == 70u && alliedEf) ti.overlapAlliedGuardian = true;
        else if (ef.spell == 70u && !alliedEf) ti.overlapEnemyGuardian = true;
        else if (ef.spell == 65u) ti.overlapPestilence = true;
      }
      if (totemSpell == 70u) {
        ti.affectedAllies = ctx.collectPe32ObsGroup(
            ctx.allies, placeCell, tRad, game::pe32AiObsFilterForTotem(true));
        ti.affectedEnemies = ctx.collectPe32ObsGroup(
            ctx.enemies, placeCell, tRad, game::pe32AiObsFilterForTotem(false));
      } else {
        ti.affectedAllies = ctx.collectMetricsNear(ctx.allies, placeCell, tRad);
        ti.affectedEnemies = ctx.collectMetricsNear(ctx.enemies, placeCell, tRad);
      }
      ti.ctx = ctx.groupCtx;
      ti.cast = ctx.makeCastCommon(totemSpell, cellChebyshev(st.stand, placeCell),
                                   st.travelTicks);
      const auto ev = game::pe32AiScoreTotemEffect(ti, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(totemSpell, v.actor, placeCell,
                     WizardTacticalContext::biased(ev.finalScore, ctx.defPref),
                     st.travelTicks, st.stand);
    }
  }
}

// 4c. Exact PE32 0x00414BC0 Hostile Totem Fallback Targeting for Super Fireball (62/89)
// and Lightning (72) when hostile Totems of Life (69) or Guardians (70) are active in range.
void evaluateHostileTotemFallback(WizardTacticalContext &ctx) {
  if (ctx.activeTotemEntries.empty())
    return;
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  const game::Pe32AiGridCell mapDims{dims.x, dims.y, dims.z};
  auto probeSky = [&ctx](std::int32_t x, std::int32_t y, std::int32_t z) {
    return ctx.probeCellForAi(x, y, z);
  };
  for (const auto &tot : ctx.activeTotemEntries) {
    if (tot.alliedToQueryOwner)
      continue;
    const m::Cell tPos{tot.position.x, tot.position.y, tot.position.z};
    if (ctx.readyNow(72) && ctx.inRangeCell(72, tPos) &&
        game::pe32AiHasOpenSky(tot.position, 2, dims.z, probeSky)) {
      const std::int32_t baseDmg =
          (72u < s.spells.size() && s.spells[72u].magnitude > 0)
              ? s.spells[72u].magnitude
              : 40;
      // Exact Chaos.exe 0x00444d2a (owner_campaign_lightning.cpp::effectScore):
      // fold Totem of Life (69) vs Guardian (70) feature sign tables around aim (radius 7).
      const auto areaAllies7 = ctx.collectPe32ObsGroup(
          ctx.allies, tPos, 7u, game::pe32AiObsFilterForStrictOwnedIn3DRange());
      const auto areaEnemies7 = ctx.collectPe32ObsGroup(
          ctx.enemies, tPos, 7u, game::pe32AiObsFilterForHostilesIn3DRange());
      const auto ev = game::pe32AiScoreLightningTotemEffect(
          tot.spellId == 69u, baseDmg, areaAllies7, areaEnemies7, ctx.groupCtx,
          ctx.makeCastCommon(72u, cellChebyshev(ctx.wizard.ai.position, tPos)),
          ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(72u, v.actor, tPos,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref));
    }
    for (unsigned sfSpell : {89u, 62u}) {
      if (!ctx.readyNow(sfSpell))
        continue;
      const unsigned sfRad =
          (sfSpell < s.spellMeta.size() && s.spellMeta[sfSpell].radius > 0u)
              ? s.spellMeta[sfSpell].radius
              : 4u;
      if (game::pe32AiCasterWillEnterEffect(
              ctx.casterRouteState, tot.position, int(sfRad + 1u), mapDims,
              wrapToroidal)) {
        continue;
      }
      const auto st = ctx.resolveSpellStand(
          sfSpell, v.actor, tPos, false, true, sfRad + 1u, 50);
      if (!st.found)
        continue;
      const std::int32_t baseDmg =
          (sfSpell < s.spells.size() && s.spells[sfSpell].magnitude > 0)
              ? s.spells[sfSpell].magnitude
              : 35;
      const std::int32_t hostileTotems = game::pe32AiCountTotemsInRange(
          ctx.activeTotemEntries, tot.position, int(sfRad), true, mapDims,
          wrapToroidal);
      const std::int32_t alliedTotems = game::pe32AiCountTotemsInRange(
          ctx.activeTotemEntries, tot.position, int(sfRad), false, mapDims,
          wrapToroidal);
      const std::int32_t netImpact = (hostileTotems - alliedTotems) * baseDmg * 2;
      if (netImpact <= 0)
        continue;
      game::Pe32AiAreaSpellInput ai;
      ai.caster = ctx.casterMetrics();
      ai.netImpact = netImpact;
      ai.contextAllies = ctx.wizardAreaAllies;
      ai.contextEnemies = ctx.enemyMetrics;
      ai.ctx = ctx.groupCtx;
      ai.cast = ctx.makeCastCommon(sfSpell, cellChebyshev(st.stand, tPos),
                                   st.travelTicks);
      const auto ev = game::pe32AiScoreSuperFireball(ai, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(sfSpell, v.actor, tPos,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                     st.travelTicks, st.stand);
    }
  }
}

} // namespace

// Exact Chaos.exe 0x004473a0 (Storm Lightning 88) & 0x00448100 (Meteor Shower 34):
// Bombardment targets 0x00413330 hostile observation cluster centroids (and active
// hostile totems 69/70) directly without stand-search, rather than evaluating every
// individual enemy creature tile (owner_campaign_bombardment.cpp).
void evaluateSpatialBombardmentSpells(
    WizardTacticalContext &ctx,
    const std::vector<game::Pe32AiUnitCluster> &enemyClusters) {
  const auto &c = ctx.c;
  const auto &s = ctx.s;
  const auto &v = ctx.v;
  const auto &wizard = ctx.wizard;
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  const game::Pe32AiGridCell mapDims{dims.x, dims.y, dims.z};

  for (unsigned aoeSpell : {34u, 88u}) {
    if (!ctx.readyNow(aoeSpell))
      continue;
    const unsigned rad =
        (aoeSpell < s.spellMeta.size() && s.spellMeta[aoeSpell].radius > 0u)
            ? s.spellMeta[aoeSpell].radius
            : 4u;
    const unsigned safetyRad = rad + 1u;
    const unsigned overlapRad = (rad + 1u) / 2u;
    const std::int32_t dmg =
        (aoeSpell < s.spells.size() && s.spells[aoeSpell].magnitude > 0)
            ? s.spells[aoeSpell].magnitude
            : 35;

    auto evalAim = [&](m::Cell aoeAim, unsigned targetSlot, bool observedTotem) {
      if (!ctx.inRangeCell(aoeSpell, aoeAim))
        return;
      if (hasActiveEffectForSpell(
              s, aoeSpell, unsigned(ctx.owner), aoeAim,
              std::max(1u, overlapRad),
              wrapToroidal ? dims : m::Extent{0, 0, 0}))
        return;
      const bool tooClose =
          wrapToroidal
              ? withinRadiusWrapped(wizard.ai.position, aoeAim, safetyRad, dims)
              : withinRadius(wizard.ai.position, aoeAim, safetyRad);
      if (tooClose ||
          game::pe32AiCasterWillEnterEffect(
              ctx.casterRouteState, {aoeAim.x, aoeAim.y, aoeAim.z},
              int(safetyRad), mapDims, wrapToroidal)) {
        return;
      }
      ctx.brainCostUnits += 1;
      std::vector<game::Pe32AiCreatureMetrics> affEnemies;
      std::vector<game::Pe32AiCreatureMetrics> affAllies;
      if (aoeSpell == 34u) {
        const std::int32_t mDmg =
            (34u < s.spellMeta.size() && s.spellMeta[34u].damage > 0)
                ? s.spellMeta[34u].damage
                : 80;
        const auto wave =
            propagateNativeBlastWaveCached(c, ctx.profile, aoeAim, mDmg, 10, false);
        affEnemies = ctx.collectBlastExposedMetrics(ctx.enemies, aoeAim, rad, wave);
        affAllies = ctx.collectBlastExposedMetrics(ctx.allies, aoeAim, rad, wave);
      } else {
        affEnemies = ctx.collectPe32ObsGroup(
            ctx.enemies, aoeAim, rad, game::pe32AiObsFilterForOpenSky(false));
        affAllies = ctx.collectPe32ObsGroup(
            ctx.allies, aoeAim, rad, game::pe32AiObsFilterForOpenSky(true));
      }
      if (!observedTotem && affEnemies.empty())
        return;
      const std::int32_t hostileTotems = game::pe32AiCountTotemsInRange(
          ctx.activeTotemEntries, {aoeAim.x, aoeAim.y, aoeAim.z}, int(rad), true,
          mapDims, wrapToroidal);
      const std::int32_t alliedTotems = game::pe32AiCountTotemsInRange(
          ctx.activeTotemEntries, {aoeAim.x, aoeAim.y, aoeAim.z}, int(rad), false,
          mapDims, wrapToroidal);
      const std::int32_t wDmg = (3 * dmg) / 2;
      const unsigned castDist =
          wrapToroidal ? cellChebyshevWrapped(wizard.ai.position, aoeAim, dims)
                       : cellChebyshev(wizard.ai.position, aoeAim);
      game::Pe32AiAreaSpellInput ai;
      ai.caster = ctx.casterMetrics();
      ai.primaryTarget = targetSlot < c.world.creatures.size()
                             ? ctx.metricsOf(targetSlot)
                             : ctx.casterMetrics();
      ai.distance = std::int32_t(castDist);
      ai.pressured = ctx.wizardPressured;
      ai.knowsCure = v.learned[41u];
      ai.maxMana = std::int32_t(v.maximumMana);
      ai.affectedAllies = std::move(affAllies);
      ai.affectedEnemies = std::move(affEnemies);
      ai.contextAllies = ctx.wizardAreaAllies;
      ai.contextEnemies = ctx.enemyMetrics;
      ai.ctx = ctx.groupCtx;
      ai.cast = ctx.makeCastCommon(aoeSpell, castDist, 0);
      ai.netImpact = (hostileTotems - alliedTotems) * wDmg;
      const auto ev = game::pe32AiScoreBombardment(aoeSpell == 34u, ai, ctx.aiSlots);
      if (ev.admissible)
        ctx.consider(aoeSpell, targetSlot, aoeAim,
                     WizardTacticalContext::biased(ev.finalScore, ctx.offPref),
                     0, wizard.ai.position);
    };

    for (const auto &tot : ctx.activeTotemEntries) {
      if (tot.alliedToQueryOwner)
        continue;
      evalAim(m::Cell{tot.position.x, tot.position.y, tot.position.z}, v.actor, true);
    }
    for (const auto &cl : enemyClusters) {
      const m::Cell clAim{cl.centroid.x, cl.centroid.y, cl.centroid.z};
      const unsigned targetSlot = cl.members.empty() ? v.actor : cl.members.front();
      evalAim(clAim, targetSlot, false);
    }
  }
}

void evaluateWizardOffenseAndSpatialSpells(WizardTacticalContext &ctx) {
  // 4. Per-enemy offensive spells, CC, lightning, projectiles, AoE, hazards, terrain.
  for (unsigned eid : ctx.enemies) {
    evaluateEnemyControlDebuffs(ctx, eid);
    evaluateEnemyLightningSpells(ctx, eid);
    evaluateEnemyProjectiles(ctx, eid);
    evaluateEnemyAreaAndTerrainSpells(ctx, eid);
  }

  // 4c. 0x00414BC0 hostile totem fallback targeting (runs even if no enemy creature visible).
  evaluateHostileTotemFallback(ctx);

  // 4b. PE32 Brain1 Tactical Spell-Aiming Helpers (0x00414180, 0x00413940, 0x00412630)
  std::vector<game::Pe32AiUnitCluster> enemyClusters;
  if (!ctx.enemies.empty()) {
    std::vector<game::Pe32AiClusterUnit> enemyClusterUnits;
    enemyClusterUnits.reserve(ctx.enemies.size());
    for (unsigned eid : ctx.enemies) {
      const auto &e = ctx.c.world.creatures[eid];
      const bool flier = e.flag104 != 0u || e.ai.flying != 0u ||
                         (e.ai.type < ctx.profile.native.types.size() &&
                          ctx.profile.native.types[e.ai.type].canFly);
      const int reg =
          (e.region >= 0 && std::size_t(e.region) < ctx.c.native.regions.size())
              ? e.region
              : -1;
      enemyClusterUnits.push_back({eid, e.ai.position.x, e.ai.position.y,
                                   e.ai.position.z, flier,
                                   int(std::max(1u, e.ai.health)), reg});
    }
    enemyClusters = clusterOwnerUnitsLive(ctx.c, ctx.profile, enemyClusterUnits);
  }

  evaluateSpatialBombardmentSpells(ctx, enemyClusters);
  if (ctx.enemies.empty())
    return;

  evaluateSpatialEntanglingSpells(ctx, enemyClusters);
  evaluateSpatialSlothSpell(ctx);
  evaluateSpatialOffensiveTotems(ctx, enemyClusters);
}

} // namespace mnm::encounter::strategic_detail
