#include "pure_native_campaign_state.hpp"
#include "pure_native_scenarios.hpp"
#include "realm_viewer_assets.hpp"
#include "../../assets/asset_file.hpp"
#include "../../assets/scenario_script.hpp"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <algorithm>
#include <cctype>

namespace mnm::shell {
namespace {

std::string toLowerAscii(std::string s) {
  for (char &c : s) {
    if (c >= 'A' && c <= 'Z')
      c = char(c - 'A' + 'a');
  }
  return s;
}

std::string normalizeRealmSubpath(std::string raw) {
  for (char &c : raw) {
    if (c == '\\')
      c = '/';
  }
  while (!raw.empty() && raw.front() == '/')
    raw.erase(raw.begin());
  while (!raw.empty() && raw.back() == '/')
    raw.pop_back();
  const std::string low = toLowerAscii(raw);
  if (low.rfind("realms/", 0) == 0)
    raw = raw.substr(7);
  return raw;
}

std::string resolveScenarioForRegion(const std::vector<PureNativeScenario> &scenarios,
                                     const std::string &realmName,
                                     const std::string &preferredTheme,
                                     const std::string &preferredPrefix) {
  const std::string themeLow = toLowerAscii(preferredTheme);
  const std::string prefixLow = toLowerAscii(preferredPrefix);
  const std::string realmLow = toLowerAscii(realmName);

  // 1. Exact theme + section prefix match (preferring featured scenarios first).
  if (!themeLow.empty()) {
    for (int pass = 0; pass < 2; ++pass) {
      for (const auto &sc : scenarios) {
        if (!sc.isRealmBattle)
          continue;
        if (pass == 0 && !sc.featured)
          continue;
        if (toLowerAscii(sc.realm) == themeLow &&
            (prefixLow.empty() || toLowerAscii(sc.section).rfind(prefixLow, 0) == 0)) {
          return sc.id;
        }
      }
    }
  }
  // 2. Any playable scenario in the same top-level realm (Celtic / Greek / Medieval).
  for (int pass = 0; pass < 2; ++pass) {
    for (const auto &sc : scenarios) {
      if (!sc.isRealmBattle)
        continue;
      if (pass == 0 && !sc.featured)
        continue;
      if (toLowerAscii(sc.realm).rfind(realmLow + "/", 0) == 0)
        return sc.id;
    }
  }
  // 3. Fallback to first available realm scenario, or legacy roster.
  for (const auto &sc : scenarios) {
    if (sc.isRealmBattle)
      return sc.id;
  }
  return "legacy:roster";
}

QString sanitizeSaveId(const QString &rawName) {
  QString base = rawName.trimmed();
  if (base.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive))
    base.chop(5);
  QString out;
  out.reserve(base.size());
  for (const QChar ch : base) {
    if (ch.isLetterOrNumber() || ch == QLatin1Char('-') || ch == QLatin1Char('_'))
      out.append(ch);
    else if (ch == QLatin1Char(' '))
      out.append(QLatin1Char('_'));
  }
  while (out.startsWith(QLatin1Char('_')) || out.startsWith(QLatin1Char('-')))
    out.remove(0, 1);
  if (out.size() > 48)
    out.truncate(48);
  return out;
}

QJsonObject stateToJson(const PureNativeCampaignState &state) {
  QJsonArray statsJson;
  for (int v : state.stats)
    statsJson.append(v);

  QJsonArray selectedJson;
  for (const auto &id : state.selectedRegionIds)
    selectedJson.append(id);

  QJsonObject diffsJson;
  for (const auto &[regionId, diff] : state.regionDifficulties)
    diffsJson[regionId] = diff;

  QJsonObject progressJson;
  for (const auto &[regionId, rec] : state.regionProgress) {
    progressJson[regionId] = QJsonObject{
        {"best_experience", qint64(rec.bestExperience)},
        {"highest_difficulty", rec.highestDifficulty},
        {"victories", qint64(rec.victories)},
        {"attempts", qint64(rec.attempts)},
    };
  }

  QJsonArray loadoutJson;
  for (const auto &a : state.talismanLoadout) {
    loadoutJson.append(QJsonObject{
        {"talisman_id", a.talismanId},
        {"item_id", a.itemId},
        {"spell_id", a.spellId},
        {"alignment", a.alignment},
    });
  }

  const QString timestamp = state.savedTimestampUtc.isEmpty()
                                ? QDateTime::currentDateTimeUtc().toString(Qt::ISODate)
                                : state.savedTimestampUtc;

  return QJsonObject{
      {"schema", PureNativeCampaignState::kSchemaVersion},
      {"campaign_id", state.campaignId},
      {"wizard_name", state.wizardName},
      {"active_realm", state.activeRealm},
      {"selected_regions", selectedJson},
      {"experience_points", state.experiencePoints},
      {"total_experience_earned", qint64(state.totalExperienceEarned)},
      {"stats", statsJson},
      {"region_difficulties", diffsJson},
      {"region_progress", progressJson},
      {"talisman_loadout", loadoutJson},
      {"saved_utc", timestamp},
  };
}

std::optional<PureNativeCampaignState> stateFromJson(const QJsonObject &obj, QString *errorOut) {
  if (obj.value(QStringLiteral("schema")).toInt(-1) != PureNativeCampaignState::kSchemaVersion) {
    if (errorOut)
      *errorOut = QStringLiteral("Unsupported pure-native campaign save schema");
    return std::nullopt;
  }

  PureNativeCampaignState state;
  state.campaignId = obj.value(QStringLiteral("campaign_id"))
                         .toString(QStringLiteral("pure-native-campaign"));
  state.wizardName =
      obj.value(QStringLiteral("wizard_name")).toString(QStringLiteral("Cornelius"));
  state.activeRealm = std::clamp(obj.value(QStringLiteral("active_realm")).toInt(0), 0, 2);
  state.experiencePoints = std::max(0, obj.value(QStringLiteral("experience_points")).toInt(0));
  state.totalExperienceEarned =
      std::uint64_t(std::max<qint64>(0, obj.value(QStringLiteral("total_experience_earned")).toInteger(0)));
  state.savedTimestampUtc = obj.value(QStringLiteral("saved_utc")).toString();

  const auto selectedArr = obj.value(QStringLiteral("selected_regions")).toArray();
  for (int i = 0; i < 3 && i < selectedArr.size(); ++i)
    state.selectedRegionIds[std::size_t(i)] = selectedArr[i].toString();

  const auto statsArr = obj.value(QStringLiteral("stats")).toArray();
  if (statsArr.size() == 6) {
    for (int i = 0; i < 6; ++i)
      state.stats[std::size_t(i)] = statsArr[i].toInt(state.stats[std::size_t(i)]);
  }

  const auto diffsObj = obj.value(QStringLiteral("region_difficulties")).toObject();
  for (auto it = diffsObj.begin(); it != diffsObj.end(); ++it)
    state.regionDifficulties[it.key()] = std::clamp(it.value().toInt(0), 0, 3);

  const auto progressObj = obj.value(QStringLiteral("region_progress")).toObject();
  for (auto it = progressObj.begin(); it != progressObj.end(); ++it) {
    const auto recObj = it.value().toObject();
    CompletedRegionStats rec;
    rec.bestExperience =
        std::uint32_t(std::max<qint64>(0, recObj.value(QStringLiteral("best_experience")).toInteger(0)));
    rec.highestDifficulty =
        std::clamp(recObj.value(QStringLiteral("highest_difficulty")).toInt(0), 0, 3);
    rec.victories =
        std::uint32_t(std::max<qint64>(0, recObj.value(QStringLiteral("victories")).toInteger(0)));
    rec.attempts =
        std::uint32_t(std::max<qint64>(0, recObj.value(QStringLiteral("attempts")).toInteger(0)));
    state.regionProgress[it.key()] = rec;
  }

  const auto loadoutArr = obj.value(QStringLiteral("talisman_loadout")).toArray();
  for (const auto &entry : loadoutArr) {
    const auto itemObj = entry.toObject();
    CampaignTalismanAssignment a;
    a.talismanId = itemObj.value(QStringLiteral("talisman_id")).toString();
    a.itemId = itemObj.value(QStringLiteral("item_id")).toString();
    a.spellId = itemObj.value(QStringLiteral("spell_id")).toString();
    a.alignment = std::clamp(itemObj.value(QStringLiteral("alignment")).toInt(0), 0, 2);
    if (!a.talismanId.isEmpty())
      state.talismanLoadout.push_back(std::move(a));
  }

  return state;
}

} // namespace

