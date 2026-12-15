#pragma once

#include <QDateTime>
#include <QPoint>
#include <QString>
#include <QVector>
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace mnm::shell {

struct PureNativeScenario;

struct CampaignRegionRecord {
  int realmIndex = 0; // 0 = Celtic, 1 = Greek, 2 = Medieval
  int regionNumber = 1;
  QString id;          // e.g. "celtic-region-1"
  QString name;        // Installed RealmViewer region name
  QPoint flagPosition; // Installed FlagPath position
  std::string scenarioId; // Resolved playable PureNativeScenario::id
};

struct CompletedRegionStats {
  std::uint32_t bestExperience = 0;
  int highestDifficulty = 0; // 0..3
  std::uint32_t victories = 0;
  std::uint32_t attempts = 0;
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

struct CampaignResolvedSpellboxLoadout {
  unsigned startingMana = 150;
  unsigned controlLimit = 10;
  std::array<unsigned, 3> talismans{1u, 1u, 1u};
  std::vector<unsigned> summonRoster;
  std::vector<unsigned> grantIngredients;
  std::vector<unsigned> extraSpells;
  std::array<int, 63> talismanAssignments{};
};

struct CampaignBattleSummary {
  QString regionId;
  QString regionName;
  bool victory = false;
  bool firstClear = false;
  int difficulty = 0;
  std::uint32_t ticksElapsed = 0;
  std::uint32_t baseExperience = 0;
  std::uint32_t difficultyBonus = 0;
  std::uint32_t firstClearBonus = 0;
  std::uint32_t totalAwarded = 0;
  std::vector<QString> newlyUnlockedRegions;
};

struct PureNativeCampaignState {
  static constexpr int kSchemaVersion = 1;

  QString campaignId = QStringLiteral("pure-native-campaign");
  QString wizardName = QStringLiteral("Cornelius");
  int activeRealm = 0; // 0 = Celtic, 1 = Greek, 2 = Medieval
  std::array<QString, 3> selectedRegionIds{};
  int experiencePoints = 0;
  std::uint64_t totalExperienceEarned = 0;
  // Mana, Health, ControlLimit, LawTalismans, NeutralTalismans, ChaosTalismans
  std::array<int, 6> stats{50, 100, 10, 1, 1, 1};
  std::map<QString, int> regionDifficulties;
  std::map<QString, CompletedRegionStats> regionProgress;
  QVector<CampaignTalismanAssignment> talismanLoadout;
  QString savedTimestampUtc;

  bool isRegionCompleted(const QString &regionId) const;
  bool isRealmUnlocked(int realmIndex) const;
  bool isRegionUnlocked(int realmIndex, int regionNumber) const;
  std::size_t completedRegionCount() const;
  QString wizardRating() const;
  std::vector<unsigned> unlockedSummonRoster() const;
  CampaignResolvedSpellboxLoadout resolveBattleLoadout() const;

  CampaignBattleSummary recordBattleOutcome(const QString &regionId,
                                            const QString &regionName,
                                            int realmIndex,
                                            int regionNumber,
                                            int difficulty,
                                            bool victory,
                                            std::uint32_t ticksElapsed,
                                            const std::array<int, 3> &realmRegionCounts);

  void applyCharacterStats(int remainingExperience, const std::array<int, 6> &newValues);
};

struct CampaignSaveEntry {
  QString id;       // Stem / identifier inside save directory
  QString fileName; // Display filename (e.g. "hero-run.json")
  QString summary;  // Human-readable wizard XP / regions / timestamp details
  std::filesystem::path path;
};

// Map installed RealmViewer regions (Celtic 1..8, Greek 1..12, Medieval 1..16)
// onto playable PureNativeScenario IDs using installed realm CFGs when present.
std::array<std::vector<CampaignRegionRecord>, 3> discoverCampaignRegions(
    const std::filesystem::path &assetsRoot);

// Build default starter campaign state positioned at Celtic Region 1.
PureNativeCampaignState createNewPureNativeCampaign(
    const std::array<std::vector<CampaignRegionRecord>, 3> &regions);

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

std::vector<CampaignSaveEntry> listPureNativeCampaignSaves(const std::filesystem::path &saveDir);

bool deletePureNativeCampaignSave(const std::filesystem::path &saveDir,
                                  const QString &saveId,
                                  QString *errorOut = nullptr);

} // namespace mnm::shell
