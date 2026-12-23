#include "../game/simulation/pe32_doors_traps_ai.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using namespace mnm::game;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

bool nearEq(double a, double b, double eps = 1e-9) {
    return std::abs(a - b) <= eps;
}

void testPe32DoorRules() {
    // 0x00487667..0x00487966 loader clamps.
    require(pe32DoorClampCount(-5) == 0 && pe32DoorClampCount(4) == 4 &&
                pe32DoorClampCount(999) == 500,
            "pe32DoorClampCount [0, 500] mismatch");
    require(pe32DoorClampHeight(-1) == 0 && pe32DoorClampHeight(4) == 4 &&
                pe32DoorClampHeight(15) == 10,
            "pe32DoorClampHeight [0, 10] mismatch");
    require(pe32DoorClampU16Cap(-2) == 0 && pe32DoorClampU16Cap(1012) == 1012 &&
                pe32DoorClampU16Cap(20000) == 9999,
            "pe32DoorClampU16Cap [0, 9999] mismatch");

    // 0x004F36EA vertical span multiplier & slice count.
    require(pe32DoorSpanMultiplier(10, 10, 20) == 1, "a == b must yield span multiplier 1");
    require(pe32DoorSpanMultiplier(10, 12, 10) == 2, "a == c must yield span multiplier 2");
    require(pe32DoorSpanMultiplier(10, 12, 14) == 4, "otherwise must yield span multiplier 4");
    require(pe32DoorClearSliceCount(4, 10, 12, 14) == 16, "4 * 4 = 16 cleared slices");
    require(pe32DoorClearSliceCount(99, 10, 10, 20) == 10, "clamped height 10 * 1 = 10");

    // 0x0048797D post-load flag pass and 0x004F3766 flag clear.
    require(pe32DoorPostLoadTileFlags(0x0001u, true, -1) == 0x0081u,
            "ObjectNum==-1 must OR 0x0080");
    require(pe32DoorPostLoadTileFlags(0x0001u, true, 51) == 0x0001u,
            "non-NONE ObjectNum must not OR 0x0080");
    require(pe32DoorClearTileFlags(0x0185u) == 0x0005u,
            "OpenDoor must clear 0x0080 and 0x0100 while preserving other bits");

    // 0x0050F850 proximity door-open & wizard-only key check.
    require(kPe32DoorHardcodedSoundId == 813, "hardcoded OpenDoor sound must be 813 (0x032D)");
    const std::vector<Pe32DoorInventorySlot> keyInv{{7, true}, {51, false}, {16, true}};
    // Non-door tile rejected.
    require(!pe32DoorCanOpenTile(0x0000u, 0, keyInv).canOpen, "non-door tile must be refused");
    // Unlocked door (0x0080) opens for any creature without consuming a key.
    {
        const auto res = pe32DoorCanOpenTile(kPe32DoorTileFlagUnlocked, 1, {});
        require(res.canOpen && !res.matchedInventorySlot.has_value(),
                "unlocked door must open for non-wizard without key");
    }
    // Locked door (0x0100): non-wizard refused even when carrying active key 16/51.
    require(!pe32DoorCanOpenTile(kPe32DoorTileFlagLocked, 1, keyInv).canOpen,
            "non-wizard must not unlock locked door even with key");
    // Locked door (0x0100): wizard skips inactive slot 1 (id 51) and matches active slot 2 (id 16).
    for (std::int32_t wizSpecies : kPe32DoorWizardSpeciesIds) {
        const auto res = pe32DoorCanOpenTile(kPe32DoorTileFlagLocked, wizSpecies, keyInv);
        require(res.canOpen && res.matchedInventorySlot == 2u,
                "wizard must unlock locked door using first active key (51 or 16)");
    }
    // Cheat override opens locked door for non-wizard.
    {
        const auto res = pe32DoorCanOpenTile(kPe32DoorTileFlagLocked, 1, {}, true);
        require(res.canOpen && !res.matchedInventorySlot.has_value(),
                "cheat override must unlock locked door");
    }
}