bool PureNativeCampaignState::isRegionCompleted(const QString &regionId) const {
  const auto it = regionProgress.find(regionId);
  return it != regionProgress.end() && it->second.victories > 0;
}

bool PureNativeCampaignState::isRealmUnlocked(int realmIndex) const {
  if (realmIndex == 0)
    return true;
  if (realmIndex == 1)
    return isRegionCompleted(QStringLiteral("celtic-region-1"));
  if (realmIndex == 2)
    return isRegionCompleted(QStringLiteral("greek-region-1")) || completedRegionCount() >= 2;
  return false;
}

bool PureNativeCampaignState::isRegionUnlocked(int realmIndex, int regionNumber) const {
  if (realmIndex < 0 || realmIndex > 2 || regionNumber < 1)
    return false;
  if (!isRealmUnlocked(realmIndex))
    return false;
  if (regionNumber == 1)
    return true;
  static const std::array<const char *, 3> kRealmPrefix{"celtic", "greek", "medieval"};
  const QString prevId =
      QStringLiteral("%1-region-%2").arg(QLatin1String(kRealmPrefix[std::size_t(realmIndex)])).arg(regionNumber - 1);
  return isRegionCompleted(prevId);
}

std::size_t PureNativeCampaignState::completedRegionCount() const {
  std::size_t count = 0;
  for (const auto &[_, rec] : regionProgress) {
    if (rec.victories > 0)
      ++count;
  }
  return count;
}

