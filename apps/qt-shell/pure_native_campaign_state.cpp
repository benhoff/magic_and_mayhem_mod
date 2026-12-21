#include "pure_native_campaign_state.hpp"
#include "pure_native_scenarios.hpp"
#include "realm_viewer_assets.hpp"
#include "../../assets/asset_file.hpp"
#include "../../assets/persistence.hpp"
#include "../../assets/save_world.hpp"
#include "../../assets/scenario_script.hpp"
#include "../../game/persistence/campaign.hpp"
#include "../../game/persistence/campaign_import.hpp"
#include "../../game/simulation/grimoire_research.hpp"
#include <QByteArray>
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
#include <cstring>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>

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
      {"experience_points", state.experiencePoints},
      {"total_experience_earned", qint64(state.totalExperienceEarned)},
      {"stats", statsJson},
      {"region_difficulties", diffsJson},
      {"region_progress", progressJson},
      {"talisman_loadout", loadoutJson},
      {"tutorial_completed", state.tutorialCompleted},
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
                         .toString(QStringLiteral("pure-native-campaign"));
  state.wizardName =
      obj.value(QStringLiteral("wizard_name")).toString(QStringLiteral("Cornelius"));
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

bool PureNativeCampaignState::isCampaignCompleted() const {
  return progression.completed() || isRegionCompleted(QStringLiteral("medieval-region-16")) ||
         completedRegionCount() >= game::kTotalCampaignRegions;
}

std::size_t PureNativeCampaignState::completedRegionCount() const {
  std::size_t count = 0;
  for (const auto &[_, rec] : regionProgress) {
    if (rec.victories > 0)
      ++count;
  }
  return count;
}

std::uint32_t PureNativeCampaignState::wizardLevel() const {
  return game::pe32WizardLevelForRegions(completedRegionCount(), pe32ManaRules);
}

game::Pe32CampaignRatingSummary PureNativeCampaignState::campaignRatingSummary() const {
  return progression.campaignRatingSummary();
}

QString PureNativeCampaignState::wizardRating() const {
  return QString::fromStdString(campaignRatingSummary().formattedLabel);
}

game::Pe32CharacterStat PureNativeCampaignState::pe32CharacterStatForIndex(std::size_t statIndex) {
  switch (statIndex) {
  case 0u: return game::Pe32CharacterStat::mana;
  case 1u: return game::Pe32CharacterStat::health;
  case 2u: return game::Pe32CharacterStat::controlLimit;
  case 3u: return game::Pe32CharacterStat::talismanLaw;
  case 4u: return game::Pe32CharacterStat::talismanNeutral;
  case 5u: return game::Pe32CharacterStat::talismanChaos;
  default: return game::Pe32CharacterStat::mana;
  }
}

