#include "simulation/campaign_playthrough.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace mnm::assets;
using namespace mnm::game;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

ScenarioScript makeSyntheticRegionScript(std::uint32_t globalRegionId,
                                         std::int32_t bossSpecies,
                                         std::optional<std::int32_t> rewardIngredient = std::nullopt,
                                         std::optional<std::int32_t> requireCompletedGlobal = std::nullopt,
                                         std::optional<std::int32_t> requireIncompleteGlobal = std::nullopt,
                                         std::string requireAligned = {}) {
    ScenarioScript script;

    // EVENT_1: Opening deployment of a creature species on tick 1
    {
        ScenarioEvent ev;
        ev.id = 1;
        ev.valid = true;
        ev.type = ScenarioEventType::deployment;
        ev.deployment.deployedCharacter = "Guard_" + std::to_string(globalRegionId);
        ev.deployment.deployedArmy = "Wandering";
        ev.deployment.creatureType = bossSpecies;
        ev.deployment.deploymentLocation = "SpawnBox";
        script.events.push_back(std::move(ev));
    }

    // EVENT_2: Boss death opens exit portal
    {
        ScenarioEvent ev;
        ev.id = 2;
        ev.valid = true;
        ev.type = ScenarioEventType::portal;
        ev.conditions.dependentCharacter = "Boss_" + std::to_string(globalRegionId);
        ev.conditions.dependentCharacterStatus = "DEAD_IN_BATTLE";
        ev.portal.portalPosition = "LOCATION";
        ev.portal.portalLocation = "PortalBox";
        script.events.push_back(std::move(ev));
    }

    // EVENT_3: Experience + optional ingredient reward when portal opens (Complete1 = 2)
    {
        ScenarioEvent ev;
        ev.id = 3;
        ev.valid = true;
        ev.type = ScenarioEventType::experience;
        ev.completeIds.push_back(2);
        ev.experience.experienceCharacter = "Cornelius";
        ev.experience.experiencePoints = 40;
        ev.experience.experienceText = "Cleared region " + std::to_string(globalRegionId);
        ev.conditions.itemGained = rewardIngredient;
        script.events.push_back(std::move(ev));
    }

    // EVENT_4: Optional cross-region RegionComplete / RegionIncomplete branch probe
    if (requireCompletedGlobal || requireIncompleteGlobal) {
        ScenarioEvent ev;
        ev.id = 4;
        ev.valid = true;
        ev.type = ScenarioEventType::dialogue;
        ev.conditions.regionComplete = requireCompletedGlobal;
        ev.conditions.regionIncomplete = requireIncompleteGlobal;
        ev.dialogue.speakingCharacter = "Hermes";
        ev.dialogue.speech = "Cross-region branch fired";
        script.events.push_back(std::move(ev));
    }

    // EVENT_5: Optional alignment probe
    if (!requireAligned.empty()) {
        ScenarioEvent ev;
        ev.id = 5;
        ev.valid = true;
        ev.type = ScenarioEventType::dialogue;
        ev.conditions.isAligned = requireAligned;
        ev.dialogue.speakingCharacter = "Hermes";
        ev.dialogue.speech = "Alignment branch fired";
        script.events.push_back(std::move(ev));
    }

    // EVENT_6: Hard-only (Adept/Wizard, MinimumDifficulty = 2) trap spell observation
    {
        ScenarioEvent ev;
        ev.id = 6;
        ev.valid = true;
        ev.type = ScenarioEventType::trap;
        ev.minimumDifficulty = 2;
        ev.trap.trapTarget = "LOCATION";
        ev.trap.trapTargetLocation = "SpawnBox";
        ev.trap.trapSpell = 71; // Fireball
        script.events.push_back(std::move(ev));
    }

    return script;
}

ScenarioAreaIndex makeStandardAreas() {
    ScenarioAreaIndex areas;
    areas.addArea("SpawnBox", {12, 12, 1}, {16, 16, 1});
    areas.addArea("PortalBox", {24, 24, 1}, {28, 28, 1});
    return areas;
}