void testPe32ScenarioTrapRules() {
    require(pe32TrapParseTarget("CHARACTER") == Pe32TrapTarget::Character &&
                pe32TrapParseTarget("LOCATION") == Pe32TrapTarget::Location &&
                pe32TrapParseTarget("TRIGGERING") == Pe32TrapTarget::Triggering &&
                pe32TrapParseTarget("ACTIVE") == Pe32TrapTarget::Active,
            "pe32TrapParseTarget mismatch");
    require(pe32TrapParseTerrainEvent("DESTRUCTION") == Pe32TrapTerrainEvent::Destruction &&
                pe32TrapParseTerrainEvent("COLLAPSE") == Pe32TrapTerrainEvent::Collapse &&
                pe32TrapParseTerrainEvent("CREATION") == Pe32TrapTerrainEvent::Creation &&
                pe32TrapParseTerrainEvent("NONE") == Pe32TrapTerrainEvent::None,
            "pe32TrapParseTerrainEvent mismatch");
    require(pe32TrapParsePromotion("LORD") == Pe32TrapPromotion::Lord &&
                pe32TrapParsePromotion("KING") == Pe32TrapPromotion::King &&
                pe32TrapParsePromotion("COMMON") == Pe32TrapPromotion::Common,
            "pe32TrapParsePromotion mismatch");

    // 0x00569EE0 spell dispatch & pixel center conversion.
    require(pe32TrapClassifySpell(-1) == Pe32TrapSpellDispatch::None &&
                pe32TrapClassifySpell(55) == Pe32TrapSpellDispatch::TeleportSwap &&
                pe32TrapClassifySpell(60) == Pe32TrapSpellDispatch::DirectUnsummon &&
                pe32TrapClassifySpell(71) == Pe32TrapSpellDispatch::GenericSpellCast,
            "pe32TrapClassifySpell mismatch");
    const auto px = pe32TrapTileToPixelCenter(10, 7, 3);
    require(px.x == 336 && px.y == 240 && px.z == 48, "tile-to-pixel center formula mismatch");

    // 0x0056A8B4 orientation-specific CREATION tile variant lookup.
    require(pe32TrapCreationTileVariant(0, 100, 200, 300, 400) == 100 &&
                pe32TrapCreationTileVariant(1, 100, 200, 300, 400) == 200 &&
                pe32TrapCreationTileVariant(2, 100, 200, 300, 400) == 300 &&
                pe32TrapCreationTileVariant(3, 100, 200, 300, 400) == 400,
            "pe32TrapCreationTileVariant mismatch");

    // 0x0056A7AF..0x0056A85F Promotion XP grant sequence.
    // Wizards skipped.
    require(pe32TrapPromotionXpGrants(0, 0, Pe32TrapPromotion::King, 100, 250).empty() &&
                pe32TrapPromotionXpGrants(24, 0, Pe32TrapPromotion::Lord, 100, 250).empty(),
            "wizard archetypes must never be promoted by TRAP");
    // Common creature -> Lord: single grant (lordXp + 1).
    {
        const auto g = pe32TrapPromotionXpGrants(1, 0, Pe32TrapPromotion::Lord, 100, 250);
        require(g.size() == 1u && g[0] == 101, "Common->Lord must grant {lord+1}");
    }
    // Lord creature -> Lord: no-op.
    require(pe32TrapPromotionXpGrants(1, 1, Pe32TrapPromotion::Lord, 100, 250).empty(),
            "Lord->Lord must be empty");
    // Common creature -> King: two grants {lord+1, king+1}.
    {
        const auto g = pe32TrapPromotionXpGrants(1, 0, Pe32TrapPromotion::King, 100, 250);
        require(g.size() == 2u && g[0] == 101 && g[1] == 251,
                "Common->King must grant {lord+1, king+1}");
    }
    // Lord creature -> King: single grant {king+1}.
    {
        const auto g = pe32TrapPromotionXpGrants(1, 1, Pe32TrapPromotion::King, 100, 250);
        require(g.size() == 1u && g[0] == 251, "Lord->King must grant {king+1}");
    }
}

