#include "../game/simulation/campaign_playthrough.hpp"
#include "../game/simulation/campaign_progression.hpp"
#include "../game/simulation/difficulty_artifacts.hpp"
#include "../game/simulation/grimoire_research.hpp"
#include "../game/simulation/pe32_progression_rules.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace mnm::game;

namespace {

#define CHECK(expr)                                                                            \
    do {                                                                                       \
        if (!(expr)) {                                                                         \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " << #expr << "\n";  \
            std::abort();                                                                      \
        }                                                                                      \
    } while (false)

void testExactSignedDivTrunc() {
    CHECK(pe32DivTrunc(199, 100) == 1);
    CHECK(pe32DivTrunc(-199, 100) == -1);
    CHECK(pe32DivTrunc(199, -100) == -1);
    CHECK(pe32DivTrunc(-199, -100) == 1);
    CHECK(pe32DivTrunc(-55 * 50, 100) == -27);
    CHECK(pe32DivTrunc(5 * 50, 100) == 2);

    bool threw = false;
    try {
        (void)pe32DivTrunc(10, 0);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

void testDifficultyWizardStatScalingAndAirandomness() {
    const Pe32WizardStats base{200, 100, 20, 50, 50, 40};

    // Player (DifficultyModifier == 0) never scales on any difficulty.
    for (std::uint32_t d = 0; d <= 3u; ++d) {
        CHECK(applyPe32DifficultyStats(base, d, 0) == base);
    }

    // Multiplayer / non-campaign (gameMode != 0) bypasses scaling even for enemy +100.
    CHECK(applyPe32DifficultyStats(base, 3u, 100, /*gameMode=*/2) == base);
    CHECK(applyPe32DifficultyStats(base, 3u, -50, /*gameMode=*/3) == base);

    // Enemy (+100) on Wizard (3): +55% H, +50% M, +20% C, +50% MR, +50% Int, +100% Combat.
    const Pe32WizardStats enemyWiz = applyPe32WizardDifficulty(base, CampaignDifficulty::wizard, 100);
    CHECK(enemyWiz == (Pe32WizardStats{310, 150, 24, 75, 75, 80}));

    // Enemy (+100) on Initiate (0): -5% H, -25% M, -25% C, -20% MR, -20% Int, -50% Combat.
    const Pe32WizardStats enemyInit =
        applyPe32WizardDifficulty(base, CampaignDifficulty::initiate, 100);
    CHECK(enemyInit == (Pe32WizardStats{190, 75, 15, 40, 40, 20}));

    // Enemy (+100) on Apprentice (1): 0% delta across all 6 stats.
    CHECK(applyPe32WizardDifficulty(base, CampaignDifficulty::apprentice, 100) == base);

    // Allied AI wizard (-50) on Wizard (3): -27% H, -25% M, -10% C, -25% MR, -25% Int, -50% Combat.
    // Note: 50 + trunc(50 * -25 / 100) = 50 + trunc(-1250 / 100) = 50 - 12 = 38.
    const Pe32WizardStats allyWiz = applyPe32WizardDifficulty(base, CampaignDifficulty::wizard, -50);
    CHECK(allyWiz == (Pe32WizardStats{146, 75, 18, 38, 38, 20}));

    // Allied AI wizard (-50) on Initiate (0): +2% H, +12% M, +12% C, +10% MR, +10% Int, +25% Combat.
    const Pe32WizardStats allyInit =
        applyPe32WizardDifficulty(base, CampaignDifficulty::initiate, -50);
    CHECK(allyInit == (Pe32WizardStats{204, 112, 22, 55, 55, 50}));

    // AIRandomness = {60, 15, 0, 0} and (prng & 0x7fffffff) % 100 < threshold.
    CHECK(pe32DifficultyAiRandomnessPct(CampaignDifficulty::initiate) == 60);
    CHECK(pe32DifficultyAiRandomnessPct(CampaignDifficulty::apprentice) == 15);
    CHECK(pe32DifficultyAiRandomnessPct(CampaignDifficulty::adept) == 0);
    CHECK(pe32DifficultyAiRandomnessPct(CampaignDifficulty::wizard) == 0);

    CHECK(pe32ShouldUseRandomAiDecision(59u, 0u));
    CHECK(!pe32ShouldUseRandomAiDecision(60u, 0u));
    CHECK(pe32ShouldUseRandomAiDecision(0x8000000eu, 1u));  // bit 31 masked -> 14 < 15
    CHECK(!pe32ShouldUseRandomAiDecision(0x8000000fu, 1u)); // bit 31 masked -> 15 >= 15
    CHECK(!pe32ShouldUseRandomAiDecision(0u, 2u));
    CHECK(!pe32ShouldUseRandomAiDecision(0u, 3u));

    // Scenario difficulty inclusive gates (-1 unbounded).
    CHECK(pe32ScenarioDifficultyAllows(0u, -1, -1));
    CHECK(pe32ScenarioDifficultyAllows(2u, 1, 2));
    CHECK(!pe32ScenarioDifficultyAllows(3u, 1, 2));
    CHECK(!pe32ScenarioDifficultyAllows(0u, 1, -1));

    // Spendable XP is unscaled in PE32 (unlike native policy scaleExperienceReward).
    CHECK(pe32SpendableExperienceReward(100u) == 100u);
    CHECK(scaleExperienceReward(100u, CampaignDifficulty::wizard) == 200u);
}

void testChaosCfgIniParsers() {
    const std::string ini = R"(
[DIFFICULTY]
HealthModify0=-10 ; comment
HealthModify3=60
AIRandomness0=75
[MANA_SYSTEM]
ManaGeneration=25
ManaRecoveryDelay=20
ManaRecovery=2
HealthReduction=0
LordBooster=60
KingBooster=120 ; clamped to 100 per Chaos.exe 0x004e5c8b
[WIZARD_LEVEL]
SPUpgradeLevel=3, 7, 12, 18, 25
)";
    const auto diff = parsePe32DifficultyTableFromChaosCfg(ini);
    CHECK(diff.healthModify[0] == -10);
    CHECK(diff.healthModify[1] == 0);  // canonical fallback
    CHECK(diff.healthModify[3] == 60);
    CHECK(diff.aiRandomness[0] == 75);

    const auto mana = parsePe32ManaSystemRulesFromChaosCfg(ini);
    CHECK(mana.manaGeneration == 25);
    CHECK(mana.manaRecoveryDelay == 20);
    CHECK(mana.manaRecovery == 2);
    CHECK(mana.lordBooster == 60);
    CHECK(mana.kingBooster == 100); // clamped [1, 100]
    CHECK((mana.spUpgradeLevels == std::array<std::int32_t, 5>{3, 7, 12, 18, 25}));
}

void testCampaignRatingFourTiers() {
    Pe32CampaignRating empty;
    const auto zeroEval = empty.evaluate();
    CHECK(zeroEval.tierIndex == 0u);
    CHECK(std::string(zeroEval.tierName) == "Initiate");
    CHECK(zeroEval.percent == 0);
    CHECK(zeroEval.formattedLabel == "Rating: Initiate (0%)");

    const char* expectedNames[4] = {"Initiate", "Apprentice", "Adept", "Wizard"};
    for (std::uint32_t d = 0; d <= 3u; ++d) {
        Pe32CampaignRating r;
        r.recordVictory(100, 100, d);
        CHECK(r.ratingMax == 400);
        CHECK(r.ratingEarned == static_cast<std::int32_t>((d + 1u) * 100u));
        const auto s = r.evaluate();
        CHECK(s.tierIndex == d);
        CHECK(std::string(s.tierName) == expectedNames[d]);
        CHECK(s.percent == 100);
        CHECK(s.formattedLabel == std::string("Rating: ") + expectedNames[d] + " (100%)");
    }

    // Mixed campaign: 100/100 Apprentice (200/400) + 50/100 Wizard (200/400) -> 400/800 (Apprentice 100%).
    Pe32CampaignRating mixed;
    mixed.recordVictory(100, 100, 1u);
    mixed.recordVictory(100, 50, 3u);
    CHECK(mixed.ratingMax == 800);
    CHECK(mixed.ratingEarned == 400);
    CHECK(mixed.evaluate().formattedLabel == "Rating: Apprentice (100%)");

    // Crossing above 2*quarter enters Adept with denominator 3*quarter = 600: trunc(401*100/600) = 66%.
    Pe32CampaignRating adept{800, 401};
    const auto adeptSummary = adept.evaluate();
    CHECK(adeptSummary.tierIndex == 2u);
    CHECK(adeptSummary.percent == 66);
    CHECK(adeptSummary.formattedLabel == "Rating: Adept (66%)");
}

void testCharacterScreenUpgradePricingAndProgressionIntegration() {
    // Exact 0x004b5d10 prices for starting Cornelius stats.
    CHECK(pe32CharacterUpgradePrice(50, canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat::mana), true) == 11);
    CHECK(pe32CharacterUpgradePrice(55, canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat::mana), false) == 11);
    CHECK(pe32CharacterUpgradePrice(200, canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat::health), true) == 11);
    CHECK(pe32CharacterUpgradePrice(15, canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat::controlLimit), true) == 18);
    CHECK(pe32CharacterUpgradePrice(1, canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat::talismanLaw), true) == 64);
    CHECK(pe32CharacterUpgradePrice(6, canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat::talismanChaos), true) == 254);

    // Wire into CampaignProgression in pe32CharacterScreen mode.
    auto prog = CampaignProgression::startNew(
        canonicalInstalledCampaignTopology(), defaultStartingCorneliusProfile(), /*difficulty=*/2u);
    CHECK(prog.upgradePricingMode() == UpgradePricingMode::nativeFlatPolicy);
    prog.setUpgradePricingMode(UpgradePricingMode::pe32CharacterScreen);

    // Give Cornelius 100 XP via first Celtic victory (difficulty 2 Adept, 100/100 XP -> Adept 100%).
    CampaignMissionSettlement win;
    win.realmIndex = 0u;
    win.localRegionId = 1u;
    win.difficulty = 2u;
    win.victory = true;
    win.attemptToken = 1u;
    win.experienceEarned = 100u;
    win.maxRegionExperience = 100u;
    const auto receipt = prog.settleMission(win);
    CHECK(receipt.applied);
    CHECK(prog.campaignRatingSummary().formattedLabel == "Rating: Adept (100%)");
    CHECK(prog.wizardLevel() == 1u);

    // Magic Resistance and Intelligence are NOT purchasable on the original Character Screen.
    CHECK(!prog.attributeUpgradeCost(WizardAttribute::magicResistance).has_value());
    CHECK(!prog.attributeUpgradeCost(WizardAttribute::intelligence).has_value());
    CHECK(!prog.canUpgradeAttribute(WizardAttribute::magicResistance));
    CHECK(!prog.upgradeAttribute(WizardAttribute::intelligence));

    // Exact non-linear prices: Mana 50 -> 55 costs 11 XP, Control 15 -> 16 costs 18 XP, Law 1 -> 2 costs 64 XP.
    CHECK(prog.attributeUpgradeCost(WizardAttribute::maxMana) == std::optional<std::uint64_t>(11u));
    CHECK(prog.attributeUpgradeCost(WizardAttribute::controlLimit) == std::optional<std::uint64_t>(18u));
    CHECK(prog.attributeUpgradeCost(WizardAttribute::talismanLaw) == std::optional<std::uint64_t>(64u));

    CHECK(prog.upgradeAttribute(WizardAttribute::maxMana));
    CHECK(prog.maxMana() == 55);
    CHECK(prog.experience() == 89u);
    // Next Mana step (55 -> 60, index 12): trunc((12 * 0.6)^1.3) = trunc(7.2^1.3) = 13 XP.
    CHECK(prog.attributeUpgradeCost(WizardAttribute::maxMana) == std::optional<std::uint64_t>(13u));

    // Downgrade refunds exact 11 XP (symmetric with increase).
    CHECK(prog.attributeDowngradeRefund(WizardAttribute::maxMana) == std::optional<std::uint64_t>(11u));
    CHECK(prog.downgradeAttribute(WizardAttribute::maxMana));
    CHECK(prog.maxMana() == 50);
    CHECK(prog.experience() == 100u);

    // Buy Law Talisman 1 -> 2 for 64 XP (36 XP left); cannot buy 2 -> 3 (trunc((3 * 22)^1.1) = 100 XP).
    CHECK(prog.upgradeAttribute(WizardAttribute::talismanLaw));
    CHECK(prog.spellbook().talismanCounts[0] == 2u);
    CHECK(prog.experience() == 36u);
    CHECK(prog.attributeUpgradeCost(WizardAttribute::talismanLaw) == std::optional<std::uint64_t>(100u));
    CHECK(!prog.canUpgradeAttribute(WizardAttribute::talismanLaw));
}

