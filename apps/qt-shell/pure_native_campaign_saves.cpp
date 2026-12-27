#include "pure_native_campaign_state.hpp"
#include "pure_native_campaign_state_internal.hpp"
#include "../../game/persistence/campaign.hpp"
#include <QByteArray>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace mnm::shell {
namespace {

using campaign_detail::sanitizeSaveId;
using campaign_detail::toLowerAscii;

QJsonObject stateToJson(const PureNativeCampaignState &state) {
  QJsonArray statsJson;
  for (int v : state.stats)
    statsJson.append(v);

  QJsonArray selectedJson;
  for (const auto &id : state.selectedRegionIds)
    selectedJson.append(id);

  QJsonArray playerLocationsJson;
  for (int loc : state.playerLocationByRealm)
    playerLocationsJson.append(loc);

  QJsonObject diffsJson;
  for (const auto &[regionId, diff] : state.regionDifficulties)
    diffsJson[regionId] = diff;

  QJsonObject progressJson;
  for (const auto &[regionId, rec] : state.regionProgress) {
    QJsonArray colIngs;
    for (std::uint32_t id : rec.collectedIngredients)
      colIngs.append(qint64(id));
    QJsonArray colArts;
    for (std::uint32_t id : rec.collectedArtifacts)
      colArts.append(qint64(id));
    QJsonObject entry{
        {"best_experience", qint64(rec.bestExperience)},
        {"max_experience", qint64(rec.maxExperience)},
        {"highest_difficulty", rec.highestDifficulty},
        {"victories", qint64(rec.victories)},
        {"attempts", qint64(rec.attempts)},
        {"best_rating_max", qint64(rec.bestRatingMax)},
        {"best_rating_earned", qint64(rec.bestRatingEarned)},
    };
    if (!colIngs.isEmpty())
      entry["collected_ingredients"] = colIngs;
    if (!colArts.isEmpty())
      entry["collected_artifacts"] = colArts;
    progressJson[regionId] = std::move(entry);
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

  QJsonArray importedIngredientsJson;
  for (unsigned ing : state.importedOwnedIngredients)
    importedIngredientsJson.append(qint64(ing));

  QJsonArray importedSpellsJson;
  for (unsigned sp : state.importedUnlockedSpells)
    importedSpellsJson.append(qint64(sp));

  QString progressionB64;
  try {
    const auto bytes = state.progression.exportBytes();
    progressionB64 = QString::fromLatin1(
        QByteArray(reinterpret_cast<const char *>(bytes.data()), qsizetype(bytes.size())).toBase64());
  } catch (...) {
  }

  QJsonObject obj{
      {"schema", PureNativeCampaignState::kSchemaVersion},
      {"campaign_id", state.campaignId},
      {"wizard_name", state.wizardName},
      {"active_realm", state.activeRealm},
      {"default_difficulty", std::clamp(state.defaultDifficulty, 0, 3)},
      {"selected_regions", selectedJson},
      {"player_locations", playerLocationsJson},
      {"experience_points", state.experiencePoints},
      {"total_experience_earned", qint64(state.totalExperienceEarned)},
      {"stats", statsJson},
      {"region_difficulties", diffsJson},
      {"region_progress", progressJson},
      {"talisman_loadout", loadoutJson},
      {"tutorial_completed", state.tutorialCompleted},
      {"realm_tutorial_seen", state.realmTutorialSeen},
      {"saved_utc", timestamp},
      {"progression_mnmcamp_b64", progressionB64},
      {"next_settlement_token", qint64(state.nextSettlementToken)},
      {"pe32_rating_max", qint64(state.progression.campaignRating().ratingMax)},
      {"pe32_rating_earned", qint64(state.progression.campaignRating().ratingEarned)},
      {"spell_discovery_mode",
       state.spellDiscoveryMode == game::SpellDiscoveryMode::pe32FreePortmanteau
           ? QStringLiteral("pe32_portmanteau")
           : QStringLiteral("native_xp")},
  };
  if (!importedIngredientsJson.isEmpty())
    obj["imported_ingredients"] = importedIngredientsJson;
  if (!importedSpellsJson.isEmpty())
    obj["imported_spells"] = importedSpellsJson;
  if (!state.deadCampaignCharacters.empty()) {
    QJsonArray deadJson;
    for (const auto &name : state.deadCampaignCharacters)
      deadJson.append(QString::fromStdString(name));
    obj["dead_campaign_characters"] = deadJson;
  }
  if (!state.campaignScriptFlags.empty()) {
    QJsonArray flagsJson;
    for (std::int32_t flagId : state.campaignScriptFlags)
      flagsJson.append(qint64(flagId));
    obj["campaign_script_flags"] = flagsJson;
  }
  return obj;
}

std::optional<PureNativeCampaignState> stateFromJson(const QJsonObject &obj, QString *errorOut) {
  if (obj.value(QStringLiteral("schema")).toInt(-1) != PureNativeCampaignState::kSchemaVersion) {
    if (errorOut)
      *errorOut = QStringLiteral("Unsupported pure-native campaign save schema");
    return std::nullopt;
  }

  PureNativeCampaignState state;
  state.campaignId = obj.value(QStringLiteral("campaign_id"))
                         .toString(QStringLiteral("pure-native-campaign"))
                         .left(128);
  if (state.campaignId.isEmpty())
    state.campaignId = QStringLiteral("pure-native-campaign");
  state.wizardName =
      obj.value(QStringLiteral("wizard_name")).toString(QStringLiteral("Cornelius")).trimmed().left(128);
  if (state.wizardName.isEmpty())
    state.wizardName = QStringLiteral("Cornelius");
  state.activeRealm = std::clamp(obj.value(QStringLiteral("active_realm")).toInt(0), 0, 2);
  state.defaultDifficulty =
      std::clamp(obj.value(QStringLiteral("default_difficulty")).toInt(0), 0, 3);
  state.experiencePoints = std::max(0, obj.value(QStringLiteral("experience_points")).toInt(0));
  state.totalExperienceEarned =
      std::uint64_t(std::max<qint64>(0, obj.value(QStringLiteral("total_experience_earned")).toInteger(0)));
  state.tutorialCompleted = obj.value(QStringLiteral("tutorial_completed")).toBool(false);
  state.savedTimestampUtc = obj.value(QStringLiteral("saved_utc")).toString();

  const auto selectedArr = obj.value(QStringLiteral("selected_regions")).toArray();
  for (int i = 0; i < 3 && i < selectedArr.size(); ++i)
    state.selectedRegionIds[std::size_t(i)] = selectedArr[i].toString();

  const auto locArr = obj.value(QStringLiteral("player_locations")).toArray();
  for (int i = 0; i < 3 && i < locArr.size(); ++i)
    state.playerLocationByRealm[std::size_t(i)] =
        std::clamp(locArr[i].toInt(state.playerLocationByRealm[std::size_t(i)]), 1, 19);

  const auto statsArr = obj.value(QStringLiteral("stats")).toArray();
  if (statsArr.size() == 6) {
    constexpr std::array<int, 6> kStatMin{1, 1, 1, 0, 0, 0};
    constexpr std::array<int, 6> kStatMax{1000, 10000, 40, 21, 21, 21};
    for (int i = 0; i < 6; ++i) {
      const int raw = statsArr[i].toInt(state.stats[std::size_t(i)]);
      state.stats[std::size_t(i)] =
          std::clamp(raw, kStatMin[std::size_t(i)], kStatMax[std::size_t(i)]);
    }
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
    rec.maxExperience =
        std::uint32_t(std::max<qint64>(0, recObj.value(QStringLiteral("max_experience")).toInteger(0)));
    rec.highestDifficulty =
        std::clamp(recObj.value(QStringLiteral("highest_difficulty")).toInt(0), 0, 3);
    rec.victories =
        std::uint32_t(std::max<qint64>(0, recObj.value(QStringLiteral("victories")).toInteger(0)));
    rec.attempts =
        std::uint32_t(std::max<qint64>(0, recObj.value(QStringLiteral("attempts")).toInteger(0)));
    rec.bestRatingMax = static_cast<std::int32_t>(
        std::clamp<qint64>(recObj.value(QStringLiteral("best_rating_max")).toInteger(0), 0,
                           std::numeric_limits<std::int32_t>::max()));
    rec.bestRatingEarned = static_cast<std::int32_t>(
        std::clamp<qint64>(recObj.value(QStringLiteral("best_rating_earned")).toInteger(0), 0,
                           std::numeric_limits<std::int32_t>::max()));
    for (const auto &v : recObj.value(QStringLiteral("collected_ingredients")).toArray()) {
      const int id = v.toInt(-1);
      if (id >= 0 && id < 21)
        rec.collectedIngredients.push_back(std::uint32_t(id));
    }
    for (const auto &v : recObj.value(QStringLiteral("collected_artifacts")).toArray()) {
      const int id = v.toInt(-1);
      if (id >= 21 && game::isPersistentCampaignArtifactId(std::uint32_t(id)))
        rec.collectedArtifacts.push_back(std::uint32_t(id));
    }
    state.regionProgress[it.key()] = std::move(rec);
  }
  state.realmTutorialSeen =
      obj.value(QStringLiteral("realm_tutorial_seen"))
          .toBool(state.completedRegionCount() > 0u);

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

  for (const auto &v : obj.value(QStringLiteral("imported_ingredients")).toArray()) {
    const int id = v.toInt(-1);
    if (id >= 0 && id < 21)
      state.importedOwnedIngredients.push_back(unsigned(id));
  }
  for (const auto &v : obj.value(QStringLiteral("imported_spells")).toArray()) {
    const int id = v.toInt(-1);
    if (id > 0 && id <= 103)
      state.importedUnlockedSpells.push_back(unsigned(id));
  }
  for (const auto &v : obj.value(QStringLiteral("dead_campaign_characters")).toArray()) {
    const std::string low = toLowerAscii(v.toString().trimmed().toStdString());
    if (!low.empty())
      state.deadCampaignCharacters.insert(low);
  }
  for (const auto &v : obj.value(QStringLiteral("campaign_script_flags")).toArray()) {
    const int flagId = v.toInt(-1);
    if (flagId >= 0 && flagId < 60)
      state.campaignScriptFlags.insert(static_cast<std::int32_t>(flagId));
  }

  state.nextSettlementToken = std::uint64_t(
      std::max<qint64>(1, obj.value(QStringLiteral("next_settlement_token")).toInteger(1)));
  bool restoredProgression = false;
  const QString progB64 = obj.value(QStringLiteral("progression_mnmcamp_b64")).toString();
  if (!progB64.isEmpty()) {
    const QByteArray raw = QByteArray::fromBase64(progB64.toLatin1());
    if (!raw.isEmpty()) {
      try {
        game::Bytes bytes(raw.size());
        std::copy(raw.begin(), raw.end(), reinterpret_cast<char *>(bytes.data()));
        state.progression = game::CampaignProgression::importBytes(bytes);
        restoredProgression = true;
      } catch (...) {
        restoredProgression = false;
      }
    }
  }
  if (!restoredProgression) {
    state.progression = game::CampaignProgression::startNew();
    state.syncProgressionFromUiState();
  } else {
    if (state.talismanLoadout.isEmpty() && !state.progression.spellbook().equippedTalismans.empty()) {
      for (const auto &eq : state.progression.spellbook().equippedTalismans) {
        if (eq.alignment >= 3u)
          continue;
        if (const auto *spec = findCampaignSpellboxIngredientByMitemId(eq.ingredient)) {
          CampaignTalismanAssignment assign;
          assign.talismanId = QStringLiteral("talisman-%1-%2").arg(eq.alignment).arg(eq.slot);
          assign.itemId = QLatin1String(spec->id);
          assign.spellId = QStringLiteral("%1-a%2").arg(assign.itemId).arg(eq.alignment);
          assign.alignment = int(eq.alignment);
          state.talismanLoadout.push_back(std::move(assign));
        }
      }
    }
    for (const auto &[regId, rec] : state.regionProgress) {
      int rIdx = -1;
      int localNum = 0;
      if (regId.startsWith(QStringLiteral("celtic-region-"))) {
        rIdx = 0;
        localNum = regId.mid(14).toInt();
      } else if (regId.startsWith(QStringLiteral("greek-region-"))) {
        rIdx = 1;
        localNum = regId.mid(13).toInt();
      } else if (regId.startsWith(QStringLiteral("medieval-region-"))) {
        rIdx = 2;
        localNum = regId.mid(16).toInt();
      }
      if (rIdx >= 0 && localNum >= 1) {
        state.progression.restoreRegionHistory(
            std::uint32_t(rIdx), std::uint32_t(localNum), rec.victories, rec.attempts,
            std::uint32_t(std::clamp(rec.highestDifficulty, 0, 3)), rec.bestExperience,
            rec.maxExperience, rec.bestRatingMax, rec.bestRatingEarned);
      }
    }
  }
  state.progression.setUpgradePricingMode(game::UpgradePricingMode::pe32CharacterScreen);
  if (obj.contains(QStringLiteral("pe32_rating_max")) ||
      obj.contains(QStringLiteral("pe32_rating_earned"))) {
    game::Pe32CampaignRating rating;
    rating.ratingMax = static_cast<std::int32_t>(
        std::clamp<qint64>(obj.value(QStringLiteral("pe32_rating_max")).toInteger(0), 0,
                           std::numeric_limits<std::int32_t>::max()));
    rating.ratingEarned = static_cast<std::int32_t>(
        std::clamp<qint64>(obj.value(QStringLiteral("pe32_rating_earned")).toInteger(0), 0,
                           std::numeric_limits<std::int32_t>::max()));
    state.progression.setCampaignRating(rating);
  }
  const QString discMode = obj.value(QStringLiteral("spell_discovery_mode")).toString();
  state.spellDiscoveryMode = (discMode == QStringLiteral("pe32_portmanteau"))
                                 ? game::SpellDiscoveryMode::pe32FreePortmanteau
                                 : game::SpellDiscoveryMode::nativeXpResearch;

  return state;
}

} // namespace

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
  const QByteArray payload = QJsonDocument(stateToJson(state)).toJson(QJsonDocument::Indented);
  mnm::game::Bytes jsonBytes(payload.size());
  if (!payload.isEmpty())
    std::memcpy(jsonBytes.data(), payload.constData(), static_cast<std::size_t>(payload.size()));
  mnm::game::CommitResult writeRes;
  try {
    writeRes = mnm::game::atomicWriteSaveBytes(filePath, jsonBytes, true);
  } catch (const std::exception &e) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to commit save file: %1").arg(QString::fromUtf8(e.what()));
    return false;
  }
  if (!writeRes.durable) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to commit save file: %1")
                      .arg(QString::fromStdString(writeRes.detail));
    return false;
  }

  // Also publish a validated MNMCAMP v6 (.mnmc) sidecar so game::scanSaveDirectory can
  // inspect and verify campaign saves natively alongside checkpoints and replays.
  try {
    PureNativeCampaignState synced = state;
    synced.syncProgressionFromUiState();
    const auto mnmcBytes = synced.progression.exportBytes();
    if (!mnmcBytes.empty()) {
      const auto mnmcPath = saveDir / (id.toStdString() + ".mnmc");
      (void)mnm::game::atomicWriteSaveBytes(mnmcPath, mnmcBytes, true);
    }
  } catch (const std::exception &) {
    // Non-fatal: JSON save is already durably committed.
  }

  if (savedIdOut)
    *savedIdOut = id;
  return true;
}