QString PureNativeCampaignState::wizardRating() const {
  const auto clears = completedRegionCount();
  if (clears >= 10)
    return QStringLiteral("Archmage");
  if (clears >= 5)
    return QStringLiteral("High Wizard");
  if (clears >= 2)
    return QStringLiteral("Adept");
  if (clears >= 1)
    return QStringLiteral("Apprentice");
  return QStringLiteral("Initiate");
}

const std::vector<CampaignSpellboxIngredientSpec> &campaignSpellboxCatalog() {
  static const std::vector<CampaignSpellboxIngredientSpec> kCatalog{
      {"ingredient-mandrake", "Mandrake Root", 2u, 0,
       {1u, 41u, 10u}, {"Summon Brownie", "Cure", "Summon Redcap"}, {3, 17, 10}},
      {"ingredient-mistletoe", "Ginseng Root", 0u, 1,
       {3u, 73u, 17u}, {"Summon Elf", "Magic Sphere", "Summon Crocodile"}, {4, 18, 11}},
      {"ingredient-silver", "Unicorn Horn", 7u, 2,
       {2u, 42u, 16u}, {"Summon Centaur", "Blood Lust", "Summon Basilisk"}, {5, 19, 12}},
      {"ingredient-feather", "Phoenix Feather", 4u, 3,
       {7u, 82u, 6u}, {"Summon Unicorn", "Haste", "Summon Phoenix"}, {6, 20, 13}},
      {"ingredient-iron", "Troll Hide", 13u, 4,
       {5u, 74u, 21u}, {"Summon Hero", "Iron Skin", "Summon Troll"}, {7, 21, 14}},
      {"ingredient-sulfur", "Brimstone", 1u, 5,
       {72u, 55u, 71u}, {"Lightning", "Teleport", "Fireball"}, {8, 23, 15}},
      {"ingredient-dragonscale", "Dragon Scale", 3u, 6,
       {87u, 85u, 18u}, {"Chain Lightning", "Invisibility", "Summon Dragon"}, {9, 24, 16}},
      {"ingredient-batwing", "Bat Wing", 5u, 7,
       {69u, 38u, 4u}, {"Totem of Life", "Bury", "Summon Griffin"}, {10, 25, 17}},
  };
  return kCatalog;
}

const CampaignSpellboxIngredientSpec *findCampaignSpellboxIngredient(const QString &itemId) {
  for (const auto &spec : campaignSpellboxCatalog()) {
    if (itemId == QLatin1String(spec.id))
      return &spec;
  }
  return nullptr;
}

