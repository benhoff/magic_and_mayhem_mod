#include "simulation/campaign_progression.hpp"
#include "simulation/scenario_runner.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm::game;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

void testGlobalRegionBijection() {
    require(globalCampaignRegionId(0, 1) == 1u, "Celtic 1 -> global 1");
    require(globalCampaignRegionId(0, 6) == 6u, "Celtic 6 (Misty Marshes) -> global 6");
    require(globalCampaignRegionId(0, 8) == 8u, "Celtic 8 (Joyous Garde) -> global 8");
    require(!globalCampaignRegionId(0, 9).has_value(), "Celtic 9 (exit ship / tutorial) not in 1..36");
    require(globalCampaignRegionId(1, 1) == 9u, "Greek 1 -> global 9");
    require(globalCampaignRegionId(1, 12) == 20u, "Greek 12 (Knossos) -> global 20");
    require(!globalCampaignRegionId(1, 13).has_value(), "Greek 13 entry ship not playable");
    require(globalCampaignRegionId(2, 1) == 21u, "Medieval 1 (Carbonek) -> global 21");
    require(globalCampaignRegionId(2, 9) == 29u, "Medieval 9 (Camelot) -> global 29");
    require(globalCampaignRegionId(2, 14) == 34u, "Medieval 14 (Carleon) -> global 34");
    require(globalCampaignRegionId(2, 16) == 36u, "Medieval 16 (Dinas Emrys) -> global 36");

    for (std::uint32_t g = 1; g <= kTotalCampaignRegions; ++g) {
        const auto loc = localCampaignRegionId(g);
        require(loc.has_value(), "local mapping exists");
        require(globalCampaignRegionId(loc->first, loc->second) == g, "global/local bijection");
    }
    require(!localCampaignRegionId(0).has_value(), "global 0 invalid");
    require(!localCampaignRegionId(37).has_value(), "global 37 invalid");
}