std::optional<PureNativeCampaignState> loadPureNativeCampaignFile(
    const std::filesystem::path &filePath,
    QString *errorOut) {
  std::error_code ec;
  const auto st = std::filesystem::symlink_status(filePath, ec);
  if (ec || !std::filesystem::exists(st)) {
    if (errorOut)
      *errorOut = QStringLiteral("Save file does not exist");
    return std::nullopt;
  }
  if (std::filesystem::is_symlink(st)) {
    if (errorOut)
      *errorOut = QStringLiteral("Refusing to read symlinked save file");
    return std::nullopt;
  }
  if (!std::filesystem::is_regular_file(st)) {
    if (errorOut)
      *errorOut = QStringLiteral("Save path is not a regular file");
    return std::nullopt;
  }
  constexpr std::uintmax_t kMaxCampaignJsonBytes = 2u * 1024u * 1024u;
  const auto sz = std::filesystem::file_size(filePath, ec);
  if (ec || sz == 0u || sz > kMaxCampaignJsonBytes) {
    if (errorOut)
      *errorOut = QStringLiteral("Save JSON file is empty or exceeds size limit");
    return std::nullopt;
  }
  QFile in(QString::fromStdString(filePath.string()));
  if (!in.open(QIODevice::ReadOnly)) {
    if (errorOut)
      *errorOut = QStringLiteral("Cannot open save file: %1").arg(in.errorString());
    return std::nullopt;
  }
  const QByteArray payload = in.read(static_cast<qint64>(kMaxCampaignJsonBytes) + 1);
  if (payload.size() > static_cast<qint64>(kMaxCampaignJsonBytes)) {
    if (errorOut)
      *errorOut = QStringLiteral("Save JSON file grew beyond size limit");
    return std::nullopt;
  }
  QJsonParseError parseErr{};
  const auto doc = QJsonDocument::fromJson(payload, &parseErr);
  if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
    if (errorOut)
      *errorOut = QStringLiteral("Corrupt campaign save JSON: %1").arg(parseErr.errorString());
    return std::nullopt;
  }
  return stateFromJson(doc.object(), errorOut);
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
  return loadPureNativeCampaignFile(saveDir / (id.toStdString() + ".json"), errorOut);
}

