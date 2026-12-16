#include "../game/simulation/ai_decision_profile.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using namespace mnm::assets;
using namespace mnm::game;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

bool nearEq(double a, double b, double eps = 1e-9) {
    return std::abs(a - b) <= eps;
}

// 1. Canonical 58-curve ai.cfg table + buildAiDecisionProfile + clamping + cadence scaling.
void testCanonicalCurvesAndDifficultyCadence() {
    const auto p = canonicalInstalledAiDecisionProfile(CampaignDifficulty::apprentice);
    require(p.populatedCurveCount() == 58u,
            "canonical ai.cfg profile must embed all 58 populated (threshold, scale) pairs");

    // Spot-check exact installed CFG/Encrypted/ai.cfg values using PE32 0x0040EA00
    // rational hyperbolic normalization: (value - center) / (spread + |value - center|).
    require(nearEq(p.normalize("OG_NCREATURES", 2.0), 0.0), "OG_NCREATURES at threshold must be 0");
    require(nearEq(p.normalize("og_ncreatures", 4.0), 2.0 / 3.0),
            "OG_NCREATURES at 4 must be (4-2)/(1+2) = 2/3");
    require(nearEq(p.normalize("EG_AVERAGE_MAXSPEED", 550.0), -0.5),
            "EG_AVERAGE_MAXSPEED at 550 must be (550-800)/(250+250) = -0.5");
    require(nearEq(p.normalize("WA_WIZARD_DANGER", 500.0), 0.5),
            "WA_WIZARD_DANGER at 500 must be (500-125)/(375+375) = +0.5");
    require(nearEq(p.normalize("SC_CHANCE", 50.0), -0.5),
            "SC_CHANCE at 50 must be (50-75)/(25+25) = -0.5");
    require(nearEq(p.normalize("SC_MANA_REMAINING", 60.0), 1.0 / 3.0),
            "SC_MANA_REMAINING at 60 must be (60-50)/(20+10) = +1/3");
    require(nearEq(p.normalize("OG_MANA_INCOME", 99.0, 0.25), 0.25),
            "blank/missing key must return clamped fallback");

    // Verify buildAiDecisionProfile ingests AiDecisionCatalog cleanly and ignores blank/zero-scale.
    AiDecisionCatalog cat;
    cat.parameters["og_ncreatures"] = {"OG_NCREATURES", 4, 2};
    cat.parameters["og_mana_income"] = {"OG_MANA_INCOME", std::nullopt, std::nullopt};
    cat.parameters["bad_zero_scale"] = {"BAD_ZERO_SCALE", 10, 0};
    const auto built = buildAiDecisionProfile(cat, CampaignDifficulty::wizard);
    require(built.populatedCurveCount() == 1u,
            "buildAiDecisionProfile should skip blank and zero-scale entries");
    require(nearEq(built.normalize("OG_NCREATURES", 5.0), 1.0 / 3.0),
            "custom AiDecisionCatalog hyperbolic curve normalization mismatch");
    require(built.pe32Slots.hasSlot(1u) && nearEq(built.pe32Slots.center[1u], 4.0f) &&
                nearEq(built.pe32Slots.spread[1u], 2.0f),
            "buildAiDecisionProfile did not populate pe32Slots[1]");

    // Effective cadence ticks decrease monotonically as difficulty rises (Initiate -> Wizard).
    const auto pInit = canonicalInstalledAiDecisionProfile(CampaignDifficulty::initiate);
    const auto pApp = canonicalInstalledAiDecisionProfile(CampaignDifficulty::apprentice);
    const auto pAdept = canonicalInstalledAiDecisionProfile(CampaignDifficulty::adept);
    const auto pWiz = canonicalInstalledAiDecisionProfile(CampaignDifficulty::wizard);
    require(pInit.effectiveCadenceTicks(20u) > pApp.effectiveCadenceTicks(20u) &&
                pApp.effectiveCadenceTicks(20u) > pAdept.effectiveCadenceTicks(20u) &&
                pAdept.effectiveCadenceTicks(20u) >= pWiz.effectiveCadenceTicks(20u),
            "AI cadence ticks must tighten monotonically with CampaignDifficulty");
    require(pWiz.effectiveCadenceTicks(0u) == 1u, "zero base cadence must clamp to >= 1 tick");
}