void testPe32AiUtilityFusion() {
    const auto table = pe32CanonicalAiSlotTable();
    std::size_t populatedCount = 0;
    for (std::size_t s = 1; s <= kPe32AiSlotCount; ++s) {
        if (table.hasSlot(s))
            ++populatedCount;
    }
    require(populatedCount == 58u, "canonical PE32 AI slot table must have 58 populated slots");

    // Slot key mapping including shipped typo/colon mismatches.
    require(pe32AiSlotForKey("OG_NCREATURES") == 1u &&
                pe32AiSlotForKey("OG_INVISIBILTY") == 24u &&
                pe32AiSlotForKey("OG_POTENTIAL_MANA:") == 35u &&
                pe32AiSlotForKey("EG_WIZARD_IN_GROUP:") == 94u &&
                pe32AiSlotForKey("SC_MANA_REMAINING") == 125u &&
                pe32AiSlotForKey("SC_CHANCE") == 130u,
            "pe32AiSlotForKey mismatch");

    // 0x0040EA00 rational hyperbolic normalization.
    require(nearEq(pe32AiNormalizeFactor(50, 50.0f, 20.0f, false), 0.0), "at center must be 0");
    require(nearEq(pe32AiNormalizeFactor(70, 50.0f, 20.0f, false), 0.5), "(70-50)/(20+20) = 0.5");
    require(nearEq(pe32AiNormalizeFactor(70, 50.0f, 20.0f, true), -0.5), "inverted must negate");
    require(nearEq(pe32AiNormalizeFactor(10, 50.0f, 20.0f, false), -40.0 / 60.0),
            "(10-50)/(20+40) = -2/3");

    // 0x0040EB24 relativistic velocity addition == tanh(p1*atanh(A) + p2*atanh(x)).
    {
        double w = 0.0;
        double acc = 0.0;
        pe32AiCombineFactor(125, 90, 2.0, w, acc, table); // norm = (90-50)/(20+40) = 2/3
        const double x1 = 40.0 / 60.0;
        require(nearEq(w, 2.0) && nearEq(acc, x1, 1e-12),
                "first combine into W=0 must equal single normalized factor");

        pe32AiCombineFactor(-126, 20, 3.0, w, acc, table); // norm = -(20-10)/(10+10) = -0.5
        const double x2 = -0.5;
        const double expected = std::tanh((2.0 / 5.0) * std::atanh(x1) + (3.0 / 5.0) * std::atanh(x2));
        require(nearEq(w, 5.0) && nearEq(acc, expected, 1e-12),
                "weighted hyperbolic fusion must match tanh(p1*atanh(A)+p2*atanh(x))");
    }

    // 0x0040ED0E Möbius / Bayes prior transform.
    require(nearEq(pe32AiBayesPriorTransform(0.4, 1.0), 0.4), "prior p=1.0 must be identity");
    require(nearEq(pe32AiBayesPriorTransform(0.0, 3.0), 0.5), "s=0, p=3 => (3-1)/(3+1)=0.5");
    require(nearEq(pe32AiBayesPriorTransform(0.25, 2.0), (3.0 * 0.25 + 1.0) / (1.0 * 0.25 + 3.0)),
            "Möbius prior formula mismatch");

    // 0x0040EC70 AiScoreSpellCast range guard & full evaluation.
    {
        Pe32AiSpellCastInput farCast;
        farCast.castRange = 201;
        require(nearEq(pe32AiScoreSpellCast(farCast, table), -1.0),
                "castRange > 200 must return -1.0 immediately");

        Pe32AiSpellCastInput in;
        in.manaFp8 = 100 << 8;
        in.castRange = 8;
        in.spellManaCost = 15;
        in.castCount = 1;
        in.spellPriorP = 1.5;
        in.rngRaw = 50u; // 0.000 jitter
        in.initialTotalWeight = 2.0;
        in.initialScore = 0.25;
        const double scored = pe32AiScoreSpellCast(in, table);

        // Cross-check manually step by step.
        double w = 2.0;
        double acc = 0.25;
        pe32AiCombineFactor(125, 100, 0.2, w, acc, table);
        pe32AiCombineFactor(-126, 8, w, w, acc, table);
        pe32AiCombineFactor(-127, 15, w * (1.0 / 6.0), w, acc, table);
        const double manual = std::clamp(pe32AiBayesPriorTransform(acc, 1.5), -1.0, 1.0);
        require(nearEq(scored, manual, 1e-12), "pe32AiScoreSpellCast mismatch vs step-by-step");

        // Verify jitter range for rngRaw=0 (-0.050) and rngRaw=99 (+0.049).
        auto inLow = in;
        inLow.rngRaw = 0u;
        auto inHigh = in;
        inHigh.rngRaw = 99u;
        require(nearEq(pe32AiScoreSpellCast(inLow, table), std::clamp(manual - 0.050, -1.0, 1.0), 1e-12) &&
                    nearEq(pe32AiScoreSpellCast(inHigh, table), std::clamp(manual + 0.049, -1.0, 1.0), 1e-12),
                "AiScoreSpellCast RNG jitter bounds [-0.050, +0.049] mismatch");
    }

    // 0x0040EE3C..0x0040EE89 wizard personality bias scaling & [-1.0, 0.999] clamp.
    require(nearEq(pe32AiApplyPersonalityBias(0.5, 100), 0.5), "pref=100 must be exact identity");
    require(nearEq(pe32AiApplyPersonalityBias(0.0, 50), -0.5), "s=0, pref=50 => -0.5");
    require(nearEq(pe32AiApplyPersonalityBias(0.5, 120), 0.8), "s=0.5, pref=120 => 1.5*1.2-1=0.8");
    require(nearEq(pe32AiApplyPersonalityBias(0.8, 150), 0.999), "upper clamp >= 1.0 => 0.999");
    require(nearEq(pe32AiApplyPersonalityBias(0.2, -50), -1.0), "lower clamp < -1.0 => -1.0");
}