std::vector<CampaignSaveEntry> listPureNativeCampaignSaves(
    const std::filesystem::path &saveDir,
    std::size_t *corruptSkippedOut) {
  if (corruptSkippedOut)
    *corruptSkippedOut = 0u;
  std::vector<CampaignSaveEntry> entries;
  std::error_code ec;
  const auto dirSt = std::filesystem::symlink_status(saveDir, ec);
  if (ec || std::filesystem::is_symlink(dirSt) || !std::filesystem::is_directory(dirSt))
    return entries;

  for (const auto &item : std::filesystem::directory_iterator(saveDir, ec)) {
    std::error_code itemEc;
    const auto st = item.symlink_status(itemEc);
    if (itemEc || std::filesystem::is_symlink(st) || !std::filesystem::is_regular_file(st))
      continue;
    if (toLowerAscii(item.path().extension().string()) != ".json")
      continue;
    if (item.path().filename() == "preferences.json")
      continue;
    const QString id = QString::fromStdString(item.path().stem().string());
    const auto loaded = loadPureNativeCampaignFile(item.path());
    if (!loaded) {
      if (corruptSkippedOut)
        ++(*corruptSkippedOut);
      continue;
    }
    CampaignSaveEntry entry;
    entry.id = id;
    entry.fileName = QString::fromStdString(item.path().filename().string());
    entry.path = item.path();
    entry.savedTimestampUtc = loaded->savedTimestampUtc.trimmed();
    QString savedLabel;
    if (!entry.savedTimestampUtc.isEmpty()) {
      const QDateTime parsed = QDateTime::fromString(entry.savedTimestampUtc, Qt::ISODate);
      savedLabel = parsed.isValid()
                       ? parsed.toUTC().toString(QStringLiteral("yyyy-MM-dd HH:mm 'UTC'"))
                       : entry.savedTimestampUtc;
    }
    entry.summary = QStringLiteral("%1 (%2) • %3 regions cleared • %4 XP • %5 spells • %6 Grimoire")
                        .arg(loaded->wizardName, loaded->wizardRating())
                        .arg(qulonglong(loaded->completedRegionCount()))
                        .arg(loaded->experiencePoints)
                        .arg(qulonglong(loaded->progression.spellbook().unlockedSpells.size()))
                        .arg(qulonglong(loaded->progression.spellbook().grimoire.size()));
    if (!savedLabel.isEmpty())
      entry.summary += QStringLiteral("\nSaved: %1").arg(savedLabel);
    entries.push_back(std::move(entry));
  }
  std::sort(entries.begin(), entries.end(),
            [](const CampaignSaveEntry &a, const CampaignSaveEntry &b) {
              if (a.savedTimestampUtc != b.savedTimestampUtc) {
                if (a.savedTimestampUtc.isEmpty())
                  return false;
                if (b.savedTimestampUtc.isEmpty())
                  return true;
                return a.savedTimestampUtc > b.savedTimestampUtc;
              }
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
  mnm::game::CommitResult delRes;
  try {
    delRes = mnm::game::deleteSaveEntry(saveDir, id.toStdString() + ".json");
  } catch (const std::exception &e) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to remove save file: %1").arg(QString::fromUtf8(e.what()));
    return false;
  }
  if (!delRes.durable) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to remove save file: %1")
                      .arg(QString::fromStdString(delRes.detail));
    return false;
  }
  try {
    (void)mnm::game::deleteSaveEntry(saveDir, id.toStdString() + ".mnmc");
  } catch (const std::exception &) {
  }
  return true;
}