std::vector<unsigned> PureNativeCampaignState::unlockedSummonRoster() const {
  // Progressive ground melee roster across all 9 supported species:
  // Start with Brownie (1), Elf (3), Crocodile (17), Faun (19).
  // Unlock Centaur (2) & Hero (5) after 1 clear; Unicorn (7), Basilisk (16), Troll (21) after 2+.
  const auto clears = completedRegionCount();
  if (clears >= 2)
    return {}; // Empty vector -> all 9 installed ordinary ground species
  if (clears >= 1)
    return {1u, 2u, 3u, 5u, 17u, 19u};
  return {1u, 3u, 17u, 19u};
}

CampaignResolvedSpellboxLoadout PureNativeCampaignState::resolveBattleLoadout() const {
  CampaignResolvedSpellboxLoadout out;
  out.talismanAssignments.fill(-1);
  out.startingMana = std::max(120u, unsigned(std::max(0, stats[0])) * 3u);
  out.controlLimit = unsigned(std::clamp(stats[2], 4, 24));
  for (unsigned a = 0; a < 3; ++a)
    out.talismans[a] = unsigned(std::clamp(stats[std::size_t(3 + a)], 1, 7));

  out.summonRoster = unlockedSummonRoster();
  if (out.summonRoster.empty())
    out.summonRoster = {1u, 2u, 3u, 5u, 7u, 16u, 17u, 19u, 21u};

  auto addUnique = [](std::vector<unsigned> &vec, unsigned v) {
    if (std::find(vec.begin(), vec.end(), v) == vec.end())
      vec.push_back(v);
  };

  std::array<unsigned, 3> nextSlot{0u, 0u, 0u};
  for (const auto &entry : talismanLoadout) {
    const auto *spec = findCampaignSpellboxIngredient(entry.itemId);
    if (!spec)
      continue;
    const unsigned align = unsigned(std::clamp(entry.alignment, 0, 2));
    // Parse explicit slot index from "talisman-<align>-<slot>" when available.
    unsigned slotIdx = nextSlot[align];
    const auto parts = entry.talismanId.split(QLatin1Char('-'));
    if (parts.size() == 3) {
      bool ok = false;
      const unsigned parsed = parts[2].toUInt(&ok);
      if (ok && parsed < out.talismans[align])
        slotIdx = parsed;
    }
    if (slotIdx < out.talismans[align] && slotIdx < 21u) {
      out.talismanAssignments[align * 21u + slotIdx] = int(spec->mitemId);
      nextSlot[align] = std::max(nextSlot[align], slotIdx + 1u);
    }
    addUnique(out.grantIngredients, spec->mitemId);
    const unsigned spellId = spec->spellIds[align];
    if (spellId >= 1u && spellId <= 23u) {
      addUnique(out.summonRoster, spellId);
    } else if (spellId > 0u) {
      addUnique(out.extraSpells, spellId);
    }
  }
  return out;
}

CampaignBattleSummary PureNativeCampaignState::recordBattleOutcome(
    const QString &regionId,
    const QString &regionName,
    int realmIndex,
    int regionNumber,
    int difficulty,
    bool victory,
    std::uint32_t ticksElapsed,
    const std::array<int, 3> &realmRegionCounts) {
  CampaignBattleSummary summary;
  summary.regionId = regionId;
  summary.regionName = regionName;
  summary.victory = victory;
  summary.difficulty = std::clamp(difficulty, 0, 3);
  summary.ticksElapsed = ticksElapsed;

  const bool greekWasUnlocked = isRealmUnlocked(1);
  const bool medievalWasUnlocked = isRealmUnlocked(2);

  auto &rec = regionProgress[regionId];
  ++rec.attempts;
  regionDifficulties[regionId] = summary.difficulty;

  if (victory) {
    summary.firstClear = (rec.victories == 0);
    ++rec.victories;
    summary.baseExperience = 40u;
    summary.difficultyBonus = std::uint32_t(summary.difficulty) * 20u;
    summary.firstClearBonus = summary.firstClear ? 30u : 0u;
    summary.totalAwarded =
        summary.baseExperience + summary.difficultyBonus + summary.firstClearBonus;
    rec.bestExperience = std::max(rec.bestExperience, summary.totalAwarded);
    rec.highestDifficulty = std::max(rec.highestDifficulty, summary.difficulty);

    static const std::array<const char *, 3> kRealmNames{"Celtic", "Greek", "Medieval"};
    if (summary.firstClear && realmIndex >= 0 && realmIndex <= 2 &&
        regionNumber < realmRegionCounts[std::size_t(realmIndex)]) {
      summary.newlyUnlockedRegions.push_back(
          QStringLiteral("%1 Region %2")
              .arg(QLatin1String(kRealmNames[std::size_t(realmIndex)]))
              .arg(regionNumber + 1));
    }
    if (!greekWasUnlocked && isRealmUnlocked(1))
      summary.newlyUnlockedRegions.push_back(QStringLiteral("Greek Realm (Region 1)"));
    if (!medievalWasUnlocked && isRealmUnlocked(2))
      summary.newlyUnlockedRegions.push_back(QStringLiteral("Medieval Realm (Region 1)"));
  } else {
    summary.baseExperience = 15u;
    summary.totalAwarded = 15u;
  }

  experiencePoints += int(summary.totalAwarded);
  totalExperienceEarned += summary.totalAwarded;
  return summary;
}