// 2. Group-vs-group engagement stance, anti-undead bonus, illusion discount, danger & difficulty.
void testGroupEngagementEvaluator() {
    const auto pApp = canonicalInstalledAiDecisionProfile(CampaignDifficulty::apprentice);

    AiGroupSnapshot strong;
    strong.creatures = 5;
    strong.averageHealth = 35;
    strong.averageMaxSpeed = 950;
    strong.generalHthStrength = 3200;
    strong.specificHthStrength = 3200;
    strong.generalLrcStrength = 1200;
    strong.specificLrcStrength = 1200;
    strong.averageMagicResistance = 50;
    strong.averageHthDuration = 30;
    strong.averageLrcDuration = 15;
    strong.flierCount = 2;
    strong.averageBravery = 50;
    strong.averageDanger = 50;

    AiGroupSnapshot weak;
    weak.creatures = 1;
    weak.averageHealth = 10;
    weak.averageMaxSpeed = 500;
    weak.generalHthStrength = 800;
    weak.specificHthStrength = 800;
    weak.generalLrcStrength = 200;
    weak.specificLrcStrength = 200;
    weak.averageMagicResistance = 0;
    weak.averageHthDuration = 10;
    weak.averageLrcDuration = 5;
    weak.averageBravery = 10;

    const auto winEval = evaluateGroupEngagement(pApp, strong, weak);
    require(winEval.stance == AiEngagementStance::overwhelmingAttack &&
                winEval.forceAdvantage > 0.5,
            "strong vs weak should evaluate to overwhelmingAttack");

    const auto loseEval = evaluateGroupEngagement(pApp, weak, strong);
    require(loseEval.stance == AiEngagementStance::retreat && loseEval.forceAdvantage < -0.5,
            "weak vs strong should evaluate to retreat");

    // Equal groups -> cautiousSkirmish on Apprentice, higher forceAdvantage on Wizard than Initiate.
    const auto evenApp = evaluateGroupEngagement(pApp, strong, strong);
    require(evenApp.stance == AiEngagementStance::cautiousSkirmish &&
                nearEq(evenApp.forceAdvantage, 0.0, 1e-6),
            "equal groups at low danger on Apprentice should be neutral cautiousSkirmish");
    const auto pInit = canonicalInstalledAiDecisionProfile(CampaignDifficulty::initiate);
    const auto pWiz = canonicalInstalledAiDecisionProfile(CampaignDifficulty::wizard);
    const auto evenInit = evaluateGroupEngagement(pInit, strong, strong);
    const auto evenWiz = evaluateGroupEngagement(pWiz, strong, strong);
    require(evenWiz.forceAdvantage > evenApp.forceAdvantage &&
                evenApp.forceAdvantage > evenInit.forceAdvantage,
            "Wizard difficulty must bias engagement advantage higher than Apprentice and Initiate");

    // High OG_AVERAGE_DANGER penalizes engagement and can push equal fight into defensive/retreat.
    auto endangered = strong;
    endangered.averageDanger = 600.0;
    const auto dangerEval = evaluateGroupEngagement(pApp, endangered, strong);
    require(dangerEval.dangerPenalty > 0.14 && dangerEval.forceAdvantage < evenApp.forceAdvantage,
            "high OG_AVERAGE_DANGER must penalize engagement advantage");

    // Anti-undead bonus activates against undead enemies, and illusions discount own strength.
    auto undeadFoe = strong;
    undeadFoe.undeadCount = 3;
    auto holyOwn = strong;
    holyOwn.antiUndeadStrength = 2500;
    const auto vsUndead = evaluateGroupEngagement(pApp, holyOwn, undeadFoe);
    require(vsUndead.forceAdvantage > evenApp.forceAdvantage,
            "anti-undead strength must boost engagement against undead group");

    auto illusionOwn = strong;
    illusionOwn.percentIllusions = 80.0;
    const auto illEval = evaluateGroupEngagement(pApp, illusionOwn, strong);
    require(illEval.ownStrength < evenApp.ownStrength,
            "high OG_PERCENT_ILLUSIONS must discount own group strength");
}