void testFreePortmanteauSpellDiscovery() {
    auto prog = CampaignProgression::startNew();
    const auto recipes = canonicalInstalledSpellRecipes();
    CHECK(prog.experience() == 0u);

    // Starting Cornelius owns Brimstone (1), Mandrake (3), Holly (4) and 1 Law/Neutral/Chaos talisman.
    // Under nativeXpResearch with 0 XP, research is blocked; under pe32FreePortmanteau it is FREE (0 XP)!
    const std::uint32_t brimstoneLaw = recipes.ingredients[1].spells[0];
    CHECK(brimstoneLaw > 0u);
    CHECK(!canResearchSpell(prog, brimstoneLaw, recipes, SpellDiscoveryMode::nativeXpResearch));
    CHECK(canResearchSpell(prog, brimstoneLaw, recipes, SpellDiscoveryMode::pe32FreePortmanteau));

    const auto cands =
        listSpellResearchCandidates(prog, recipes, SpellDiscoveryMode::pe32FreePortmanteau);
    bool sawZeroCostEligible = false;
    for (const auto& c : cands) {
        CHECK(c.xpCost == 0u);
        if (c.spellId == brimstoneLaw && c.canResearch)
            sawZeroCostEligible = true;
    }
    CHECK(sawZeroCostEligible);

    const auto rec = discoverPortmanteauSpell(prog, /*ingredientId=*/1u, /*alignment=*/0u, recipes);
    CHECK(rec.researched);
    CHECK(rec.spellId == brimstoneLaw);
    CHECK(rec.xpSpent == 0u);
    CHECK(prog.experience() == 0u);
    // Duplicate discovery refuses cleanly.
    CHECK(!discoverPortmanteauSpell(prog, 1u, 0u, recipes).researched);
}