void PureNativeCampaignState::applyCharacterStats(int remainingExperience,
                                                  const std::array<int, 6> &newValues) {
  experiencePoints = std::max(0, remainingExperience);
  stats = newValues;
}

std::array<std::vector<CampaignRegionRecord>, 3> discoverCampaignRegions(
    const std::filesystem::path &assetsRoot) {
  const auto scenarios = discoverPureNativeScenarios(assetsRoot);
  std::array<std::vector<CampaignRegionRecord>, 3> result;
  const auto uiCatalog = mnm::ui::loadRealmCatalog(QString::fromStdString(assetsRoot.string()));

  static const std::array<const char *, 3> kRealmNames{"Celtic", "Greek", "Medieval"};
  static const std::array<const char *, 3> kRealmIds{"celtic", "greek", "medieval"};
  static const std::array<const char *, 3> kRealmCfgs{
      "Realms/Celtic/Celtic.cfg",
      "Realms/Greek/Greek.cfg",
      "Realms/Medieval/Medieval.cfg",
  };

  auto storeRes = mnm::assets::AssetStore::create(assetsRoot);
  const auto *store = std::get_if<mnm::assets::AssetStore>(&storeRes);

  for (int r = 0; r < 3; ++r) {
    std::map<std::uint32_t, std::pair<std::string, std::string>> cfgHints;
    if (store) {
      auto opened = store->open(kRealmCfgs[std::size_t(r)]);
      if (auto *filePtr = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened)) {
        auto parsed = mnm::assets::loadRealmScenarioCatalog(**filePtr);
        if (const auto *cat = std::get_if<mnm::assets::RealmScenarioCatalog>(&parsed)) {
          for (const auto &reg : cat->regions) {
            cfgHints[reg.id] = {normalizeRealmSubpath(reg.path), reg.sectionPrefix};
          }
        }
      }
    }

    for (const auto &entry : uiCatalog[std::size_t(r)]) {
      CampaignRegionRecord rec;
      rec.realmIndex = r;
      rec.regionNumber = entry.artworkNumber;
      rec.id = QStringLiteral("%1-region-%2")
                   .arg(QLatin1String(kRealmIds[std::size_t(r)]))
                   .arg(entry.artworkNumber);
      rec.name = entry.name;
      rec.flagPosition = entry.flagPosition;
      std::string themeHint, prefixHint;
      const auto it = cfgHints.find(std::uint32_t(entry.artworkNumber));
      if (it != cfgHints.end()) {
        themeHint = it->second.first;
        prefixHint = it->second.second;
      }
      rec.scenarioId = resolveScenarioForRegion(
          scenarios, kRealmNames[std::size_t(r)], themeHint, prefixHint);
      result[std::size_t(r)].push_back(std::move(rec));
    }
  }
  return result;
}

PureNativeCampaignState createNewPureNativeCampaign(
    const std::array<std::vector<CampaignRegionRecord>, 3> &regions) {
  PureNativeCampaignState state;
  state.activeRealm = 0;
  for (int r = 0; r < 3; ++r) {
    if (!regions[std::size_t(r)].empty())
      state.selectedRegionIds[std::size_t(r)] = regions[std::size_t(r)].front().id;
  }
  return state;
}