// 3. WA_* strategic priorities + Training.cfg PoP / Mana Sprite / Wandering adjustments.
void testStrategicPrioritiesAndTrainingTuning() {
    // A. Critically wounded & threatened wizard prioritizes retreating.
    {
        const auto profile = canonicalInstalledAiDecisionProfile(CampaignDifficulty::apprentice);
        AiWizardArmySnapshot crisis;
        crisis.creatures = 6;
        crisis.defenders = 1;
        crisis.wizardHealth = 12;
        crisis.wizardMaxHealth = 100;
        crisis.wizardDanger = 480;
        crisis.averageDanger = 350;
        const auto rep = evaluateStrategicPriorities(profile, crisis);
        require(rep.topDirective == AiStrategicDirective::retreatWizard &&
                    rep.retreatWizardPriority > rep.attackPriority,
                "endangered low-HP wizard must prioritize retreatWizard");
    }

    // B. Mana-rich wizard with empty army & free summon slots prioritizes summoning.
    {
        const auto profile = canonicalInstalledAiDecisionProfile(CampaignDifficulty::apprentice);
        AiWizardArmySnapshot summonReady;
        summonReady.creatures = 1;
        summonReady.scouts = 5;
        summonReady.defenders = 1;
        summonReady.mana = 140;
        summonReady.maxMana = 140;
        summonReady.wizardHealth = 100;
        summonReady.wizardMaxHealth = 100;
        summonReady.wizardDanger = 0;
        summonReady.summonSlotsFree = 4;
        const auto rep = evaluateStrategicPriorities(profile, summonReady);
        require(rep.topDirective == AiStrategicDirective::summon && rep.summonPriority > 0.7,
                "mana-rich low-creature wizard with free slots must prioritize summon");
    }

    // C. Training.cfg high MaxRegionofPower & MaxManaSprites boost PoP & item collection priorities.
    {
        SkirmishTuningOverrides richMap;
        richMap.maxRegionOfPower = 8;
        richMap.maxManaSprites = 12;
        richMap.manaSpriteRegenRate = 1000;
        richMap.maxWanderingCreatures = 100;

        const auto baseProfile = canonicalInstalledAiDecisionProfile(CampaignDifficulty::apprentice);
        const auto tunedProfile =
            canonicalInstalledAiDecisionProfile(CampaignDifficulty::apprentice, richMap);

        AiWizardArmySnapshot midGame;
        midGame.creatures = 8;
        midGame.scouts = 5;
        midGame.attackers = 3;
        midGame.defenders = 3;
        midGame.mana = 45;
        midGame.maxMana = 120;
        midGame.manaGain = -5;
        midGame.wizardHealth = 95;
        midGame.wizardMaxHealth = 100;
        midGame.wizardDanger = 20;
        midGame.controlledPowerPoints = 1;
        midGame.totalPowerPoints = 5;
        midGame.availableMapItems = 3;

        const auto baseRep = evaluateStrategicPriorities(baseProfile, midGame);
        const auto tunedRep = evaluateStrategicPriorities(tunedProfile, midGame);
        require(tunedRep.capturePowerPointPriority > baseRep.capturePowerPointPriority,
                "Training.cfg MaxRegionofPower must boost capturePowerPointPriority");
        require(tunedRep.collectManaItemsPriority > baseRep.collectManaItemsPriority,
                "Training.cfg MaxManaSprites/Regen must boost collectManaItemsPriority");
        require(tunedRep.defendWizardPriority > baseRep.defendWizardPriority,
                "Training.cfg high MaxWanderingCreatures must raise defendWizard caution");
    }
}