void testWizardLevelsRankBoostersAndDeathManaRefund() {
    CHECK(pe32WizardLevelForRegions(0u) == 1u);
    CHECK(pe32WizardLevelForRegions(3u) == 1u);
    CHECK(pe32WizardLevelForRegions(4u) == 2u);
    CHECK(pe32WizardLevelForRegions(8u) == 3u);
    CHECK(pe32WizardLevelForRegions(14u) == 4u);
    CHECK(pe32WizardLevelForRegions(20u) == 5u);
    CHECK(pe32WizardLevelForRegions(28u) == 6u);
    CHECK(pe32WizardLevelForRegions(36u) == 6u);

    CHECK(pe32ApplyCreatureRankBooster(100, 0u) == 100);
    CHECK(pe32ApplyCreatureRankBooster(100, 1u) == 150); // Lord +50%
    CHECK(pe32ApplyCreatureRankBooster(100, 2u) == 200); // King +100%
    CHECK(pe32ApplyCreatureRankBooster(45, 1u) == 67);   // trunc(45*50/100) = 22

    CHECK(pe32DeathManaRefundWhole(25) == 5);
    CHECK(pe32DeathManaRefundFp8(25) == (5 << 8));
    CHECK(pe32DeathManaRefundWhole(19) == 3);
    CHECK(pe32DeathManaRefundFp8(19) == (3 << 8));
    CHECK(pe32DeathManaRefundFp8(0) == 0);
}