void testPe32CreatureProfileScorer() {
    const auto table = pe32CanonicalAiSlotTable();
    Pe32AiStrengthModifiers mods;
    mods.lordBonusPct = 50;
    mods.kingBonusPct = 100;
    mods.ironSkinPct = 50;
    mods.excaliburBonus = 12;
    mods.scythianBowBonus = 8;

    // 1. 0x00520620 effective speed (haste doubles, slow halves, both cancel).
    {
        Pe32AiCreatureMetrics m;
        m.maxSpeed = 15;
        require(pe32AiEffectiveSpeed(m) == 15, "base speed mismatch");
        m.hasted = true;
        require(pe32AiEffectiveSpeed(m) == 30, "hasted speed must double");
        m.slowed = true;
        require(pe32AiEffectiveSpeed(m) == 15, "hasted+slowed speed must cancel");
        m.hasted = false;
        require(pe32AiEffectiveSpeed(m) == 7, "slowed speed must trunc-halve (15/2=7)");
    }

    // 2. 0x0040E2D0 / 0x0040E460 specific HTH/LRC with living-vs-undead /3, buffs, IronSkin, species 8/20 LRC=10.
    {
        Pe32AiCreatureMetrics attacker;
        attacker.species = 5u; // Hero
        attacker.hthRow.fill(30);
        attacker.lrcRow.fill(18);
        require(pe32AiSpecificHthVs(attacker, 11u, false, false, mods) == 30, "base HTH");
        require(pe32AiSpecificHthVs(attacker, 11u, true, false, mods) == 10,
                "living vs undead HTH must divide by 3");
        attacker.isUndead = true;
        require(pe32AiSpecificHthVs(attacker, 11u, true, false, mods) == 30,
                "undead vs undead HTH must not divide by 3");
        attacker.isUndead = false;
        attacker.giantPct = 50; // 30 + 15 = 45
        attacker.bloodlust = true; // *2 = 90
        attacker.rank = 1; // +50% = 135
        attacker.hasExcalibur = true; // +12 = 147
        require(pe32AiSpecificHthVs(attacker, 1u, false, false, mods) == 147,
                "HTH modifier chain mismatch");
        require(pe32AiSpecificHthVs(attacker, 1u, false, true, mods) == 73,
                "IronSkin 50% mitigation on 147 must trunc to 73");

        // Species 8 (Hell Hound) & 20 (Champ of Law) return special LRC rating 10.
        Pe32AiCreatureMetrics hound;
        hound.species = kPe32AiSpeciesHellHound;
        hound.lrcRow.fill(0);
        require(pe32AiSpecificLrcVs(hound, 1u, false, false, mods) == kPe32AiSpecialLrcRating,
                "Hell Hound specific LRC must return 10");
        Pe32AiCreatureMetrics champ;
        champ.species = kPe32AiSpeciesChampOfLaw;
        champ.lrcRow.fill(0);
        require(pe32AiSpecificLrcVs(champ, 11u, true, false, mods) == kPe32AiSpecialLrcRating,
                "Champion of Law specific LRC must return 10");
        champ.rank = 2; // +100% -> 20
        champ.hasScythianBow = true; // +8 -> 28
        require(pe32AiSpecificLrcVs(champ, 1u, false, true, mods) == 14,
                "LRC rank+bow+IronSkin chain mismatch");
    }

    // 3. 0x005244F0 general HTH/LRC strength & stunnedOrBlocked halving.
    {
        Pe32AiCreatureMetrics c;
        c.species = 21u;
        c.health = 100;
        c.hthRow.fill(28);
        c.lrcRow.fill(14);
        require(pe32AiGeneralHthStrength(c, 0u, false, mods) == 2800,
                "general HTH = (28*28/28)*100 = 2800");
        require(pe32AiGeneralLrcStrength(c, 0u, false, mods) == 1400,
                "general LRC = (14*28/28)*100 = 1400");
        c.stunnedOrBlocked = true;
        require(pe32AiGeneralHthStrength(c, 0u, true, mods) == 1400 &&
                    pe32AiGeneralLrcStrength(c, 0u, true, mods) == 700,
                "stunnedOrBlocked OG halving mismatch");
    }

    // 4. 0x0044220F summon base score responds positively to stronger enemy army / fewer friendlies.
    {
        Pe32AiCreatureMetrics weakAlly;
        weakAlly.species = 1u;
        weakAlly.health = 50;
        weakAlly.hthRow.fill(10);
        Pe32AiCreatureMetrics strongEnemy;
        strongEnemy.species = 18u;
        strongEnemy.health = 300;
        strongEnemy.hthRow.fill(60);
        strongEnemy.lrcRow.fill(40);
        const double outnumbered = pe32AiComputeSummonBaseScore(
            {weakAlly}, {strongEnemy, strongEnemy, strongEnemy}, 0u, table, mods);
        const double dominant = pe32AiComputeSummonBaseScore(
            {strongEnemy, strongEnemy, strongEnemy}, {weakAlly}, 0u, table, mods);
        require(outnumbered > dominant,
                "Kind-15 summon base score must be higher when outnumbered by stronger enemies");
    }

    // 5. 0x0040F1B0 3-role scoring, Hell Hound (species 8) Role-3 exclusion, and all 13 enemy-spell counters.
    auto makeCreature = [](std::uint32_t sp, int hp, int spd, int mr, int intel, int brv,
                           bool fly, bool undead, int hth, int lrc) {
        Pe32AiCreatureMetrics m;
        m.species = sp;
        m.health = hp;
        m.maxSpeed = spd;
        m.magicResist = mr;
        m.intelligence = intel;
        m.bravery = brv;
        m.canFly = fly;
        m.isUndead = undead;
        m.hthRow.fill(hth);
        m.lrcRow.fill(lrc);
        return m;
    };
    const auto enemySkel = makeCreature(11u, 110, 12, 30, 30, 100, false, true, 25, 0);
    const std::uint32_t undeadMask = (1u << 11u) | (1u << 14u);

    // Hell Hound (species 8) must receive tankScore == -1.0f exactly.
    {
        Pe32AiCreatureProfileInput pin;
        pin.candidate = makeCreature(kPe32AiSpeciesHellHound, 180, 20, 40, 50, 70, false, false, 35, 0);
        pin.enemyGroup = {enemySkel};
        pin.threatGroup = {enemySkel};
        pin.undeadSpeciesMask = undeadMask;
        pin.mods = mods;
        const auto res = pe32AiScoreCreatureProfile(pin, table);
        require(nearEq(res.tankScore, -1.0, 1e-12),
                "species 8 (Hell Hound) must have tankScore == -1.0");
        require(res.finalScore >= res.utilityScore - 1e-9 &&
                    res.finalScore >= res.meleeScore - 1e-9,
                "finalScore without enemy counters must equal max of roles");

        pin.candidate.species = 21u; // Non-Hell-Hound with same stats gets real Role 3 tankScore.
        const auto resTank = pe32AiScoreCreatureProfile(pin, table);
        require(resTank.tankScore > -0.99, "non-Hell-Hound must compute finite Role 3 tankScore");
    }

    // Specific HTH matchup vs threatGroup drives Role 2/3 preference.
    {
        Pe32AiCreatureProfileInput pin;
        pin.friendlyGroup = {makeCreature(0u, 200, 10, 40, 40, 80, false, false, 10, 0)};
        pin.friendlyGroup[0].isWizard = true;
        pin.enemyGroup = {enemySkel};
        pin.threatGroup = {enemySkel};
        pin.undeadSpeciesMask = undeadMask;
        pin.mods = mods;

        pin.candidate = makeCreature(1u, 80, 12, 20, 40, 50, false, false, 12, 5);
        const auto weakScore = pe32AiScoreCreatureProfile(pin, table);

        pin.candidate = makeCreature(7u, 240, 18, 80, 60, 90, false, false, 60, 0);
        const auto strongScore = pe32AiScoreCreatureProfile(pin, table);
        require(strongScore.finalScore > weakScore.finalScore,
                "stronger combatant must outscore weaker combatant in 0x0040F1B0");
    }

    // All 13 observed enemy-spell counter branches: verify direction for each counter.
    {
        auto evalCounterDelta = [&](const Pe32AiCreatureMetrics& cand,
                                    const Pe32AiEnemySpellCounters& ec) {
            Pe32AiCreatureProfileInput base;
            base.candidate = cand;
            base.enemyGroup = {enemySkel};
            base.undeadSpeciesMask = undeadMask;
            base.mods = mods;
            const double s0 = pe32AiScoreCreatureProfile(base, table).finalScore;
            base.hostileEnemySpells = {ec};
            const double s1 = pe32AiScoreCreatureProfile(base, table).finalScore;
            return s1 - s0;
        };

        const auto flier = makeCreature(4u, 150, 20, 30, 50, 70, true, false, 30, 0);
        const auto ground = makeCreature(5u, 150, 14, 30, 50, 70, false, false, 30, 0);
        const auto highMr = makeCreature(7u, 150, 14, 90, 90, 95, false, false, 30, 0);
        const auto lowMr = makeCreature(1u, 150, 14, 5, 10, 10, false, false, 30, 0);
        const auto undead = makeCreature(11u, 150, 14, 20, 40, 100, false, true, 30, 0);

        Pe32AiEnemySpellCounters ec;
        ec.gooeyBlob = true;
        require(evalCounterDelta(flier, ec) > evalCounterDelta(ground, ec),
                "SPELL_33 Gooey Blob must favor flier (+18)");
        ec = {};
        ec.tangleVine = true;
        require(evalCounterDelta(flier, ec) > evalCounterDelta(ground, ec),
                "SPELL_35 Tangle Vine must favor flier (+18)");
        ec = {};
        ec.earthbind = true;
        require(evalCounterDelta(flier, ec) < evalCounterDelta(ground, ec),
                "SPELL_44 Earthbind must penalize flier (-18)");
        ec = {};
        ec.bury = true;
        require(nearEq(evalCounterDelta(ground, ec), 0.0, 1e-12) &&
                    evalCounterDelta(undead, ec) < 0.0,
                "SPELL_38 Bury counter must fire only when candidate isUndead");
        ec = {};
        ec.gorgonStare = true;
        require(evalCounterDelta(highMr, ec) > evalCounterDelta(lowMr, ec),
                "SPELL_46 Gorgon Stare must favor high MR (+8)");
        ec = {};
        ec.subversion = true;
        require(evalCounterDelta(highMr, ec) > evalCounterDelta(lowMr, ec),
                "SPELL_54 Subversion must favor high MR (+8, w=4)");
        ec = {};
        ec.judgement = true;
        require(evalCounterDelta(highMr, ec) > evalCounterDelta(lowMr, ec),
                "SPELL_81 Judgement must favor high MR (+8, w=4)");
        ec = {};
        ec.lure = true;
        require(evalCounterDelta(highMr, ec) > evalCounterDelta(lowMr, ec),
                "SPELL_50 Lure must favor high Intelligence (+13)");
        ec = {};
        ec.magicMist = true;
        require(evalCounterDelta(highMr, ec) > evalCounterDelta(lowMr, ec),
                "SPELL_77 Magic Mist must favor high Intelligence (+13)");
        ec = {};
        ec.lorelei = true;
        require(evalCounterDelta(highMr, ec) > evalCounterDelta(lowMr, ec),
                "SPELL_92 Lorelei must favor high Intelligence (+13)");
        ec = {};
        ec.terror = true;
        require(evalCounterDelta(highMr, ec) > evalCounterDelta(lowMr, ec),
                "SPELL_76 Terror must favor high Bravery (+27)");
        ec = {};
        ec.totemOfFear = true;
        require(evalCounterDelta(highMr, ec) > evalCounterDelta(lowMr, ec),
                "SPELL_91 Totem of Fear must favor high Bravery (+27)");
        ec = {};
        ec.pestilence = true;
        require(evalCounterDelta(undead, ec) > evalCounterDelta(ground, ec),
                "SPELL_65 Pestilence must favor Undead (+16)");
    }
}

} // namespace

int main() try {
    testPe32DoorRules();
    testPe32ScenarioTrapRules();
    testPe32AiUtilityFusion();
    testPe32CreatureProfileScorer();
    std::cout << "pe32-doors-traps-ai-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "pe32-doors-traps-ai-test FAIL: " << e.what() << '\n';
    return 1;
}