void testFull36RegionSyntheticPlaythrough() {
    auto session = CampaignPlaythroughSession::startNew(
        canonicalInstalledCampaignTopology(),
        defaultStartingCorneliusProfile(),
        CampaignDifficulty::adept);

    require(session.activeDifficultyModifiers().level == CampaignDifficulty::adept &&
                session.activeDifficultyModifiers().playerXpMultiplierPct == 150,
            "Adept difficulty starts with 150% XP multiplier");

    // 1. Defeat in Celtic 1 followed by clean retry + victory.
    {
        PlaythroughMissionInput defeatIn;
        defeatIn.realmIndex = 0;
        defeatIn.localRegionId = 1;
        defeatIn.script = makeSyntheticRegionScript(1, 10);
        defeatIn.areas = makeStandardAreas();
        defeatIn.victory = false;
        defeatIn.totalTicks = 20;
        defeatIn.snapshotRoundTripTick = 10;
        const auto rep = session.runMission(defeatIn);
        require(rep.settlement.applied && !rep.settlement.firstClear, "defeat recorded cleanly");
        require(rep.scaledExperienceAwarded == 0u, "defeat awards 0 XP");
        require(rep.scenarioSnapshotVerified && rep.campaignSnapshotVerified,
                "defeat mission verified MNMSCR01 v2 and MNMCAMP v6 round-trips");
        require(!session.progression().isRegionCompleted(0, 1), "region 1 remains unconquered after defeat");
    }

    // Valid adjacency traversal orders for all 36 regions (Celtic 8 + Greek 12 + Medieval 16).
    const std::vector<std::uint32_t> celticOrder = {1, 2, 3, 4, 5, 6, 7, 8};
    const std::vector<std::uint32_t> greekOrder = {1, 2, 3, 4, 5, 6, 7, 10, 8, 9, 11, 12};
    const std::vector<std::uint32_t> medievalOrder = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    const std::array<std::vector<std::uint32_t>, 3> orders = {
        celticOrder, greekOrder, medievalOrder};

    std::size_t totalPortals = 0;
    for (std::uint32_t realmIdx = 0; realmIdx < 3u; ++realmIdx) {
        for (std::uint32_t localId : orders[realmIdx]) {
            const std::uint32_t gid = *globalCampaignRegionId(realmIdx, localId);
            const std::int32_t species = static_cast<std::int32_t>(((gid - 1u) % 23u) + 1u);

            std::optional<std::int32_t> rewardIng;
            if (gid == 2u)
                rewardIng = 2; // Tincal
            else if (gid == 4u)
                rewardIng = 9; // Clover

            std::optional<std::int32_t> reqComplete;
            std::optional<std::int32_t> reqIncomplete;
            std::string reqAligned;
            if (gid == 7u)
                reqComplete = 6; // Celtic 7 checks RegionComplete=6 (Misty Marshes)
            if (gid == 28u)
                reqIncomplete = 29; // Before Camelot (29) is completed
            if (gid == 20u)
                reqAligned = "LAW"; // Greek 12 Knossos checks Law alignment after upgrading Law talisman

            PlaythroughMissionInput in;
            in.realmIndex = realmIdx;
            in.localRegionId = localId;
            in.script = makeSyntheticRegionScript(
                gid, species, rewardIng, reqComplete, reqIncomplete, reqAligned);
            in.areas = makeStandardAreas();
            in.totalTicks = 30;
            in.snapshotRoundTripTick = 12;
            in.victory = true;
            in.autoAdvanceRealmOnConquest = true;
            in.autoEquipAndResearch = true;
            in.maxSpellsToResearch = 1;
            in.verifyCampaignRoundTrip = true;

            // Kill boss at tick 18 (after MNMSCR01 v2 snapshot at tick 12!) to open portal & earn +40 raw XP.
            PlaythroughMissionStep spawnAndKill;
            spawnAndKill.atTick = 18;
            spawnAndKill.actorName = "Boss_" + std::to_string(gid);
            spawnAndKill.ensureActorPresent = true;
            spawnAndKill.setStatus = ScenarioCharacterStatus::deadInBattle;
            in.steps.push_back(spawnAndKill);

            // Activate a timed artifact buff on tick 5 (Gauntlet of Might = 7) to verify ArtifactCatalog.
            PlaythroughMissionStep buff;
            buff.atTick = 5;
            buff.activateArtifactId = 7u;
            buff.activateAsWizard = false;
            in.steps.push_back(buff);

            // Award the 3 campaign quest relics in their canonical regions.
            if (gid == 6u)
                in.extraGainedItems.push_back(120); // Holy Grail in Celtic 6
            if (gid == 16u)
                in.extraGainedItems.push_back(121); // Golden Fleece in Greek 8
            if (gid == 29u)
                in.extraGainedItems.push_back(122); // Emerald Tablet in Medieval 9

            const auto rep = session.runMission(in);
            require(rep.settlement.applied && rep.settlement.firstClear, "synthetic region conquered");
            require(rep.portalsOpened == 1u, "boss death opened scripted portal");
            require(rep.rawScriptExperience == 40 && rep.scaledExperienceAwarded == 60u,
                    "Adept scaled 40 raw XP -> 60 XP");
            require(rep.hasCompletedEvent(6), "Adept difficulty (>= 2) triggered EVENT_6 Fireball trap");
            require(rep.scenarioSnapshotVerified && rep.scenarioSnapshotBytes > 0u,
                    "MNMSCR01 v2 cold round-trip verified");
            require(rep.campaignSnapshotVerified && rep.campaignSnapshotBytes > 0u,
                    "MNMCAMP v6 cold round-trip verified");
            require(rep.artifactsActivated == 1u, "Gauntlet of Might activated");
            require(rep.enemyDifficultyModifiers.meleeDamagePct == 460 &&
                        rep.enemyDifficultyModifiers.incomingDamageDivisor == 4,
                    "Adept enemy melee (115%) * Gauntlet (4x) == 460% with /4 incoming damage");
            if (gid == 7u)
                require(rep.hasCompletedEvent(4), "Celtic 7 RegionComplete=6 fired after Celtic 6");
            if (gid == 28u)
                require(rep.hasCompletedEvent(4), "pre-Camelot RegionIncomplete=29 fired");
            if (gid == 20u)
                require(rep.hasCompletedEvent(5), "Knossos LAW alignment survived cold MNMCAMP v6 round-trip");

            totalPortals += rep.portalsOpened;

            // After Celtic 1 victory, upgrade Law talisman so player becomes LAW-aligned across cold reloads!
            if (gid == 1u) {
                require(session.mutableProgression().upgradeAttribute(WizardAttribute::talismanLaw),
                        "upgraded Law talisman after Celtic 1");
                require(session.verifyColdCampaignRoundTrip(), "post-upgrade MNMCAMP v6 round-trip");
                require(session.progression().playerAlignmentLabel() == "LAW",
                        "Law talisman alignment persisted across cold MNMCAMP v6 reload");
            }
        }
    }

    require(totalPortals == 36u, "all 36 synthetic missions opened portals");
    require(session.progression().completed() &&
                session.progression().completedRegionCount() == kTotalCampaignRegions,
            "all 36 campaign regions conquered and campaign marked complete");

    const auto artSummary = session.artifactSummary();
    require(artSummary.hasGrail && artSummary.hasGoldenFleece && artSummary.hasEmeraldTablet,
            "all 3 campaign relics preserved across 36 MNMCAMP v6 round-trips");

    const auto book = session.grimoireBook();
    require(book.unlockedCount() >= 50u, "Grimoire knowledge grew across chapters 1..7");
    require(session.progression().spellbook().unlockedSpells.size() > 3u,
            "SpellResearch unlocked additional spells beyond starter 3");
}