void testPlaythroughSessionPe32ModeEndToEnd() {
    auto session = CampaignPlaythroughSession::startNew(
        canonicalInstalledCampaignTopology(),
        defaultStartingCorneliusProfile(),
        CampaignDifficulty::wizard);

    PlaythroughMissionInput in;
    in.realmIndex = 0u;
    in.localRegionId = 1u;
    in.totalTicks = 5u;
    in.snapshotRoundTripTick = 0u;
    in.victory = true;
    in.bonusBaseExperience = 100u;
    in.maxRegionBaseExperience = 100u;
    in.autoEquipAndResearch = true;
    in.maxSpellsToResearch = 3u;
    in.usePe32ProgressionRules = true;
    in.verifyCampaignRoundTrip = true;

    const auto rep = session.runMission(in);
    // Spendable XP is unscaled (100 XP even on Wizard), NOT 200 XP!
    CHECK(rep.scaledExperienceAwarded == 100u);
    CHECK(rep.settlement.experienceAdded == 100u);
    // Campaign Rating uses (difficulty + 1) = 4x -> Wizard (100%)!
    CHECK(rep.campaignRating.formattedLabel == "Rating: Wizard (100%)");
    CHECK(rep.wizardLevel == 1u);
    // Free Portmanteau discovery spent 0 XP so all 100 XP remains after discovering 3 spells!
    CHECK(!rep.researchedSpells.empty());
    CHECK(session.progression().experience() == 100u);
    CHECK(session.progression().upgradePricingMode() == UpgradePricingMode::pe32CharacterScreen);
    CHECK(session.progression().campaignRatingSummary().formattedLabel == "Rating: Wizard (100%)");
}

