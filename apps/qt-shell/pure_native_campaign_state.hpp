#pragma once

#pragma push_macro("slots")
#undef slots
#include "../../assets/save_world.hpp"
#include "../../game/persistence/save_library.hpp"
#include "../../game/simulation/campaign_progression.hpp"
#include "../../game/simulation/grimoire_research.hpp"
#include "../../game/simulation/pe32_progression_rules.hpp"
#pragma pop_macro("slots")
#include <QDateTime>
#include <QPoint>
#include <QString>
#include <QVector>
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace mnm::shell {

struct PureNativeScenario;

struct CampaignRegionRecord {
  int realmIndex = 0; // 0 = Celtic, 1 = Greek, 2 = Medieval
  int regionNumber = 1;
  QString id;          // e.g. "celtic-region-1"
  QString name;        // Installed RealmViewer region name
  QPoint flagPosition; // Legacy preview FlagPath position
  QPoint flagAnchor;   // Authentic FP header flagpole anchor
  std::array<QPoint, 4> wizardSlots{};
  int initialOwnerWizard = 1;
  int initialFlagSequence = 1;
  int initialWizardIcon = 3;
  bool isShipNode = false;
  int shipTargetRealm = -1;
  std::vector<std::uint32_t> scriptIngredients;
  bool scriptIngredientsKnown = false;
  std::vector<std::uint32_t> scriptArtifacts;
  bool scriptArtifactsKnown = false;
  std::uint32_t scriptMaxExperience = 0;
  bool scriptMaxExperienceKnown = false;
  std::string scenarioId; // Resolved playable PureNativeScenario::id
};

struct CompletedRegionStats {
  std::uint32_t bestExperience = 0;
  std::uint32_t maxExperience = 0;
  int highestDifficulty = 0; // 0..3
  std::uint32_t victories = 0;
  std::uint32_t attempts = 0;
  std::int32_t bestRatingMax = 0;
  std::int32_t bestRatingEarned = 0;
  std::vector<std::uint32_t> collectedIngredients;
  std::vector<std::uint32_t> collectedArtifacts;
};

struct CampaignTalismanAssignment {
  QString talismanId;
  QString itemId;
  QString spellId;
  int alignment = 0; // 0 = Law, 1 = Neutral, 2 = Chaos
};

struct CampaignSpellboxIngredientSpec {
  const char *id = "";
  const char *name = "";
  unsigned mitemId = 0;
  int artIndex = 0;
  std::array<unsigned, 3> spellIds{}; // [0]=Law, [1]=Neutral, [2]=Chaos
  std::array<const char *, 3> spellNames{};
  std::array<int, 3> spellArt{};
};

const std::vector<CampaignSpellboxIngredientSpec> &campaignSpellboxCatalog();
const CampaignSpellboxIngredientSpec *findCampaignSpellboxIngredient(const QString &itemId);
const CampaignSpellboxIngredientSpec *findCampaignSpellboxIngredientByMitemId(unsigned mitemId);

struct CampaignResolvedSpellboxLoadout {
  unsigned startingMana = 50;
  unsigned maxHealth = 200;
  unsigned controlLimit = 15;
  std::array<unsigned, 3> talismans{1u, 1u, 1u};
  std::vector<unsigned> summonRoster;
  std::vector<unsigned> grantIngredients;
  std::vector<unsigned> extraSpells;
  std::array<int, 63> talismanAssignments{};
};

struct CampaignMissionLoot {
  bool exitedViaPortal = false;
  std::uint32_t scriptedExperience = 0;
  std::uint32_t maxScriptedExperience = 0;
  std::vector<std::uint32_t> awardedIngredients;
  std::vector<std::int32_t> gainedItems;
  std::set<std::string> permanentlyDeadCharacters;
  std::set<std::int32_t> activeScriptFlags;
  std::vector<std::uint32_t> observedSpecies;
  std::vector<std::uint32_t> observedSpells;
  std::vector<std::uint32_t> observedArtifacts;
};

struct CampaignBattleSummary {
  QString regionId;
  QString regionName;
  bool victory = false;
  bool firstClear = false;
  bool campaignCompleted = false;
  bool exitedViaPortal = false;
  int difficulty = 0;
  std::uint32_t ticksElapsed = 0;
  std::uint32_t baseExperience = 0;
  std::uint32_t difficultyBonus = 0;
  std::uint32_t firstClearBonus = 0;
  std::uint32_t scriptedExperience = 0;
  std::uint32_t runExperience = 0;          // Total score achieved in this run before replay delta cap
  std::uint32_t previousBestExperience = 0; // Prior best score for this region
  std::uint32_t totalAwarded = 0;           // Net XP added to wizard balance (delta on replay, 0 on defeat)
  std::uint32_t maximumExperience = 0;
  std::uint32_t wizardLevel = 1;
  game::Pe32CampaignRatingSummary ratingSummary{};
  std::optional<int> newlyUnlockedRealmIndex;
  std::size_t newlyUnlockedGrimoireCount = 0;
  std::vector<std::uint32_t> newlyGainedIngredients;
  std::vector<std::uint32_t> newlyGainedArtifacts;
  std::vector<QString> newlyUnlockedRegions;
};

struct PureNativeCampaignState {
  static constexpr int kSchemaVersion = 1;

  QString campaignId = QStringLiteral("pure-native-campaign");
  QString wizardName = QStringLiteral("Cornelius");
  int activeRealm = 0; // 0 = Celtic, 1 = Greek, 2 = Medieval
  int defaultDifficulty = 0; // 0 = Initiate, 1 = Apprentice, 2 = Adept, 3 = Wizard
  std::array<QString, 3> selectedRegionIds{};
  std::array<int, 3> playerLocationByRealm{1, 13, 17};
  int experiencePoints = 0;
  std::uint64_t totalExperienceEarned = 0;
  // Mana, Health, ControlLimit, LawTalismans, NeutralTalismans, ChaosTalismans
  // Matches Wizards/_start.wzd: MaxMana=50, MaxHealth=200, ControlLimit=15, 1 of each talisman.
  std::array<int, 6> stats{50, 200, 15, 1, 1, 1};
  std::map<QString, int> regionDifficulties;
  std::map<QString, CompletedRegionStats> regionProgress;
  QVector<CampaignTalismanAssignment> talismanLoadout;
  std::vector<unsigned> importedOwnedIngredients;
  std::vector<unsigned> importedUnlockedSpells;
  // Lowercase names of characters permanently killed in conquered missions
  // (e.g. Lucan in Carbonek, uncured Ariadne in Carleon; Chaos.exe DEAD_IN_CAMPAIGN).
  std::set<std::string> deadCampaignCharacters;
  // Campaign-persistent EVT script flags (0..59) set in conquered missions.
  std::set<std::int32_t> campaignScriptFlags;
  bool tutorialCompleted = false;
  bool realmTutorialSeen = false;
  QString savedTimestampUtc;
  // Native 36-region progression, GrimoireKnowledgeBook, and Spell Research state (MNMCAMP v6).
  game::CampaignProgression progression = game::CampaignProgression::startNew();
  game::Pe32ManaSystemRules pe32ManaRules = game::canonicalPe32ManaSystemRules();
  game::SpellDiscoveryMode spellDiscoveryMode = game::SpellDiscoveryMode::nativeXpResearch;
  std::uint64_t nextSettlementToken = 1;

  bool isRegionCompleted(const QString &regionId) const;
  bool isRealmUnlocked(int realmIndex) const;
  bool isRegionUnlocked(int realmIndex, int regionNumber) const;
  bool isCampaignCompleted() const;
  std::size_t completedRegionCount() const;
  std::uint32_t wizardLevel() const;
  game::Pe32CampaignRatingSummary campaignRatingSummary() const;
  QString wizardRating() const;
  static game::Pe32CharacterStat pe32CharacterStatForIndex(std::size_t statIndex);
  QVector<int> characterUpgradeCosts(std::size_t statIndex) const;
  std::vector<unsigned> unlockedSummonRoster() const;
  CampaignResolvedSpellboxLoadout resolveBattleLoadout() const;

  CampaignBattleSummary recordBattleOutcome(const QString &regionId,
                                            const QString &regionName,
                                            int realmIndex,
                                            int regionNumber,
                                            int difficulty,
                                            bool victory,
                                            std::uint32_t ticksElapsed,
                                            const std::array<int, 3> &realmRegionCounts,
                                            const CampaignMissionLoot &missionLoot = {});

  void applyCharacterStats(int remainingExperience, const std::array<int, 6> &newValues);
  void syncProgressionFromUiState();
  void syncUiStateFromProgression();
};

struct CampaignSaveEntry {
  QString id;       // Stem / identifier inside save directory
  QString fileName; // Display filename (e.g. "hero-run.json")
  QString summary;  // Human-readable wizard XP / regions / timestamp details
  QString savedTimestampUtc;
  std::filesystem::path path;
};

// Map installed RealmViewer regions (Celtic 1..8, Greek 1..12, Medieval 1..16)
// onto playable PureNativeScenario IDs using installed realm CFGs when present.
std::array<std::vector<CampaignRegionRecord>, 3> discoverCampaignRegions(
    const std::filesystem::path &assetsRoot);

// Load [MANA_SYSTEM] / [WIZARD_LEVEL] PE32 rules from installed CFG/Encrypted/chaos.cfg
// (falling back to canonicalPe32ManaSystemRules() if unavailable).
game::Pe32ManaSystemRules loadPe32ManaSystemRulesFromAssets(
    const std::filesystem::path &assetsRoot);

// Build default starter campaign state positioned at Celtic Region 1.
PureNativeCampaignState createNewPureNativeCampaign(
    const std::array<std::vector<CampaignRegionRecord>, 3> &regions,
    const game::Pe32ManaSystemRules &manaRules = game::canonicalPe32ManaSystemRules());

// Atomic JSON save/load/list/delete under an owned save directory.
bool savePureNativeCampaign(const std::filesystem::path &saveDir,
                            const QString &saveName,
                            const PureNativeCampaignState &state,
                            QString *savedIdOut = nullptr,
                            QString *errorOut = nullptr);

std::optional<PureNativeCampaignState> loadPureNativeCampaign(
    const std::filesystem::path &saveDir,
    const QString &saveId,
    QString *errorOut = nullptr);

std::optional<PureNativeCampaignState> loadPureNativeCampaignFile(
    const std::filesystem::path &filePath,
    QString *errorOut = nullptr);

std::vector<CampaignSaveEntry> listPureNativeCampaignSaves(
    const std::filesystem::path &saveDir,
    std::size_t *corruptSkippedOut = nullptr);

struct PureNativeCampaignPreferences {
  static constexpr int kSchemaVersion = 1;

  int musicLevel = -1500;   // -5000..0
  int soundLevel = -1000;   // -5000..0
  int scaling = 0;          // 0=Sharp, 1=Smooth, 2=Integer
  bool fullscreen = false;
  int difficulty = 0;       // 0..3
  int resolution = 0;       // 0=High, 1=Low
  int animation = 0;        // 0=Full, 1=Cut
  int dialogueSpeed = 1;    // 0=Fast, 1=Medium, 2=Slow
  int gameSpeed = 1;        // 0=Fast, 1=Medium, 2=Slow
  bool borderPicture = true;
  bool creatureTitles = true;
};

enum class OriginalSaveImportStatus {
  Ok,
  ActiveBattleRefused,
  Error,
};

struct OriginalSaveImportResult {
  OriginalSaveImportStatus status = OriginalSaveImportStatus::Error;
  PureNativeCampaignState state;
  std::vector<std::uint8_t> encodedMnmcamp; // Validated MNMCAMP v6 payload
  QString suggestedSaveId;
  QString summary;
  QString error;
  bool hadActiveBattle = false;
  QString activeBattleMapPath;
  std::optional<std::uint32_t> activeBattleRegionId;
  std::uint32_t controlledRegions = 0;
  std::uint32_t totalRegions = 0;
  std::uint32_t grimoireEntries = 0;
  std::uint32_t gameMode = 0;
  std::int32_t ratingMax = 0;
  std::int32_t ratingEarned = 0;
  std::uint32_t scriptFlagsCount = 0;
  std::uint32_t scriptCharactersCount = 0;
  std::uint32_t completedGlobalRegionFlagsCount = 0;
  bool hasResumableBattle = false;
  std::optional<mnm::assets::SavedCampaignProgress> decodedCampaign;
  std::optional<mnm::assets::SavedWorld> decodedWorld;
};

bool deletePureNativeCampaignSave(const std::filesystem::path &saveDir,
                                  const QString &saveId,
                                  QString *errorOut = nullptr);

bool renamePureNativeCampaignSave(const std::filesystem::path &saveDir,
                                  const QString &oldSaveId,
                                  const QString &newSaveName,
                                  QString *newIdOut = nullptr,
                                  QString *errorOut = nullptr);

bool exportPureNativeCampaignSave(const std::filesystem::path &saveDir,
                                  const QString &saveId,
                                  const std::filesystem::path &destPath,
                                  bool overwrite = true,
                                  QString *errorOut = nullptr);

// Maintain rolling campaign autosaves (autosave-1..maxSlots) inside saveDir/autosaves.
bool autosavePureNativeCampaign(const std::filesystem::path &saveDir,
                                const PureNativeCampaignState &state,
                                std::size_t maxSlots = 3,
                                QString *savedIdOut = nullptr,
                                QString *errorOut = nullptr);

// Decode a validated MNMCAMP v6 (.mnmc) file directly into PureNativeCampaignState.
std::optional<PureNativeCampaignState> loadPureNativeCampaignFromMnmc(
    const std::filesystem::path &mnmcPath,
    const std::array<std::vector<CampaignRegionRecord>, 3> &regions,
    QString *errorOut = nullptr);

enum class SaveLibraryCategory {
  All = 0,
  Campaigns = 1,
  Autosaves = 2,
  Checkpoints = 3,
  Replays = 4,
  LegacySaves = 5,
  Invalid = 6,
};

struct UnifiedSaveLibraryItem {
  SaveLibraryCategory category = SaveLibraryCategory::Campaigns;
  std::filesystem::path directory;
  std::string filename;
  std::filesystem::path path;
  std::filesystem::path companionPath; // Optional paired .mnmc or .json sidecar
  QString displayTitle;
  QString formatLabel;
  QString summary;
  QString detailText;
  bool valid = false;
  bool isJsonCampaign = false;
  QString campaignSaveId;
  std::int64_t modifiedEpochSeconds = 0;
  game::SaveEntryMetadata metadata;
};

struct UnifiedSaveLibraryReport {
  std::vector<UnifiedSaveLibraryItem> items;
  std::size_t validCount = 0;
  std::size_t invalidCount = 0;
  std::size_t skippedSymlinks = 0;
};

UnifiedSaveLibraryReport scanUnifiedSaveLibrary(
    const std::filesystem::path &saveDir,
    const std::filesystem::path &legacySaveDir = {});
QString formatSaveLibraryDetail(const UnifiedSaveLibraryItem &item);

// Decode an original Magic & Mayhem .sav (packed) or .vas (unpacked) through
// assets::decodeSavedCampaign + game::importOriginalCampaign (MNMCAMP v6) and
// map validated progress into PureNativeCampaignState.
OriginalSaveImportResult importOriginalCampaignSaveFile(
    const std::filesystem::path &savPath,
    const std::array<std::vector<CampaignRegionRecord>, 3> &regions,
    bool allowStripActiveBattle = false);

// Persist both the atomic JSON campaign save and its validated MNMCAMP v6 binary sidecar.
bool savePureNativeCampaignWithMnmcamp(const std::filesystem::path &saveDir,
                                       const QString &saveName,
                                       const PureNativeCampaignState &state,
                                       const std::vector<std::uint8_t> &encodedMnmcamp,
                                       QString *savedIdOut = nullptr,
                                       QString *errorOut = nullptr);

// Atomic JSON persistence for pure-native campaign preferences under saveDir.
std::optional<PureNativeCampaignPreferences> loadPureNativeCampaignPreferences(
    const std::filesystem::path &saveDir,
    QString *errorOut = nullptr);

bool savePureNativeCampaignPreferences(const std::filesystem::path &saveDir,
                                       const PureNativeCampaignPreferences &prefs,
                                       QString *errorOut = nullptr);

} // namespace mnm::shell
