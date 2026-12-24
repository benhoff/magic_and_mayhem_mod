#include "../game/simulation/pe32_doors_traps_ai.hpp"
#include "../game/simulation/pe32_spell_ai_scoring.hpp"
#include "../reconstruction/creature-ai/owner_brain_teardown.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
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

    // 0x004F36EA vertical span multiplier & exact Height slice count (GAP-512B-30):
    // 0x004f372c computes limit = Height * ebx and increments acc += ebx each iteration
    // while stepping z += 1, executing exactly Height iterations regardless of spanMultiplier.
    require(pe32DoorSpanMultiplier(10, 10, 20) == 1, "a == b must yield span multiplier 1");
    require(pe32DoorSpanMultiplier(10, 12, 10) == 2, "a == c must yield span multiplier 2");
    require(pe32DoorSpanMultiplier(10, 12, 14) == 4, "otherwise must yield span multiplier 4");
    require(pe32DoorClearSliceCount(4, 10, 12, 14) == 4,
            "0x004f372c..0x004f37c4 clears exactly Height (4) slices");
    require(pe32DoorClearSliceCount(99, 10, 10, 20) == 10, "clamped height 10 clears 10 slices");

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
    // GAP-512B-31 (0x0050f963..0x0050f97a): Hand of Glory (16) has 3 charges, Key (51) has 1.
    {
        Pe32DoorInventorySlot handOfGlory{16, true, kPe32DoorKeyMultiUseCharges};
        require(!pe32DoorConsumeKeyUse(handOfGlory) && handOfGlory.active && handOfGlory.usesLeft == 2,
                "Hand of Glory use 1/3 must keep slot active with 2 usesLeft");
        require(!pe32DoorConsumeKeyUse(handOfGlory) && handOfGlory.active && handOfGlory.usesLeft == 1,
                "Hand of Glory use 2/3 must keep slot active with 1 usesLeft");
        require(pe32DoorConsumeKeyUse(handOfGlory) && !handOfGlory.active && handOfGlory.usesLeft == 0,
                "Hand of Glory use 3/3 must deplete and deactivate slot");

        Pe32DoorInventorySlot singleKey{51, true, 1};
        require(pe32DoorConsumeKeyUse(singleKey) && !singleKey.active && singleKey.usesLeft == 0,
                "single-use Key (51) must deplete on first use");
    }
}