void testBatch7WizardPoolVoiceQueueAndSlotsLt100B() {
    // 1. 0x00505b40 & 0x00505b80 voice <-> species 4-way switches
    CHECK(pe32WizardVoiceToSpecies(0u) == 0u);
    CHECK(pe32WizardVoiceToSpecies(1u) == 24u);
    CHECK(pe32WizardVoiceToSpecies(2u) == 25u);
    CHECK(pe32WizardVoiceToSpecies(3u) == 26u);
    CHECK(pe32WizardVoiceToSpecies(9u) == 9u);
    CHECK(pe32WizardSpeciesToVoice(0u) == 0u);
    CHECK(pe32WizardSpeciesToVoice(24u) == 1u);
    CHECK(pe32WizardSpeciesToVoice(25u) == 2u);
    CHECK(pe32WizardSpeciesToVoice(26u) == 3u);
    CHECK(pe32WizardSpeciesToVoice(5u) == 5u);
    CHECK(pe32WizardSpeciesToVoice(27u) == 27u);

    // 2. 0x005755d0 reset + 0x00590bd0 25-slot AddKnownItem
    Pe32WizardSpellSlotsDefaults defaults{};
    pe32ResetWizardSpellSlotsDefaults(defaults);
    CHECK(defaults.talismanAssign[0] == -1 && defaults.talismanAssign[62] == -1);
    CHECK(defaults.knownItems[0] == -1 && defaults.knownItems[24] == -1);
    CHECK(defaults.alignmentCounts[0] == 0 && defaults.alignmentCounts[2] == 0);
    CHECK(pe32WizardAddKnownItem25(defaults.knownItems, 15));
    CHECK(defaults.knownItems[0] == 15 && defaults.knownItems[1] == -1);
    CHECK(pe32WizardAddKnownItem25(defaults.knownItems, 15)); // dedup
    CHECK(defaults.knownItems[1] == -1);
    for (std::int32_t i = 1; i < 25; ++i)
        CHECK(pe32WizardAddKnownItem25(defaults.knownItems, 100 + i));
    CHECK(!pe32WizardAddKnownItem25(defaults.knownItems, 999));

    // 3. 0x00593ba0 / 0x00593ff0 / 0x00594050 / 0x00594200 / 0x00594230 / 0x00594260 WizardPool scans
    std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity> pool{};
    CHECK(pe32WizardPoolFindFirstFree(pool) == 0);
    pool[0] = {true, true, "Cornelius", 2, 10};
    pool[1] = {true, false, "Cornelius", 2, 11};
    pool[2] = {true, true, "Lucifer", 3, 12};
    CHECK(pe32WizardPoolFindFirstFree(pool) == 3);
    CHECK(pe32WizardPoolFindAliveByName(pool, "Cornelius") == std::optional<std::size_t>{1u});
    CHECK(pe32WizardPoolFindAnyByName(pool, "Cornelius") == std::optional<std::size_t>{0u});
    CHECK(!pe32WizardPoolFindAliveByName(pool, "Lucifer").has_value());
    CHECK(pe32WizardPoolFindAnyByName(pool, "Lucifer") == std::optional<std::size_t>{2u});
    CHECK(pe32WizardPoolCountActiveByField38(pool, 2) == 2);
    CHECK(pe32WizardPoolCountActiveFlag08ByField38(pool, 2) == 1);
    CHECK(pe32WizardPoolFindActiveById88(pool, 12) == std::optional<std::size_t>{2u});
    CHECK(!pe32WizardPoolFindActiveById88(pool, -1).has_value());

    // 4. 0x004c1d40 / 0x004c1d70 / 0x004c1d80 / 0x004c1e10 WorldObjQueue (32 x 16 B)
    Pe32WorldObjQueue q{};
    Pe32WorldObjQueueEntry out{};
    CHECK(!q.peekFirst(out));
    for (std::uint32_t i = 0u; i < 32u; ++i) {
        const Pe32WorldObjQueueEntry item{i, i + 1u, i + 2u, i + 3u};
        CHECK(q.push(item));
    }
    const Pe32WorldObjQueueEntry overflowItem{99u, 0u, 0u, 0u};
    CHECK(!q.push(overflowItem));
    const Pe32WorldObjQueueEntry expectedFirst{0u, 1u, 2u, 3u};
    CHECK(q.peekFirst(out) && out == expectedFirst && q.cursor == 1);
    q.clear();
    CHECK(q.count == 0 && q.cursor == 0);
}