void testFull36RegionWalkthroughAndMnmcampRoundTrip() {
    auto prog = CampaignProgression::startNew();
    require(prog.activeRealmIndex() == 0u, "starts in Celtic");
    require(prog.playerName() == "Cornelius", "starts as Cornelius");
    require(prog.maxMana() == 50 && prog.maxHealth() == 200 && prog.controlLimit() == 15,
            "matches _start.wzd stats");
    require(prog.spellbook().ownedIngredients == std::vector<std::uint32_t>({1, 3, 4}),
            "matches _start.wzd ingredients (Brimstone, Mandrake, Holly)");
    require(prog.spellbook().unlockedSpells == std::vector<std::uint32_t>({1, 14, 71}),
            "matches _start.wzd spells (Brownie, Zombie, Fireball)");

    // Fresh Celtic: only Region 1 (The Forest of Pain) is enterable.
    require(prog.availableRegions(0) == std::vector<std::uint32_t>({1}),
            "fresh Celtic admits only Region 1");
    require(!prog.canEnterRegion(0, 2), "Region 2 locked before conquering Region 1");
    require(!prog.canEnterRegion(1, 1), "Greek locked before conquering Celtic");
    require(!prog.canAdvanceToNextRealm(), "cannot leave Celtic yet");

    // Equip starting Brimstone (1) into Law slot 0, Mandrake (3) into Neutral slot 0, Holly (4) into Chaos slot 0.
    require(prog.equipIngredient(0, 0, 1), "equip Brimstone");
    require(prog.equipIngredient(1, 0, 3), "equip Mandrake");
    require(prog.equipIngredient(2, 0, 4), "equip Holly");
    require(prog.spellbook().shelfIngredients.empty(), "all 3 starting ingredients equipped");
    require(!prog.equipIngredient(0, 1, 1), "slot 1 refused when talisman count is 1");
    require(!prog.equipIngredient(0, 0, 2), "unowned ingredient 2 (Tincal) refused");

    // Defeat in Celtic Region 1: preserves state, does NOT conquer Region 1, allows clean retry.
    const auto defeat = prog.settleMission({0, 1, 1, false, 1001, 0, {}, {}, 0});
    require(defeat.applied && !defeat.firstClear, "defeat recorded cleanly");
    require(!prog.isRegionCompleted(0, 1) && !prog.isRegionOwnedByPlayer(0, 1),
            "defeat does not conquer region");
    require(prog.regionRecord(0, 1).attempts == 1 && prog.regionRecord(0, 1).victories == 0,
            "attempt counter incremented on defeat");

    // Victory in Celtic Region 1 (Forest of Pain: +50 XP, Law +1).
    const auto r1Win = prog.settleMission({0, 1, 1, true, 1002, 50, {}, {}, +1});
    require(r1Win.applied && r1Win.firstClear && !r1Win.realmConquered, "Region 1 conquered");
    require(prog.experience() == 50 && prog.playerAlignmentLabel() == "LAW", "XP and LAW alignment updated");
    require(prog.availableRegions(0) == std::vector<std::uint32_t>({1, 2, 3}),
            "conquering Region 1 unlocks adjacent Regions 2 and 3");

    // Duplicate attemptToken (e.g. cold resume replay) must NOT double-award XP or items.
    const auto dup = prog.settleMission({0, 1, 1, true, 1002, 50, {2}, {19}, +1});
    require(!dup.applied && prog.experience() == 50, "duplicate attemptToken ignored without double reward");

    // Spend XP on wizard upgrades (Mana +5 for 15 XP, Law talisman +1 for 30 XP -> 5 XP left).
    require(prog.upgradeAttribute(WizardAttribute::maxMana) && prog.maxMana() == 55, "upgraded Mana");
    require(prog.upgradeAttribute(WizardAttribute::talismanLaw) && prog.spellbook().talismanCounts[0] == 2,
            "upgraded Law talisman");
    require(!prog.upgradeAttribute(WizardAttribute::maxHealth), "insufficient XP (5 < 15) refused");

    // Conquer remaining Celtic regions 2..8 in valid adjacency order, awarding Tincal (2) in Region 2
    // and Clover (9) in Region 4 (matching CelticScript2 EVENT_40 and CelticScript4 EVENT_43).
    std::uint64_t nextToken = 2000;
    const auto c2 = prog.settleMission({0, 2, 1, true, ++nextToken, 40, {2}, {19}, 0});
    require(c2.applied && c2.newIngredients == std::vector<std::uint32_t>({2}), "Tincal ingredient acquired");
    require(prog.equipIngredient(0, 1, 2), "equip Tincal in newly unlocked Law slot 1");

    for (std::uint32_t localId : {3u, 4u, 5u, 6u, 7u}) {
        std::vector<std::int32_t> items;
        if (localId == 4u)
            items.push_back(9); // Clover
        const auto rec = prog.settleMission({0, localId, 1, true, ++nextToken, 30, items, {}, 0});
        require(rec.applied && rec.firstClear, "Celtic region conquered");
    }
    require(prog.completedGlobalRegions().count(6) == 1,
            "Misty Marshes recorded as global region 6 (matches CelticScript7 RegionComplete=6)");
    require(!prog.canAdvanceToNextRealm(), "cannot advance to Greek before Joyous Garde (8)");

    const auto c8 = prog.settleMission({0, 8, 2, true, ++nextToken, 60, {}, {41}, 0});
    require(c8.applied && c8.realmConquered && !c8.campaignCompleted, "Celtic conquered at Joyous Garde");
    require(prog.canAdvanceToNextRealm() && prog.advanceToNextRealm(), "advanced from Celtic to Greek");
    require(prog.activeRealmIndex() == 1u && prog.playerLocation() == 13u, "arrived on Greek entry ship 13");
    require(prog.availableRegions(1) == std::vector<std::uint32_t>({1}),
            "Greek starts with only Region 1 (Base of Olympus) adjacent to owned ship 13");

    // Cold MNMCAMP v7 binary round-trip mid-campaign (entering Greek), including PE32 rating.
    const auto midBytes = prog.exportBytes();
    require(midBytes.size() > 12 && midBytes[8] == 7, "MNMCAMP v7 emitted after rated victories");
    const auto decodedState = decodeCampaign(midBytes);
    require(decodedState.realm == "Greek" && decodedState.spellbook.has_value() &&
                decodedState.pe32Rating.has_value(),
            "MNMCAMP v7 encodes Greek + spellbook + PE32 rating");
    auto resumed = CampaignProgression::importBytes(midBytes);
    require(resumed.activeRealmIndex() == 1u && resumed.completedRegionCount() == 8u,
            "cold resume preserved 8 completed Celtic regions");
    require(resumed.maxMana() == 55 && resumed.spellbook().talismanCounts[0] == 2,
            "cold resume preserved upgraded stats and talismans");
    require(resumed.spellbook().equippedTalismans.size() == 4u,
            "cold resume preserved 4 equipped talisman ingredients");
    require(resumed.campaignRating().ratingMax == prog.campaignRating().ratingMax &&
                resumed.campaignRating().ratingEarned == prog.campaignRating().ratingEarned &&
                resumed.campaignRating().ratingMax > 0,
            "cold resume preserved exact PE32 campaign rating accumulators");
    require(resumed.exportBytes() == midBytes, "MNMCAMP v7 re-encodes byte-identically");

    // Backward-compatible legacy MNMCAMP v6 import (without pe32Rating) defaults rating cleanly to 0/0.
    {
        auto legacyV6State = decodedState;
        legacyV6State.pe32Rating.reset();
        const auto v6Bytes = encodeCampaign(legacyV6State);
        require(v6Bytes.size() > 12 && v6Bytes[8] == 6, "legacy v6 blob encoded");
        const auto legacyResumed = CampaignProgression::importBytes(v6Bytes);
        require(legacyResumed.campaignRating().ratingMax == 0 &&
                    legacyResumed.campaignRating().ratingEarned == 0 &&
                    legacyResumed.completedRegionCount() == 8u,
                "legacy MNMCAMP v6 import defaults rating to 0/0 while preserving regions");
    }

    // Conquer all 12 Greek regions (1..12 in valid adjacency order including islands Colchis 8 & Knossos 12).
    const std::vector<std::uint32_t> greekOrder = {1, 2, 3, 4, 5, 6, 7, 10, 8, 9, 11, 12};
    for (std::uint32_t localId : greekOrder) {
        require(resumed.canEnterRegion(1, localId), "Greek region reachable via Silhouette+FlagPath graph");
        const auto rec = resumed.settleMission({1, localId, 2, true, ++nextToken, 40, {}, {}, 0});
        require(rec.applied && rec.firstClear, "Greek region conquered");
    }
    require(resumed.isRealmConquered(1) && resumed.canAdvanceToNextRealm() && resumed.advanceToNextRealm(),
            "advanced from Greek (Knossos) to Medieval");
    require(resumed.activeRealmIndex() == 2u && resumed.playerLocation() == 17u,
            "arrived on Medieval entry ship 17");
    require(resumed.completedRegionCount() == 20u, "20 regions completed before Medieval");

    // Before conquering Medieval 9 (Camelot = global 29) and 14 (Carleon = global 34), verify
    // ScenarioRunner sees RegionIncomplete=29 and RegionIncomplete=34!
    {
        ScenarioWorldView view;
        view.completedRegions = resumed.completedGlobalRegions();
        view.playerAlignment = resumed.playerAlignmentLabel();
        require(view.completedRegions.count(29) == 0 && view.completedRegions.count(34) == 0,
                "Camelot (29) and Carleon (34) initially incomplete");
    }

    // Conquer all 16 Medieval regions in valid adjacency order up through Dinas Emrys (16).
    const std::vector<std::uint32_t> medievalOrder = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    for (std::uint32_t localId : medievalOrder) {
        require(resumed.canEnterRegion(2, localId), "Medieval region reachable via Silhouette+FlagPath graph");
        const auto rec = resumed.settleMission({2, localId, 3, true, ++nextToken, 50, {}, {}, 0});
        require(rec.applied && rec.firstClear, "Medieval region conquered");
        if (localId == 16u) {
            require(rec.realmConquered && rec.campaignCompleted, "Dinas Emrys completes campaign!");
        }
    }

    require(resumed.completed() && resumed.completedRegionCount() == kTotalCampaignRegions,
            "all 36 campaign regions conquered and campaign marked complete");
    const auto finalGlobals = resumed.completedGlobalRegions();
    require(finalGlobals.count(6) == 1 && finalGlobals.count(29) == 1 && finalGlobals.count(34) == 1 &&
                finalGlobals.count(36) == 1,
            "all global script milestones 1..36 recorded");

    // Final MNMCAMP v7 roundtrip preserves completed=true, all 36 regions, and PE32 rating.
    const auto finalBytes = resumed.exportBytes();
    const auto finalRestored = CampaignProgression::importBytes(finalBytes);
    require(finalRestored.completed() && finalRestored.completedRegionCount() == 36u &&
                finalRestored.campaignRating().ratingMax == resumed.campaignRating().ratingMax &&
                finalRestored.campaignRating().ratingEarned == resumed.campaignRating().ratingEarned,
            "final campaign completion and PE32 rating preserved across MNMCAMP v7 round-trip");
}