// 4. SC_* spell cast scoring, survival urgency, admissibility refusals, and tie-breaking.
void testSpellCastScoringAndSelection() {
    const auto profile = canonicalInstalledAiDecisionProfile(CampaignDifficulty::apprentice);

    AiWizardArmySnapshot healthyArmy;
    healthyArmy.creatures = 10;
    healthyArmy.wizardHealth = 95;
    healthyArmy.wizardMaxHealth = 100;
    healthyArmy.wizardDanger = 0;
    healthyArmy.summonSlotsFree = 2;

    // Unaffordable and zero-chance spells are rejected.
    AiSpellCastCandidate unaffordable{73u, -5.0, 5.0, 20.0, 6.0, 45.0, 90.0, false, false};
    AiSpellCastCandidate zeroChance{71u, 60.0, 0.0, 15.0, 6.0, 50.0, 0.0, false, false};
    require(!evaluateSpellCast(profile, unaffordable, healthyArmy).admissible,
            "negative remaining mana cast must be inadmissible");
    require(!evaluateSpellCast(profile, zeroChance, healthyArmy).admissible,
            "zero-chance cast must be inadmissible");

    // High-impact reliable spell beats low-chance expensive spell.
    AiSpellCastCandidate magicSphere{73u, 80.0, 4.0, 12.0, 7.0, 45.0, 95.0, false, false};
    AiSpellCastCandidate riskyBlast{88u, 20.0, 25.0, 40.0, 4.0, 30.0, 35.0, false, false};
    AiSpellCastCandidate cureSelf{41u, 85.0, 4.0, 10.0, 5.0, 25.0, 100.0, true, false};

    const auto bestHealthy =
        selectBestSpellCast(profile, {unaffordable, zeroChance, riskyBlast, magicSphere, cureSelf},
                            healthyArmy);
    require(bestHealthy.has_value() && bestHealthy->spellId == 73u,
            "healthy wizard should pick high-impact Magic Sphere (73)");

    // Critical wizard must prioritize defensive Cure (41).
    AiWizardArmySnapshot dyingArmy = healthyArmy;
    dyingArmy.wizardHealth = 8;
    dyingArmy.wizardDanger = 480;
    const auto bestDying =
        selectBestSpellCast(profile, {magicSphere, cureSelf}, dyingArmy);
    require(bestDying.has_value() && bestDying->spellId == 41u && bestDying->urgencyBonus > 0.5,
            "critical wizard must prioritize defensive Cure (41)");

    // Exact PE32 >200 range refusal, Möbius prior boost, and personality bias.
    AiSpellCastCandidate tooFar = magicSphere;
    tooFar.rangeUsed = 201.0;
    require(!evaluateSpellCast(profile, tooFar, healthyArmy).admissible,
            "rangeUsed > 200 must be refused per PE32 0x0040EC86");
    auto boosted = magicSphere;
    boosted.spellPriorP = 2.5;
    boosted.personalityPreferencePct = 120;
    const auto baseEval = evaluateSpellCast(profile, magicSphere, healthyArmy);
    const auto boostEval = evaluateSpellCast(profile, boosted, healthyArmy);
    require(boostEval.totalScore > baseEval.totalScore,
            "higher Möbius prior and personality preference must increase spell score");
    require(nearEq(profile.applyPe32PersonalityBias(0.5, 100), 0.5) &&
                nearEq(profile.applyPe32PersonalityBias(0.0, 50), -0.5),
            "profile.applyPe32PersonalityBias mismatch");

    // Exact score tie deterministically selects smaller spellId.
    AiSpellCastCandidate tieA{25u, 60.0, 10.0, 15.0, 5.0, 25.0, 80.0, false, false};
    AiSpellCastCandidate tieB{12u, 60.0, 10.0, 15.0, 5.0, 25.0, 80.0, false, false};
    const auto bestTie = selectBestSpellCast(profile, {tieA, tieB}, healthyArmy);
    require(bestTie.has_value() && bestTie->spellId == 12u,
            "exact tie must deterministically choose lower spellId");
}

// 5. Full 58-feature normalized vector bounds and deterministic ordering.
void testNormalizedFeatureVector() {
    const auto profile = canonicalInstalledAiDecisionProfile(CampaignDifficulty::adept);
    AiGroupSnapshot og{};
    og.creatures = 4;
    og.averageHealth = 30;
    og.averageDanger = 100;
    AiGroupSnapshot eg{};
    eg.creatures = 2;
    eg.averageHealth = 15;
    AiWizardArmySnapshot wa{};
    wa.creatures = 9;
    wa.mana = 120;
    wa.wizardHealth = 80;
    AiSpellCastCandidate sc{73u, 70.0, 6.0, 15.0, 6.0, 35.0, 90.0, false, false};

    const auto vecA = extractNormalizedFeatureVector(profile, og, eg, wa, sc);
    const auto vecB = extractNormalizedFeatureVector(profile, og, eg, wa, sc);
    require(vecA.size() == 58u && vecB.size() == 58u,
            "normalized feature vector must contain all 58 populated ai.cfg keys");
    for (std::size_t i = 0; i < vecA.size(); ++i) {
        require(vecA[i].key == vecB[i].key && nearEq(vecA[i].value, vecB[i].value),
                "feature vector extraction must be deterministic");
        require(vecA[i].value >= -1.0 && vecA[i].value <= 1.0,
                "every normalized feature value must stay within [-1.0, 1.0]");
        if (i > 0)
            require(vecA[i - 1].key < vecA[i].key, "feature keys must be strictly sorted");
    }
}

} // namespace

int main() try {
    testCanonicalCurvesAndDifficultyCadence();
    testGroupEngagementEvaluator();
    testStrategicPrioritiesAndTrainingTuning();
    testSpellCastScoringAndSelection();
    testNormalizedFeatureVector();
    std::cout << "ai-decision-profile-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "ai-decision-profile-test FAIL: " << e.what() << '\n';
    return 1;
}