void testQuickBattleMitemsSampler() {
    // GAP-512B-19: exact 0x00574c70 spell-ID clamp, 0x00574f50 SelectionWeight clamp [0, 100],
    // and 0x005751b0 weighted without-replacement sampler.
    CHECK(pe32ClampMitemSpellId(-1) == 92u);
    CHECK(pe32ClampMitemSpellId(0) == 0u);
    CHECK(pe32ClampMitemSpellId(91) == 91u);
    CHECK(pe32ClampMitemSpellId(92) == 92u);
    CHECK(pe32ClampMitemSpellId(150) == 92u);

    CHECK(pe32ClampMitemSelectionWeight(-5) == 0);
    CHECK(pe32ClampMitemSelectionWeight(0) == 0);
    CHECK(pe32ClampMitemSelectionWeight(40) == 40);
    CHECK(pe32ClampMitemSelectionWeight(100) == 100);
    CHECK(pe32ClampMitemSelectionWeight(150) == 100);
    CHECK(pe32ClampMitemSelectionWeight(200) == 100);

    auto table = canonicalPe32QuickBattleMitemTable();
    std::int32_t clampedSum = 0;
    for (const auto& entry : table)
        clampedSum += pe32ClampMitemSelectionWeight(entry.selectionWeight);
    CHECK(clampedSum == 1490);

    // Clamp requestedCount to [0, 21] and verify without-replacement distinct draws.
    std::uint32_t rng = 0x12345678u;
    auto nextRng = [&rng]() -> std::uint32_t {
        rng = rng * 1664525u + 1013904223u;
        return rng;
    };
    const auto all21 = pe32SampleQuickBattleMagicItems(table, 99, 1000u, nextRng);
    CHECK(all21.clampedCount == 21);
    CHECK(all21.eligibleCount == 21);
    CHECK(all21.eligibleTotalWeight == 1490);
    CHECK(all21.pickedIds.size() == 21u);
    {
        auto sorted = all21.pickedIds;
        std::sort(sorted.begin(), sorted.end());
        for (std::uint32_t i = 0u; i < 21u; ++i)
            CHECK(sorted[i] == i);
    }

    // Negative/zero requestedCount -> 0 picks.
    CHECK(pe32SampleQuickBattleMagicItems(table, -3, 1000u, nextRng).pickedIds.empty());
    CHECK(pe32SampleQuickBattleMagicItems(table, 0, 1000u, nextRng).pickedIds.empty());

    // Mana-limit filter (0x0057529c..0x005752d5): any spell > manaLimit excludes item;
    // weight <= 0 also excludes item.
    table[0].selectionWeight = 0;
    table[1].spellManaCosts = {10u, 80u, 20u}; // Neutral 80 > 50 -> excluded
    table[2].spellManaCosts = {50u, 50u, 50u}; // All <= 50 -> eligible
    const auto filtered = pe32SampleQuickBattleMagicItems(table, 21, 50u, nextRng);
    CHECK(filtered.eligibleCount == 19);
    CHECK(filtered.pickedIds.size() == 19u);
    CHECK(std::find(filtered.pickedIds.begin(), filtered.pickedIds.end(), 0u) ==
          filtered.pickedIds.end());
    CHECK(std::find(filtered.pickedIds.begin(), filtered.pickedIds.end(), 1u) ==
          filtered.pickedIds.end());
    CHECK(std::find(filtered.pickedIds.begin(), filtered.pickedIds.end(), 2u) !=
          filtered.pickedIds.end());

    // Deterministic roll selection: roll 0 selects first eligible item (item 2),
    // second roll 0 selects next remaining item (item 3).
    const auto det = pe32SampleQuickBattleMagicItems(table, 2, 50u, []() { return 0u; });
    CHECK(det.pickedIds.size() == 2u && det.pickedIds[0] == 2u && det.pickedIds[1] == 3u);
}

} // namespace