void testRefusals() {
    auto prog = CampaignProgression::startNew();
    // Non-adjacent / locked region settlement must throw.
    bool refusedLocked = false;
    try {
        (void)prog.settleMission({0, 5, 1, true, 1, 10, {}, {}, 0});
    } catch (const std::invalid_argument&) {
        refusedLocked = true;
    }
    require(refusedLocked, "settling unreachable region must throw");

    // Invalid difficulty must throw.
    bool refusedDiff = false;
    try {
        prog.setDifficulty(9);
    } catch (const std::invalid_argument&) {
        refusedDiff = true;
    }
    require(refusedDiff, "invalid difficulty must throw");
}

void testReplayDeltaXpRatingReplacementAndArtifacts() {
    auto prog = CampaignProgression::startNew();

    // First clear of Celtic Region 1 on Initiate (0): 50 / 100 XP, no artifacts yet.
    // Rating: ratingMax = 400, ratingEarned = 50 -> Initiate (50%).
    const auto first = prog.settleMission({0, 1, 0, true, 1, 50, {}, {}, +1, 100});
    require(first.applied && first.firstClear && first.experienceAdded == 50u &&
                first.previousBestExperience == 0u && prog.experience() == 50u,
            "first clear awards full 50 XP");
    require(prog.campaignRating().ratingMax == 400 && prog.campaignRating().ratingEarned == 50 &&
                prog.campaignRatingSummary().formattedLabel == "Rating: Initiate (50%)",
            "first clear sets initial PE32 rating 50/400");

    // Defeat on replay awards 0 XP and preserves best score & rating.
    const auto loss = prog.settleMission({0, 1, 1, false, 2, 0, {120}, {}, 0, 100});
    require(loss.applied && !loss.firstClear && loss.experienceAdded == 0u &&
                prog.experience() == 50u && prog.spellbook().otherInventory.empty(),
            "defeat on replay grants 0 XP and no loot");

    // Replay victory with equal/lower XP on Initiate: 0 delta XP, rating unchanged (no farming!).
    const auto lowerReplay = prog.settleMission({0, 1, 0, true, 3, 40, {}, {}, +1, 100});
    require(lowerReplay.applied && !lowerReplay.firstClear && lowerReplay.experienceAdded == 0u &&
                lowerReplay.previousBestExperience == 50u && prog.experience() == 50u &&
                prog.alignmentBalance() == 1,
            "lower-score replay awards 0 XP and does not farm alignment");
    require(prog.campaignRating().ratingMax == 400 && prog.campaignRating().ratingEarned == 50,
            "lower-score replay does not double-count campaign rating");

    // Replay victory snagging missed XP (100/100) + script ingredient 99 (Tincal = mitem 2) +
    // persistent artifact 26 (Seven League Boots) + quest relic 120 (The Grail) + Door Key 51 (ignored):
    // Awards ONLY delta (100 - 50 = 50 XP), updates ratingEarned 50 -> 100 without inflating ratingMax!
    const auto betterReplay =
        prog.settleMission({0, 1, 0, true, 4, 100, {99, 26, 51, 120}, {}, 0, 100});
    require(betterReplay.applied && !betterReplay.firstClear &&
                betterReplay.experienceAdded == 50u &&
                betterReplay.previousBestExperience == 50u && prog.experience() == 100u,
            "higher-score replay awards exact delta XP (50)");
    require(prog.campaignRating().ratingMax == 400 && prog.campaignRating().ratingEarned == 100 &&
                prog.campaignRatingSummary().formattedLabel == "Rating: Initiate (100%)",
            "higher-score replay replaces rating contribution without double-counting ratingMax");
    require(betterReplay.newIngredients == std::vector<std::uint32_t>({2u}),
            "script ingredient ID 99 normalizes to mitem 2 (Tincal) instead of otherInventory");
    require(betterReplay.newArtifacts == std::vector<std::uint32_t>({26u, 120u}) &&
                prog.spellbook().otherInventory == std::vector<std::uint32_t>({26u, 120u}),
            "persistent artifacts 26 and 120 stored cleanly without Door Key 51 or ingredient 99");

    // Replay victory at Wizard (3) with same 100/100 XP and same artifacts:
    // 0 extra XP (already earned 100/100), rating replaces 100 -> 400 (Wizard 100%), no duplicate artifacts!
    const auto wizardReplay =
        prog.settleMission({0, 1, 3, true, 5, 100, {26, 120}, {}, 0, 100});
    require(wizardReplay.applied && wizardReplay.experienceAdded == 0u && prog.experience() == 100u,
            "Wizard replay with same XP awards 0 extra XP");
    require(prog.regionRecord(0, 1).highestDifficulty == 3u &&
                prog.campaignRating().ratingMax == 400 &&
                prog.campaignRating().ratingEarned == 400 &&
                prog.campaignRatingSummary().formattedLabel == "Rating: Wizard (100%)",
            "Wizard replay upgrades highestDifficulty and replaces rating to Wizard (100%)");
    require(wizardReplay.newArtifacts.empty() &&
                prog.spellbook().otherInventory == std::vector<std::uint32_t>({26u, 120u}),
            "re-acquiring owned persistent artifacts does not duplicate otherInventory");
}

} // namespace

int main() try {
    testGlobalRegionBijection();
    testFull36RegionWalkthroughAndMnmcampRoundTrip();
    testRefusals();
    testReplayDeltaXpRatingReplacementAndArtifacts();
    std::cout << "campaign-progression-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "campaign-progression-test failed: " << error.what() << '\n';
    return 1;
}
