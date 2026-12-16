#pragma once
#include "campaign_progression.hpp"
#include "difficulty_artifacts.hpp"
#include "grimoire_research.hpp"
#include "scenario_runner.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mnm::game {

// Deterministic headless interaction directive executed during a simulated campaign mission.
struct PlaythroughMissionStep {
    std::uint32_t atTick = 1; // 1-based tick before ScenarioRunner::step(world)
    std::string actorName;    // Empty defaults to player's wizard name ("Cornelius")
    bool ensureActorPresent = false;
    std::string spawnArmy;
    bool spawnWizard = true;
    std::int32_t spawnSpeciesId = 0;

    std::string moveToArea;
    std::optional<Point> moveToPoint;
    std::string moveNearActor;
    std::optional<ScenarioCharacterStatus> setStatus;
    std::optional<bool> setDiscovered;
    std::optional<std::int32_t> giveArtefact;
    std::optional<std::pair<std::int32_t, std::string>> dropArtefactAtArea;
    std::optional<std::string> markChangedLocation;
    std::optional<std::string> interfaceCommand;
    std::optional<std::int32_t> selectedCreatureType;
    std::optional<std::uint32_t> activateArtifactId;
    bool activateAsWizard = true;
};

struct PlaythroughMissionInput {
    std::uint32_t realmIndex = 0;
    std::uint32_t localRegionId = 1;
    assets::ScenarioScript script;
    ScenarioAreaIndex areas;
    ScenarioDiplomacyState diplomacy;

    std::uint64_t attemptToken = 0; // 0 auto-assigns a monotonic session token
    std::uint32_t totalTicks = 30;
    std::uint32_t snapshotRoundTripTick = 12; // 0 disables mid-mission MNMSCR01 v2 round-trip
    bool autoCompleteDialogue = true;
    bool victory = true;
    std::int32_t alignmentDelta = 0;
    std::uint64_t bonusBaseExperience = 0;
    std::vector<std::int32_t> extraGainedItems;
    std::vector<std::uint32_t> extraUnlockedSpells;
    std::vector<PlaythroughMissionStep> steps;

    bool autoAdvanceRealmOnConquest = false;
    bool autoEquipAndResearch = false;
    std::size_t maxSpellsToResearch = 2;
    bool verifyCampaignRoundTrip = true;
    // When true, applies exact recovered Chaos.exe (40209ca7) progression rules:
    //   - unscaled spendable XP (only Campaign Rating multiplied by difficulty + 1)
    //   - 0-XP free Portmanteau spell discovery (SpellBox.CPP)
    //   - exact 0x004b5d10 Character Screen upgrade pricing on progression
    bool usePe32ProgressionRules = false;
    // Optional maximum achievable region XP for Campaign Rating (0 defaults to rawPositiveXp).
    std::uint64_t maxRegionBaseExperience = 0;
};

struct MissionPlaythroughReport {
    std::uint32_t realmIndex = 0;
    std::uint32_t localRegionId = 1;
    std::uint32_t globalRegionId = 0;
    std::string regionName;
    CampaignDifficulty difficulty = CampaignDifficulty::apprentice;

    std::uint32_t ticksExecuted = 0;
    std::size_t scriptEventCount = 0;
    std::size_t completedEventCount = 0;
    std::size_t totalActionsFired = 0;
    std::size_t portalsOpened = 0;
    std::vector<std::uint32_t> completedEventIds;
    std::vector<std::uint32_t> firedEventIds;
    std::vector<std::uint32_t> observedSpecies;
    std::vector<std::uint32_t> observedSpells;
    std::vector<std::uint32_t> observedArtifacts;
    std::vector<std::int32_t> scriptGainedItems;

    std::int64_t rawScriptExperience = 0;
    std::uint64_t scaledExperienceAwarded = 0;
    EffectiveUnitModifiers enemyDifficultyModifiers{};
    std::size_t artifactsActivated = 0;
    std::size_t artifactEffectsExpired = 0;

    bool scenarioSnapshotVerified = false;
    std::size_t scenarioSnapshotBytes = 0;
    bool campaignSnapshotVerified = false;
    std::size_t campaignSnapshotBytes = 0;