int main() {
    testExactSignedDivTrunc();
    testDifficultyWizardStatScalingAndAirandomness();
    testChaosCfgIniParsers();
    testCampaignRatingFourTiers();
    testCharacterScreenUpgradePricingAndProgressionIntegration();
    testFreePortmanteauSpellDiscovery();
    testWizardLevelsRankBoostersAndDeathManaRefund();
    testPlaythroughSessionPe32ModeEndToEnd();
    testBatch7WizardPoolVoiceQueueAndSlotsLt100B();
    testQuickBattleMitemsSampler();

    // Exact 0x0046bcb0 World::AutoHarvestRegionRewards (4 passes).
    {
        Pe32AutoHarvestInput absent{};
        absent.localPlayerWizardPresent = false;
        absent.worldObjects.push_back({100, {1, 2, 3, 4}});
        const auto emptyRes = pe32AutoHarvestRegionRewards(absent);
        CHECK(emptyRes.xpRewards.empty() && emptyRes.itemGrants.empty());

        Pe32AutoHarvestInput in{};
        in.localPlayerWizardPresent = true;
        in.difficulty = 2u; // Hard
        in.localPlayerCreatureId = 0;
        in.lookupObjectSpecData = [](std::int32_t id) {
            return std::array<std::int32_t, 4>{id * 10, 1, 2, 3};
        };
        // Pass 1: EXPERIENCE events
        in.events.push_back({8, 0, 1, 3, 250, "Win bonus", 105, {}, {-1, -1, -1}, -1}); // eligible -> itemGained=8
        in.events.push_back({8, 2, -1, -1, 999, "Completed", -1, {}, {-1, -1, -1}, -1}); // state==2 skipped
        in.events.push_back({8, 0, 3, 3, 500, "Too hard", -1, {}, {-1, -1, -1}, -1}); // diff<min skipped
        // Pass 1: DEPLOYMENT events (character 3-slot vs standalone)
        in.events.push_back({3, 0, -1, 2, 0, {}, -1, "Goblin", {5, 19, 42}, 99}); // 5(food) & 19(sprite) skipped, 42 granted
        in.events.push_back({3, 0, 0, 2, 0, {}, -1, "", {-1, -1, -1}, 54}); // scroll 54 skipped
        in.events.push_back({3, 0, 0, 2, 0, {}, -1, "", {-1, -1, -1}, 70}); // standalone 70 granted
        // Pass 2 & Pass 4: world objects
        in.worldObjects.push_back({98, {7, 8, 9, 10}});   // Pass 2 relic (>=97, notify=true), skipped in Pass 4
        in.worldObjects.push_back({50, {45, 0, 0, 0}});   // Pass 2 chest payload 45 (notify=true), chest skipped in Pass 4
        in.worldObjects.push_back({50, {55, 0, 0, 0}});   // Pass 2 chest payload scroll 55 skipped
        in.worldObjects.push_back({61, {1, 0, 0, 0}});    // PoP (61) skipped in Pass 4
        in.worldObjects.push_back({40, {11, 12, 13, 14}}); // Pass 4 ground artefact (notify=false)
        // Pass 3: creature inventories
        in.creatures.push_back({0, true, true, true, {{88, {1, 0, 0, 0}, true}}}); // player self skipped
        in.creatures.push_back({1, true, false, true, {{88, {1, 0, 0, 0}, true}}}); // dead skipped
        in.creatures.push_back({2, true, true, true, {{6, {0, 0, 0, 0}, true}, {77, {9, 9, 9, 9}, false}, {78, {5, 6, 7, 8}, true}}}); // only active 78 granted

        const auto res = pe32AutoHarvestRegionRewards(in);
        CHECK(res.xpRewards.size() == 1u && res.xpRewards[0].xpAmount == 250 &&
              res.xpRewards[0].itemGainedId == 8);
        CHECK(res.itemGrants.size() == 6u);
        CHECK(res.itemGrants[0].objectId == 42 && res.itemGrants[0].pass == 1u && res.itemGrants[0].notify &&
              res.itemGrants[1].objectId == 70 && res.itemGrants[1].pass == 1u && res.itemGrants[1].notify &&
              res.itemGrants[2].objectId == 98 && res.itemGrants[2].pass == 2u && res.itemGrants[2].notify &&
              res.itemGrants[3].objectId == 45 && res.itemGrants[3].pass == 2u && res.itemGrants[3].notify &&
              res.itemGrants[4].objectId == 78 && res.itemGrants[4].pass == 3u && res.itemGrants[4].notify &&
              res.itemGrants[5].objectId == 40 && res.itemGrants[5].pass == 4u && !res.itemGrants[5].notify);
    }

    // Exact 0x00550e10 RealmView::ApplyBattleOutcome.
    {
        // Victory: eliminate stationary matching-affiliation rival, transfer regions, unlock adjacent Grimoire entries capped at 20.
        Pe32RealmBattleOutcomeState st{};
        st.realmIndex = 2;
        st.battleOutcome = 1; // victory
        st.winnerWizardIndex = 0;
        st.wizards = {
            {true, false, 1, false, 0, 0},  // 0: winner (self skipped)
            {true, false, 1, false, 1, 1},  // 1: eligible stationary matching affiliation -> eliminated
            {true, true, 1, false, 2, 2},   // 2: moving -> spared
            {true, false, 2, false, 3, 3},  // 3: different affiliation -> spared
        };
        st.regionOwners.assign(25u, 0);
        st.regionOwners[0] = 1; // owned by rival 1 -> transfers to 0
        st.regionOwners[1] = 2; // owned by spared rival 2 -> unchanged
        st.regionAdjacency.assign(25u, std::vector<bool>(25u, false));
        for (std::size_t j = 1u; j < 25u; ++j)
            st.regionAdjacency[0][j] = true; // 24 adjacent regions -> 24 discovered, popupQueue capped at 20!

        const auto rWin = pe32ApplyRealmBattleOutcome(st);
        CHECK(rWin.victory && st.lastWinnerGlobal == 0);
        CHECK(rWin.eliminatedWizards.size() == 1u && rWin.eliminatedWizards[0] == 1 &&
              !st.wizards[1].eligible && st.wizards[2].eligible && st.wizards[3].eligible);
        CHECK(rWin.transferredRegions.size() == 1u && rWin.transferredRegions[0] == 0 &&
              st.regionOwners[0] == 0 && st.regionOwners[1] == 2);
        CHECK(rWin.newlyUnlockedGrimoireEntries.size() == 24u &&
              st.grimoire.popupQueue.size() == kPe32GrimoirePopupQueueCap);

        // Non-victory: Celtic critical wizard defeat latches [0x659e3f]=1 and clears [0x659e50]=0.
        Pe32RealmBattleOutcomeState stCeltic{};
        stCeltic.realmIndex = kPe32RealmCelticIndex;
        stCeltic.battleOutcome = 0;
        stCeltic.winnerWizardIndex = 0;
        stCeltic.wizards = {{true, false, 1, true, 3, 5}};
        const auto rCeltic = pe32ApplyRealmBattleOutcome(stCeltic);
        CHECK(!rCeltic.victory && rCeltic.latchedCelticDefeat &&
              stCeltic.celticCriticalDefeatLatched && !stCeltic.realmSessionActive);

        // Non-victory: non-Celtic restores prior destination.
        Pe32RealmBattleOutcomeState stRollback{};
        stRollback.realmIndex = 2;
        stRollback.battleOutcome = 0;
        stRollback.winnerWizardIndex = 0;
        stRollback.wizards = {{true, false, 1, true, 3, 5}};
        const auto rBack = pe32ApplyRealmBattleOutcome(stRollback);
        CHECK(!rBack.victory && !rBack.latchedCelticDefeat && rBack.restoredPriorDestination &&
              rBack.restoredDestinationRegion == 3 && stRollback.wizards[0].currentDestination == 3 &&
              stRollback.lastWinnerGlobal == 0);
    }

    // Exact 0x004ea5a0 (#005) SaveSystem::WriteNamedSave .sav envelope codec.
    {
        CHECK(pe32BuildNamedSavePath("MySave") == "Save\\MySave.sav");

        Pe32NamedSaveEnvelope env{};
        env.metadata[0] = 0x41u;
        env.metadata[511] = 0x5au;
        env.wizardPayload = {1u, 2u, 3u, 4u};
        env.realmPayload = {5u, 6u};
        env.grimoirePayload = {7u, 8u, 9u};
        env.globalBlock[0] = 0x11u;
        env.scriptPayload = {10u, 11u};
        env.ratingMax = 1000;
        env.ratingEarned = 750;
        env.hasBattleWorld = false;

        // Overwrite guard: fileAlreadyExists && !allowOverwrite -> statusCode == 2
        const auto blocked = pe32EncodeNamedSaveEnvelope(env, true, false);
        CHECK(blocked.statusCode == 2 && blocked.encodedBytes.empty());

        // Without battle world -> tag 0x00, header round-trips with version 0x14
        const auto noBattle = pe32EncodeNamedSaveEnvelope(env, false, false);
        CHECK(noBattle.statusCode == 1 && noBattle.totalBytes == noBattle.encodedBytes.size());
        std::uint32_t ver = 0u, totalSize = 0u;
        CHECK(pe32DecodeNamedSaveEnvelopeHeader(noBattle.encodedBytes, ver, totalSize));
        CHECK(ver == kPe32NamedSaveVersion && totalSize == noBattle.totalBytes);
        // Last 4 bytes are battle tag 0x00000000
        const std::size_t nbLen = noBattle.encodedBytes.size();
        CHECK(noBattle.encodedBytes[nbLen - 4] == 0u && noBattle.encodedBytes[nbLen - 1] == 0u);

        // With battle world -> tag 0x17 + 0x18 battle header + battleWorldPayload
        env.hasBattleWorld = true;
        env.battleHeader[0] = 0x99u;
        env.battleWorldPayload = {0xdeu, 0xadu, 0xbeu, 0xefu};
        const auto withBattle = pe32EncodeNamedSaveEnvelope(env, true, true);
        CHECK(withBattle.statusCode == 1 && withBattle.totalBytes == withBattle.encodedBytes.size());
        CHECK(withBattle.totalBytes == nbLen + kPe32NamedSaveBattleHeaderBytes + 4u);
        CHECK(pe32DecodeNamedSaveEnvelopeHeader(withBattle.encodedBytes, ver, totalSize));
        CHECK(ver == kPe32NamedSaveVersion && totalSize == withBattle.totalBytes);
        // Tag dword right before battleHeader + 4-byte payload is 0x17
        const std::size_t tagOff = withBattle.totalBytes - kPe32NamedSaveBattleHeaderBytes - 4u - 4u;
        CHECK(withBattle.encodedBytes[tagOff] == kPe32NamedSaveBattlePresentTag);
    }

    std::cout << "pe32-progression-rules-test: ALL PASSED\n";
    return 0;
}
