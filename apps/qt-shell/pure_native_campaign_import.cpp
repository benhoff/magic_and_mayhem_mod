#include "pure_native_campaign_state.hpp"
#include "pure_native_campaign_state_internal.hpp"
#include "../../assets/persistence.hpp"
#include "../../assets/save_world.hpp"
#include "../../game/persistence/campaign.hpp"
#include "../../game/persistence/campaign_import.hpp"
#include <QDateTime>
#include <QStringList>
#include <algorithm>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace mnm::shell {
namespace {

using campaign_detail::sanitizeSaveId;
using campaign_detail::toLowerAscii;

} // namespace

QString formatSaveLibraryDetail(const UnifiedSaveLibraryItem &item) {
  QStringList lines;
  lines << QStringLiteral("File: %1").arg(QString::fromStdString(item.path.string()));
  lines << QStringLiteral("Format: %1 (v%2) • %3 bytes • Status: %4")
               .arg(item.formatLabel)
               .arg(item.metadata.formatVersion)
               .arg(qulonglong(item.metadata.sizeBytes))
               .arg(item.valid ? QStringLiteral("Valid") : QStringLiteral("Invalid / Corrupt"));
  if (item.metadata.digestFnv1a64 != 0u) {
    lines << QStringLiteral("Digest (FNV-1a64): 0x%1")
                 .arg(QString::number(qulonglong(item.metadata.digestFnv1a64), 16).rightJustified(16, QLatin1Char('0')));
  }
  if (!item.summary.isEmpty())
    lines << QStringLiteral("Summary: %1").arg(item.summary);
  if (item.valid && item.metadata.isLegacyImportCandidate) {
    lines << QStringLiteral("Action: Click 'Import .sav' to convert this 1998 save into a native MNMCAMP v6 campaign slot.");
  }
  if (!item.valid && !item.metadata.errorDetail.empty())
    lines << QStringLiteral("Error: %1").arg(QString::fromStdString(item.metadata.errorDetail));
  return lines.join(QLatin1Char('\n'));
}