void testPe32ScenarioTrapRules() {
    require(pe32TrapParseTarget("CHARACTER") == Pe32TrapTarget::Character &&
                pe32TrapParseTarget("LOCATION") == Pe32TrapTarget::Location &&
                pe32TrapParseTarget("CREATURE_TYPE") == Pe32TrapTarget::CreatureType &&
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

void testPe32Kind7AndBrain1Aimers() {
    // 1. 0x00433CD0 Task Kind 7 Cautious Attack: danger abort, wizard-danger abort, arrival.
    {
        Pe32AiKind7Input in;
        in.targetCenterX = 20;
        in.targetCenterY = 20;
        Pe32AiKind7Member m1;
        m1.slot = 1u;
        m1.x = 10;
        m1.y = 20;
        m1.combatValue = 100;
        m1.exceedsDanger = true;
        Pe32AiKind7Member m2 = m1;
        m2.slot = 2u;
        m2.exceedsDanger = false;
        in.members = {m1, m2};
        const auto dangerRes = pe32AiExecuteKind7CautiousAttack(in);
        require(!dangerRes.continued && dangerRes.abortedByDanger &&
                    dangerRes.actions.size() == 2u &&
                    dangerRes.actions[0].kind == Pe32AiKind7ActionKind::stop &&
                    dangerRes.actions[1].kind == Pe32AiKind7ActionKind::stop,
                "Kind 7 danger abort must stop all members and return continued=false");

        in.members[0].exceedsDanger = false;
        in.wizardInDanger = true;
        const auto wizDangerRes = pe32AiExecuteKind7CautiousAttack(in);
        require(!wizDangerRes.continued && wizDangerRes.abortedByWizardDanger,
                "Kind 7 wizard-in-danger abort mismatch");

        in.wizardInDanger = false;
        in.members[0].x = 18; // distSq = 4 <= 9, enemies empty
        const auto arrivedRes = pe32AiExecuteKind7CautiousAttack(in);
        require(!arrivedRes.continued && arrivedRes.abortedByArrival,
                "Kind 7 arrival with no enemies must complete");
    }

    // 2. 0x00433CD0 formation cohesion holds (meleeHoldSq, wizardStandOffSq) & threat-spread targeting.
    {
        Pe32AiKind7Input in;
        in.targetCenterX = 30;
        in.targetCenterY = 10;

        // Front melee (dist=5), trailing melee (dist=20 -> spread=15 > 4 -> meleeHoldSq=(25/2)^2=156),
        // and wizard standing too close (dist=10 < (20+3)=23 -> wizardStandOffSq=529).
        Pe32AiKind7Member frontMelee{10u, 21u, false, false, true, false, false, false, false, 25, 10, 0, 200};
        Pe32AiKind7Member backMelee{11u, 21u, false, false, true, false, false, false, false, 10, 10, 0, 200};
        Pe32AiKind7Member wizard{12u, 0u, true, false, false, false, false, false, false, 20, 10, 0, 150};
        in.members = {frontMelee, backMelee, wizard};

        Pe32AiKind7Enemy eWeak{20u, 1u, false, false, 100, 100, false, false, false};
        Pe32AiKind7Enemy eWiz{21u, 0u, true, false, 100, 100, false, false, false};
        in.enemies = {eWeak, eWiz};

        const auto res = pe32AiExecuteKind7CautiousAttack(in);
        require(res.continued && res.meleeHoldSq == 156 && res.wizardStandOffSq == 529,
                "Kind 7 meleeHoldSq=156 and wizardStandOffSq=529 mismatch");
        require(res.actions.size() == 3u &&
                    res.actions[0].kind == Pe32AiKind7ActionKind::stop &&
                    res.actions[1].kind == Pe32AiKind7ActionKind::attack &&
                    res.actions[1].targetEnemySlot == 21u &&
                    res.actions[2].kind == Pe32AiKind7ActionKind::stop,
                "Front melee must hold, trailing melee attacks enemy wizard (4x), wizard holds 3 tiles back");
    }

    // 3. 0x00433CD0 threat-spread prevents over-committing both attackers onto one enemy,
    //    and defends our wizard (4x) / ranged ally (2x) and halves living-vs-undead.
    {
        Pe32AiKind7Input in;
        in.targetCenterX = 15;
        in.targetCenterY = 10;
        Pe32AiKind7Member a1{1u, 5u, false, false, true, false, false, false, false, 10, 10, 0, 200};
        Pe32AiKind7Member a2{2u, 5u, false, false, true, false, false, false, false, 11, 10, 0, 200};
        in.members = {a1, a2};
        // Two identical enemies: a1 takes slot 30 (adding 200 assignedThreat -> net < 0),
        // so a2 spreads to slot 31!
        Pe32AiKind7Enemy e1{30u, 5u, false, false, 50, 150, false, false, false};
        Pe32AiKind7Enemy e2{31u, 5u, false, false, 50, 150, false, false, false};
        in.enemies = {e1, e2};
        const auto spreadRes = pe32AiExecuteKind7CautiousAttack(in);
        require(spreadRes.actions.size() == 2u &&
                    spreadRes.actions[0].targetEnemySlot == 30u &&
                    spreadRes.actions[1].targetEnemySlot == 31u,
                "Kind 7 assignedThreat must spread attackers across equal enemies");

        // Enemy targeting our wizard gets 4x priority over equal non-threatening enemy.
        in.members = {a1};
        in.enemies[0].targetOwnedByUs = false;
        in.enemies[1].targetOwnedByUs = true;
        in.enemies[1].targetIsWizard = true;
        const auto peelRes = pe32AiExecuteKind7CautiousAttack(in);
        require(peelRes.actions[0].targetEnemySlot == 31u,
                "Kind 7 must prioritize enemy attacking our wizard (4x)");

        // Living attacker halves priority vs undead enemy.
        in.enemies[1].targetOwnedByUs = false;
        in.enemies[0].isUndead = true;
        in.enemies[1].isUndead = false;
        const auto undeadRes = pe32AiExecuteKind7CautiousAttack(in);
        require(undeadRes.actions[0].targetEnemySlot == 31u,
                "Kind 7 living attacker must halve priority vs undead enemy");
    }

    // 4. 0x00414180 chokepoint scanner finds 1-tile doorway along approach path.
    {
        // Horizontal path from (10,5) to (2,5); open field everywhere EXCEPT a wall at x=6
        // leaving only (6,5) passable (corridor width = 1).
        std::vector<Pe32AiGridCell> path;
        for (int x = 10; x >= 2; --x)
            path.push_back({x, 5, 0});
        auto passable = [](int, int, int, int tx, int ty, int tz) {
            if (tz != 0 || tx < 0 || tx > 20 || ty < 0 || ty > 10)
                return false;
            if (tx == 6 && ty != 5)
                return false; // Wall blocking y != 5 at x == 6
            return true;
        };
        const auto choke = pe32AiFindChokepointAlongPath(path, {2, 5, 0}, 2, 8, passable);
        require(choke.found && choke.cell.x == 6 && choke.cell.y == 5 &&
                    choke.corridorWidth == 1,
                "0x00414180 must locate the exact width-1 doorway at (6,5)");
    }

    // 5. 0x00413940 hierarchical clustering merges close same-canFly units and separates fliers / distant groups.
    {
        std::vector<Pe32AiClusterUnit> units = {
            {1u, 10, 10, 0, false, 100},
            {2u, 14, 10, 0, false, 100}, // distSq=16 <= 100 -> merges with 1
            {3u, 12, 10, 0, true, 100},  // flier -> never merges with ground
            {4u, 30, 10, 0, false, 100}, // distSq>100 -> separate cluster
        };
        const auto clusters = pe32AiClusterOwnerUnits(units);
        require(clusters.size() == 3u, "0x00413940 must yield 3 clusters (merged ground, flier, distant)");
        bool foundMerged = false;
        for (const auto& cl : clusters) {
            if (cl.members.size() == 2u) {
                foundMerged = (!cl.canFly && cl.centroid.x == 12 && cl.centroid.y == 10 &&
                               cl.spread == 16 && cl.totalWeight == 200);
            }
        }
        require(foundMerged, "Merged cluster centroid=(12,10), spread=16, totalWeight=200 mismatch");
    }

    // 6. 0x00412630 Sloth forward-cone collector (+-60 deg 3D cone + !alreadySlowed).
    {
        require(pe32AiCompassDirection8(0, -5) == 0 &&
                    pe32AiCompassDirection8(5, 0) == 2 &&
                    pe32AiCompassDirection8(0, 5) == 4 &&
                    pe32AiCompassDirection8(-5, 0) == 6,
                "0x004EACC0 8-way compass direction mismatch");

        const Pe32AiGridCell caster{10, 10, 0};
        const Pe32AiGridCell aim{15, 10, 0}; // dir=2 (+X), apex shifted back to (14,10,0)
        std::vector<Pe32AiSlothCandidate> cands = {
            {1u, 15, 10, 0, false}, // directly on aim (angle 0 deg) -> IN
            {2u, 17, 12, 0, false}, // dx=+3, dy=+2 from apex (angle ~33 deg <= 60, d=3.6<=5) -> IN
            {3u, 16, 10, 0, true},  // already slowed -> OUT
            {4u, 12, 10, 0, false}, // behind apex (dx=-2) -> OUT
            {5u, 15, 14, 0, false}, // dx=+1, dy=+4 from apex (angle ~76 deg > 60) -> OUT
            {6u, 22, 10, 0, false}, // beyond radius 5 (dx=+8) -> OUT
        };
        const auto hits = pe32AiCollectSlothConeTargets(caster, aim, 5, cands);
        require(hits.size() == 2u && hits[0] == 1u && hits[1] == 2u,
                "0x00412630 Sloth cone must select only un-slowed targets inside +-60 deg & radius");
    }
}

void testPe32AiWizardLoadoutScorer() {
    // 1. 0x005047F1..0x005048CE AI_CreatureCategory parser.
    require(pe32ParseAiCreatureCategory("") == 0u, "empty category must be 0");
    require(pe32ParseAiCreatureCategory("SCOUT") == kPe32AiCreatureRoleScout,
            "SCOUT bit mismatch");
    require(pe32ParseAiCreatureCategory("ATTACKER, DEFENDER") ==
                (kPe32AiCreatureRoleAttacker | kPe32AiCreatureRoleDefender),
            "ATTACKER, DEFENDER mask mismatch");
    require(pe32ParseAiCreatureCategory("  scout=1 , attacker=yes , defender ") ==
                (kPe32AiCreatureRoleScout | kPe32AiCreatureRoleAttacker |
                 kPe32AiCreatureRoleDefender),
            "trimmed '=...' suffix & case-insensitive role parsing mismatch");

    // 2. 0x00579F70 / 0x00579F86 exact scoring arithmetic.
    Pe32AiLoadoutCatalog cat;
    cat.gorgonShatterDamageThreshold = 20u;
    // Configure test spells:
    //   1  (Brownie): summon, cost=10, ground, ranged, SCOUT
    //   13 (Ghost):   summon, cost=30, flying, melee, ATTACKER
    //   16 (Phoenix): summon, cost=50, flying, ranged, DEFENDER
    //   52 (Raise Dead, 0x34): special summon, cost=20, increments rangedCount
    //   42 (Blood Lust): offensive powerup, cost=15
    //   74 (Iron Skin):  defensive powerup, cost=35
    //   71 (Fireball, 0x47): attack, cost=25, damage=25 (>= 20 -> high damage!)
    //   73 (Magic Sphere, 0x49): attack, cost=10, damage=10 (< 20)
    //   69 (Totem of Life, 0x45): other+totem, cost=15
    //   22 (Spying Eye, 0x16): other+spyingEye, cost=10
    //   85 (Invisibility, 0x55): other+invis, cost=20
    //   41 (Cure, 0x29): other+cure, cost=12
    //   46 (Gorgon Stare, 0x2E): other+gorgon, cost=30
    //   38 (Bury, 0x26): other+bury, cost=20
    cat.spells[1] = {10u, 0u, false, false};
    cat.creatures[1] = {false, true, kPe32AiCreatureRoleScout};
    cat.spells[13] = {30u, 0u, false, false};
    cat.creatures[13] = {true, false, kPe32AiCreatureRoleAttacker};
    cat.spells[16] = {50u, 0u, false, false};
    cat.creatures[16] = {true, true, kPe32AiCreatureRoleDefender};
    cat.spells[52] = {20u, 0u, false, false};
    cat.spells[42] = {15u, 0u, true, false};
    cat.spells[74] = {35u, 0u, false, true};
    cat.spells[71] = {25u, 25u, false, false};
    cat.spells[73] = {10u, 10u, false, false};
    cat.spells[69] = {15u, 0u, false, false};
    cat.spells[22] = {10u, 0u, false, false};
    cat.spells[85] = {20u, 0u, false, false};
    cat.spells[41] = {12u, 0u, false, false};
    cat.spells[46] = {30u, 0u, false, false};
    cat.spells[38] = {20u, 0u, false, false};

    // Empty spells -> 0.
    require(pe32ScoreAiWizardLoadout({}, {1}, 100u, cat) == 0,
            "0x00579F70 must return 0 for empty spell list");

    // Strict affordability check: maxMana <= cost excluded (cost == maxMana is NOT castable).
    require(pe32ScoreAiWizardLoadout({1u}, {}, 10u, cat) == 0,
            "cost == maxMana must be excluded (0x0057A02E jbe)");
    // With maxMana = 11: castable=1/1 -> 100, summonMin=summonMax=10 (spread 0),
    // summonCount=1 (no composition term), scoutCount=1 (+10) -> 110; plus jitter 17 -> 127.
    require(pe32ScoreAiWizardLoadout({1u}, {}, 11u, cat, []() { return 0x80000043u; }) == 127,
            "exact single-spell castable + scout + jitter ((0x43)%50=17) score mismatch");

    // Verify Gorgon Stare + high-damage (+20) vs low-damage (+0).
    const std::int32_t gorgonLow = pe32ScoreAiWizardLoadout({46u, 73u}, {}, 100u, cat);
    const std::int32_t gorgonHigh = pe32ScoreAiWizardLoadout({46u, 71u}, {}, 100u, cat);
    // Both have 2 castable (100), attackSpread=0, otherSpread=0, summonCount=0;
    // only difference is hasHighDamageAttack (+20).
    require(gorgonHigh - gorgonLow == 20,
            "Gorgon Stare + high-damage attack synergy must add exactly +20");

    // Verify Hemlock (7) missing Cure penalty (-10) vs Cure present, and Bury (38) + item 1 (+15).
    const std::int32_t noCureNoHemlock = pe32ScoreAiWizardLoadout({69u}, {}, 100u, cat);
    const std::int32_t noCureHemlock = pe32ScoreAiWizardLoadout({69u}, {7}, 100u, cat);
    require(noCureHemlock - noCureNoHemlock == -10,
            "Hemlock (7) without Cure must apply -10 penalty");
    const std::int32_t withCureHemlock = pe32ScoreAiWizardLoadout({41u}, {7}, 100u, cat);
    const std::int32_t withCureNoHemlock = pe32ScoreAiWizardLoadout({41u}, {}, 100u, cat);
    require(withCureHemlock == withCureNoHemlock,
            "Hemlock (7) penalty must not apply when Cure (41) is present");
    const std::int32_t buryNoItem = pe32ScoreAiWizardLoadout({38u}, {}, 100u, cat);
    const std::int32_t buryWithItem = pe32ScoreAiWizardLoadout({38u}, {1}, 100u, cat);
    require(buryWithItem - buryNoItem == 15,
            "Bury (38) with item 1 must add +15");

    // Verify Spying Eye (22) + Blue Zircon (12) (+10), and Galactides (10) + Ghost (13) (-10).
    const std::int32_t spyBase = pe32ScoreAiWizardLoadout({22u}, {}, 100u, cat);
    const std::int32_t spyVsZircon = pe32ScoreAiWizardLoadout({22u}, {12}, 100u, cat);
    require(spyVsZircon - spyBase == 10,
            "Spying Eye (22) + Blue Zircon (12) must add +10");
    const std::int32_t ghostBase = pe32ScoreAiWizardLoadout({13u}, {}, 100u, cat);
    const std::int32_t ghostVsGal = pe32ScoreAiWizardLoadout({13u}, {10}, 100u, cat);
    require(ghostVsGal - ghostBase == -10,
            "Galactides (10) + Ghost (13) must subtract -10");

    // Verify flying & ranged composition branches on 2 summons (Brownie ground/ranged + Ghost fly/melee).
    // No items: flying = 1*100/2 = 50; ranged = (1*1*100)/(1*1) = 100.
    // With item 2 (antiAir): flying = (1*1*100)/(1*1) = 100 (+50 delta vs 50!).
    // With item 18 (Iron only): ranged = (2-1)*100/2 = 50 (-50 delta vs 100!).
    // With item 7 (Hemlock only): ranged = 1*100/2 = 50 AND -10 noCure (-60 delta!).
    const std::int32_t sumBase = pe32ScoreAiWizardLoadout({1u, 13u}, {}, 100u, cat);
    const std::int32_t sumAntiAir = pe32ScoreAiWizardLoadout({1u, 13u}, {2}, 100u, cat);
    const std::int32_t sumIron = pe32ScoreAiWizardLoadout({1u, 13u}, {18}, 100u, cat);
    const std::int32_t sumHemlock = pe32ScoreAiWizardLoadout({1u, 13u}, {7}, 100u, cat);
    require(sumAntiAir - sumBase == 50, "anti-air item (2) flying balance delta must be +50");
    require(sumIron - sumBase == -50, "Iron (18) melee-bias delta must be -50");
    require(sumHemlock - sumBase == -60, "Hemlock (7) ranged-bias (-50) + noCure (-10) delta must be -60");

    // Verify Raise Dead (52) counts as summon + ranged: {13 (melee), 52 (ranged)} -> 2 summons, 1 ranged.
    const std::int32_t rdPair = pe32ScoreAiWizardLoadout({13u, 52u}, {}, 100u, cat);
    // castable=100, summonSpread=(30-20)/2=5, flying=1*100/2=50, ranged=(1*1*100)/1=100, attacker=+10 -> 265.
    require(rdPair == 265, "Raise Dead (52) + Ghost (13) exact score must be 265");

    // 3. 0x00579D30 trial shuffle R250 draw count & multi-trial hill-climb.
    cat.recipes[1] = {41u, 71u, 52u};  // Brimstone: Cure, Fireball, Raise Dead
    cat.recipes[2] = {74u, 73u, 46u};  // Tincal: Iron Skin, Magic Sphere, Gorgon Stare
    cat.recipes[3] = {1u, 13u, 16u};   // Synthetic summons
    cat.recipes[7] = {69u, 71u, 38u};  // Totem / Fireball / Bury

    std::uint32_t drawCount = 0u;
    std::uint32_t lcg = 12345u;
    auto fakeRng = [&]() -> std::uint32_t {
        ++drawCount;
        lcg = lcg * 1664525u + 1013904223u;
        return lcg;
    };
    const std::vector<std::int32_t> owned = {1, 2, 3, 7, -1, 9}; // sentinel -1 stops at 4 items
    const auto single = pe32RunAiWizardLoadoutTrial(owned, {2u, 1u, 1u}, 100u, cat, fakeRng);
    // Exact draws: 4 (item shuffle) + 4 (talisman shuffle) + 1 (score jitter) = 9!
    require(drawCount == 9u && single.spells.size() == 4u && single.pairings.size() == 4u,
            "0x00579D30 single trial must draw numItems + totalTalismans + 1 R250 words");

    drawCount = 0u;
    lcg = 12345u;
    const auto multi = pe32OptimizeAiWizardLoadout(owned, {2u, 1u, 1u}, 100u, cat, 16u, fakeRng);
    require(drawCount == 16u * 9u && multi.score >= single.score && multi.spells.size() == 4u,
            "0x00579D30 16-trial optimizer must draw 16*9 words and beat/match trial 1");
}

void testPe32SpellbookAiScoring() {
    const auto table = pe32CanonicalAiSlotTable();

    auto makeUnit = [](std::uint32_t species, std::int32_t hp, std::int32_t hth,
                       std::int32_t lrc, std::int32_t mr, std::int32_t intel,
                       std::int32_t brav, bool flier = false, bool wizard = false,
                       bool onPop = false, bool illusion = false) {
        Pe32AiCreatureMetrics m{};
        m.species = species;
        m.health = hp;
        m.maxSpeed = 600;
        m.magicResist = mr;
        m.intelligence = intel;
        m.bravery = brav;
        m.canFly = flier;
        m.isWizard = wizard;
        m.onPowerPoint = onPop;
        m.isIllusion = illusion;
        m.hthRow.fill(hth);
        m.lrcRow.fill(lrc);
        return m;
    };

    const auto caster = makeUnit(0u, 200, 5, 0, 40, 50, 80, false, true, false, false);
    const auto allyPop = makeUnit(21u, 180, 28, 0, 30, 30, 60, false, false, true, false);
    const auto allyIll = makeUnit(1u, 40, 4, 0, 10, 20, 20, false, false, false, true);
    const auto enemyWeak = makeUnit(1u, 40, 4, 0, 10, 20, 20, false, false, false, false);
    const auto enemyStrong = makeUnit(21u, 200, 30, 10, 20, 30, 50, false, false, true, false);
    const auto enemyHighMr = makeUnit(7u, 200, 20, 0, 90, 60, 70, false, false, false, false);
    const auto enemyFlier = makeUnit(4u, 140, 22, 0, 20, 30, 50, true, false, false, false);
    const auto enemyWiz = makeUnit(0u, 60, 5, 0, 40, 50, 80, false, true, false, false);

    Pe32AiGroupEvalContext ctx{};
    ctx.waCreatureCount = 4;
    ctx.waManaGain = 33;
    ctx.waWizardHealth = 200;
    ctx.manaGainPerPop = 33;

    const Pe32AiSpellCastCommon cast{120 * 256, 0, 15, 1, 1.0};

    // 1. Exact 0x0040B420 group metrics (PoP mana gain 12/70/120, illusion % 57, wizards 20/78).
    {
        const std::vector<Pe32AiCreatureMetrics> og{caster, allyPop, allyIll};
        const std::vector<Pe32AiCreatureMetrics> eg{enemyStrong, enemyWiz};
        require(pe32AiEvalGroupMetric(1u, og, eg, ctx) == 3, "OG_NCREATURES == 3");
        require(pe32AiEvalGroupMetric(12u, og, eg, ctx) == 33, "OG_MANA_GAIN == 33 (1 PoP)");
        require(pe32AiEvalGroupMetric(20u, og, eg, ctx) == 1, "OG_NWIZARDS == 1 (non-illusion)");
        require(pe32AiEvalGroupMetric(57u, og, eg, ctx) == 33, "OG_PERCENT_ILLUSIONS == 33%");
        require(pe32AiEvalGroupMetric(59u, og, eg, ctx) == 2, "EG_NCREATURES == 2");
        require(pe32AiEvalGroupMetric(70u, og, eg, ctx) == 33, "EG_MANA_GAIN == 33");
        require(pe32AiEvalGroupMetric(78u, og, eg, ctx) == 1, "EG_NWIZARDS == 1");
        require(pe32AiEvalGroupMetric(113u, og, eg, ctx) == 4 &&
                    pe32AiEvalGroupMetric(120u, og, eg, ctx) == 33 &&
                    pe32AiEvalGroupMetric(123u, og, eg, ctx) == 200,
                "WA_* slots 113/120/123 mismatch");
    }

    // 2. Cure (41): rejects near-full target, scores urgent wizard higher than non-urgent ally.
    {
        Pe32AiCureInput ci{};
        ci.target = allyPop;
        ci.maxHealth = 180;
        ci.healing = 100;
        ci.ctx = ctx;
        ci.cast = cast;
        require(!pe32AiScoreCure(ci, table).admissible, "Cure refuses full-health target");

        ci.target = caster;
        ci.target.health = 70;
        ci.maxHealth = 200;
        const auto urgentWiz = pe32AiScoreCure(ci, table);

        ci.target = allyPop;
        ci.target.health = 70;
        ci.maxHealth = 180;
        ci.threats = {enemyStrong};
        const auto woundedAlly = pe32AiScoreCure(ci, table);
        require(urgentWiz.admissible && woundedAlly.admissible &&
                    urgentWiz.finalScore > woundedAlly.finalScore,
                "Urgent wizard Cure must outscore non-wizard wounded ally");
    }

    // 3. Ally buffs (74 Iron Skin, 85 Invis, 42 Blood Lust, 78 Scythian Bow, 84 Ornithopter, 83 Excalibur, 82 Haste, 55 Teleport).
    {
        Pe32AiAllyBuffInput bi{};
        bi.target = allyPop;
        bi.threats = {enemyStrong};
        bi.areaAllies = {caster, allyPop};
        bi.areaEnemies = {enemyStrong};
        bi.regionalDanger = 300;
        bi.ctx = ctx;
        bi.cast = cast;

        require(pe32AiScoreIronSkin(bi, table).admissible, "Iron Skin admissible");
        require(pe32AiScoreInvisibility(bi, table).admissible, "Invisibility admissible");
        require(pe32AiScoreBloodLust(bi, table).admissible, "Blood Lust admissible");
        require(pe32AiScoreScythianBow(bi, table).admissible, "Scythian Bow admissible");
        require(pe32AiScoreOrnithopter(bi, table).admissible, "Ornithopter admissible");
        require(pe32AiScoreExcalibur(bi, table).admissible, "Excalibur admissible");

        Pe32AiAllyBuffInput emptyEnemies = bi;
        emptyEnemies.areaEnemies.clear();
        require(!pe32AiScoreIronSkin(emptyEnemies, table).admissible,
                "Iron Skin refuses when no nearby enemies exist");

        Pe32AiHasteInput hi{};
        hi.isSelfMoveHaste = false;
        hi.travelDistance = 12;
        hi.targetGroup = {allyPop};
        hi.enemyGroup = {enemyStrong};
        hi.ctx = ctx;
        hi.cast = cast;
        require(pe32AiScoreHaste(hi, table).admissible, "Group Haste admissible");
        hi.isSelfMoveHaste = true;
        hi.bonusCount = 2;
        require(pe32AiScoreHaste(hi, table).admissible, "Self-move Haste admissible");

        Pe32AiTeleportInput ti{};
        ti.casterHealth = 100;
        ti.casterMaxHealth = 200;
        ti.travelDistance = 16;
        ti.departureDanger = 500;
        ti.destinationDanger = 0;
        ti.bonusCount = 2;
        ti.directThreats = {enemyStrong};
        ti.areaAllies = {caster};
        ti.areaEnemies = {enemyStrong};
        ti.ctx = ctx;
        ti.cast = cast;
        const auto tpSafeDest = pe32AiScoreTeleport(ti, table);
        ti.departureDanger = 0;
        ti.destinationDanger = 500;
        const auto tpDangerDest = pe32AiScoreTeleport(ti, table);
        require(tpSafeDest.admissible && tpSafeDest.finalScore > tpDangerDest.finalScore,
                "Teleport must prefer fleeing high danger to safe destination");
    }

    // 4. Control & Debuffs (46 Gorgon Stare, 54 Subversion, 44 Earthbind, 80 Levitate, 50 Lure).
    {
        Pe32AiTargetDebuffInput di{};
        di.caster = caster;
        di.target = enemyStrong;
        di.distance = 4;
        di.expectedDamage = 40;
        di.spellStrength = 40;
        di.creatureProfileScore = 0.5;
        di.maxMana = 150;
        di.areaAllies = {caster};
        di.areaEnemies = {enemyStrong, enemyWeak};
        di.ctx = ctx;
        di.cast = cast;

        require(pe32AiScoreGorgonStare(di, table).admissible, "Gorgon Stare admissible");
        require(pe32AiScoreLevitate(di, table).admissible, "Levitate admissible");
        require(pe32AiScoreLure(di, table).admissible, "Lure admissible");

        const auto subvLowMr = pe32AiScoreSubversion(di, table);
        di.target = enemyHighMr;
        const auto subvHighMr = pe32AiScoreSubversion(di, table);
        require(subvLowMr.finalScore > subvHighMr.finalScore,
                "Subversion must score low-MR target higher than 90-MR target");

        // Exact 0x0044b75f empty-allies branch uses -59 (not +59): verify sign against +59 baseline.
        Pe32AiTargetDebuffInput soloFew = di;
        soloFew.target = enemyStrong;
        soloFew.areaAllies.clear();
        soloFew.areaEnemies = {enemyStrong};
        Pe32AiTargetDebuffInput soloMany = soloFew;
        soloMany.areaEnemies = {enemyStrong, enemyStrong, enemyStrong, enemyStrong};
        const auto subvSoloFew = pe32AiScoreSubversion(soloFew, table);
        const auto subvSoloMany = pe32AiScoreSubversion(soloMany, table);
        require(subvSoloFew.admissible && subvSoloMany.admissible &&
                    subvSoloMany.finalScore != subvSoloFew.finalScore,
                "Subversion solo-caster empty-allies branch must respond to -59 enemy-count ratio");

        di.target = enemyFlier;
        di.targetAirborne = true;
        di.expectedDamage = 90;
        const auto ebHigh = pe32AiScoreEarthbind(di, table);
        di.targetAirborne = false;
        di.expectedDamage = 0;
        const auto ebLow = pe32AiScoreEarthbind(di, table);
        require(ebHigh.finalScore > ebLow.finalScore,
                "Earthbind must score higher on high-altitude airborne flier");
    }

    // 5. Direct Bolts & Lightning (71 Fireball, 87 Chain Lightning, 72 Lightning, 73 Magic Sphere).
    {
        Pe32AiBoltInput bi{};
        bi.caster = caster;
        bi.target = enemyWiz; // 60 HP, killable with 3 casts of 20 dmg @ 6 mana = 18 <= 120 mana
        bi.baseDamage = 20;
        bi.netDamage = 60;
        bi.wizardHits = 1;
        bi.affordableHits = 1;
        bi.contextAllies = {caster};
        bi.contextEnemies = {enemyWiz, enemyWeak};
        bi.ctx = ctx;
        bi.cast = {120 * 256, 0, 6, 1, 1.0};

        const auto fbKill = pe32AiScoreFireball(bi, table);
        require(fbKill.admissible && fbKill.instantMaxScore &&
                    std::fabs(fbKill.finalScore - 1.0) < 1e-6,
                "Fireball affordable wizard kill must return exact 1.0");
        const auto ltKill = pe32AiScoreLightning(bi, table);
        require(ltKill.admissible && ltKill.instantMaxScore &&
                    std::fabs(ltKill.finalScore - 1.0) < 1e-6,
                "Lightning affordable wizard kill must return exact 1.0");
        require(pe32AiScoreChainLightning(bi, table).admissible, "Chain Lightning admissible");
        require(pe32AiScoreMagicSphere(bi, table).admissible, "Magic Sphere admissible");

        bi.netDamage = -20;
        require(!pe32AiScoreChainLightning(bi, table).admissible,
                "Chain Lightning must reject negative net damage");
    }

    // 6. Area / Bombardment / Terrain / Hazards / Totems / Sacrifice / Illusion.
    {
        Pe32AiAreaSpellInput ai{};
        ai.caster = caster;
        ai.primaryTarget = enemyStrong;
        ai.netImpact = 80;
        ai.distance = 6;
        ai.maxMana = 150;
        ai.affectedEnemies = {enemyStrong, enemyFlier};
        ai.contextAllies = {caster};
        ai.contextEnemies = {enemyStrong, enemyFlier};
        ai.ctx = ctx;
        ai.cast = cast;

        require(pe32AiScoreFire(ai, table).admissible, "Fire admissible");
        require(pe32AiScoreSuperFireball(ai, table).admissible, "Super Fireball admissible");
        require(pe32AiScoreBombardment(true, ai, table).admissible, "Meteor Shower admissible");
        require(pe32AiScoreBombardment(false, ai, table).admissible, "Storm Lightning admissible");
        require(pe32AiScoreJudgement(ai, table).admissible, "Judgement admissible");
        require(pe32AiScoreTerrainSpell(true, ai, table).admissible, "Bury admissible");
        require(pe32AiScoreTerrainSpell(false, ai, table).admissible, "Disenchant admissible");
        require(pe32AiScoreMagicMist(ai, table).admissible, "Magic Mist admissible");
        require(pe32AiScoreTerror(ai, table).admissible, "Terror admissible");
        require(pe32AiScoreSloth(ai, table).admissible, "Sloth admissible");
        require(pe32AiScoreTornado(ai, table).admissible, "Tornado admissible");
        require(pe32AiScoreEntangling(ai, table).admissible, "Entangling admissible");

        const auto pestNoCure = pe32AiScorePestilence(ai, table);
        ai.knowsCure = true;
        const auto pestWithCure = pe32AiScorePestilence(ai, table);
        require(pestWithCure.finalScore > pestNoCure.finalScore,
                "Pestilence knowing Cure (41) must receive +0.1 boost");

        ai.netImpact = 0;
        require(!pe32AiScoreSuperFireball(ai, table).admissible &&
                    !pe32AiScoreJudgement(ai, table).admissible &&
                    !pe32AiScoreTerrainSpell(false, ai, table).admissible,
                "Super Fireball, Judgement, and Disenchant must reject zero/negative impact");

        // Totems (69, 70, 91, 92)
        Pe32AiTotemInput ti{};
        ti.kind = Pe32AiTotemSpellKind::lorelei;
        ti.affectedEnemies = {enemyStrong};
        ti.overlapEnemyGuardian = true;
        ti.ctx = ctx;
        ti.cast = cast;
        require(!pe32AiScoreTotemEffect(ti, table).admissible,
                "Lorelei must refuse placement overlapping enemy Guardian");
        ti.overlapEnemyGuardian = false;
        ti.hasFollowupSpell = true;
        require(pe32AiScoreTotemEffect(ti, table).admissible, "Lorelei admissible without enemy Guardian");
        ti.kind = Pe32AiTotemSpellKind::totemOfLife;
        ti.affectedAllies = {caster, allyPop};
        ti.totemHealingBenefit = 90;
        require(pe32AiScoreTotemEffect(ti, table).admissible, "Totem of Life admissible");
        ti.kind = Pe32AiTotemSpellKind::guardian;
        require(pe32AiScoreTotemEffect(ti, table).admissible, "Guardian admissible");
        ti.kind = Pe32AiTotemSpellKind::totemOfFear;
        require(pe32AiScoreTotemEffect(ti, table).admissible, "Totem of Fear admissible");

        // Lucifer's Farewell (79): net <= 0 rejected; positive blast into enemies accepted.
        Pe32AiLucifersFarewellInput li{};
        li.target = allyPop; // 180 HP
        li.baseDamage = 50;
        li.collateralEnemies = {enemyWeak}; // only 40 HP -> 2*40 - 180 = -100 <= 0
        li.ctx = ctx;
        li.cast = cast;
        require(!pe32AiScoreLucifersFarewell(li, table).admissible,
                "Lucifer's Farewell must reject negative net damage trade");
        li.target = allyIll; // 40 HP
        li.collateralEnemies = {enemyStrong, enemyWiz};
        require(pe32AiScoreLucifersFarewell(li, table).admissible,
                "Lucifer's Farewell must accept positive net damage trade");

        // Unsummon (60): rejected when mana >= maxMana/2, accepted when low mana.
        Pe32AiUnsummonInput ui{};
        ui.maxMana = 100;
        ui.ownedGroup = {caster, allyPop};
        ui.enemyGroup = {enemyStrong};
        ui.ctx = ctx;
        ui.cast = {60 * 256, 0, 5, 1, 1.0};
        require(!pe32AiScoreUnsummon(ui, table).admissible,
                "Unsummon must reject when mana >= maxMana/2");
        ui.cast.manaFp8 = 15 * 256;
        require(pe32AiScoreUnsummon(ui, table).admissible,
                "Unsummon must accept when mana < maxMana/2");

        // Illusion (86): higher illusion % lowers score via -57, and observed
        // hostile Disenchant (43) applies -0.33 per hostile owner (0x0045E363).
        Pe32AiIllusionInput ii{};
        ii.creatureProfileScore = 0.5;
        ii.ownedGroup = {caster, allyPop};
        ii.enemyGroup = {enemyStrong};
        ii.ctx = ctx;
        ii.cast = cast;
        const auto illClean = pe32AiScoreIllusion(ii, table);
        ii.disenchantHostileCount = 1;
        const auto illDisenchant1 = pe32AiScoreIllusion(ii, table);
        ii.disenchantHostileCount = 6;
        const auto illDisenchantClamped = pe32AiScoreIllusion(ii, table);
        require(illClean.finalScore > illDisenchant1.finalScore &&
                    illDisenchant1.finalScore > illDisenchantClamped.finalScore &&
                    illDisenchantClamped.finalScore >= -1.0,
                "Illusion score must decrease by 0.33 per hostile observed with Disenchant, clamped at -1.0");
        ii.disenchantHostileCount = 0;
        ii.ownedGroup = {allyIll, allyIll, allyIll};
        const auto illHeavy = pe32AiScoreIllusion(ii, table);
        require(illClean.finalScore > illHeavy.finalScore,
                "Illusion score must decrease when owned group is already heavily illusions (-57)");
    }
}

void testPe32Brain1StandSearch() {
    auto gridNeighbors = [](int width, int height,
                            const std::function<bool(int, int)> &walkable) {
        return [width, height, walkable](Pe32AiGridCell from,
                                         std::vector<Pe32AiStandNeighbor> &out) {
            constexpr int kDirs[8][3] = {
                {0, -1, 10}, {1, 0, 10}, {0, 1, 10}, {-1, 0, 10},
                {1, -1, 14}, {1, 1, 14}, {-1, 1, 14}, {-1, -1, 14}};
            for (const auto &d : kDirs) {
                const int nx = from.x + d[0];
                const int ny = from.y + d[1];
                if (nx >= 0 && nx < width && ny >= 0 && ny < height &&
                    walkable(nx, ny)) {
                    out.push_back({{nx, ny, from.z}, d[2]});
                }
            }
        };
    };

    // 1. Zero-cost fast path: castable directly from start without expanding neighbors.
    {
        Pe32AiStandSearchInput in{};
        in.start = {5, 5, 2};
        in.mapWidth = 16;
        in.mapHeight = 16;
        in.mapDepth = 8;
        in.maxExpansions = 50;
        in.maxRadiusTiles = 5;
        in.motionSpeed = 720;
        int neighborCalls = 0;
        const auto res = pe32AiFindSpellCastStand(
            in,
            [](Pe32AiGridCell c) { return c.x == 5 && c.y == 5; },
            [&](Pe32AiGridCell, std::vector<Pe32AiStandNeighbor> &) { ++neighborCalls; });
        require(res.found && res.stand.x == 5 && res.stand.y == 5 &&
                    res.travelCost == 0 && res.travelTicks == 0 &&
                    res.expanded == 1 && neighborCalls == 0,
                "0x0042ED60 fast path must return start with cost=0, ticks=0, expanded=1");
    }

    // 2. Dijkstra minimum-cost side-step around pillar: prefers diagonal (6,4) cost 14
    //    over 2-ortho detour (5,3) cost 20 when (5,4) and (6,5) are blocked.
    {
        Pe32AiStandSearchInput in{};
        in.start = {5, 5, 2};
        in.mapWidth = 16;
        in.mapHeight = 16;
        in.mapDepth = 8;
        in.maxExpansions = 50;
        in.maxRadiusTiles = 5;
        in.motionSpeed = 200;
        auto walkable = [](int x, int y) {
            return !(x == 6 && y == 5) && !(x == 5 && y == 4);
        };
        auto canCast = [](Pe32AiGridCell c) {
            return (c.x == 6 && c.y == 4) || (c.x == 5 && c.y == 3);
        };
        const auto res = pe32AiFindSpellCastStand(
            in, canCast, gridNeighbors(16, 16, walkable));
        require(res.found && res.stand.x == 6 && res.stand.y == 4 &&
                    res.travelCost == 14 && res.travelTicks == (14 * 461) / 200,
                "0x0042ED60 Dijkstra must pick minimum-cost diagonal side-step (cost 14)");
    }

    // 3. Travel-tick conversion scales with travelCost * 461 / motionSpeed (~4608/speed per tile).
    {
        Pe32AiStandSearchInput in{};
        in.start = {2, 5, 2};
        in.mapWidth = 16;
        in.mapHeight = 16;
        in.mapDepth = 8;
        in.maxExpansions = 100;
        in.maxRadiusTiles = 5;
        in.motionSpeed = 720;
        auto walkable = [](int, int y) { return y == 5; };
        const auto res = pe32AiFindSpellCastStand(
            in,
            [](Pe32AiGridCell c) { return c.x == 6 && c.y == 5; },
            gridNeighbors(16, 16, walkable));
        require(res.found && res.stand.x == 6 && res.travelCost == 40 &&
                    res.travelTicks == (40 * 461) / 720,
                "0x0042ED60 travelTicks must match exact PE32 4608/motionSpeed per tile scale");
    }

    // 4. Budget exhaustion and maxRadiusTiles clamping refuse unreachable/far stands.
    {
        Pe32AiStandSearchInput in{};
        in.start = {2, 5, 2};
        in.mapWidth = 16;
        in.mapHeight = 16;
        in.mapDepth = 8;
        in.maxExpansions = 2;
        in.maxRadiusTiles = 5;
        in.motionSpeed = 720;
        auto walkable = [](int, int y) { return y == 5; };
        const auto budgetOut = pe32AiFindSpellCastStand(
            in,
            [](Pe32AiGridCell c) { return c.x == 6 && c.y == 5; },
            gridNeighbors(16, 16, walkable));
        require(!budgetOut.found && budgetOut.expanded == 2,
                "0x0042ED60 must respect maxExpansions budget");

        in.maxExpansions = 50;
        in.maxRadiusTiles = 2;
        const auto radiusOut = pe32AiFindSpellCastStand(
            in,
            [](Pe32AiGridCell c) { return c.x == 6 && c.y == 5; },
            gridNeighbors(16, 16, walkable));
        require(!radiusOut.found,
                "0x0042ED60 must clamp search within maxRadiusTiles");
    }
}

void testPe32ManaReserve() {
    Pe32AiManaReserveInput in{};
    in.maximumMana = 0;
    require(std::fabs(pe32AiScoreManaReserve(in) - (-1.0)) < 1e-6,
            "Kind 59 Mana Reserve with maximumMana=0 must return -1.0");

    // Low mana (10/100), unpressured, summonCount=2/4 -> threshold=30%, reservePct=10% <= 30%:
    // deficit=90, production=0 -> 90*0.005 - 0.1 = +0.35.
    in.manaFp8 = 10 * 256;
    in.maximumMana = 100;
    in.activeProducers = 0;
    in.producerRate = 1;
    in.pressured = false;
    in.summonCount = 2;
    in.summonLimit = 4;
    const double lowUnpressured = pe32AiScoreManaReserve(in);
    require(std::fabs(lowUnpressured - 0.35) < 1e-6,
            "Kind 59 Mana Reserve low-mana unpressured must equal +0.35");

    // Pressured drops score by exact -0.7 (-> -0.35).
    in.pressured = true;
    const double lowPressured = pe32AiScoreManaReserve(in);
    require(std::fabs(lowPressured - (-0.35)) < 1e-6,
            "Kind 59 Mana Reserve pressured penalty must equal -0.7");

    // High mana (90/100), unpressured: reservePct=90 > threshold=30 -> 10*0.005 - 0.1 - 0.2 = -0.25.
    in.pressured = false;
    in.manaFp8 = 90 * 256;
    require(std::fabs(pe32AiScoreManaReserve(in) - (-0.25)) < 1e-6,
            "Kind 59 Mana Reserve high-mana unpressured must equal -0.25");

    // Mana sprites count toward reservePct: 10 mana + 40 sprites = 50% (> 30% threshold) ->
    // 50*0.005 - 0.1 - 0.2 = -0.05.
    in.manaFp8 = 10 * 256;
    in.manaSpritesReserve = 40;
    require(std::fabs(pe32AiScoreManaReserve(in) - (-0.05)) < 1e-6,
            "Kind 59 Mana Reserve must include kind-0x13 mana sprites");

    // Regional danger ratio > 4.0 subtracts 0.1 + 0.1 + 0.1 + 0.2 = 0.5 total.
    in.manaSpritesReserve = 0;
    in.dangerTotal = 50;
    in.deductionTotal = 9; // ratio = 5.0 > 4.0
    require(std::fabs(pe32AiScoreManaReserve(in) - (0.35 - 0.5)) < 1e-6,
            "Kind 59 Mana Reserve danger ratio > 4.0 must subtract 0.5");
}

void testPe32SectionBTotemFinderAndObsGroups() {
    // 9. 0x00412FC0 27-offset 3D totem/hazard cell finder + headroom switch (0x004132B0)
    {
        require(pe32AiTotemHazardHeadroom(65u) == 7, "Pestilence headroom == 7");
        require(pe32AiTotemHazardHeadroom(70u) == 7, "Guardian headroom == 7");
        require(pe32AiTotemHazardHeadroom(92u) == 7, "Lorelei headroom == 7");
        require(pe32AiTotemHazardHeadroom(69u) == 6, "Totem of Life headroom == 6");
        require(pe32AiTotemHazardHeadroom(91u) == 6, "Totem of Fear headroom == 6");
        require(pe32AiTotemHazardHeadroom(71u) == 0, "Non-totem headroom == 0");

        // Caster at (4,5,1), target at (6,5,1) -> steps 1 tile toward caster to (5,5,1).
        // Make (5,5,1) blocked by a creature so finder falls back to offset 1 (0,-1,0) -> (5,4,1).
        auto probe = [](std::int32_t x, std::int32_t y, std::int32_t z) -> Pe32AiTotemCellInfo {
            if (z == 0)
                return {10u, 0xffffu, 0xffffu, 0u, 0x10}; // solid ground floor
            if (x == 5 && y == 5 && z == 1)
                return {0u, 2u, 0xffffu, kPe32AiTotemPlaceableFlag, 0}; // occupied by creature 2
            if (x == 5 && y == 4 && z == 1)
                return {0u, 0xffffu, 0xffffu, kPe32AiTotemPlaceableFlag, 0}; // valid air over solid
            // Clear air above z=1 up to z=9
            return {0u, 0xffffu, 0xffffu, 0u, 0};
        };
        const auto res = pe32AiFindTotemHazardCell(
            {4, 5, 1}, {6, 5, 1}, 70u, {16, 16, 10}, true, probe);
        require(res.found && res.offsetIndex == 1u &&
                    res.baseCell.x == 5 && res.baseCell.y == 4 && res.baseCell.z == 1 &&
                    res.topZ == 7,
                "0x00412FC0 must step toward caster (6->5), skip occupied (5,5), pick offset 1 (5,4) with topZ=1+7-1=7");

        // Insufficient vertical headroom (ceiling tile at z=5 blocks H=6 Totem of Life)
        auto lowCeiling = [](std::int32_t, std::int32_t, std::int32_t z) -> Pe32AiTotemCellInfo {
            if (z == 0)
                return {10u, 0xffffu, 0xffffu, 0u, 0x10};
            if (z == 1)
                return {0u, 0xffffu, 0xffffu, kPe32AiTotemPlaceableFlag, 0};
            if (z == 5)
                return {9u, 0xffffu, 0xffffu, 0u, 0x10}; // low ceiling across entire map
            return {0u, 0xffffu, 0xffffu, 0u, 0};
        };
        const auto failRes = pe32AiFindTotemHazardCell(
            {4, 5, 1}, {6, 5, 1}, 69u, {16, 16, 10}, true, lowCeiling);
        require(!failRes.found, "0x00412FC0 must reject placement when 6-layer headroom is blocked");
    }

    // 10. 0x00419920 3D squared distance & 7 observation-group collector presets
    {
        // Toroidal wrap: x=1 to x=15 on width 16 has dx=-2 (dist^2 = 4 <= 4)
        require(pe32AiWithinTileDistance3D({1, 5, 2}, {15, 5, 2}, 2, 16, 16, true),
                "0x00419920 must wrap toroidally across X seam");
        require(!pe32AiWithinTileDistance3D({1, 5, 2}, {15, 5, 2}, 2, 16, 16, false),
                "Non-toroidal distance between x=1 and x=15 exceeds range 2");
        // Z counts half as much as XY: dz=4 -> (4<<4)^2 >> 10 = 4096>>10 = 4 <= 2^2
        require(pe32AiWithinTileDistance3D({5, 5, 1}, {5, 5, 5}, 2, 16, 16, true),
                "0x0040A6B0 Z-scale: dz=4 -> distSq=4 <= 2^2");
        require(!pe32AiWithinTileDistance3D({5, 5, 1}, {5, 5, 6}, 2, 16, 16, true),
                "0x0040A6B0 Z-scale: dz=5 -> distSq=6 > 2^2");

        Pe32AiObsCandidateState c;
        c.alive = true;
        c.visibleToOwner = true;
        c.isAlliedToOwner = false;
        c.isWizard = false;
        c.creatureHeight = 2;
        c.position = {7, 5, 1};
        auto losClear = [](Pe32AiGridCell, Pe32AiGridCell) { return true; };
        auto losBlocked = [](Pe32AiGridCell, Pe32AiGridCell) { return false; };

        // Lure (0x00410500 / 0x00411E70): excludes wizards, targetSelf, beh6, flag784, flag798; requires LOS
        const auto lureHostile = pe32AiObsFilterForLure(false);
        require(pe32AiMatchesObsGroupFilter(lureHostile, c, {5, 5, 1}, 4, {16, 16, 8}, true, losClear),
                "Lure hostile collector accepts clear-LOS visible enemy");
        require(!pe32AiMatchesObsGroupFilter(lureHostile, c, {5, 5, 1}, 4, {16, 16, 8}, true, losBlocked),
                "Lure hostile collector rejects blocked-LOS enemy");
        c.hasBehavior6 = true;
        require(!pe32AiMatchesObsGroupFilter(lureHostile, c, {5, 5, 1}, 4, {16, 16, 8}, true, losClear),
                "Lure hostile collector excludes behavior 6");
        c.hasBehavior6 = false;

        // Terror (0x00410BC0): excludes wizards, flagDE3, flag798; NO LOS raycast!
        const auto terrorHostile = pe32AiObsFilterForTerror();
        require(pe32AiMatchesObsGroupFilter(terrorHostile, c, {5, 5, 1}, 4, {16, 16, 8}, true, losBlocked),
                "Terror collector (0x00410BC0) must NOT reject on blocked LOS");
        c.hasFlagDE3 = true;
        require(!pe32AiMatchesObsGroupFilter(terrorHostile, c, {5, 5, 1}, 4, {16, 16, 8}, true, losClear),
                "Terror collector excludes flagDE3");
        c.hasFlagDE3 = false;

        // Magic Mist (0x00410860): excludes wizards, elevates aim LOS Z by +1, requires LOS
        const auto mistHostile = pe32AiObsFilterForMagicMist(false);
        bool sawElevatedZ = false;
        auto checkMistZ = [&](Pe32AiGridCell fromCell, Pe32AiGridCell) {
            sawElevatedZ = (fromCell.z == 2);
            return true;
        };
        require(pe32AiMatchesObsGroupFilter(mistHostile, c, {5, 5, 1}, 4, {16, 16, 8}, true, checkMistZ) &&
                    sawElevatedZ,
                "Magic Mist collector must elevate aim LOS Z from 1 to 2");

        // Totem (0x00411790 / 0x00412CC0): includes wizards (no species filter), requires LOS
        const auto totemHostile = pe32AiObsFilterForTotem(false);
        c.isWizard = true;
        require(pe32AiMatchesObsGroupFilter(totemHostile, c, {5, 5, 1}, 4, {16, 16, 8}, true, losClear),
                "Guardian/TotemOfLife collector (0x00411790) must include wizards");
        require(!pe32AiMatchesObsGroupFilter(mistHostile, c, {5, 5, 1}, 4, {16, 16, 8}, true, losClear),
                "Magic Mist collector (0x00410860) must exclude wizards");
    }
}

void testPe32SpyingEyeAndGroupHaste() {
    const auto table = pe32CanonicalAiSlotTable();

    // 1. Kind 16 Spying Eye admission (owner_campaign_scout_raise.cpp:114-131):
    require(!pe32AiSpyingEyeAdmits(2, 6, 0, 3),
            "Spying Eye must require limit > used + 4 (6 <= 2 + 4)");
    require(!pe32AiSpyingEyeAdmits(1, 6, 0, 2),
            "Spying Eye must require at least 3 other owned units");
    require(pe32AiSpyingEyeAdmits(1, 6, 0, 3),
            "Spying Eye must admit when limit > used + 4 and otherOwned >= 3");
    require(!pe32AiSpyingEyeAdmits(1, 10, 2, 5),
            "Spying Eye must reject when otherOwned / existingEyes < 3 (5 / 2 = 2)");
    require(pe32AiSpyingEyeAdmits(1, 10, 2, 6),
            "Spying Eye must admit when otherOwned / existingEyes >= 3 (6 / 2 = 3)");
    require(!pe32AiSpyingEyeAdmits(1, 20, 5, 20),
            "Spying Eye must cap existingEyes <= 4");

    // 2. Kind 16 Spying Eye scorer: elevated high-visibility perch beats restricted ground.
    Pe32AiCreatureMetrics ally{};
    ally.species = 10;
    ally.health = 100;
    ally.maxSpeed = 600;
    ally.hthRow.fill(20);
    ally.lrcRow.fill(0);
    Pe32AiSpyingEyeInput groundIn;
    groundIn.aimZ = 2;
    groundIn.elevated = false;
    groundIn.visibleSightSamples = 4;
    groundIn.restrictedDirs = 5;
    groundIn.ownedGroup = {ally};
    groundIn.cast = Pe32AiSpellCastCommon{150 * 256, 0, 15, 1, 1.0};

    Pe32AiSpyingEyeInput elevatedIn = groundIn;
    elevatedIn.aimZ = 8;
    elevatedIn.elevated = true;
    elevatedIn.visibleSightSamples = 14;
    elevatedIn.restrictedDirs = 0;

    const auto groundEv = pe32AiScoreSpyingEye(groundIn, table);
    const auto elevatedEv = pe32AiScoreSpyingEye(elevatedIn, table);
    require(groundEv.admissible && elevatedEv.admissible &&
                elevatedEv.finalScore > groundEv.finalScore + 0.2,
            "Elevated open Spying Eye perch must score substantially above restricted ground");

    // 3. Kind 54 Group Haste (owner_campaign_group_haste.cpp):
    Pe32AiGroupHasteInput gh;
    gh.alreadyHurried = 0;
    gh.unhurriedCount = 0;
    gh.totalTravelMetric = 80;
    gh.maxRange = 8;
    gh.groupMembers = {ally};
    gh.cast = Pe32AiSpellCastCommon{150 * 256, 0, 10, 1, 1.0};
    require(!pe32AiScoreGroupHaste(gh, table).admissible,
            "Group Haste must reject empty unhurried squad");

    gh.unhurriedCount = 1;
    gh.includesCaster = true;
    require(!pe32AiScoreGroupHaste(gh, table).admissible,
            "Group Haste must reject solo caster (handled by Kind 53)");

    gh.includesCaster = false;
    gh.unhurriedCount = 2;
    gh.totalTravelMetric = 8; // (8 - 8) / 8 = 0 <= 0
    require(!pe32AiScoreGroupHaste(gh, table).admissible,
            "Group Haste must reject short travel measurement <= 0");

    gh.totalTravelMetric = 80; // (80 - 8) / 8 = 9
    gh.groupMembers = {ally, ally};
    const auto freshEv = pe32AiScoreGroupHaste(gh, table);
    gh.alreadyHurried = 2; // seed rises from -0.5 to 0.0
    const auto chainedEv = pe32AiScoreGroupHaste(gh, table);
    require(freshEv.admissible && chainedEv.admissible &&
                chainedEv.finalScore > freshEv.finalScore,
            "Group Haste score must rise as alreadyHurried squad members accumulate");
}

void testPe32Group4StrategicTacticalAi() {
    // 1. 0x00448E60 / 0x00448F70: Raise Dead graveyard tile cache (100-cap, 1 per (x,y), live re-check)
    {
        const Pe32AiGridCell dims{20, 20, 6};
        auto allGrave = [](std::int32_t, std::int32_t, std::int32_t z) { return z == 1 || z == 3; };
        const auto cache = pe32AiBuildGraveyardCache(dims, allGrave);
        require(cache.size() == kPe32GraveyardCacheCapacity,
                "0x00448E60 graveyard cache must cap at 100 entries");
        require(cache.front().x == 0 && cache.front().y == 0 && cache.front().z == 1,
                "0x00448E60 must scan y,x,z order and keep lowest z per (x,y) column");

        bool graveAlive = true;
        auto sparseGrave = [&](std::int32_t x, std::int32_t y, std::int32_t z) {
            return graveAlive && x == 10 && y == 10 && z == 2;
        };
        const auto sparseCache = pe32AiBuildGraveyardCache(dims, sparseGrave);
        require(sparseCache.size() == 1u, "Sparse graveyard cache must contain 1 entry");
        Pe32AiGridCell hit{};
        require(pe32AiHasGraveyardInRange(sparseCache, {6, 10, 2}, 4, dims, false, sparseGrave, &hit) &&
                    hit.x == 10 && hit.y == 10 && hit.z == 2,
                "0x00448F70 must admit graveyard tile within octile <= 2*range");
        require(!pe32AiHasGraveyardInRange(sparseCache, {0, 0, 2}, 4, dims, false, sparseGrave, &hit),
                "0x00448F70 must reject graveyard tile beyond octile > 2*range");
        graveAlive = false;
        require(!pe32AiHasGraveyardInRange(sparseCache, {6, 10, 2}, 4, dims, false, sparseGrave, &hit),
                "0x00448F70 must live-recheck graveyard tile bit before admitting");
    }

    // 2. 0x00522610 open-sky predicate + all 10 Group-4 observation collectors (0x0040F9E0..0x00412500)
    {
        bool roofTile = false;
        bool flyingOccupant = false;
        auto probeSky = [&](std::int32_t, std::int32_t, std::int32_t z) {
            Pe32AiTotemCellInfo info{};
            if (roofTile && z == 5)
                info.tileId = 12u;
            if (flyingOccupant && z == 4)
                info.creatureOccupant = 7u;
            return info;
        };
        require(pe32AiHasOpenSky({5, 5, 1}, 2, 8, probeSky),
                "0x00522610 open sky must pass when [z+h .. mapZ-1] are empty");
        roofTile = true;
        require(!pe32AiHasOpenSky({5, 5, 1}, 2, 8, probeSky),
                "0x00522610 open sky must fail when solid roof tile exists above head");
        roofTile = false;
        flyingOccupant = true;
        require(!pe32AiHasOpenSky({5, 5, 1}, 2, 8, probeSky),
                "0x00522610 open sky must fail when creature occupies column above head");
        flyingOccupant = false;
        require(pe32AiHasOpenSky({5, 5, 7}, 2, 8, probeSky),
                "0x00522610 open sky must pass when z+h >= mapZ");

        const Pe32AiGridCell dims{32, 32, 8};
        Pe32AiObsCandidateState c{};
        c.alive = true;
        c.visibleToOwner = true;
        c.isAlliedToOwner = false;
        c.isStrictOwnedByOwner = false;
        c.position = {20, 20, 1};

        const auto noHermes = pe32AiObsFilterForHostilesExcludingHermes();
        require(pe32AiMatchesObsGroupFilter(noHermes, c, {5, 5, 1}, 2, dims, false),
                "0x0040F9E0 must ignore distance for non-Hermes hostiles");
        c.isHermes = true;
        require(!pe32AiMatchesObsGroupFilter(noHermes, c, {5, 5, 1}, 2, dims, false),
                "0x0040F9E0 must exclude Hermes (species 27)");
        c.isHermes = false;

        const auto host3d = pe32AiObsFilterForHostilesIn3DRange();
        require(!pe32AiMatchesObsGroupFilter(host3d, c, {5, 5, 1}, 4, dims, false),
                "0x0040FF50 must reject out-of-range hostile");
        c.position = {7, 5, 1};
        require(pe32AiMatchesObsGroupFilter(host3d, c, {5, 5, 1}, 4, dims, false),
                "0x0040FF50 must accept in-range hostile");

        const auto openHost = pe32AiObsFilterForOpenSky(false);
        const auto openOwn = pe32AiObsFilterForOpenSky(true);
        c.hasOpenSky = false;
        require(!pe32AiMatchesObsGroupFilter(openHost, c, {5, 5, 1}, 4, dims, false),
                "0x004100B0 must reject roofed hostile");
        c.hasOpenSky = true;
        require(pe32AiMatchesObsGroupFilter(openHost, c, {5, 5, 1}, 4, dims, false),
                "0x004100B0 must accept open-sky hostile");

        const auto nonLev = pe32AiObsFilterForNonLevitatingHostiles();
        c.hasFlag798 = true;
        require(!pe32AiMatchesObsGroupFilter(nonLev, c, {5, 5, 1}, 4, dims, false),
                "0x00410220 must exclude levitating (+0x798) hostiles");
        c.hasFlag798 = false;
        require(pe32AiMatchesObsGroupFilter(nonLev, c, {5, 5, 1}, 4, dims, false),
                "0x00410220 must include non-levitating hostiles");

        const auto pestHost = pe32AiObsFilterForPestilence(false);
        const auto buryHost = pe32AiObsFilterForBury(false);
        c.isUndead = false;
        require(pe32AiMatchesObsGroupFilter(pestHost, c, {5, 5, 1}, 4, dims, false),
                "0x00410390 Pestilence must include living hostiles");
        require(!pe32AiMatchesObsGroupFilter(buryHost, c, {5, 5, 1}, 4, dims, false),
                "0x00410EA0 Bury must exclude living hostiles");
        c.isUndead = true;
        require(!pe32AiMatchesObsGroupFilter(pestHost, c, {5, 5, 1}, 4, dims, false),
                "0x00410390 Pestilence must exclude undead hostiles");
        require(pe32AiMatchesObsGroupFilter(buryHost, c, {5, 5, 1}, 4, dims, false),
                "0x00410EA0 Bury must include undead hostiles");

        c.isAlliedToOwner = true;
        c.isStrictOwnedByOwner = false;
        const auto own3d = pe32AiObsFilterForStrictOwnedIn3DRange();
        const auto pestOwn = pe32AiObsFilterForPestilence(true);
        const auto buryOwn = pe32AiObsFilterForBury(true);
        require(!pe32AiMatchesObsGroupFilter(own3d, c, {5, 5, 1}, 4, dims, false),
                "0x00411AB0 must reject allied unit not strictly owned by queryOwner");
        c.isStrictOwnedByOwner = true;
        require(pe32AiMatchesObsGroupFilter(own3d, c, {5, 5, 1}, 4, dims, false),
                "0x00411AB0 must accept strictly owned unit in 3D range");
        require(pe32AiMatchesObsGroupFilter(openOwn, c, {5, 5, 1}, 4, dims, false),
                "0x00411BE0 must accept strictly owned open-sky unit");
        require(pe32AiMatchesObsGroupFilter(buryOwn, c, {5, 5, 1}, 4, dims, false),
                "0x00412500 must accept strictly owned undead unit");
        require(!pe32AiMatchesObsGroupFilter(pestOwn, c, {5, 5, 1}, 4, dims, false),
                "0x00411D20 must exclude strictly owned undead unit");
        c.isUndead = false;
        require(pe32AiMatchesObsGroupFilter(pestOwn, c, {5, 5, 1}, 4, dims, false),
                "0x00411D20 must accept strictly owned living unit");
    }

    // 3. 0x00414BC0: Totem count / fallback targeting (spells 69 & 70 only)
    {
        const std::vector<Pe32AiTotemEffectEntry> totems{
            {69u, false, {10, 10, 1}},
            {70u, false, {12, 10, 1}},
            {70u, true, {11, 10, 1}},
            {91u, false, {10, 11, 1}},
            {69u, false, {25, 25, 1}},
        };
        const Pe32AiGridCell dims{32, 32, 8};
        require(pe32AiCountTotemsInRange(totems, {10, 10, 1}, 4, true, dims, false) == 2,
                "0x00414BC0 must count exactly 2 hostile 69/70 totems in range");
        require(pe32AiCountTotemsInRange(totems, {10, 10, 1}, 4, false, dims, false) == 1,
                "0x00414BC0 must count exactly 1 allied 69/70 totem in range");
    }

    // 4. 0x00414CC0: Route-aware caster-in-effect predicate
    {
        const Pe32AiGridCell dims{32, 32, 8};
        Pe32AiCasterRouteState caster{};
        caster.position = {2, 2, 1};
        caster.destination = {20, 2, 1};
        caster.behavior = 1u;
        require(!pe32AiCasterWillEnterEffect(caster, {20, 2, 1}, 3, dims, false),
                "0x00414CC0 must early-out false when idle and current position is outside effect");
        require(pe32AiCasterWillEnterEffect(caster, {3, 2, 1}, 3, dims, false),
                "0x00414CC0 must return true when current position is inside effect");

        caster.behavior = 2u;
        caster.hasRegionalRoute = true;
        caster.routeCursor = 1u;
        caster.routeWaypoints = {{10, 10, 1}, {10, 2, 1}, {15, 2, 1}};
        require(!pe32AiCasterWillEnterEffect(caster, {10, 10, 1}, 2, dims, false),
                "0x00414CC0 must ignore already-passed waypoints before routeCursor");
        require(pe32AiCasterWillEnterEffect(caster, {11, 2, 1}, 2, dims, false),
                "0x00414CC0 must return true when upcoming regional waypoint enters effect");
        require(pe32AiCasterWillEnterEffect(caster, {20, 2, 1}, 2, dims, false),
                "0x00414CC0 must return true when final destination enters effect");
    }

    // 5. 0x0040EFF0 deadlines + 0x0052A3A0 critical wizard + 0x004378D0 Kind 10 prepare gates
    {
        require(pe32AiTaskEvaluationDeadline(6u, 100, 3) == 126, "Kind 6 deadline");
        require(pe32AiTaskEvaluationDeadline(7u, 100, 3) == 126, "Kind 7 deadline");
        require(pe32AiTaskEvaluationDeadline(8u, 100, 3) == 146, "Kind 8 deadline");
        require(pe32AiTaskEvaluationDeadline(9u, 100, 5) == 115, "Kind 9 deadline");
        require(pe32AiTaskEvaluationDeadline(10u, 100, 5) == 110, "Kind 10 deadline");
        require(pe32AiTaskEvaluationDeadline(11u, 100, 3) == 111, "Kind 11 deadline");
        require(pe32AiTaskEvaluationDeadline(12u, 100, 3) == 121, "Kind 12 deadline");
        require(pe32AiTaskEvaluationDeadline(13u, 100, 5) == 105, "Kind 13 deadline");
        require(pe32AiTaskEvaluationDeadline(14u, 100, 3) == 116, "Kind 14 deadline");
        require(pe32AiTaskEvaluationDeadline(99u, 100, 3) == 130, "Default deadline");

        require(!pe32AiWizardIsCriticalLowHealthAndDanger(true, false, 50, 100, 5, 9),
                "0x0052A3A0 exact 0.5 boundary must be false (> 0.5 strict)");
        require(pe32AiWizardIsCriticalLowHealthAndDanger(true, false, 50, 100, 6, 9),
                "0x0052A3A0 hp <= maxHp/2 && danger > 0.5 must be true");
        require(!pe32AiWizardIsCriticalLowHealthAndDanger(true, true, 10, 100, 99, 1),
                "0x0052A3A0 blocked7c must return false");

        Pe32AiKind10PrepareInput k10{};
        k10.evadeDetectionWeight = 120;
        k10.visibleHostileCount = 2;
        k10.currentTick = 200;
        k10.groupMemberCount = 3;
        const auto okRes = pe32AiCanPrepareKind10EvadeDetection(k10);
        require(okRes.admitted && okRes.deadlineTick == 210,
                "0x004378D0 must admit valid Kind 10 group with deadline tick+10");
        k10.ownerWizardCritical = true;
        require(!pe32AiCanPrepareKind10EvadeDetection(k10).admitted,
                "0x004378D0 must reject when owner wizard is 0x0052A3A0 critical");
        k10.ownerWizardCritical = false;
        k10.allMembersOffSpecialCells = false;
        k10.singleUnblockedWizardWithMana = false;
        require(!pe32AiCanPrepareKind10EvadeDetection(k10).admitted,
                "0x004378D0 must reject when neither 0x40AA90 nor 0x40AAE0 passes");
        k10.singleUnblockedWizardWithMana = true;
        require(pe32AiCanPrepareKind10EvadeDetection(k10).admitted,
                "0x004378D0 must admit when 0x40AAE0 overrides 0x40AA90");
        k10.groupHasUnblockedWizard = false;
        require(!pe32AiCanPrepareKind10EvadeDetection(k10).admitted,
                "0x004378D0 must reject when 0x40AB60 fails");
    }

    // 6. 0x00415300 roam support predicate (outer/inner rings + 4-mode switch)
    {
        const Pe32AiGridCell dims{32, 32, 10};
        const auto alwaysStand = [](Pe32AiGridCell) { return true; };
        const auto neverStand = [](Pe32AiGridCell) { return false; };
        require(pe32AiRoamCellSupported({15, 10, 2}, {10, 10, 2}, {10, 10, 2},
                                        6, 4, 1u, 4, 2, dims, false, alwaysStand),
                "0x00415300 mode 1 must accept standable cell in annulus (3, 6]");
        require(!pe32AiRoamCellSupported({13, 10, 2}, {10, 10, 2}, {10, 10, 2},
                                         6, 4, 1u, 4, 2, dims, false, alwaysStand),
                "0x00415300 must reject cell inside inner exclusion ring <= 3");
        require(!pe32AiRoamCellSupported({17, 10, 2}, {10, 10, 2}, {10, 10, 2},
                                         6, 4, 1u, 4, 2, dims, false, alwaysStand),
                "0x00415300 must reject cell outside outer maxRadius 6");
        require(pe32AiRoamCellSupported({15, 10, 5}, {10, 10, 5}, {10, 10, 5},
                                        6, 4, 2u, 5, 2, dims, false, neverStand),
                "0x00415300 mode 2 (flying) must accept non-standable z >= waterLevel");
        require(!pe32AiRoamCellSupported({15, 10, 4}, {10, 10, 4}, {10, 10, 4},
                                         6, 4, 2u, 5, 2, dims, false, neverStand),
                "0x00415300 mode 2 (flying) must reject z < waterLevel");
        require(pe32AiRoamCellSupported({15, 10, 4}, {10, 10, 4}, {10, 10, 4},
                                        6, 4, 3u, 5, 2, dims, false, neverStand),
                "0x00415300 mode 3 (swimming) must accept waterLevel-height <= z < waterLevel");
        require(!pe32AiRoamCellSupported({15, 10, 5}, {10, 10, 5}, {10, 10, 5},
                                         6, 4, 3u, 5, 2, dims, false, neverStand),
                "0x00415300 mode 3 (swimming) must reject z >= waterLevel");
        require(pe32AiRoamCellSupported({15, 10, 1}, {10, 10, 1}, {10, 10, 1},
                                        6, 4, 0u, 5, 2, dims, false, neverStand),
                "0x00415300 mode 0 must accept regardless of stand/water");
    }

    // 7. 0x00523360 Teleport regional danger sentinel 50 (0x32)
    {
        auto evalDanger = [](std::int32_t idx) { return idx * 10 + 7; };
        require(pe32AiTeleportDestinationDanger(-1, 5, evalDanger) == 50,
                "0x00523360 must return sentinel 50 when regionIdx < 0");
        require(pe32AiTeleportDestinationDanger(2, 5, evalDanger) == 27,
                "0x00523360 must evaluate valid region danger");
    }

    // 8. 0x00414eb0 OwnerBrain::IsPlaceOfPowerOccupiedByAlly (radius 3, allied other owner, 0x522690 stationed)
    {
        const Pe32AiGridCell dims{32, 32, 8};
        const std::vector<Pe32AiGridCell> pops{{0, 10, 2}, {16, 16, 2}};
        auto isAllied = [](std::int32_t a, std::int32_t b) {
            return a == b || (a == 0 && b == 1) || (a == 1 && b == 0);
        };
        // Out-of-bounds popIdx returns false.
        require(!pe32AiPlaceOfPowerOccupiedByAlly(0, -1, pops, {}, isAllied, dims, true),
                "0x00414eb0 must reject negative popIdx");
        require(!pe32AiPlaceOfPowerOccupiedByAlly(0, 2, pops, {}, isAllied, dims, true),
                "0x00414eb0 must reject popIdx >= popCount");

        // Own creature stationed on PoP -> skipped (cOwner == ownerIdx).
        const std::vector<Pe32AiPopAllyProbeCreature> ownOnly{
            {true, true, 0, {0, 10, 2}}};
        require(!pe32AiPlaceOfPowerOccupiedByAlly(0, 0, pops, ownOnly, isAllied, dims, true),
                "0x00414eb0 must ignore own owner's creature on PoP");

        // Hostile creature stationed on PoP -> skipped (allied byte == 0).
        const std::vector<Pe32AiPopAllyProbeCreature> hostileOnly{
            {true, true, 2, {0, 10, 2}}};
        require(!pe32AiPlaceOfPowerOccupiedByAlly(0, 0, pops, hostileOnly, isAllied, dims, true),
                "0x00414eb0 must ignore hostile creatures ([army+cOwner+0x18] == 0)");

        // Allied creature NOT stationed on any PoP (0x522690 == 0) -> skipped.
        const std::vector<Pe32AiPopAllyProbeCreature> allyUnstationed{
            {true, false, 1, {1, 10, 2}}};
        require(!pe32AiPlaceOfPowerOccupiedByAlly(0, 0, pops, allyUnstationed, isAllied, dims, true),
                "0x00414eb0 must require 0x522690 stationedOnPlaceOfPower");

        // Dead allied creature -> skipped (0x412aa0).
        const std::vector<Pe32AiPopAllyProbeCreature> allyDead{
            {false, true, 1, {0, 10, 2}}};
        require(!pe32AiPlaceOfPowerOccupiedByAlly(0, 0, pops, allyDead, isAllied, dims, true),
                "0x00414eb0 must require 0x412aa0 alive");

        // Allied stationed creature within 0x004e1380 radius 3 across toroidal wrap (x=29 -> dx=-3, dz=1):
        // ((3<<5)^2 + (1<<4)^2) >> 10 = (9216 + 256) >> 10 = 9 <= 9 -> true!
        const std::vector<Pe32AiPopAllyProbeCreature> allyWrappedInRange{
            {true, true, 1, {29, 10, 3}}};
        require(pe32AiPlaceOfPowerOccupiedByAlly(0, 0, pops, allyWrappedInRange, isAllied, dims, true),
                "0x00414eb0 must match allied stationed creature at toroidal dx=-3, dz=1");

        // Allied stationed creature just outside radius 3 (dx=3, dy=1 -> 10 > 9): false.
        const std::vector<Pe32AiPopAllyProbeCreature> allyOutOfRange{
            {true, true, 1, {3, 11, 2}}};
        require(!pe32AiPlaceOfPowerOccupiedByAlly(0, 0, pops, allyOutOfRange, isAllied, dims, true),
                "0x00414eb0 must reject allied stationed creature outside radius 3");
    }

    // 9. 0x00417350 OwnerBrain::StepOneCellTowardCreature (toroidal +-1 XY + z-1..z+1 air scan)
    {
        const Pe32AiGridCell dims{32, 32, 6};
        // Normal diagonal step with z-1 blocked (full block) and z valid air.
        {
            Pe32AiGridCell pos{5, 5, 3};
            auto probe = [](std::int32_t, std::int32_t, std::int32_t z) -> Pe32AiStepCellProbe {
                if (z == 2)
                    return {false, 10u, 0x10, true}; // full solid block
                if (z == 3)
                    return {false, 0u, 0, true};     // valid air
                return {false, 0u, 0, true};
            };
            require(pe32AiStepOneCellTowardTarget(pos, {8, 2, 3}, dims, probe, true),
                    "0x00417350 must step diagonally and pick z when z-1 is solid");
            require(pos.x == 6 && pos.y == 4 && pos.z == 3,
                    "0x00417350 expected stepped position (6,4,3)");
        }
        // Shortest toroidal wrap across x=0/31 and y=0/31; z-1 valid air wins first.
        {
            Pe32AiGridCell pos{0, 0, 3};
            auto probe = [](std::int32_t, std::int32_t, std::int32_t) -> Pe32AiStepCellProbe {
                return {false, 0u, 0, true};
            };
            require(pe32AiStepOneCellTowardTarget(pos, {31, 30, 3}, dims, probe, true),
                    "0x00417350 must wrap toroidally across origin");
            require(pos.x == 31 && pos.y == 31 && pos.z == 2,
                    "0x00417350 toroidal wrap expected (31,31,2)");
        }
        // Rejects void, occupied, and non-air partial terrain across z-1..z+1.
        {
            Pe32AiGridCell pos{10, 10, 2};
            auto probe = [](std::int32_t, std::int32_t, std::int32_t z) -> Pe32AiStepCellProbe {
                if (z == 1)
                    return {true, 0u, 0, true};  // void
                if (z == 2)
                    return {false, 0u, 0, false}; // occupied
                return {false, 5u, 0x08, true};   // non-air terrainId != 0
            };
            require(!pe32AiStepOneCellTowardTarget(pos, {12, 10, 2}, dims, probe, true),
                    "0x00417350 must fail when z-1..z+1 are void, occupied, or non-air");
        }
        // Top-of-map early exit (curZ >= mapZ - 1 stops scan).
        {
            Pe32AiGridCell pos{10, 10, 5};
            int probed = 0;
            auto probe = [&](std::int32_t, std::int32_t, std::int32_t) -> Pe32AiStepCellProbe {
                ++probed;
                return {false, 0u, 0, false}; // occupied
            };
            require(!pe32AiStepOneCellTowardTarget(pos, {11, 10, 5}, dims, probe, true),
                    "0x00417350 must return false at ceiling");
            require(probed == 2,
                    "0x00417350 must probe z=4 and z=5 (mapZ-1) then stop");
        }
    }

    // 10. 0x004F2EB0 Map::RemoveAnimatedTile (EVT trap animated-tile unlink)
    {
        std::vector<std::uint32_t> animList{11u, 22u, 33u};
        std::uint16_t flags = static_cast<std::uint16_t>(0x4000u | kPe32MapCellFlagAnimated);
        std::uint16_t terrainId = 215u;

        // Absent cell leaves flags, terrainId, and list untouched (0x004F2ECF)
        const auto miss = pe32MapRemoveAnimatedTile(animList, 99u, flags, terrainId, 0u);
        require(!miss.foundAndRemoved && flags == 0x4008u && terrainId == 215u &&
                    miss.remainingCount == 3u && animList.size() == 3u,
                "0x004F2EB0 absent cell must leave flags, terrainId, and count untouched");

        // Present cell clears bit 0x0008, writes replacement terrainId, unlinks & decrements
        const auto hit = pe32MapRemoveAnimatedTile(animList, 22u, flags, terrainId, 0u);
        require(hit.foundAndRemoved && hit.newFlags == 0x4000u && flags == 0x4000u &&
                    hit.newTerrainId == 0u && terrainId == 0u &&
                    hit.remainingCount == 2u && animList == std::vector<std::uint32_t>({11u, 33u}),
                "0x004F2EB0 must unlink cell, clear bit 0x0008, and apply replacement terrainId");
    }
}

void testPe32AiMicroRules100B() {
    // 1. 0x0040A600 AI task abandonment probability test
    {
        Pe32AiTaskAbandonInput in;
        in.hasOwnerWizard = true;
        in.wizardNumerator = 10;
        in.wizardDenominator = 1; // wizRatio = 5.0
        in.taskBaseline = 0.0f;
        in.taskSuccesses = 0;
        in.taskAttempts = 9;      // taskRatio = 0.1
        in.startTick = 100;
        in.endTick = 200;
        in.nowTick = 200;         // elapsed = 1.0 -> base = (0.1 * 0.001) / 5.001 < 0.001f
        require(pe32AiTaskShouldAbandon(in),
                "0x0040A600 must abandon stalled task when wizard ratio dominates");

        in.nowTick = 100;         // elapsed = 0.0 -> pow(base, 0) = 1.0
        require(!pe32AiTaskShouldAbandon(in),
                "0x0040A600 must not abandon at startTick (elapsed == 0)");

        Pe32AiTaskAbandonInput noWiz;
        noWiz.hasOwnerWizard = false;
        noWiz.wizardNumerator = 999; // ignored when wizard missing -> wizRatio = 0.0
        noWiz.wizardDenominator = 0;
        noWiz.taskBaseline = 0.5f;
        noWiz.taskSuccesses = 0;
        noWiz.taskAttempts = 0;
        noWiz.startTick = 0;
        noWiz.endTick = 100;
        noWiz.nowTick = 50;
        const double prob = pe32AiTaskAbandonProbability(noWiz);
        require(std::abs(prob - std::sqrt(501.0)) < 1e-6 && !pe32AiTaskShouldAbandon(noWiz),
                "0x0040A600 missing owner wizard must use 0.0 ratio");

        // Zero-length duration guard fails closed cleanly.
        Pe32AiTaskAbandonInput zeroSpan = in;
        zeroSpan.endTick = zeroSpan.startTick;
        require(!pe32AiTaskShouldAbandon(zeroSpan),
                "0x0040A600 zero-length task span must fail closed");
    }

    // 2. 0x0043EF20 AI Task execute (attack) using AI PRNG 0x6a29d8
    {
        Pe32AiAttackTaskExecInput in;
        in.hasCreature = true;
        in.sameActor = false;
        in.attackerOwner = 1;
        in.targetOwner = 0;
        in.ownersAllied = false;
        in.targetVisibleToOwner = true;
        in.targetHealth = 50;
        in.aiRngRaw = 0x8000002Bu; // masked 43 -> 50 + 43 = 93
        const auto ok = pe32AiExecuteAttackTask(in);
        require(ok.issuedAttackOrder && ok.nextDelayTicks == 93,
                "0x0043EF20 must issue attack when visible & alive and return 50 + (raw&0x7fffffff)%100");

        // Hidden, dead, allied, self, or out-of-range owner skips attack but still returns AI RNG delay.
        auto hidden = in;
        hidden.targetVisibleToOwner = false;
        hidden.aiRngRaw = 199u;
        const auto resHidden = pe32AiExecuteAttackTask(hidden);
        require(!resHidden.issuedAttackOrder && resHidden.nextDelayTicks == 149,
                "0x0043EF20 hidden target skips attack but still returns 50 + raw%100");

        auto dead = in;
        dead.targetHealth = 0;
        require(!pe32AiExecuteAttackTask(dead).issuedAttackOrder,
                "0x0043EF20 dead target skips attack");

        auto allied = in;
        allied.ownersAllied = true;
        require(!pe32AiExecuteAttackTask(allied).issuedAttackOrder,
                "0x0043EF20 allied target skips attack");

        auto badOwner = in;
        badOwner.attackerOwner = 8;
        require(!pe32AiExecuteAttackTask(badOwner).issuedAttackOrder,
                "0x0043EF20 attackerOwner >= 8 skips attack");
    }

    // 3. 0x0043FED0 AI Task execute (move) + 0x0040B3F0 exponential WanderDelay
    {
        int aiRngDraws = 0;
        auto aiRng = [&]() -> std::uint32_t {
            ++aiRngDraws;
            return 0x40000000u; // u = 0.5 -> -ln(0.5) = ln(2)
        };

        Pe32AiMoveTaskExecInput busyIn;
        busyIn.hasCreature = true;
        busyIn.creatureBusy = true;
        busyIn.baseDelay = 25;
        busyIn.speciesWanderDelay = 100;
        busyIn.destination = {12, 14, 2};
        const auto busyOut = pe32AiExecuteMoveTask(busyIn, aiRng);
        require(!busyOut.issuedMoveOrder && !busyOut.consumedAiRng &&
                    busyOut.nextDelayTicks == 25 && aiRngDraws == 0,
                "0x0043FED0 busy creature must return baseDelay without moving or drawing AI RNG");

        Pe32AiMoveTaskExecInput idleIn = busyIn;
        idleIn.creatureBusy = false;
        const auto idleOut = pe32AiExecuteMoveTask(idleIn, aiRng);
        // trunc(25 + 100 * ln(2)) = trunc(94.3147...) = 94
        require(idleOut.issuedMoveOrder && idleOut.consumedAiRng &&
                    idleOut.nextDelayTicks == 94 && aiRngDraws == 1 &&
                    idleOut.destination.x == 12 && idleOut.destination.y == 14 &&
                    idleOut.destination.z == 2,
                "0x0043FED0 idle creature must move, consume 1 AI RNG draw, and return trunc(base + exp(wanderDelay))");

        Pe32AiMoveTaskExecInput nullIn = idleIn;
        nullIn.hasCreature = false;
        const auto nullOut = pe32AiExecuteMoveTask(nullIn, aiRng);
        require(!nullOut.issuedMoveOrder && !nullOut.consumedAiRng &&
                    nullOut.nextDelayTicks == 25 && aiRngDraws == 1,
                "0x0043FED0 null creature must return baseDelay without drawing AI RNG");
    }

    // 4. 0x0040A860 AI sole-wizard group check
    {
        for (std::uint32_t sp : {0u, 24u, 25u, 26u}) {
            require(pe32AiGroupIsSoleWizard({sp}),
                    "0x0040A860 must return true for single-member wizard group");
        }
        require(!pe32AiGroupIsSoleWizard({}), "0x0040A860 empty group returns false");
        require(!pe32AiGroupIsSoleWizard({5u}), "0x0040A860 single non-wizard returns false");
        require(!pe32AiGroupIsSoleWizard({0u, 5u}), "0x0040A860 multi-member group with wizard returns false");
        require(!pe32AiGroupIsSoleWizard({0u, 24u}), "0x0040A860 two-wizard group returns false");
    }
}

void testPe32Priority1AiArmyPopLt100B() {
    // 1. 0x0043F180 AITask5c5944::ExecuteMove
    {
        const Pe32AiSimpleMoveTaskInput withCreature{true, {9, 13, 2}, 0x8000007bu}; // 123 % 100 = 23 -> 73
        const auto r1 = pe32AiExecuteSimpleMoveTask(withCreature);
        require(r1.issuedMoveOrder && r1.destination.x == 9 && r1.destination.y == 13 &&
                    r1.destination.z == 2 && r1.nextDelayTicks == 73,
                "0x0043F180 issues move and returns 50 + ((raw & 0x7fffffff) % 100)");

        const Pe32AiSimpleMoveTaskInput noCreature{false, {9, 13, 2}, 99u};
        const auto r2 = pe32AiExecuteSimpleMoveTask(noCreature);
        require(!r2.issuedMoveOrder && r2.nextDelayTicks == 149,
                "0x0043F180 without creature still draws AI PRNG delay in [50, 149]");
    }

    // 2. 0x004F3930 Map::CountHostileOccupiedPoPs
    {
        const std::array<bool, kPe32ArmySlotCount> active = {
            true, true, false, true, false, false, false, false};
        const std::vector<std::array<std::int32_t, kPe32ArmySlotCount>> pops = {
            // PoP 0: only owner 0 occupies -> not counted
            {5, -1, -1, -1, -1, -1, -1, -1},
            // PoP 1: inactive army 2 occupies -> not counted
            {-1, -1, 7, -1, -1, -1, -1, -1},
            // PoP 2: active armies 1 and 3 both occupy -> counted ONCE
            {-1, 2, -1, 9, -1, -1, -1, -1},
            // PoP 3: active army 3 occupies -> counted
            {1, -1, -1, 4, -1, -1, -1, -1},
        };
        require(pe32MapCountHostileOccupiedPoPs(0, active, pops) == 2,
                "0x004F3930 counts each PoP occupied by >=1 active non-self army once");
        require(pe32MapCountHostileOccupiedPoPs(0, active, {}) == 0,
                "0x004F3930 empty PoP list returns 0");
    }

    // 3. 0x0052A0F0 Creature::ComputeSupportDeltaRatioVsWizard
    {
        require(pe32AiComputeSupportDeltaRatioVsWizard(false, false, 100, 20, 4) == 0.0f,
                "0x0052A0F0 returns 0.0f when owner wizard is null");
        require(pe32AiComputeSupportDeltaRatioVsWizard(true, true, 100, 20, 4) == 0.0f,
                "0x0052A0F0 returns 0.0f when creature is the owner wizard");
        const float ratio = pe32AiComputeSupportDeltaRatioVsWizard(true, false, 100, 20, 4);
        require(std::fabs(ratio - 16.0f) < 1e-6f,
                "0x0052A0F0 returns (supportScore - baseline92a) / (denom922 + 1)");
    }

    // 4. 0x0052A410 Creature::HasMeleePowerAndNotDragon
    {
        require(pe32AiCreatureHasMeleePowerAndNotDragon(1, 5u),
                "0x0052A410 returns true for non-Dragon with +0x90e > 0");
        require(!pe32AiCreatureHasMeleePowerAndNotDragon(0, 5u) &&
                    !pe32AiCreatureHasMeleePowerAndNotDragon(-10, 5u),
                "0x0052A410 returns false when +0x90e <= 0");
        require(!pe32AiCreatureHasMeleePowerAndNotDragon(500, kPe32SpeciesDragon),
                "0x0052A410 returns false for Dragon (species 18 / 0x12)");
    }

    // 5. 0x00466980 ArmyManager::HasActiveHostileArmy
    {
        std::array<Pe32ArmyHostilityEntry, kPe32ArmySlotCount> armies{};
        armies[0].active = true;
        armies[0].initialized4 = true;
        armies[0].alliedWith[0] = true; // self-allied
        armies[1].active = true;
        armies[1].initialized4 = false; // uninitialized -> skipped
        armies[1].alliedWith[0] = false;
        require(!pe32ArmyManagerHasActiveHostileArmy(0, armies),
                "0x00466980 skips uninitialized or allied armies");

        armies[1].initialized4 = true; // active, initialized, hostile (byte == 0)
        require(pe32ArmyManagerHasActiveHostileArmy(0, armies),
                "0x00466980 returns true when an active initialized army is hostile");

        armies[1].alliedWith[0] = true; // allied (byte != 0)
        require(!pe32ArmyManagerHasActiveHostileArmy(0, armies),
                "0x00466980 returns false when all active armies are allied");
    }
}

void testPe32Slice1CAiMetricsAndIllusionAsymmetry() {
    Pe32AiCreatureMetrics realWiz{};
    realWiz.species = 0u;
    realWiz.isWizard = true;
    realWiz.isIllusion = false;
    realWiz.canFly = false;
    realWiz.isUndead = false;

    Pe32AiCreatureMetrics illusionWiz{};
    illusionWiz.species = 0u;
    illusionWiz.isWizard = true;
    illusionWiz.isIllusion = true;
    illusionWiz.stunnedOrBlocked = true;

    Pe32AiCreatureMetrics flyerUndead{};
    flyerUndead.species = 12u;
    flyerUndead.canFly = true;
    flyerUndead.isUndead = true;

    Pe32AiGroupEvalContext ctx{};
    ctx.waCreatureCount = 5;
    ctx.waMana = 42;
    ctx.waMaxMana = 120;
    ctx.waManaGain = 66;
    ctx.waWizardDanger = 19;
    ctx.waWizardHealth = 450;
    ctx.waWizardMaxHealth = 600;

    const std::vector<Pe32AiCreatureMetrics> own{realWiz, illusionWiz, flyerUndead};
    const std::vector<Pe32AiCreatureMetrics> enemy{illusionWiz, flyerUndead};

    // Exact 0x0040B8B2 (OG_NWIZARDS) vs 0x0040CC5F (EG_NWIZARDS) +0x7C asymmetry:
    require(pe32AiEvalGroupMetric(20u, own, enemy, ctx) == 1,
            "0x0040B8B2 OG_NWIZARDS excludes own +0x7C illusion wizards");
    require(pe32AiEvalGroupMetric(78u, own, enemy, ctx) == 1,
            "0x0040CC5F EG_NWIZARDS counts enemy +0x7C illusion wizards");

    // Exact 0x0040BCF1 (OG_WIZARD_IN_GROUP) vs 0x0040D053 (EG_WIZARD_IN_GROUP):
    const std::vector<Pe32AiCreatureMetrics> ownOnlyIllusion{illusionWiz};
    require(pe32AiEvalGroupMetric(36u, ownOnlyIllusion, enemy, ctx) == 0,
            "0x0040BCF1 OG_WIZARD_IN_GROUP excludes own illusion wizard");
    require(pe32AiEvalGroupMetric(36u, own, enemy, ctx) == 1,
            "0x0040BCF1 OG_WIZARD_IN_GROUP returns 1 for real own wizard");
    require(pe32AiEvalGroupMetric(94u, own, enemy, ctx) == 1,
            "0x0040D053 EG_WIZARD_IN_GROUP returns 1 for enemy illusion wizard");

    // Exact 0x0040BBD3/0x40BBEC/0x40C6B1/0x40CF39/0x40CF4B percentages & counts:
    require(pe32AiEvalGroupMetric(32u, own, enemy, ctx) == 33,
            "0x0040BBD3 OG_PERCENT_FLIERS = 100 / 3 = 33");
    require(pe32AiEvalGroupMetric(33u, own, enemy, ctx) == 33,
            "0x0040BBEC OG_PERCENT_UNDEAD = 100 / 3 = 33");
    require(pe32AiEvalGroupMetric(56u, own, enemy, ctx) == 1,
            "0x0040C6B1 OG_NILLUSIONS counts own +0x7C illusions");
    require(pe32AiEvalGroupMetric(90u, own, enemy, ctx) == 50,
            "0x0040CF39 EG_PERCENT_FLIERS = 100 / 2 = 50");
    require(pe32AiEvalGroupMetric(91u, own, enemy, ctx) == 50,
            "0x0040CF4B EG_PERCENT_UNDEAD = 100 / 2 = 50");

    // Exact Switch 4 WA_* scalars (0x0040DC23/0x40DC5B/0x40DC90/0x40DCC5/0x40DD9F):
    require(pe32AiEvalGroupMetric(113u, own, enemy, ctx) == 5 &&
                pe32AiEvalGroupMetric(118u, own, enemy, ctx) == 42 &&
                pe32AiEvalGroupMetric(119u, own, enemy, ctx) == 120 &&
                pe32AiEvalGroupMetric(120u, own, enemy, ctx) == 66 &&
                pe32AiEvalGroupMetric(122u, own, enemy, ctx) == 19 &&
                pe32AiEvalGroupMetric(123u, own, enemy, ctx) == 450 &&
                pe32AiEvalGroupMetric(124u, own, enemy, ctx) == 600,
            "Switch 4 WA_* metrics match exact context fields");
}

void testPe32WizardStartPos4f09e0() {
    // GAP-1K-08 (0x004F09E0 Map::GetWizardStartPos):
    // 1. Occupied anchor skipped, weighted SIM_RNG pick across optional friendly anchors.
    std::vector<Pe32WizardStartAnchor> anchors = {
        {2, 2, 1, 1, 50, -1, true},   // occupied -> must skip (G01)
        {4, 4, 1, 1, 20, -1, false},  // cumWeight 20
        {18, 18, 1, 1, 80, -1, false} // cumWeight 100
    };
    const auto pickSecond = pe32SelectWizardStartPos(
        anchors, 1, -1, {}, 20, 20, []() { return 25u; });
    require(pickSecond.found && pickSecond.anchorIndex == 2u && pickSecond.rngDraws == 1u &&
                !pickSecond.usedRelaxedPass,
            "0x4f09e0: weighted RNG draw r=25 must select second unoccupied anchor (index 2)");

    // 2. Guaranteed chance == 100 picks immediately with 0 RNG draws.
    anchors[1].chance = 100;
    const auto pickGuaranteed = pe32SelectWizardStartPos(
        anchors, 1, -1, {}, 20, 20, []() { return 99u; });
    require(pickGuaranteed.found && pickGuaranteed.anchorIndex == 1u && pickGuaranteed.rngDraws == 0u,
            "0x4f09e0: chance==100 must return immediately with 0 RNG draws");

    // 3. Pass-1 wizard proximity exclusion (< width/2 && < height/2) + pass-2 relaxed retry.
    anchors[1].chance = 50;
    const std::vector<Pe32AiGridCell> activeWiz = {{5, 5, 1}};
    // On a 20x20 map, halfW=10, halfH=10: (4,4) has dx=1,dy=1 (excluded); (18,18) has torus dx=7,dy=7 (excluded) -> pass-2 retry!
    const auto pickRelaxed = pe32SelectWizardStartPos(
        anchors, 1, -1, activeWiz, 20, 20, []() { return 5u; });
    require(pickRelaxed.found && pickRelaxed.usedRelaxedPass && pickRelaxed.anchorIndex == 1u,
            "0x4f09e0: pass-1 proximity exclusion must fall back to pass-2 relaxed retry");

    // 4. Enemy mode (2) per-owner filtering (G03).
    std::vector<Pe32WizardStartAnchor> enemyAnchors = {
        {1, 1, 1, 2, 100, 1, false},
        {9, 9, 1, 2, 100, 2, false},
    };
    const auto enemyOwner2 = pe32SelectWizardStartPos(
        enemyAnchors, 2, 2, {}, 20, 20, []() { return 0u; });
    require(enemyOwner2.found && enemyOwner2.anchorIndex == 1u,
            "0x4f09e0: enemy mode must filter by argOwner == 2");
}

void testWaveBClusteringDeploymentAndBrainReset() {
    // 1. GAP-1K-15 (#36 0x00413940): toroidal dx^2+dy^2+dz^2/4 + regional/line reachability.
    {
        // Two units across a 32x32 toroidal seam (x=1 and x=31 -> dx=2) with dz=8 (dz^2/4=16 -> distSq=20 <= 100).
        // Non-toroidal distSq would be 30^2 + 64 = 964 > 100!
        std::vector<Pe32AiClusterUnit> seamUnits = {
            {1u, 1, 10, 0, false, 100, 3},
            {2u, 31, 10, 8, false, 100, 7},
        };
        int regionalCalls = 0;
        int lineCalls = 0;
        const auto mergedRegional = pe32AiClusterOwnerUnits(
            seamUnits,
            [&](Pe32AiGridCell, Pe32AiGridCell, bool) {
                ++lineCalls;
                return true;
            },
            32, 32,
            [&](std::int32_t ra, std::int32_t rb) -> std::int32_t {
                ++regionalCalls;
                require((ra == 3 && rb == 7) || (ra == 7 && rb == 3),
                        "0x413940 G05 must pass unit regions to regional callback");
                return 5;
            });
        require(mergedRegional.size() == 1u && regionalCalls == 1 && lineCalls == 0 &&
                    mergedRegional[0].region == 5 && mergedRegional[0].spread == 20,
                "0x413940 toroidal dz^2/4 + regional midpoint merge");

        // When either unit has region == -1, must fall back to line reachability (0x4f4ba0) and reject when false.
        seamUnits[1].region = -1;
        regionalCalls = 0;
        lineCalls = 0;
        const auto blockedLine = pe32AiClusterOwnerUnits(
            seamUnits,
            [&](Pe32AiGridCell, Pe32AiGridCell, bool) {
                ++lineCalls;
                return false;
            },
            32, 32,
            [&](std::int32_t, std::int32_t) -> std::int32_t {
                ++regionalCalls;
                return 5;
            });
        require(blockedLine.size() == 2u && regionalCalls == 0 && lineCalls == 1,
                "0x413940 G05/G06 region==-1 falls back to line callback and rejects unreachable pair");
    }

    // 2. GAP-1K-18 (#62 0x00470500): World::DeployBattleWizards policy arms (G04..G08).
    {
        // G04 mode-4 name override (< 0x46 vs >= 0x46) + G05 unassigned army scan.
        Pe32BattleWizardDeployInput in{};
        in.gameMode = 4;
        in.loadedWizardName = "OldName";
        in.overrideWizardName = "TutorialCornelius";
        in.armyActive[0] = true;
        in.armyControlCode[0] = 0;
        in.armyActive[3] = true;
        in.armyControlCode[3] = -1;
        const auto planTut = pe32PlanBattleWizardDeployment(in);
        require(!planTut.isDemoAiDuel &&
                    planTut.effectiveWizardName == "TutorialCornelius" &&
                    planTut.firstUnassignedArmyIndex == 3,
                "0x470500 G04/G05 mode-4 name override and unassigned army scan");

        in.overrideWizardName = std::string(0x46, 'X');
        const auto planLong = pe32PlanBattleWizardDeployment(in);
        require(planLong.effectiveWizardName == "OldName",
                "0x470500 G04 must skip mode-4 override when strlen >= 0x46");

        // G06 demo/AI-duel mode (0x6e1f0c == 1).
        Pe32BattleWizardDeployInput demoIn{};
        demoIn.gameMode = 2;
        demoIn.demoOrStressMode = 1;
        const auto planDemo = pe32PlanBattleWizardDeployment(demoIn);
        require(planDemo.isDemoAiDuel &&
                    planDemo.effectiveQbMana == 200 &&
                    planDemo.demoWizardA == "Cornelius" &&
                    planDemo.demoWizardB == "CelticWizard",
                "0x470500 G06 demo/AI-duel mode selects Cornelius + CelticWizard at 200 mana");

        // G07 PoP cap (min(mapPoPs, qbPoPs)) + G08 stress-test 10000 mana override.
        Pe32BattleWizardDeployInput qbIn{};
        qbIn.gameMode = 2;
        qbIn.demoOrStressMode = 2;
        qbIn.configuredQbMana = 250;
        qbIn.mapPoPCount = 3;
        qbIn.qbPlacesOfPower = 5;
        for (int i = 0; i < 4; ++i) {
            qbIn.armyActive[i] = true;
            qbIn.armyControlCode[i] = (i == 0 ? 0 : 1);
        }
        const auto planQb = pe32PlanBattleWizardDeployment(qbIn);
        require(!planQb.isDemoAiDuel &&
                    planQb.effectiveQbMana == 10000 &&
                    planQb.effectivePopCap == 3 &&
                    planQb.activeArmyCount == 4 &&
                    !planQb.withinPopCap,
                "0x470500 G07/G08 PoP cap and stress-test 10,000-mana override");
    }

    // 3. GAP-1K-15 (#70 0x004156b0): OwnerBrainTeardown::reset (G01..G08).
    {
        struct ResetArena {
            std::map<std::uint32_t, std::uint32_t> words;
            std::uint32_t nextAlloc = 0x200000u;
            std::uint32_t freedCount = 0u;
            std::uint32_t destroyedSources = 0u;

            std::uint32_t get32(std::uint32_t p) const {
                const auto it = words.find(p);
                return it == words.end() ? 0u : it->second;
            }
            void set32(std::uint32_t p, std::uint32_t v) { words[p] = v; }
            std::uint8_t get8(std::uint32_t p) const {
                const std::uint32_t aligned = p & ~3u;
                const std::uint32_t shift = (p & 3u) * 8u;
                return static_cast<std::uint8_t>((get32(aligned) >> shift) & 0xffu);
            }
            void set8(std::uint32_t p, std::uint8_t v) {
                const std::uint32_t aligned = p & ~3u;
                const std::uint32_t shift = (p & 3u) * 8u;
                const std::uint32_t cur = get32(aligned);
                set32(aligned, (cur & ~(0xffu << shift)) | (std::uint32_t(v) << shift));
            }
            std::uint32_t allocate(std::uint32_t n) {
                const std::uint32_t p = nextAlloc;
                nextAlloc += (n + 15u) & ~15u;
                return p;
            }
            void free(std::uint32_t p) {
                if (p)
                    ++freedCount;
            }
            void freeBuffer(std::uint32_t p) { free(p); }
            void releaseObject(std::uint32_t, std::uint32_t) {}
            void destroySource(std::uint32_t) { ++destroyedSources; }
            std::uint32_t actorPool() const { return 0x300000u; }
        };

        ResetArena arena;
        constexpr std::uint32_t kBrain = 0x100000u;
        constexpr std::uint32_t kNilObs = 0x180000u;
        constexpr std::uint32_t kNilTask = 0x181000u;
        constexpr std::uint32_t kFactoryTbl = 0x5d8474u;
        arena.set32(kBrain, 0u);
        arena.set32(0x5faf4cu, kNilObs);
        arena.set32(0x5faf50u, kNilTask);
        arena.set32(0x5d854cu, 3u);

        // Seed G01 primary tasks (+0x04), G02 primary sources (+0x1a), G04 secondary (+0x11e05).
        auto seedVec = [&](std::uint32_t hdr, const std::vector<std::uint32_t>& vals) {
            const std::uint32_t buf = arena.allocate(64u);
            for (std::size_t i = 0; i < vals.size(); ++i)
                arena.set32(buf + std::uint32_t(i * 4u), vals[i]);
            arena.set32(hdr + 4u, buf);
            arena.set32(hdr + 8u, buf + std::uint32_t(vals.size() * 4u));
            arena.set32(hdr + 12u, buf + 64u);
        };
        const std::uint32_t oldTask =
            mnm::reconstruction::combat::OwnerTaskStorage<ResetArena>(arena).fallback();
        seedVec(kBrain + 4u, {oldTask});
        seedVec(kBrain + 0x1au, {0x222000u});
        seedVec(kBrain + 0x11e05u, {0x222000u, 0x223000u});

        // Seed G03 pending deques (+0x2a non-empty, +0x5a empty, +0x8a non-empty).
        auto seedDeque = [&](std::uint32_t hdr, bool nonEmpty) {
            if (!nonEmpty)
                return;
            const std::uint32_t map = arena.allocate(16u);
            const std::uint32_t blk = arena.allocate(64u);
            arena.set32(map, blk);
            arena.set32(hdr + 4u, blk);
            arena.set32(hdr + 8u, blk + 64u);
            arena.set32(hdr + 12u, blk);
            arena.set32(hdr + 16u, map);
            arena.set32(hdr + 20u, blk);
            arena.set32(hdr + 24u, blk + 64u);
            arena.set32(hdr + 28u, blk + 4u);
            arena.set32(hdr + 32u, map);
            arena.set32(hdr + 36u, map);
            arena.set32(hdr + 40u, 4u);
            arena.set32(hdr + 44u, 1u);
        };
        seedDeque(kBrain + 0x2au, true);
        seedDeque(kBrain + 0x5au, false);
        seedDeque(kBrain + 0x8au, true);

        // Seed G05 active-task RB-tree (+0xba) with 1 node + G08 8 owner trees + 16 cache banks.
        auto seedTree = [&](std::uint32_t hdr, std::uint32_t nilPtr, bool withNode) {
            const std::uint32_t head = arena.allocate(32u);
            arena.set32(hdr + 4u, head);
            if (withNode) {
                const std::uint32_t node = arena.allocate(0xe68u);
                arena.set32(node, nilPtr);
                arena.set32(node + 4u, head);
                arena.set32(node + 8u, nilPtr);
                arena.set32(head, node);
                arena.set32(head + 4u, node);
                arena.set32(head + 8u, node);
                arena.set32(hdr + 12u, 1u);
            } else {
                arena.set32(head, head);
                arena.set32(head + 4u, nilPtr);
                arena.set32(head + 8u, head);
                arena.set32(hdr + 12u, 0u);
            }
            return head;
        };
        const std::uint32_t activeHead = seedTree(kBrain + 0xbau, kNilTask, true);
        for (std::uint32_t owner = 0u; owner < 8u; ++owner) {
            const std::uint32_t h = kBrain + 0x11c02u + 48u * owner;
            (void)seedTree(h, kNilObs, (owner & 1u) != 0u);
            seedVec(h + 16u, (owner & 1u) ? std::vector<std::uint32_t>{0x333u}
                                          : std::vector<std::uint32_t>{});
            seedVec(h + 32u, {0x444u});
        }

        // Seed G07 null-terminated factory table (2 factories).
        arena.set32(kFactoryTbl + 0u, 0x7001u);
        arena.set32(kFactoryTbl + 4u, 0x7002u);
        arena.set32(kFactoryTbl + 8u, 0u);

        mnm::reconstruction::combat::OwnerBrainResetHooks hooks;
        std::uint32_t kind0Ptr = 0u;
        std::vector<std::uint32_t> clonedPtrs;
        hooks.allocKind0Fallback = [&]() {
            kind0Ptr = mnm::reconstruction::combat::OwnerTaskStorage<ResetArena>(arena).fallback();
            return kind0Ptr;
        };
        hooks.cloneFactory = [&](std::uint32_t) {
            const std::uint32_t p =
                mnm::reconstruction::combat::OwnerTaskStorage<ResetArena>(arena).fallback();
            clonedPtrs.push_back(p);
            return p;
        };
        mnm::reconstruction::combat::OwnerBrainTeardown<ResetArena>(arena).reset(kBrain, hooks);

        // Verify G01..G08 outcomes.
        const std::uint32_t taskBegin = arena.get32(kBrain + 8u);
        const std::uint32_t taskEnd = arena.get32(kBrain + 12u);
        require(taskEnd - taskBegin == 12u &&
                    clonedPtrs.size() == 2u &&
                    arena.get32(taskBegin + 0u) == kind0Ptr &&
                    arena.get32(taskBegin + 4u) == clonedPtrs[0] &&
                    arena.get32(taskBegin + 8u) == clonedPtrs[1],
                "0x4156b0 G01/G06/G07 must clear tasks, push Kind-0 fallback, and clone 0x5d8474 factories");
        require(arena.get32(kBrain + 0x1au + 4u) == arena.get32(kBrain + 0x1au + 8u) &&
                    arena.freedCount > 0u &&
                    arena.get32(kBrain + 0x11e05u + 4u) == arena.get32(kBrain + 0x11e05u + 8u),
                "0x4156b0 G02/G04 primary and secondary source vectors cleared");
        require(arena.get32(kBrain + 0x2au + 44u) == 0u &&
                    arena.get32(kBrain + 0x5au + 44u) == 0u &&
                    arena.get32(kBrain + 0x8au + 44u) == 0u,
                "0x4156b0 G03 all 3 pending deques drained");
        require(arena.get32(kBrain + 0xbau + 4u) == activeHead &&
                    arena.get32(kBrain + 0xbau + 12u) == 0u &&
                    arena.get32(activeHead + 4u) == kNilTask,
                "0x4156b0 G05 active-task RB-tree cleared while preserving sentinel head");
        for (std::uint32_t owner = 0u; owner < 8u; ++owner) {
            const std::uint32_t h = kBrain + 0x11c02u + 48u * owner;
            require(arena.get32(h + 12u) == 0u &&
                        arena.get32(h + 20u) == arena.get32(h + 24u) &&
                        arena.get32(h + 36u) == arena.get32(h + 40u),
                    "0x4156b0 G08 all 8 owner trees and 16 knowledge banks cleared");
        }
        require(arena.get32(kBrain + 0x11da2u) == 0u &&
                    arena.get8(kBrain + 0x11daau) == 1u &&
                    arena.get8(kBrain + 0x12098u) == 1u,
                "0x4156b0 G08 scalar/dirty fields reset");

        // Verify G06 allocation failure pushes NULL onto +0x04 without throwing.
        hooks.allocKind0Fallback = []() { return 0u; };
        arena.set32(kFactoryTbl + 0u, 0u);
        mnm::reconstruction::combat::OwnerBrainTeardown<ResetArena>(arena).reset(kBrain, hooks);
        const std::uint32_t nullBegin = arena.get32(kBrain + 8u);
        const std::uint32_t nullEnd = arena.get32(kBrain + 12u);
        require(nullEnd - nullBegin == 4u && arena.get32(nullBegin) == 0u,
                "0x4156b0 G06 failed Kind-0 allocation must push NULL onto +0x04");
    }
}

void testSpawnScriptedWizard48f930() {
    // GAP-512B-36 (#69 0x0048F930 Effect::SpawnScriptedWizard): exercises G01..G07 T/F arms.
    auto makeBaseInput = []() {
        Pe32ScriptedWizardInput in{};
        in.eventIndex = 2;
        in.scriptEventCount = 5;
        in.regionId = 3;
        in.wizardPrefix = "Celtic";
        in.targetSubX = 7 * 32 + 16;
        in.targetSubY = 9 * 32 + 16;
        in.targetSubZ = 2 * 16;
        in.mapWidthTiles = 32;
        in.mapHeightTiles = 32;
        in.mapDepthTiles = 8;
        in.creatureCount = 64u;
        return in;
    };

    int loadCalls = 0, ownerCalls = 0, spawnCalls = 0, applyCalls = 0;
    std::int32_t appliedSlot = -1, appliedEvent = -1;
    std::string loadedPath;
    auto makeBaseCb = [&]() {
        loadCalls = ownerCalls = spawnCalls = applyCalls = 0;
        appliedSlot = appliedEvent = -1;
        loadedPath.clear();
        Pe32ScriptedWizardCallbacks cb{};
        cb.resolveEventCharacterName = [](std::int32_t idx) -> std::optional<std::string> {
            return idx == 2 ? std::optional<std::string>("Boudica") : std::nullopt;
        };
        cb.readWizardName = [](std::int32_t slot, std::string_view) -> std::string {
            return slot == 4 ? "Boudica" : "OtherWizard";
        };
        cb.loadWizardProfile = [&](std::int32_t, std::string_view path) {
            ++loadCalls;
            loadedPath = std::string(path);
            return true;
        };
        cb.findOwnerByName = [&](std::string_view name) {
            ++ownerCalls;
            return name == "Boudica" ? 1 : -1;
        };
        cb.spawnWizard = [&](std::int32_t, std::int32_t, std::int32_t, std::int32_t) {
            ++spawnCalls;
            return 12;
        };
        cb.applyDeploymentProperties = [&](std::int32_t slot, std::int32_t ev) {
            ++applyCalls;
            appliedSlot = slot;
            appliedEvent = ev;
        };
        return cb;
    };

    // G01: negative, >= count, or null event fails InvalidEventIndex.
    {
        auto in = makeBaseInput();
        auto cb = makeBaseCb();
        in.eventIndex = 5;
        auto rHi = pe32SpawnScriptedWizard(in, cb);
        require(!rHi.spawned && rHi.failure == Pe32ScriptedWizardFailure::InvalidEventIndex &&
                    rHi.slotsProbed == 0u,
                "0x48f930 G01: eventIndex >= scriptEventCount must abort");
        in.eventIndex = -1;
        auto rNeg = pe32SpawnScriptedWizard(in, cb);
        require(!rNeg.spawned && rNeg.failure == Pe32ScriptedWizardFailure::InvalidEventIndex,
                "0x48f930 G01: negative eventIndex must abort");
        in.eventIndex = 1; // resolves to nullopt
        auto rNull = pe32SpawnScriptedWizard(in, cb);
        require(!rNull.spawned && rNull.failure == Pe32ScriptedWizardFailure::InvalidEventIndex,
                "0x48f930 G01: null ScriptEvent pointer must abort");
    }

    // G02 + G03: exhausted slots 1..9 without match fails WizardSlotNotFound (slot == 10).
    {
        auto in = makeBaseInput();
        auto cb = makeBaseCb();
        cb.readWizardName = [](std::int32_t, std::string_view) { return std::string("Nobody"); };
        const auto r = pe32SpawnScriptedWizard(in, cb);
        require(!r.spawned && r.failure == Pe32ScriptedWizardFailure::WizardSlotNotFound &&
                    r.matchedWzdSlot == 10 && r.slotsProbed == 9u && loadCalls == 0,
                "0x48f930 G02/G03: missing wizard name across slots 1..9 must exhaust at slot 10");
    }

    // G04: Wizard::Load failure stops before OwnerTable lookup.
    {
        auto in = makeBaseInput();
        auto cb = makeBaseCb();
        cb.loadWizardProfile = [&](std::int32_t, std::string_view) { ++loadCalls; return false; };
        const auto r = pe32SpawnScriptedWizard(in, cb);
        require(!r.spawned && r.failure == Pe32ScriptedWizardFailure::WizardLoadFailed &&
                    r.matchedWzdSlot == 4 && r.slotsProbed == 4u && loadCalls == 1 && ownerCalls == 0,
                "0x48f930 G04: failed Wizard::Load must abort before OwnerTable lookup");
    }

    // G05: missing owner fails OwnerNotFound before coordinate check / spawn.
    {
        auto in = makeBaseInput();
        auto cb = makeBaseCb();
        cb.findOwnerByName = [&](std::string_view) { ++ownerCalls; return -1; };
        const auto r = pe32SpawnScriptedWizard(in, cb);
        require(!r.spawned && r.failure == Pe32ScriptedWizardFailure::OwnerNotFound &&
                    ownerCalls == 1 && spawnCalls == 0,
                "0x48f930 G05: null OwnerTable entry must abort before Wizard::Spawn");
    }

    // G06: OOB tile Z fails OutOfMapBounds before Wizard::Spawn.
    {
        auto in = makeBaseInput();
        auto cb = makeBaseCb();
        in.targetSubZ = 8 * 16; // tz == 8 >= mapDepth (8)
        const auto r = pe32SpawnScriptedWizard(in, cb);
        require(!r.spawned && r.failure == Pe32ScriptedWizardFailure::OutOfMapBounds &&
                    spawnCalls == 0,
                "0x48f930 G06: target Z >= mapDepth must abort before Wizard::Spawn");
    }

    // G07 (valid slot): full happy path spawns at (7,9,2), clears secondary slot, applies properties.
    {
        auto in = makeBaseInput();
        auto cb = makeBaseCb();
        const auto r = pe32SpawnScriptedWizard(in, cb);
        require(r.spawned && r.failure == Pe32ScriptedWizardFailure::None &&
                    r.matchedWzdSlot == 4 && r.matchedWzdPath == "Celtic34.wzd" &&
                    loadedPath == "Celtic34.wzd" && r.ownerIndex == 1 &&
                    r.spawnTileX == 7 && r.spawnTileY == 9 && r.spawnTileZ == 2 &&
                    r.spawnedCreatureSlot == 12 && r.clearedOwnerSecondarySlot &&
                    r.appliedDeploymentProperties && applyCalls == 1 &&
                    appliedSlot == 12 && appliedEvent == 2,
                "0x48f930 G07: valid spawned slot must clear [owner+0x10] and apply deployment properties");
    }

    // G07 (slot == -1): returns spawned == true but skips ApplyDeploymentProperties.
    {
        auto in = makeBaseInput();
        auto cb = makeBaseCb();
        cb.spawnWizard = [&](std::int32_t, std::int32_t, std::int32_t, std::int32_t) {
            ++spawnCalls;
            return -1;
        };
        const auto r = pe32SpawnScriptedWizard(in, cb);
        require(r.spawned && r.clearedOwnerSecondarySlot &&
                    !r.appliedDeploymentProperties && applyCalls == 0,
                "0x48f930 G07: creature slot -1 must skip ApplyDeploymentProperties and return 1");
    }

    // #11 0x00414180 G06: Brain1::FindChokepointAlongPath toroidal XY seam wrap.
    {
        // Route runs north along x=0 (mapWidth=16, mapHeight=16); perpendicular rays are (-1,0) and (+1,0).
        // When wrapping is enabled, stepping (-1,0) from x=0 wraps to x=15, which is passable,
        // widening the corridor to width 3 (x=15, 0, 1) instead of stopping at x=-1 (width 2).
        const std::vector<Pe32AiGridCell> route{{0, 6, 1}, {0, 5, 1}, {0, 4, 1}};
        auto passable = [](std::int32_t, std::int32_t, std::int32_t,
                           std::int32_t tx, std::int32_t ty, std::int32_t tz) -> bool {
            if (tz != 1 || ty < 0 || ty >= 16)
                return false;
            return tx == 0 || tx == 1 || tx == 15;
        };
        const auto noWrap = pe32AiFindChokepointAlongPath(route, {0, 0, 1}, 2, 8, passable, 0, 0);
        const auto wrapped = pe32AiFindChokepointAlongPath(route, {0, 0, 1}, 2, 8, passable, 16, 16);
        require(noWrap.found && noWrap.corridorWidth == 2 &&
                    wrapped.found && wrapped.corridorWidth == 3,
                "0x004145e5 G06: toroidal wrap must step across x=0 <-> x=15 map seam");
    }
}

} // namespace

int main() try {
    testPe32DoorRules();
    testPe32ScenarioTrapRules();
    testPe32AiUtilityFusion();
    testPe32CreatureProfileScorer();
    testPe32Kind7AndBrain1Aimers();
    testPe32AiWizardLoadoutScorer();
    testPe32SpellbookAiScoring();
    testPe32Brain1StandSearch();
    testPe32ManaReserve();
    testPe32SectionBTotemFinderAndObsGroups();
    testPe32SpyingEyeAndGroupHaste();
    testPe32Group4StrategicTacticalAi();
    testPe32AiMicroRules100B();
    testPe32Priority1AiArmyPopLt100B();
    testPe32Slice1CAiMetricsAndIllusionAsymmetry();
    testPe32WizardStartPos4f09e0();
    testWaveBClusteringDeploymentAndBrainReset();
    testSpawnScriptedWizard48f930();
    std::cout << "pe32-doors-traps-ai-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "pe32-doors-traps-ai-test FAIL: " << e.what() << '\n';
    return 1;
}
