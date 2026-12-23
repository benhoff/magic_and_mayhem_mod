#pragma once
#include "../../assets/persistence.hpp"
#include "../../assets/wizard.hpp"
#include "../persistence/campaign.hpp"
#include "pe32_progression_rules.hpp"
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace mnm::game {

constexpr std::uint32_t kCelticPlayableRegions = 8;
constexpr std::uint32_t kGreekPlayableRegions = 12;
constexpr std::uint32_t kMedievalPlayableRegions = 16;
constexpr std::uint32_t kTotalCampaignRegions =
    kCelticPlayableRegions + kGreekPlayableRegions + kMedievalPlayableRegions; // 36

// Maps (realmIndex 0..2, localRegionId 1..N) to the campaign script global region ID (1..36):
//   Celtic   1..8  ->  1..8   (e.g. RegionComplete=6 -> Celtic 6 The Misty Marshes)
//   Greek    1..12 ->  9..20
//   Medieval 1..16 -> 21..36  (e.g. RegionIncomplete=29 -> Camelot, 34 -> Carleon)
std::optional<std::uint32_t> globalCampaignRegionId(std::uint32_t realmIndex,
                                                    std::uint32_t localRegionId);
std::optional<std::pair<std::uint32_t, std::uint32_t>> localCampaignRegionId(
    std::uint32_t globalRegionId);

struct RealmRegionTopology {
    std::uint32_t localId = 0; // 1-based region or ship ordinal from RealmView.cfg
    std::optional<std::uint32_t> globalId; // 1..36 for playable battle regions; nullopt for ships
    std::string name;
    std::int32_t initialOwnerWizard = -1; // 0 = player wizard; >0 = enemy wizard; -1 = unowned
    bool isEntryNode = false;
    bool isExitNode = false;
    std::vector<std::uint32_t> adjacentLocalIds;
};

struct RealmTopology {
    std::uint32_t realmIndex = 0; // 0 = Celtic, 1 = Greek, 2 = Medieval
    std::string name;
    std::string nextRealm;
    std::int32_t playerWizard = 0;
    std::uint32_t wizardCount = 0;
    std::uint32_t playableRegionCount = 0;
    std::uint32_t startLocation = 1; // Player wizard's starting local region / entry ship
    std::uint32_t lastRegion = 0;    // RealmView.cfg lastRegion (exit ship or final battle)
    std::uint32_t finalBattleRegion = 0; // Playable battle that conquers the realm (8, 12, 16)
    std::vector<RealmRegionTopology> regions;

    const RealmRegionTopology* findRegion(std::uint32_t localId) const;
};

// Builds a RealmTopology from installed RealmView.cfg, region names, and undirected adjacency
// (derived from silhouette borders + FlagPath endpoints).
RealmTopology buildRealmTopology(
    std::uint32_t realmIndex,
    const assets::RealmConfig& config,
    const std::vector<std::string>& regionNames,
    const std::map<std::uint32_t, std::vector<std::uint32_t>>& adjacency);

// Canonical 3-realm, 36-region campaign topology matching installed RealmView.cfg
// and Silhouette/FlagPath adjacency across Celtic (1..8), Greek (1..12), and Medieval (1..16).
std::array<RealmTopology, 3> canonicalInstalledCampaignTopology();

struct CampaignWizardProfile {
    std::string name = "Cornelius";
    std::int32_t maxMana = 50;
    std::int32_t maxHealth = 200;
    std::int32_t controlLimit = 15;
    std::int32_t magicResistance = 45;
    std::int32_t intelligence = 45;
    std::array<std::uint32_t, 3> talismanCounts{1, 1, 1}; // Law, Neutral, Chaos
    std::vector<std::uint32_t> ownedIngredients;          // 0..20
    std::vector<std::uint32_t> unlockedSpells;            // 0..103
};

CampaignWizardProfile wizardProfileFromDefinition(const assets::WizardDefinition& def);
CampaignWizardProfile defaultStartingCorneliusProfile();

enum class WizardAttribute {
    maxMana,
    maxHealth,
    controlLimit,
    magicResistance,
    intelligence,
    talismanLaw,
    talismanNeutral,
    talismanChaos,
};

struct AttributeUpgradeRule {
    std::uint64_t xpCost = 0;
    std::int32_t increment = 0;
    std::int32_t maximum = 0;
};

enum class UpgradePricingMode : std::uint8_t {
    nativeFlatPolicy = 0,     // Legacy flat XP costs; allows MR & Intelligence
    pe32CharacterScreen = 1,  // Exact Chaos.exe 0x004b5d10 curve; MR & Intelligence unpurchasable
};

AttributeUpgradeRule attributeUpgradeRule(WizardAttribute attr);
std::optional<Pe32CharacterStat> toPe32CharacterStat(WizardAttribute attr);

struct CampaignMissionSettlement {
    std::uint32_t realmIndex = 0;
    std::uint32_t localRegionId = 1;
    std::uint32_t difficulty = 1;
    bool victory = false;
    std::uint64_t attemptToken = 0; // Nonzero token prevents duplicate settlement on replay/resume
    std::uint64_t experienceEarned = 0;
    std::vector<std::int32_t> gainedItems;      // 0..20 spell ingredients, >=21 special items
    std::vector<std::uint32_t> unlockedSpells;  // 0..103
    std::int32_t alignmentDelta = 0;            // >0 Law, <0 Chaos
    // Optional maximum achievable region XP (sum of type-8 events in Chaos.exe 0x0056c700).
    // Kept trailing to preserve positional aggregate initializers; 0 defaults to experienceEarned.
    std::uint64_t maxRegionExperience = 0;
};

struct CampaignSettlementReceipt {
    bool applied = false;          // False if duplicate attemptToken was already settled
    bool firstClear = false;       // True when this victory conquered the region for the first time
    bool realmConquered = false;   // True when realm's final battle region is conquered
    bool campaignCompleted = false;
    std::uint64_t experienceAdded = 0;        // Delta XP actually added (replay awards max(0, score - prevBest))
    std::uint64_t previousBestExperience = 0; // Region's best XP prior to this settlement
    std::vector<std::uint32_t> newIngredients;
    std::vector<std::uint32_t> newArtifacts;  // Newly acquired persistent artifacts/relics (>=21, excl. 97..117)
    std::vector<std::uint32_t> newSpells;
};

struct RegionProgressRecord {
    std::int32_t ownerWizard = -1;
    bool completed = false;
    std::uint32_t victories = 0;
    std::uint32_t attempts = 0;
    std::uint32_t highestDifficulty = 0;
    std::uint64_t bestExperience = 0;
    std::uint64_t bestMaxExperience = 0;
    std::int32_t bestRatingMax = 0;
    std::int32_t bestRatingEarned = 0;
};

// Returns true for persistent campaign artifacts/relics carried in otherInventory (>=21,
// excluding spell ingredients 97..117, chests/keys/scrolls 50..56, and unused slots 57/59/61).
bool isPersistentCampaignArtifactId(std::uint32_t objectId);

// Qt-free, Wine-free native 36-region campaign progression state machine.
// Tracks ownership, adjacency-based region availability, realm transitions
// (Celtic -> Greek -> Medieval -> Dinas Emrys victory), wizard XP/attributes,
// Spellbox talismans/ingredients, alignment, and MNMCAMP v6 cold persistence.
class CampaignProgression {
public:
    static CampaignProgression startNew(
        std::array<RealmTopology, 3> topology = canonicalInstalledCampaignTopology(),
        CampaignWizardProfile starter = defaultStartingCorneliusProfile(),
        std::uint32_t difficulty = 1,
        CampaignIdentity identity = {"native-campaign", "nocd-s7"});

    static CampaignProgression fromCampaignState(
        const CampaignState& state,
        std::array<RealmTopology, 3> topology = canonicalInstalledCampaignTopology());

    static CampaignProgression importBytes(
        const Bytes& bytes,
        std::array<RealmTopology, 3> topology = canonicalInstalledCampaignTopology(),
        const CampaignLimits& limits = {});

    std::uint32_t activeRealmIndex() const { return activeRealm_; }
    const RealmTopology& activeRealm() const { return topology_[activeRealm_]; }
    const RealmTopology& realm(std::uint32_t realmIndex) const;
    std::uint32_t selectedLocalRegion() const { return selectedLocalRegion_; }
    std::uint32_t playerLocation() const { return playerLocation_; }
    std::uint32_t difficulty() const { return difficulty_; }
    void setDifficulty(std::uint32_t difficulty);
    bool completed() const { return campaignCompleted_; }
    std::uint64_t transition() const { return transition_; }

    // Ownership & adjacency admission (mirrors recovered normal-mode Realm View rules).
    bool isRegionOwnedByPlayer(std::uint32_t realmIndex, std::uint32_t localRegionId) const;
    bool isRegionCompleted(std::uint32_t realmIndex, std::uint32_t localRegionId) const;
    bool canEnterRegion(std::uint32_t realmIndex, std::uint32_t localRegionId) const;
    std::vector<std::uint32_t> availableRegions(std::uint32_t realmIndex) const;
    bool selectRegion(std::uint32_t localRegionId);

    // Realm transitions (Celtic -> Greek -> Medieval).
    bool isRealmConquered(std::uint32_t realmIndex) const;
    bool canAdvanceToNextRealm() const;
    bool advanceToNextRealm();
    bool switchRealm(std::uint32_t realmIndex);

    // Battle settlement (victory/defeat/retry, duplicate-reward safe).
    CampaignSettlementReceipt settleMission(const CampaignMissionSettlement& outcome);

    // Feeds directly into ScenarioWorldView::completedRegions & playerAlignment.
    std::set<std::int32_t> completedGlobalRegions() const;
    std::size_t completedRegionCount() const;
    std::int32_t alignmentBalance() const { return alignmentBalance_; }
    std::string playerAlignmentLabel() const;

    // Wizard progression & Spellbox management.
    const std::string& playerName() const { return playerName_; }
    std::uint64_t experience() const { return experience_; }
    std::uint64_t totalExperienceEarned() const { return totalExperienceEarned_; }
    std::uint32_t wizardLevel() const;
    const Pe32CampaignRating& campaignRating() const { return campaignRating_; }
    Pe32CampaignRatingSummary campaignRatingSummary() const { return campaignRating_.evaluate(); }
    void setCampaignRating(Pe32CampaignRating rating) { campaignRating_ = rating; }
    UpgradePricingMode upgradePricingMode() const { return upgradePricingMode_; }
    void setUpgradePricingMode(UpgradePricingMode mode) { upgradePricingMode_ = mode; }
    std::int32_t maxMana() const { return maxMana_; }
    std::int32_t maxHealth() const { return maxHealth_; }
    std::int32_t controlLimit() const { return controlLimit_; }
    std::int32_t magicResistance() const { return magicResistance_; }
    std::int32_t intelligence() const { return intelligence_; }
    const CampaignSpellbookState& spellbook() const { return spellbook_; }
    const RegionProgressRecord& regionRecord(std::uint32_t realmIndex,
                                             std::uint32_t localRegionId) const;
    // Restores per-region best-XP/rating history (e.g. from native JSON sidecar) onto an
    // already-loaded region record without mutating ownership or wizard XP.
    void restoreRegionHistory(std::uint32_t realmIndex,
                              std::uint32_t localRegionId,
                              std::uint32_t victories,
                              std::uint32_t attempts,
                              std::uint32_t highestDifficulty,
                              std::uint64_t bestExperience,
                              std::uint64_t bestMaxExperience = 0,
                              std::int32_t bestRatingMax = 0,
                              std::int32_t bestRatingEarned = 0);

    std::optional<std::uint64_t> attributeUpgradeCost(WizardAttribute attr) const;
    std::optional<std::uint64_t> attributeDowngradeRefund(WizardAttribute attr) const;
    bool canUpgradeAttribute(WizardAttribute attr) const;
    bool upgradeAttribute(WizardAttribute attr);
    bool canDowngradeAttribute(WizardAttribute attr) const;
    bool downgradeAttribute(WizardAttribute attr);
    bool equipIngredient(std::uint32_t alignment, std::uint32_t slot, std::uint32_t ingredientId);
    bool unequipIngredient(std::uint32_t alignment, std::uint32_t slot);

    // Monotonic Grimoire knowledge & Spell Research state transitions (persisted in MNMCAMP v6).
    bool unlockGrimoireFlat(std::uint16_t flatIndex, std::uint8_t minLevel = 1);
    std::uint8_t grimoireLevel(std::uint16_t flatIndex) const;
    std::size_t recordBattleObservations(const std::vector<std::uint32_t>& observedSpecies,
                                         const std::vector<std::uint32_t>& observedSpells,
                                         const std::vector<std::uint32_t>& observedArtifacts);
    bool unlockSpell(std::uint32_t spellId, std::uint64_t xpCost = 0);

    // Lossless MNMCAMP v6 serialization.
    CampaignState toCampaignState() const;
    Bytes exportBytes(const CampaignLimits& limits = {}) const;

private:
    CampaignProgression() = default;
    void validateRealmIndex(std::uint32_t realmIndex) const;
    void syncSpellbookRealmMeta();
    void addOwnedIngredient(std::uint32_t ingredientId);

    CampaignIdentity identity_{"native-campaign", "nocd-s7"};
    std::array<RealmTopology, 3> topology_{};
    std::uint32_t activeRealm_ = 0;
    std::uint32_t unlockedRealmMax_ = 0;
    std::uint32_t selectedLocalRegion_ = 1;
    std::uint32_t playerLocation_ = 1;
    std::uint32_t difficulty_ = 1;
    std::uint64_t transition_ = 0;
    bool campaignCompleted_ = false;

    std::string playerName_ = "Cornelius";
    std::uint64_t experience_ = 0;
    std::uint64_t totalExperienceEarned_ = 0;
    std::int32_t maxMana_ = 50;
    std::int32_t maxHealth_ = 200;
    std::int32_t controlLimit_ = 15;
    std::int32_t magicResistance_ = 45;
    std::int32_t intelligence_ = 45;
    std::int32_t alignmentBalance_ = 0;
    UpgradePricingMode upgradePricingMode_ = UpgradePricingMode::nativeFlatPolicy;
    Pe32CampaignRating campaignRating_{};
    CampaignSpellbookState spellbook_{};

    std::array<std::map<std::uint32_t, RegionProgressRecord>, 3> progress_{};
    std::set<std::uint64_t> settledAttempts_;
    std::optional<CampaignResult> lastResult_;
};

} // namespace mnm::game