bool renamePureNativeCampaignSave(const std::filesystem::path &saveDir,
                                  const QString &oldSaveId,
                                  const QString &newSaveName,
                                  QString *newIdOut,
                                  QString *errorOut) {
  const QString oldId = sanitizeSaveId(oldSaveId);
  const QString newId = sanitizeSaveId(newSaveName);
  if (oldId.isEmpty() || newId.isEmpty()) {
    if (errorOut)
      *errorOut = QStringLiteral("Enter a valid save name using letters, digits, '-' or '_'");
    return false;
  }
  if (oldId == newId) {
    if (newIdOut)
      *newIdOut = newId;
    return true;
  }
  mnm::game::CommitResult renJson;
  try {
    renJson = mnm::game::renameSaveEntry(
        saveDir, oldId.toStdString() + ".json", newId.toStdString() + ".json", false);
  } catch (const std::exception &e) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to rename save: %1").arg(QString::fromUtf8(e.what()));
    return false;
  }
  if (!renJson.durable) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to rename save: %1")
                      .arg(QString::fromStdString(renJson.detail));
    return false;
  }
  std::error_code ec;
  if (std::filesystem::is_regular_file(saveDir / (oldId.toStdString() + ".mnmc"), ec)) {
    try {
      (void)mnm::game::renameSaveEntry(
          saveDir, oldId.toStdString() + ".mnmc", newId.toStdString() + ".mnmc", true);
    } catch (const std::exception &) {
    }
  }
  if (newIdOut)
    *newIdOut = newId;
  return true;
}