QVector<int> PureNativeCampaignState::characterUpgradeCosts(std::size_t statIndex) const {
  QVector<int> costs;
  if (statIndex >= 6u)
    return costs;
  const auto spec = game::canonicalPe32CharacterUpgradeSpec(pe32CharacterStatForIndex(statIndex));
  const int current = std::clamp(stats[statIndex], spec.minimum, spec.maximum);
  for (int v = current; v <= spec.maximum - spec.increment; v += spec.increment) {
    costs.push_back(int(game::pe32CharacterUpgradePrice(v, spec, true)));
  }
  return costs;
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
  out.startingMana = unsigned(std::clamp(stats[0], 1, 200));
  out.maxHealth = unsigned(std::clamp(stats[1], 1, 800));
  out.controlLimit = unsigned(std::clamp(stats[2], 1, 40));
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
      addUnique(out.extraSpells, spellId);
    } else if (spellId > 0u) {
      addUnique(out.extraSpells, spellId);
    }
  }
  for (unsigned ing : importedOwnedIngredients) {
    if (ing < 21u)
      addUnique(out.grantIngredients, ing);
  }
  for (unsigned sp : importedUnlockedSpells) {
    if (sp >= 1u && sp <= 23u)
      addUnique(out.summonRoster, sp);
    else if (sp > 23u && sp <= 103u)
      addUnique(out.extraSpells, sp);
  }

  // Merge researched/unlocked spells and owned ingredients from native CampaignProgression.
  for (std::uint32_t ing : progression.spellbook().ownedIngredients) {
    if (ing < 21u)
      addUnique(out.grantIngredients, ing);
  }
  for (std::uint32_t spellId : progression.spellbook().unlockedSpells) {
    if (spellId >= 1u && spellId <= 23u) {
      addUnique(out.summonRoster, spellId);
    } else if (spellId > 23u) {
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
    const std::array<int, 3> &realmRegionCounts,
    const CampaignMissionLoot &missionLoot) {
  CampaignBattleSummary summary;
  summary.regionId = regionId;
  summary.regionName = regionName;
  summary.victory = victory;
  summary.exitedViaPortal = victory && missionLoot.exitedViaPortal;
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
    summary.scriptedExperience = std::min<std::uint32_t>(missionLoot.scriptedExperience, 5000u);
    summary.totalAwarded = summary.baseExperience + summary.difficultyBonus +
                           summary.firstClearBonus + summary.scriptedExperience;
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
    if (!greekWasUnlocked && isRealmUnlocked(1)) {
      summary.newlyUnlockedRegions.push_back(QStringLiteral("Greek Realm (Region 1)"));
      summary.newlyUnlockedRealmIndex = 1;
    }
    if (!medievalWasUnlocked && isRealmUnlocked(2)) {
      summary.newlyUnlockedRegions.push_back(QStringLiteral("Medieval Realm (Region 1)"));
      summary.newlyUnlockedRealmIndex = 2;
    }
  } else {
    summary.baseExperience = 15u;
    summary.totalAwarded = 15u;
  }

  experiencePoints += int(summary.totalAwarded);
  totalExperienceEarned += summary.totalAwarded;
  summary.maximumExperience =
      40u + 3u * 20u + (summary.firstClear ? 30u : 0u) + summary.scriptedExperience;

  // Mirror settlement into native 36-region CampaignProgression & GrimoireKnowledgeBook.
  const std::size_t grimoireBefore = progression.spellbook().grimoire.size();
  if (realmIndex >= 0 && realmIndex <= 2 && regionNumber >= 1) {
    game::CampaignMissionSettlement settlement;
    settlement.realmIndex = std::uint32_t(realmIndex);
    settlement.localRegionId = std::uint32_t(regionNumber);
    settlement.difficulty = std::uint32_t(summary.difficulty);
    settlement.victory = victory;
    settlement.attemptToken = nextSettlementToken++;
    settlement.experienceEarned = summary.totalAwarded;
    settlement.maxRegionExperience = summary.maximumExperience;
    auto pushUniqueItem = [&](std::int32_t itemId) {
      if (itemId < 0)
        return;
      if (std::find(settlement.gainedItems.begin(), settlement.gainedItems.end(), itemId) ==
          settlement.gainedItems.end()) {
        settlement.gainedItems.push_back(itemId);
      }
    };
    if (victory) {
      for (std::uint32_t ing : missionLoot.awardedIngredients) {
        if (ing < 21u)
          pushUniqueItem(std::int32_t(ing));
      }
      for (std::int32_t itemId : missionLoot.gainedItems)
        pushUniqueItem(itemId);
    }
    if (victory && summary.firstClear && settlement.gainedItems.empty()) {
      if (const auto gid =
              game::globalCampaignRegionId(std::uint32_t(realmIndex), std::uint32_t(regionNumber))) {
        pushUniqueItem(std::int32_t((*gid - 1u) % 21u));
      }
    }
    try {
      const auto receipt = progression.settleMission(settlement);
      summary.newlyGainedIngredients = receipt.newIngredients;
      summary.campaignCompleted = receipt.campaignCompleted;
      if (victory && progression.canAdvanceToNextRealm())
        progression.advanceToNextRealm();
    } catch (...) {
      syncProgressionFromUiState();
      if (victory) {
        auto rating = progression.campaignRating();
        rating.recordVictory(static_cast<std::int32_t>(summary.maximumExperience),
                             static_cast<std::int32_t>(summary.totalAwarded),
                             static_cast<std::uint32_t>(summary.difficulty));
        progression.setCampaignRating(rating);
      }
    }
    if (summary.newlyUnlockedRealmIndex.has_value()) {
      if (const auto flat =
              game::grimoireRegionIndex(std::uint32_t(*summary.newlyUnlockedRealmIndex), 1u)) {
        progression.unlockGrimoireFlat(*flat, 1u);
      }
    }
  }
  const std::size_t grimoireAfter = progression.spellbook().grimoire.size();
  if (grimoireAfter > grimoireBefore)
    summary.newlyUnlockedGrimoireCount = grimoireAfter - grimoireBefore;
  if (isCampaignCompleted())
    summary.campaignCompleted = true;
  summary.ratingSummary = campaignRatingSummary();
  summary.wizardLevel = wizardLevel();

  return summary;
}