void testDifficultyXpScalingAndTalismanAlignmentPersistence() {
    const std::array<CampaignDifficulty, 4> diffs = {
        CampaignDifficulty::initiate,
        CampaignDifficulty::apprentice,
        CampaignDifficulty::adept,
        CampaignDifficulty::wizard,
    };
    const std::array<std::uint64_t, 4> expectedScaledXp = {40u, 50u, 60u, 80u};

    for (std::size_t i = 0; i < diffs.size(); ++i) {
        auto session = CampaignPlaythroughSession::startNew(
            canonicalInstalledCampaignTopology(),
            defaultStartingCorneliusProfile(),
            diffs[i]);
        PlaythroughMissionInput in;
        in.realmIndex = 0;
        in.localRegionId = 1;
        in.script = makeSyntheticRegionScript(1, 10);
        in.areas = makeStandardAreas();
        in.totalTicks = 20;
        in.snapshotRoundTripTick = 8;
        PlaythroughMissionStep kill;
        kill.atTick = 12;
        kill.actorName = "Boss_1";
        kill.ensureActorPresent = true;
        kill.setStatus = ScenarioCharacterStatus::deadInBattle;
        in.steps.push_back(kill);

        const auto rep = session.runMission(in);
        require(rep.scaledExperienceAwarded == expectedScaledXp[i],
                "difficulty scaled XP matched tier table");
        const bool expectedHardTrap = static_cast<std::uint32_t>(diffs[i]) >= 2u;
        require(rep.hasCompletedEvent(6) == expectedHardTrap,
                "MinimumDifficulty=2 trap matched difficulty tier");

        // Upgrade Chaos talisman and verify CHAOS alignment survives cold MNMCAMP v6 reload.
        require(session.mutableProgression().upgradeAttribute(WizardAttribute::talismanChaos),
                "upgraded Chaos talisman");
        require(session.verifyColdCampaignRoundTrip(), "MNMCAMP v6 round-trip");
        require(session.progression().playerAlignmentLabel() == "CHAOS",
                "CHAOS talisman alignment survived cold MNMCAMP v6 reload");
    }
}

} // namespace

int main() try {
    testFull36RegionSyntheticPlaythrough();
    testDifficultyXpScalingAndTalismanAlignmentPersistence();
    std::cout << "campaign-playthrough-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "campaign-playthrough-test failed: " << error.what() << '\n';
    return 1;
}