bool savePureNativeCampaign(const std::filesystem::path &saveDir,
                            const QString &saveName,
                            const PureNativeCampaignState &state,
                            QString *savedIdOut,
                            QString *errorOut) {
  const QString id = sanitizeSaveId(saveName);
  if (id.isEmpty()) {
    if (errorOut)
      *errorOut = QStringLiteral("Enter a save name using letters, digits, '-' or '_'");
    return false;
  }
  std::error_code ec;
  std::filesystem::create_directories(saveDir, ec);
  if (ec) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to create save directory: %1")
                      .arg(QString::fromStdString(ec.message()));
    return false;
  }

  const auto filePath = saveDir / (id.toStdString() + ".json");
  QSaveFile out(QString::fromStdString(filePath.string()));
  if (!out.open(QIODevice::WriteOnly)) {
    if (errorOut)
      *errorOut = QStringLiteral("Cannot open save file for writing: %1").arg(out.errorString());
    return false;
  }
  const QByteArray payload = QJsonDocument(stateToJson(state)).toJson(QJsonDocument::Indented);
  if (out.write(payload) != payload.size() || !out.commit()) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to commit save file: %1").arg(out.errorString());
    return false;
  }
  if (savedIdOut)
    *savedIdOut = id;
  return true;
}

std::optional<PureNativeCampaignState> loadPureNativeCampaign(
    const std::filesystem::path &saveDir,
    const QString &saveId,
    QString *errorOut) {
  const QString id = sanitizeSaveId(saveId);
  if (id.isEmpty()) {
    if (errorOut)
      *errorOut = QStringLiteral("Invalid save identifier");
    return std::nullopt;
  }
  const auto filePath = saveDir / (id.toStdString() + ".json");
  QFile in(QString::fromStdString(filePath.string()));
  if (!in.open(QIODevice::ReadOnly)) {
    if (errorOut)
      *errorOut = QStringLiteral("Cannot open save file: %1").arg(in.errorString());
    return std::nullopt;
  }
  QJsonParseError parseErr{};
  const auto doc = QJsonDocument::fromJson(in.read(2 * 1024 * 1024), &parseErr);
  if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
    if (errorOut)
      *errorOut = QStringLiteral("Corrupt campaign save JSON: %1").arg(parseErr.errorString());
    return std::nullopt;
  }
  return stateFromJson(doc.object(), errorOut);
}

std::vector<CampaignSaveEntry> listPureNativeCampaignSaves(const std::filesystem::path &saveDir) {
  std::vector<CampaignSaveEntry> entries;
  std::error_code ec;
  if (!std::filesystem::is_directory(saveDir, ec))
    return entries;

  for (const auto &item : std::filesystem::directory_iterator(saveDir, ec)) {
    if (!item.is_regular_file())
      continue;
    if (item.path().extension() != ".json")
      continue;
    const QString id = QString::fromStdString(item.path().stem().string());
    const auto loaded = loadPureNativeCampaign(saveDir, id);
    if (!loaded)
      continue;
    CampaignSaveEntry entry;
    entry.id = id;
    entry.fileName = QString::fromStdString(item.path().filename().string());
    entry.path = item.path();
    entry.summary = QStringLiteral("%1 (%2) • %3 regions cleared • %4 XP • Mana %5 / HP %6")
                        .arg(loaded->wizardName, loaded->wizardRating())
                        .arg(qulonglong(loaded->completedRegionCount()))
                        .arg(loaded->experiencePoints)
                        .arg(loaded->stats[0])
                        .arg(loaded->stats[1]);
    entries.push_back(std::move(entry));
  }
  std::sort(entries.begin(), entries.end(),
            [](const CampaignSaveEntry &a, const CampaignSaveEntry &b) {
              return a.id.compare(b.id, Qt::CaseInsensitive) < 0;
            });
  return entries;
}

bool deletePureNativeCampaignSave(const std::filesystem::path &saveDir,
                                  const QString &saveId,
                                  QString *errorOut) {
  const QString id = sanitizeSaveId(saveId);
  if (id.isEmpty()) {
    if (errorOut)
      *errorOut = QStringLiteral("Invalid save identifier");
    return false;
  }
  const auto filePath = saveDir / (id.toStdString() + ".json");
  std::error_code ec;
  if (!std::filesystem::remove(filePath, ec)) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to remove save file: %1")
                      .arg(QString::fromStdString(ec.message()));
    return false;
  }
  return true;
}

} // namespace mnm::shell