UnifiedSaveLibraryReport scanUnifiedSaveLibrary(const std::filesystem::path &saveDir,
                                                const std::filesystem::path &legacySaveDir) {
  UnifiedSaveLibraryReport report;
  auto scanOneDir = [&](const std::filesystem::path &dir, bool isAutosaveDir, bool isCheckpointDir,
                        bool isReplayDir, bool legacyOnlyDir) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec))
      return;
    mnm::game::SaveScanOptions scanOpts;
    scanOpts.validOnly = false;
    scanOpts.includeUnknownFiles = true;
    scanOpts.sortOrder = mnm::game::SaveSortOrder::modifiedDescending;

    mnm::game::SaveLibraryIndex idx;
    try {
      idx = mnm::game::scanSaveDirectory(dir, scanOpts);
    } catch (const std::exception &) {
      return;
    }
    report.skippedSymlinks += idx.skippedSymlinkCount;

    // Index valid .mnmc sidecars by stem so JSON+MNMCAMP pairs render as one entry.
    std::map<std::string, mnm::game::SaveEntryMetadata> mnmcByStem;
    for (const auto &e : idx.entries) {
      if (toLowerAscii(e.path.extension().string()) == ".mnmc" && e.valid)
        mnmcByStem.emplace(e.path.stem().string(), e);
    }
    std::set<std::string> pairedMnmcStems;

    for (const auto &e : idx.entries) {
      const std::string extLow = toLowerAscii(e.path.extension().string());
      if (e.filename == "preferences.json")
        continue;

      if (legacyOnlyDir && e.format != mnm::game::SaveFormatKind::legacyOriginalSave)
        continue;
      if (extLow == ".json" && !isCheckpointDir && !isReplayDir) {
        const std::string stem = e.path.stem().string();
        QString jsonErr;
        const auto loaded = loadPureNativeCampaignFile(e.path, &jsonErr);
        UnifiedSaveLibraryItem item;
        item.directory = dir;
        item.filename = e.filename;
        item.path = e.path;
        item.campaignSaveId = QString::fromStdString(stem);
        item.isJsonCampaign = true;
        item.modifiedEpochSeconds = e.modifiedEpochSeconds;
        item.metadata = e;
        if (loaded) {
          item.valid = true;
          item.category =
              isAutosaveDir ? SaveLibraryCategory::Autosaves : SaveLibraryCategory::Campaigns;
          item.displayTitle =
              QStringLiteral("%1%2").arg(isAutosaveDir ? QStringLiteral("[Auto] ") : QString(),
                                         QString::fromStdString(stem));
          if (const auto it = mnmcByStem.find(stem); it != mnmcByStem.end()) {
            pairedMnmcStems.insert(stem);
            item.companionPath = it->second.path;
            item.metadata = it->second;
            item.formatLabel = QStringLiteral("Campaign (JSON + MNMCAMP)");
          } else {
            item.formatLabel = QStringLiteral("Campaign (JSON)");
          }
          item.summary =
              QStringLiteral("%1 (%2) • %3 regions • %4 XP • %5 spells")
                  .arg(loaded->wizardName, loaded->wizardRating())
                  .arg(qulonglong(loaded->completedRegionCount()))
                  .arg(loaded->experiencePoints)
                  .arg(qulonglong(loaded->progression.spellbook().unlockedSpells.size()));
          ++report.validCount;
        } else {
          item.valid = false;
          item.category = SaveLibraryCategory::Invalid;
          item.displayTitle = QString::fromStdString(e.filename);
          item.formatLabel = QStringLiteral("Campaign JSON");
          item.metadata.errorDetail = jsonErr.toStdString();
          item.summary = QStringLiteral("Corrupt JSON save");
          ++report.invalidCount;
        }
        item.detailText = formatSaveLibraryDetail(item);
        report.items.push_back(std::move(item));
        continue;
      }

      if (extLow == ".mnmc" && !isCheckpointDir && !isReplayDir) {
        const std::string stem = e.path.stem().string();
        if (e.valid && pairedMnmcStems.count(stem) > 0u)
          continue;
        if (e.valid && std::filesystem::is_regular_file(dir / (stem + ".json"), ec))
          continue;
      }

      UnifiedSaveLibraryItem item;
      item.directory = dir;
      item.filename = e.filename;
      item.path = e.path;
      item.displayTitle = QString::fromStdString(e.filename);
      item.formatLabel = QString::fromUtf8(mnm::game::saveFormatName(e.format).data(),
                                           int(mnm::game::saveFormatName(e.format).size()));
      item.valid = e.valid;
      item.modifiedEpochSeconds = e.modifiedEpochSeconds;
      item.metadata = e;

      if (!e.valid) {
        item.category = SaveLibraryCategory::Invalid;
        item.summary = QString::fromStdString(
            e.errorDetail.empty() ? std::string("Unrecognized or corrupt file") : e.errorDetail);
        ++report.invalidCount;
      } else {
        ++report.validCount;
        switch (e.format) {
        case mnm::game::SaveFormatKind::campaignState:
        case mnm::game::SaveFormatKind::campaignCheckpoint:
          item.category =
              isAutosaveDir ? SaveLibraryCategory::Autosaves : SaveLibraryCategory::Campaigns;
          item.summary = QStringLiteral("%1 • %2 • %3 regions • %4 XP")
                             .arg(QString::fromStdString(e.player),
                                  QString::fromStdString(e.realm))
                             .arg(e.completedRegionCount)
                             .arg(qlonglong(e.experience));
          break;
        case mnm::game::SaveFormatKind::missionCheckpoint:
        case mnm::game::SaveFormatKind::realmBattleSnapshot:
        case mnm::game::SaveFormatKind::skirmishSnapshot:
        case mnm::game::SaveFormatKind::wizardEncounterSnapshot:
        case mnm::game::SaveFormatKind::worldSnapshot:
        case mnm::game::SaveFormatKind::doorCheckpoint:
          item.category = SaveLibraryCategory::Checkpoints;
          item.summary = QStringLiteral("%1 • tick %2 • %3 actors")
                             .arg(e.realm.empty() ? item.formatLabel
                                                  : QString::fromStdString(e.realm + "/" + e.region))
                             .arg(qulonglong(e.tick))
                             .arg(e.actorCount);
          break;
        case mnm::game::SaveFormatKind::battleReplay:
          item.category = SaveLibraryCategory::Replays;
          item.summary = QStringLiteral("%1 • %2 • %3t • %4 cmds • %5 ck")
                             .arg(QString::fromStdString(e.scenarioId),
                                  QString::fromStdString(e.mode))
                             .arg(qulonglong(e.tick))
                             .arg(e.inputCount)
                             .arg(e.checkpointCount);
          break;
        case mnm::game::SaveFormatKind::legacyOriginalSave: {
          item.category = SaveLibraryCategory::LegacySaves;
          QStringList parts;
          parts << QStringLiteral("Original 1998 SAV v%1").arg(e.formatVersion);
          if (!e.realm.empty())
            parts << QString::fromStdString(e.realm);
          if (!e.mode.empty())
            parts << QString::fromStdString(e.mode);
          item.summary = parts.join(QStringLiteral(" • ")) + QStringLiteral(" (import candidate)");
          break;
        }
        case mnm::game::SaveFormatKind::unknown:
          item.category = SaveLibraryCategory::Invalid;
          item.valid = false;
          item.summary = QStringLiteral("Unknown format");
          --report.validCount;
          ++report.invalidCount;
          break;
        }
      }
      item.detailText = formatSaveLibraryDetail(item);
      report.items.push_back(std::move(item));
    }
  };

  scanOneDir(saveDir, false, false, false, false);
  scanOneDir(saveDir / "autosaves", true, false, false, false);
  scanOneDir(saveDir / "checkpoints", false, true, false, false);
  scanOneDir(saveDir / "replays", false, false, true, false);
  if (!legacySaveDir.empty()) {
    std::error_code eqEc;
    const bool sameDir = std::filesystem::equivalent(legacySaveDir, saveDir, eqEc);
    if (eqEc || !sameDir)
      scanOneDir(legacySaveDir, false, false, false, true);
  }

  std::sort(report.items.begin(), report.items.end(),
            [](const UnifiedSaveLibraryItem &a, const UnifiedSaveLibraryItem &b) {
              if (a.valid != b.valid)
                return a.valid > b.valid;
              if (a.modifiedEpochSeconds != b.modifiedEpochSeconds)
                return a.modifiedEpochSeconds > b.modifiedEpochSeconds;
              return a.filename < b.filename;
            });
  return report;
}