bool exportPureNativeCampaignSave(const std::filesystem::path &saveDir,
                                  const QString &saveId,
                                  const std::filesystem::path &destPath,
                                  bool overwrite,
                                  QString *errorOut) {
  const QString id = sanitizeSaveId(saveId);
  if (id.isEmpty()) {
    if (errorOut)
      *errorOut = QStringLiteral("Invalid save identifier");
    return false;
  }
  const std::string extLow = toLowerAscii(destPath.extension().string());
  const auto mnmcPath = saveDir / (id.toStdString() + ".mnmc");
  const auto jsonPath = saveDir / (id.toStdString() + ".json");
  std::error_code ec;
  const std::filesystem::path sourcePath =
      (extLow == ".mnmc" && std::filesystem::is_regular_file(mnmcPath, ec)) ? mnmcPath : jsonPath;
  mnm::game::CommitResult res;
  try {
    res = mnm::game::exportSaveEntry(sourcePath, destPath, overwrite);
  } catch (const std::exception &e) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to export save: %1").arg(QString::fromUtf8(e.what()));
    return false;
  }
  if (!res.durable) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to export save: %1")
                      .arg(QString::fromStdString(res.detail));
    return false;
  }
  return true;
}

bool autosavePureNativeCampaign(const std::filesystem::path &saveDir,
                                const PureNativeCampaignState &state,
                                std::size_t maxSlots,
                                QString *savedIdOut,
                                QString *errorOut) {
  const std::size_t slots = std::clamp<std::size_t>(maxSlots, 1u, 10u);
  const auto autosaveDir = saveDir / "autosaves";
  std::error_code ec;
  std::filesystem::create_directories(autosaveDir, ec);
  if (ec) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to create autosaves directory: %1")
                      .arg(QString::fromStdString(ec.message()));
    return false;
  }
  // Rotate autosave-(slots-1) -> autosave-slots ... autosave-1 -> autosave-2.
  for (std::size_t i = slots; i > 1u; --i) {
    const std::string srcStem = "autosave-" + std::to_string(i - 1u);
    const std::string dstStem = "autosave-" + std::to_string(i);
    try {
      if (std::filesystem::is_regular_file(autosaveDir / (srcStem + ".json"), ec))
        (void)mnm::game::renameSaveEntry(autosaveDir, srcStem + ".json", dstStem + ".json", true);
      if (std::filesystem::is_regular_file(autosaveDir / (srcStem + ".mnmc"), ec))
        (void)mnm::game::renameSaveEntry(autosaveDir, srcStem + ".mnmc", dstStem + ".mnmc", true);
    } catch (const std::exception &) {
    }
  }
  return savePureNativeCampaign(autosaveDir, QStringLiteral("autosave-1"), state, savedIdOut,
                                errorOut);
}