void PureNativeCampaignState::applyCharacterStats(int remainingExperience,
                                                  const std::array<int, 6> &newValues) {
  experiencePoints = std::max(0, remainingExperience);
  stats = newValues;
  syncProgressionFromUiState();
}

void PureNativeCampaignState::syncProgressionFromUiState() {
  try {
    const auto savedRating = progression.campaignRating();
    const auto savedPricing = progression.upgradePricingMode();
    auto cs = progression.toCampaignState();
    if (!cs.wizards.empty()) {
      cs.wizards[0].experience = std::uint64_t(std::max(0, experiencePoints));
      cs.wizards[0].attributes[0] = std::clamp(stats[0], 0, 200);
      cs.wizards[0].attributes[1] = std::clamp(stats[1], 0, 800);
      cs.wizards[0].attributes[2] = std::clamp(stats[2], 0, 40);
    }
    if (cs.spellbook) {
      for (std::size_t a = 0; a < 3; ++a) {
        cs.spellbook->talismanCounts[a] =
            std::uint32_t(std::clamp(stats[3 + a], 0, 7));
      }
      auto &eq = cs.spellbook->equippedTalismans;
      eq.erase(std::remove_if(eq.begin(), eq.end(),
                              [&](const game::CampaignTalismanSlot &s) {
                                return s.alignment >= 3u ||
                                       s.slot >= cs.spellbook->talismanCounts[s.alignment];
                              }),
               eq.end());
    }
    progression = game::CampaignProgression::fromCampaignState(cs);
    progression.setCampaignRating(savedRating);
    progression.setUpgradePricingMode(savedPricing);
  } catch (...) {
  }
}

void PureNativeCampaignState::syncUiStateFromProgression() {
  experiencePoints = int(std::min<std::uint64_t>(progression.experience(), 1000000000ull));
  totalExperienceEarned = std::max(totalExperienceEarned, progression.totalExperienceEarned());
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

game::Pe32ManaSystemRules loadPe32ManaSystemRulesFromAssets(
    const std::filesystem::path &assetsRoot) {
  auto storeRes = mnm::assets::AssetStore::create(assetsRoot);
  if (const auto *store = std::get_if<mnm::assets::AssetStore>(&storeRes)) {
    auto opened = store->open("CFG/Encrypted/chaos.cfg");
    if (auto *filePtr = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened)) {
      auto unpacked = mnm::assets::loadPackedContainer(**filePtr);
      if (const auto *container = std::get_if<mnm::assets::PackedContainer>(&unpacked)) {
        const std::string_view text(
            reinterpret_cast<const char *>(container->decoded.data()),
            container->decoded.size());
        return game::parsePe32ManaSystemRulesFromChaosCfg(text);
      }
    }
  }
  return game::canonicalPe32ManaSystemRules();
}