    CampaignSettlementReceipt settlement{};
    Pe32CampaignRatingSummary campaignRating{};
    std::uint32_t wizardLevel = 1;
    std::vector<std::uint32_t> researchedSpells;
    bool advancedToNextRealm = false;

    bool hasCompletedEvent(std::uint32_t eventId) const;
    bool hasFiredEvent(std::uint32_t eventId) const;
};

// Qt-free, Wine-free end-to-end campaign playthrough orchestrator combining:
//   - CampaignProgression (36-region adjacency, XP, upgrades, alignment, MNMCAMP v6)
//   - ScenarioRunner (real EVT/Script execution, MNMSCR01 v2)
//   - GrimoireKnowledgeBook & SpellResearch (mitems/spells recipe unlocks & observations)
//   - DifficultyModifiers & ArtifactCatalog (objects.cfg buffs, relics, difficulty scaling)
class CampaignPlaythroughSession {
public:
    static CampaignPlaythroughSession startNew(
        std::array<RealmTopology, 3> topology = canonicalInstalledCampaignTopology(),
        CampaignWizardProfile starter = defaultStartingCorneliusProfile(),
        CampaignDifficulty difficulty = CampaignDifficulty::apprentice,
        assets::SpellRecipeCatalog recipes = canonicalInstalledSpellRecipes(),
        ArtifactCatalog artifacts = canonicalInstalledArtifactCatalog(),
        CampaignIdentity identity = {"native-campaign-playthrough", "nocd-s7"});

    static CampaignPlaythroughSession fromProgression(
        CampaignProgression progression,
        assets::SpellRecipeCatalog recipes = canonicalInstalledSpellRecipes(),
        ArtifactCatalog artifacts = canonicalInstalledArtifactCatalog());

    // Runs a single campaign mission end-to-end:
    //   1. Verifies region admission via CampaignProgression::canEnterRegion
    //   2. Boots ScenarioRunner with current completedGlobalRegions + playerAlignmentLabel
    //   3. Executes mission ticks & directives, tracking deployments, portals, species, spells, artifacts
    //   4. Optionally verifies cold MNMSCR01 v2 mid-mission binary round-trip in lockstep
    //   5. Applies DifficultyModifiers XP scaling and settles into CampaignProgression
    //   6. Records Grimoire observations, optionally equips ingredients & researches spells
    //   7. Optionally advances realm and verifies cold MNMCAMP v6 binary round-trip
    MissionPlaythroughReport runMission(const PlaythroughMissionInput& input);

    // Equips any shelf ingredient into the first free talisman slot and unlocks matching recipes.
    bool equipNextAvailableIngredient();

    // Researches up to `maxSpells` currently eligible spells via SpellResearch.
    std::vector<std::uint32_t> researchAffordableSpells(
        std::size_t maxSpells = 4,
        SpellDiscoveryMode discoveryMode = SpellDiscoveryMode::nativeXpResearch);

    // Cold-exports MNMCAMP v6, decodes, re-imports into a fresh CampaignProgression,
    // verifies byte-identical re-export, and adopts the cold-reloaded state.
    bool verifyColdCampaignRoundTrip(std::size_t* outByteSize = nullptr);

    const CampaignProgression& progression() const { return progression_; }
    CampaignProgression& mutableProgression() { return progression_; }
    const assets::SpellRecipeCatalog& recipes() const { return recipes_; }
    const ArtifactCatalog& artifacts() const { return artifacts_; }
    const std::vector<MissionPlaythroughReport>& history() const { return history_; }

    GrimoireKnowledgeBook grimoireBook() const;
    CampaignArtifactSummary artifactSummary() const;
    DifficultyModifiers activeDifficultyModifiers() const;

private:
    CampaignPlaythroughSession(CampaignProgression progression,
                               assets::SpellRecipeCatalog recipes,
                               ArtifactCatalog artifacts);

    CampaignProgression progression_;
    assets::SpellRecipeCatalog recipes_;
    ArtifactCatalog artifacts_;
    std::uint64_t nextAttemptToken_ = 1;
    std::vector<MissionPlaythroughReport> history_;
};

} // namespace mnm::game