std::optional<PureNativeCampaignState> loadPureNativeCampaignFromMnmc(
    const std::filesystem::path &mnmcPath,
    const std::array<std::vector<CampaignRegionRecord>, 3> &regions,
    QString *errorOut) {
  const auto meta = mnm::game::inspectSaveFile(mnmcPath);
  if (!meta.valid || meta.format != mnm::game::SaveFormatKind::campaignState) {
    if (errorOut)
      *errorOut = QStringLiteral("Invalid MNMCAMP save: %1")
                      .arg(QString::fromStdString(meta.errorDetail));
    return std::nullopt;
  }
  std::ifstream in(mnmcPath, std::ios::binary);
  if (!in) {
    if (errorOut)
      *errorOut = QStringLiteral("Cannot open MNMCAMP file");
    return std::nullopt;
  }
  mnm::game::Bytes raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  try {
    const auto decoded = mnm::game::decodeCampaign(raw);
    PureNativeCampaignState state = createNewPureNativeCampaign(regions);
    state.progression = mnm::game::CampaignProgression::fromCampaignState(decoded);
    state.progression.setUpgradePricingMode(mnm::game::UpgradePricingMode::pe32CharacterScreen);
    state.activeRealm = std::clamp(int(state.progression.activeRealmIndex()), 0, 2);
    state.syncUiStateFromProgression();
    const auto &sb = state.progression.spellbook();
    state.importedOwnedIngredients.assign(sb.ownedIngredients.begin(), sb.ownedIngredients.end());
    state.importedUnlockedSpells.assign(sb.unlockedSpells.begin(), sb.unlockedSpells.end());
    state.campaignId = QString::fromStdString(decoded.identity.id);
    if (!decoded.player.empty())
      state.wizardName = QString::fromStdString(decoded.player);
    state.defaultDifficulty = std::clamp(int(decoded.difficulty), 0, 3);
    for (int r = 0; r < 3; ++r) {
      for (const auto &rec : regions[std::size_t(r)]) {
        const auto &prog =
            state.progression.regionRecord(std::uint32_t(r), std::uint32_t(rec.regionNumber));
        if (prog.completed) {
          CompletedRegionStats stats;
          stats.victories = std::max(1u, prog.victories);
          stats.attempts = std::max(stats.victories, prog.attempts);
          stats.bestExperience = std::uint32_t(prog.bestExperience);
          stats.highestDifficulty = std::clamp(int(prog.highestDifficulty), 0, 3);
          state.regionProgress[rec.id] = stats;
        }
      }
    }
    state.realmTutorialSeen = (state.completedRegionCount() > 0u);
    return state;
  } catch (const std::exception &e) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to decode MNMCAMP save: %1").arg(QString::fromUtf8(e.what()));
    return std::nullopt;
  }
}