PureNativeCampaignState createNewPureNativeCampaign(
    const std::array<std::vector<CampaignRegionRecord>, 3> &regions,
    const game::Pe32ManaSystemRules &manaRules) {
  PureNativeCampaignState state;
  state.pe32ManaRules = manaRules;
  state.progression.setUpgradePricingMode(game::UpgradePricingMode::pe32CharacterScreen);
  state.activeRealm = 0;
  for (int r = 0; r < 3; ++r) {
    if (!regions[std::size_t(r)].empty())
      state.selectedRegionIds[std::size_t(r)] = regions[std::size_t(r)].front().id;
  }
  state.syncProgressionFromUiState();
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
  const QByteArray payload = QJsonDocument(stateToJson(state)).toJson(QJsonDocument::Indented);
  mnm::game::Bytes jsonBytes(payload.size());
  if (!payload.isEmpty())
    std::memcpy(jsonBytes.data(), payload.constData(), static_cast<std::size_t>(payload.size()));
  const auto writeRes = mnm::game::atomicWriteSaveBytes(filePath, jsonBytes, true);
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
    if (item.path().filename() == "preferences.json")
      continue;
    const QString id = QString::fromStdString(item.path().stem().string());
    const auto loaded = loadPureNativeCampaign(saveDir, id);
    if (!loaded)
      continue;
    CampaignSaveEntry entry;
    entry.id = id;
    entry.fileName = QString::fromStdString(item.path().filename().string());
    entry.path = item.path();
    entry.summary = QStringLiteral("%1 (%2) • %3 regions cleared • %4 XP • %5 spells • %6 Grimoire")
                        .arg(loaded->wizardName, loaded->wizardRating())
                        .arg(qulonglong(loaded->completedRegionCount()))
                        .arg(loaded->experiencePoints)
                        .arg(qulonglong(loaded->progression.spellbook().unlockedSpells.size()))
                        .arg(qulonglong(loaded->progression.spellbook().grimoire.size()));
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
  const auto delRes = mnm::game::deleteSaveEntry(saveDir, id.toStdString() + ".json");
  if (!delRes.durable) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to remove save file: %1")
                      .arg(QString::fromStdString(delRes.detail));
    return false;
  }
  (void)mnm::game::deleteSaveEntry(saveDir, id.toStdString() + ".mnmc");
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
  const auto renJson = mnm::game::renameSaveEntry(
      saveDir, oldId.toStdString() + ".json", newId.toStdString() + ".json", false);
  if (!renJson.durable) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to rename save: %1")
                      .arg(QString::fromStdString(renJson.detail));
    return false;
  }
  std::error_code ec;
  if (std::filesystem::is_regular_file(saveDir / (oldId.toStdString() + ".mnmc"), ec)) {
    (void)mnm::game::renameSaveEntry(
        saveDir, oldId.toStdString() + ".mnmc", newId.toStdString() + ".mnmc", true);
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
  const auto res = mnm::game::exportSaveEntry(sourcePath, destPath, overwrite);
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
    if (std::filesystem::is_regular_file(autosaveDir / (srcStem + ".json"), ec))
      (void)mnm::game::renameSaveEntry(autosaveDir, srcStem + ".json", dstStem + ".json", true);
    if (std::filesystem::is_regular_file(autosaveDir / (srcStem + ".mnmc"), ec))
      (void)mnm::game::renameSaveEntry(autosaveDir, srcStem + ".mnmc", dstStem + ".mnmc", true);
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
    state.syncUiStateFromProgression();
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
    return state;
  } catch (const std::exception &e) {
    if (errorOut)
      *errorOut = QStringLiteral("Failed to decode MNMCAMP save: %1").arg(QString::fromUtf8(e.what()));
    return std::nullopt;
  }
}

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
        const auto loaded = loadPureNativeCampaign(dir, QString::fromStdString(stem), &jsonErr);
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
  if (!std::filesystem::is_regular_file(savPath, ec)) {
    out.error = QStringLiteral("Original save file does not exist: %1")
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

  // Ensure prior realms are marked unlocked so the imported realm is accessible.
  if (realmIndex >= 1 && !regions[0].empty()) {
    auto &celticFirst = state.regionProgress[regions[0][0].id];
    celticFirst.victories = std::max(1u, celticFirst.victories);
    celticFirst.attempts = std::max(1u, celticFirst.attempts);
  }
  if (realmIndex >= 2 && !regions[1].empty()) {
    auto &greekFirst = state.regionProgress[regions[1][0].id];
    greekFirst.victories = std::max(1u, greekFirst.victories);
    greekFirst.attempts = std::max(1u, greekFirst.attempts);
  }

  if (!imported.state.realms.empty()) {
    const auto &srcRegions = imported.state.realms.front().regions;
    const auto &uiRegions = regions[std::size_t(realmIndex)];
    const std::size_t count = std::min(srcRegions.size(), uiRegions.size());
    for (std::size_t i = 0; i < count; ++i) {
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
      const CampaignSpellboxIngredientSpec *matched = nullptr;
      for (const auto &spec : campaignSpellboxCatalog()) {
        if (spec.mitemId == eq.ingredient) {
          matched = &spec;
          break;
        }
      }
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
    const auto mnmcRes = mnm::game::atomicWriteSaveBytes(mnmcPath, encodedMnmcamp, true);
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
  if (!std::filesystem::is_regular_file(filePath, ec))
    return std::nullopt;
  QFile in(QString::fromStdString(filePath.string()));
  if (!in.open(QIODevice::ReadOnly)) {
    if (errorOut)
      *errorOut = QStringLiteral("Cannot open preferences file: %1").arg(in.errorString());
    return std::nullopt;
  }
  QJsonParseError parseErr{};
  const auto doc = QJsonDocument::fromJson(in.read(256 * 1024), &parseErr);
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