OriginalSaveImportResult importOriginalCampaignSaveFile(
    const std::filesystem::path &savPath,
    const std::array<std::vector<CampaignRegionRecord>, 3> &regions,
    bool allowStripActiveBattle) {
  OriginalSaveImportResult out;
  std::error_code ec;
  const auto savSt = std::filesystem::symlink_status(savPath, ec);
  if (ec || !std::filesystem::exists(savSt)) {
    out.error = QStringLiteral("Original save file does not exist: %1")
                    .arg(QString::fromStdString(savPath.string()));
    return out;
  }
  if (std::filesystem::is_symlink(savSt)) {
    out.error = QStringLiteral("Refusing to import symlinked original save file: %1")
                    .arg(QString::fromStdString(savPath.string()));
    return out;
  }
  if (!std::filesystem::is_regular_file(savSt)) {
    out.error = QStringLiteral("Original save path is not a regular file: %1")
                    .arg(QString::fromStdString(savPath.string()));
    return out;
  }

  const mnm::assets::PersistenceLimits limits;
  const auto fileSize = std::filesystem::file_size(savPath, ec);
  if (ec || fileSize == 0u || fileSize > limits.inputBytes) {
    out.error = QStringLiteral("Original save file size is invalid or exceeds %1 bytes")
                    .arg(limits.inputBytes);
    return out;
  }

  std::ifstream in(savPath, std::ios::binary);
  if (!in) {
    out.error = QStringLiteral("Cannot open original save file: %1")
                    .arg(QString::fromStdString(savPath.string()));
    return out;
  }
  mnm::assets::Bytes raw(static_cast<std::size_t>(fileSize));
  if (!in.read(reinterpret_cast<char *>(raw.data()), static_cast<std::streamsize>(raw.size()))) {
    out.error = QStringLiteral("Failed to read original save file");
    return out;
  }

  const std::string extLow = toLowerAscii(savPath.extension().string());
  const bool hasUnpackedSavMagic =
      raw.size() >= 4u && raw[0] == 'S' && raw[1] == 'A' && raw[2] == 'V' && raw[3] == 0u;
  const bool unpacked = (extLow == ".vas") || hasUnpackedSavMagic;

  mnm::assets::Bytes decodedBytes;
  if (unpacked) {
    decodedBytes = std::move(raw);
  } else {
    auto container = mnm::assets::decodePackedContainer(
        raw, limits, mnm::assets::ContainerTransform::noCdSave);
    if (const auto *err = std::get_if<mnm::assets::PersistenceError>(&container)) {
      out.error = QStringLiteral("Invalid packed .sav container: %1")
                      .arg(QString::fromStdString(err->detail));
      return out;
    }
    decodedBytes = std::move(std::get<mnm::assets::PackedContainer>(container).decoded);
  }

  auto savedGameRes = mnm::assets::decodeSavedGame(decodedBytes, limits);
  if (const auto *err = std::get_if<mnm::assets::PersistenceError>(&savedGameRes)) {
    out.error = QStringLiteral("Invalid original save structure: %1")
                    .arg(QString::fromStdString(err->detail));
    return out;
  }

  const auto &savedGame = std::get<mnm::assets::SavedGame>(savedGameRes);
  auto campaignRes = mnm::assets::decodeSavedCampaign(savedGame);
  if (const auto *err = std::get_if<mnm::assets::PersistenceError>(&campaignRes)) {
    out.error = QStringLiteral("Original campaign save validation failed: %1")
                    .arg(QString::fromStdString(err->detail));
    return out;
  }
  const auto &saved = std::get<mnm::assets::SavedCampaignProgress>(campaignRes);
  out.decodedCampaign = saved;
  if (saved.hasActiveBattle) {
    auto worldRes = mnm::assets::decodeSavedWorld(savedGame);
    if (auto *world = std::get_if<mnm::assets::SavedWorld>(&worldRes)) {
      out.hasResumableBattle = true;
      out.decodedWorld = std::move(*world);
    }
  }

  const QString stem = sanitizeSaveId(QString::fromStdString(savPath.stem().string()));
  const QString suggestedId = stem.isEmpty() ? QStringLiteral("imported-save") : stem;

  mnm::game::CampaignImportOptions importOpts;
  importOpts.identity = {"import-" + suggestedId.toStdString(), "nocd-v20"};
  importOpts.activeBattlePolicy = allowStripActiveBattle
                                      ? mnm::game::ActiveBattleImportPolicy::stripActiveBattle
                                      : mnm::game::ActiveBattleImportPolicy::refuse;

  mnm::game::CampaignImportResult imported;
  try {
    imported = mnm::game::importOriginalCampaign(saved, importOpts);
  } catch (const std::exception &e) {
    if (saved.hasActiveBattle && !allowStripActiveBattle) {
      out.status = OriginalSaveImportStatus::ActiveBattleRefused;
      out.hadActiveBattle = true;
      if (saved.activeBattleMapPath)
        out.activeBattleMapPath = QString::fromStdString(*saved.activeBattleMapPath);
      out.activeBattleRegionId = saved.activeBattleRegionId;
      out.error = QString::fromUtf8(e.what());
      return out;
    }
    out.error = QStringLiteral("MNMCAMP v6 campaign import failed: %1")
                    .arg(QString::fromUtf8(e.what()));
    return out;
  }

  try {
    out.encodedMnmcamp = mnm::game::encodeCampaign(imported.state, importOpts.limits);
    (void)mnm::game::decodeCampaign(out.encodedMnmcamp, importOpts.limits);
  } catch (const std::exception &e) {
    out.error = QStringLiteral("MNMCAMP v6 round-trip verification failed: %1")
                    .arg(QString::fromUtf8(e.what()));
    return out;
  }

  // Map validated MNMCAMP v6 CampaignState into PureNativeCampaignState.
  PureNativeCampaignState state = createNewPureNativeCampaign(regions);
  state.campaignId = QString::fromStdString(imported.state.identity.id);
  state.wizardName = QString::fromStdString(imported.state.player);
  state.defaultDifficulty = std::clamp(int(imported.state.difficulty), 0, 3);

  const std::string realmLow = toLowerAscii(imported.state.realm);
  int realmIndex = 0;
  if (realmLow == "greek")
    realmIndex = 1;
  else if (realmLow == "medieval")
    realmIndex = 2;
  state.activeRealm = realmIndex;
  state.realmTutorialSeen = true;

  // Ensure prior realms are marked conquered so the imported realm is accessible.
  if (realmIndex >= 1) {
    auto &celticFinal = state.regionProgress[QStringLiteral("celtic-region-8")];
    celticFinal.victories = std::max(1u, celticFinal.victories);
    celticFinal.attempts = std::max(1u, celticFinal.attempts);
  }
  if (realmIndex >= 2) {
    auto &greekFinal = state.regionProgress[QStringLiteral("greek-region-12")];
    greekFinal.victories = std::max(1u, greekFinal.victories);
    greekFinal.attempts = std::max(1u, greekFinal.attempts);
  }

  if (!imported.state.realms.empty()) {
    const auto &srcRegions = imported.state.realms.front().regions;
    const auto &uiRegions = regions[std::size_t(realmIndex)];
    const std::size_t count = std::min(srcRegions.size(), uiRegions.size());
    for (std::size_t i = 0; i < count; ++i) {
      if (uiRegions[i].isShipNode)
        continue;
      state.regionDifficulties[uiRegions[i].id] = state.defaultDifficulty;
      if (srcRegions[i].completed) {
        CompletedRegionStats rec;
        rec.victories = 1u;
        rec.attempts = 1u;
        rec.highestDifficulty = state.defaultDifficulty;
        state.regionProgress[uiRegions[i].id] = rec;
      }
    }
  }

  // Map player wizard stats, experience, and spellbox loadout.
  const mnm::game::CampaignWizard *playerWiz = nullptr;
  for (const auto &w : imported.state.wizards) {
    if (w.id == imported.state.player) {
      playerWiz = &w;
      break;
    }
  }
  if (playerWiz) {
    state.experiencePoints =
        int(std::min<std::uint64_t>(playerWiz->experience,
                                    std::uint64_t(std::numeric_limits<int>::max())));
    state.totalExperienceEarned = playerWiz->experience;
    for (std::size_t i = 0; i < 6; ++i)
      state.stats[i] = playerWiz->attributes[i];
  }

  if (imported.state.spellbook) {
    const auto &sb = *imported.state.spellbook;
    const auto &uiRegions = regions[std::size_t(realmIndex)];
    if (!uiRegions.empty() && sb.playerLocation >= 1u) {
      const std::size_t idx =
          std::min<std::size_t>(uiRegions.size() - 1u, std::size_t(sb.playerLocation - 1u));
      state.selectedRegionIds[std::size_t(realmIndex)] = uiRegions[idx].id;
    }
    state.importedOwnedIngredients.assign(sb.ownedIngredients.begin(), sb.ownedIngredients.end());
    state.importedUnlockedSpells.assign(sb.unlockedSpells.begin(), sb.unlockedSpells.end());
    for (const auto &eq : sb.equippedTalismans) {
      if (eq.alignment >= 3u)
        continue;
      const auto *matched = findCampaignSpellboxIngredientByMitemId(eq.ingredient);
      if (!matched)
        continue;
      CampaignTalismanAssignment assign;
      assign.talismanId = QStringLiteral("talisman-%1-%2").arg(eq.alignment).arg(eq.slot);
      assign.itemId = QLatin1String(matched->id);
      assign.spellId = QStringLiteral("%1-a%2").arg(assign.itemId).arg(eq.alignment);
      assign.alignment = int(eq.alignment);
      state.talismanLoadout.push_back(std::move(assign));
    }
  }

  // Apply cross-realm ScriptState regions44 completion flags (Celtic 0..7, Greek 8..19, Medieval 20..35).
  for (std::uint32_t globalIdx : imported.completedGlobalRegionFlags) {
    int targetRealm = -1;
    std::size_t localIdx = 0u;
    if (globalIdx < 8u) {
      targetRealm = 0;
      localIdx = globalIdx;
    } else if (globalIdx < 20u) {
      targetRealm = 1;
      localIdx = globalIdx - 8u;
    } else if (globalIdx < 36u) {
      targetRealm = 2;
      localIdx = globalIdx - 20u;
    }
    if (targetRealm >= 0 && localIdx < regions[std::size_t(targetRealm)].size()) {
      const QString &regId = regions[std::size_t(targetRealm)][localIdx].id;
      auto &rec = state.regionProgress[regId];
      rec.victories = std::max(1u, rec.victories);
      rec.attempts = std::max(1u, rec.attempts);
      rec.highestDifficulty = std::max(rec.highestDifficulty, state.defaultDifficulty);
    }
  }

  // Import cross-mission ScriptState permanent character deaths (DEAD_IN_CAMPAIGN == 5)
  // and persistent EVT script flags (0..59).
  for (const auto &ch : imported.scriptCharacters) {
    if (ch.campaignStatus == 5) {
      const std::string low = toLowerAscii(ch.name);
      if (!low.empty())
        state.deadCampaignCharacters.insert(low);
    }
  }
  for (std::uint32_t flagId : imported.scriptFlags) {
    if (flagId < 60u)
      state.campaignScriptFlags.insert(static_cast<std::int32_t>(flagId));
  }

  state.savedTimestampUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
  try {
    state.progression = game::CampaignProgression::fromCampaignState(imported.state);
  } catch (...) {
    state.progression = game::CampaignProgression::startNew();
    state.syncProgressionFromUiState();
  }
  if (imported.ratingMax > 0 || imported.ratingEarned > 0) {
    state.progression.setCampaignRating(
        game::Pe32CampaignRating{imported.ratingMax, imported.ratingEarned});
  }

  out.status = OriginalSaveImportStatus::Ok;
  out.state = std::move(state);
  out.suggestedSaveId = suggestedId;
  out.hadActiveBattle = imported.hadActiveBattle;
  if (imported.activeBattleMapPath)
    out.activeBattleMapPath = QString::fromStdString(*imported.activeBattleMapPath);
  out.activeBattleRegionId = imported.activeBattleRegionId;
  out.controlledRegions = imported.controlledRegions;
  out.totalRegions = imported.totalRegions;
  out.grimoireEntries = imported.grimoireEntries;
  out.gameMode = imported.gameMode;
  out.ratingMax = imported.ratingMax;
  out.ratingEarned = imported.ratingEarned;
  out.scriptFlagsCount = static_cast<std::uint32_t>(imported.scriptFlags.size());
  out.scriptCharactersCount = static_cast<std::uint32_t>(imported.scriptCharacters.size());
  out.completedGlobalRegionFlagsCount =
      static_cast<std::uint32_t>(imported.completedGlobalRegionFlags.size());
  out.summary =
      QStringLiteral("%1 • %2 Realm • %3/%4 regions controlled • %5 XP • MNMCAMP v6 (%6 bytes)")
          .arg(out.state.wizardName, QString::fromStdString(imported.state.realm))
          .arg(out.controlledRegions)
          .arg(out.totalRegions)
          .arg(out.state.experiencePoints)
          .arg(qulonglong(out.encodedMnmcamp.size()));
  if (out.ratingMax > 0) {
    out.summary += QStringLiteral(" • %1")
                       .arg(QString::fromStdString(
                           out.state.campaignRatingSummary().formattedLabel));
  }
  if (out.scriptCharactersCount > 0u || out.scriptFlagsCount > 0u) {
    out.summary += QStringLiteral(" • %1 roster / %2 flags")
                       .arg(out.scriptCharactersCount)
                       .arg(out.scriptFlagsCount);
  }
  return out;
}

} // namespace mnm::shell