bool savePureNativeCampaignWithMnmcamp(const std::filesystem::path &saveDir,
                                       const QString &saveName,
                                       const PureNativeCampaignState &state,
                                       const std::vector<std::uint8_t> &encodedMnmcamp,
                                       QString *savedIdOut,
                                       QString *errorOut) {
  QString savedId;
  if (!savePureNativeCampaign(saveDir, saveName, state, &savedId, errorOut))
    return false;

  if (!encodedMnmcamp.empty()) {
    const auto mnmcPath = saveDir / (savedId.toStdString() + ".mnmc");
    mnm::game::CommitResult mnmcRes;
    try {
      mnmcRes = mnm::game::atomicWriteSaveBytes(mnmcPath, encodedMnmcamp, true);
    } catch (const std::exception &e) {
      if (errorOut)
        *errorOut = QStringLiteral("Failed to commit MNMCAMP v6 file: %1")
                        .arg(QString::fromUtf8(e.what()));
      return false;
    }
    if (!mnmcRes.durable) {
      if (errorOut)
        *errorOut = QStringLiteral("Failed to commit MNMCAMP v6 file: %1")
                        .arg(QString::fromStdString(mnmcRes.detail));
      return false;
    }
  }
  if (savedIdOut)
    *savedIdOut = savedId;
  return true;
}

std::optional<PureNativeCampaignPreferences> loadPureNativeCampaignPreferences(
    const std::filesystem::path &saveDir,
    QString *errorOut) {
  const auto filePath = saveDir / "preferences.json";
  std::error_code ec;
  const auto st = std::filesystem::symlink_status(filePath, ec);
  if (ec || !std::filesystem::exists(st))
    return std::nullopt;
  if (std::filesystem::is_symlink(st) || !std::filesystem::is_regular_file(st)) {
    if (errorOut)
      *errorOut = QStringLiteral("Refusing non-regular or symlinked preferences file");
    return std::nullopt;
  }
  constexpr std::uintmax_t kMaxPrefsBytes = 256u * 1024u;
  const auto sz = std::filesystem::file_size(filePath, ec);
  if (ec || sz == 0u || sz > kMaxPrefsBytes) {
    if (errorOut)
      *errorOut = QStringLiteral("Preferences file is empty or exceeds size limit");
    return std::nullopt;
  }
  QFile in(QString::fromStdString(filePath.string()));
  if (!in.open(QIODevice::ReadOnly)) {
    if (errorOut)
      *errorOut = QStringLiteral("Cannot open preferences file: %1").arg(in.errorString());
    return std::nullopt;
  }
  const QByteArray payload = in.read(static_cast<qint64>(kMaxPrefsBytes) + 1);
  if (payload.size() > static_cast<qint64>(kMaxPrefsBytes)) {
    if (errorOut)
      *errorOut = QStringLiteral("Preferences file exceeds size limit");
    return std::nullopt;
  }
  QJsonParseError parseErr{};
  const auto doc = QJsonDocument::fromJson(payload, &parseErr);
  if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
    if (errorOut)
      *errorOut = QStringLiteral("Corrupt preferences JSON: %1").arg(parseErr.errorString());
    return std::nullopt;
  }
  const auto obj = doc.object();
  if (obj.value(QStringLiteral("schema")).toInt(-1) !=
      PureNativeCampaignPreferences::kSchemaVersion) {
    if (errorOut)
      *errorOut = QStringLiteral("Unsupported preferences schema");
    return std::nullopt;
  }
  PureNativeCampaignPreferences prefs;
  prefs.musicLevel = std::clamp(obj.value(QStringLiteral("music_level")).toInt(-1500), -5000, 0);
  prefs.soundLevel = std::clamp(obj.value(QStringLiteral("sound_level")).toInt(-1000), -5000, 0);
  prefs.scaling = std::clamp(obj.value(QStringLiteral("scaling")).toInt(0), 0, 2);
  prefs.fullscreen = obj.value(QStringLiteral("fullscreen")).toBool(false);
  prefs.difficulty = std::clamp(obj.value(QStringLiteral("difficulty")).toInt(0), 0, 3);
  prefs.resolution = std::clamp(obj.value(QStringLiteral("resolution")).toInt(0), 0, 1);
  prefs.animation = std::clamp(obj.value(QStringLiteral("animation")).toInt(0), 0, 1);
  prefs.dialogueSpeed = std::clamp(obj.value(QStringLiteral("dialogue_speed")).toInt(1), 0, 2);
  prefs.gameSpeed = std::clamp(obj.value(QStringLiteral("game_speed")).toInt(1), 0, 2);
  prefs.borderPicture = obj.value(QStringLiteral("border_picture")).toBool(true);
  prefs.creatureTitles = obj.value(QStringLiteral("creature_titles")).toBool(true);
  return prefs;
}

bool savePureNativeCampaignPreferences(const std::filesystem::path &saveDir,
                                       const PureNativeCampaignPreferences &prefs,
                                       QString *errorOut) {
  std::error_code ec;
  std::filesystem::create_directories(saveDir, ec);
  if (ec) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to create save directory: %1")
                      .arg(QString::fromStdString(ec.message()));
    return false;
  }
  const auto filePath = saveDir / "preferences.json";
  const auto existingSt = std::filesystem::symlink_status(filePath, ec);
  if (!ec && std::filesystem::is_symlink(existingSt)) {
    if (errorOut)
      *errorOut = QStringLiteral("Refusing to write through symlinked preferences file");
    return false;
  }
  QSaveFile out(QString::fromStdString(filePath.string()));
  if (!out.open(QIODevice::WriteOnly)) {
    if (errorOut)
      *errorOut = QStringLiteral("Cannot open preferences file for writing: %1")
                      .arg(out.errorString());
    return false;
  }
  const QJsonObject obj{
      {"schema", PureNativeCampaignPreferences::kSchemaVersion},
      {"music_level", std::clamp(prefs.musicLevel, -5000, 0)},
      {"sound_level", std::clamp(prefs.soundLevel, -5000, 0)},
      {"scaling", std::clamp(prefs.scaling, 0, 2)},
      {"fullscreen", prefs.fullscreen},
      {"difficulty", std::clamp(prefs.difficulty, 0, 3)},
      {"resolution", std::clamp(prefs.resolution, 0, 1)},
      {"animation", std::clamp(prefs.animation, 0, 1)},
      {"dialogue_speed", std::clamp(prefs.dialogueSpeed, 0, 2)},
      {"game_speed", std::clamp(prefs.gameSpeed, 0, 2)},
      {"border_picture", prefs.borderPicture},
      {"creature_titles", prefs.creatureTitles},
  };
  const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Indented);
  if (out.write(payload) != payload.size() || !out.commit()) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to commit preferences file: %1").arg(out.errorString());
    return false;
  }
  return true;
}

} // namespace mnm::shell
