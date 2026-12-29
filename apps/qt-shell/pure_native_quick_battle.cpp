// Include native encounter/scenario headers before Qt headers so Qt's `slots`
// macro never collides with C++ members named `slots`.
#include "../native-encounter/encounter_types.hpp"
#include "pure_native_scenarios.hpp"

#include "../../assets/asset_file.hpp"
#include "../../assets/grimoire_catalog.hpp"
#include "../../game/simulation/pe32_progression_rules.hpp"
#include "pure_native_campaign_state.hpp"
#include "pure_native_quick_battle.hpp"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTextStream>
#include <algorithm>
#include <cctype>
#include <set>

namespace mnm::shell {
namespace {

std::string lowerAscii(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (char ch : text)
    out.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
  return out;
}

std::string stripSpellbookPrefix(std::string_view id) {
  const std::string low = lowerAscii(id);
  if (low.rfind("spellbook:", 0) == 0)
    return std::string(id.substr(10));
  return std::string(id);
}

QuickBattleRealmFilter classifyScenarioRealm(const PureNativeScenario &scenario) {
  if (!scenario.isRealmBattle)
    return QuickBattleRealmFilter::Legacy;
  if (scenario.isMultiplayerMap)
    return QuickBattleRealmFilter::Multiplayer;
  const std::string low = lowerAscii(scenario.realm);
  if (low.rfind("celtic/", 0) == 0 || low == "celtic")
    return QuickBattleRealmFilter::Celtic;
  if (low.rfind("greek/", 0) == 0 || low == "greek")
    return QuickBattleRealmFilter::Greek;
  if (low.rfind("medieval/", 0) == 0 || low == "medieval")
    return QuickBattleRealmFilter::Medieval;
  return QuickBattleRealmFilter::All;
}

std::optional<QuickBattleModMode> classifyScenarioLegacyMode(const PureNativeScenario &scenario) {
  if (scenario.isRealmBattle)
    return std::nullopt;
  switch (scenario.legacyMode) {
  case encounter::BattleMode::roster:
    return QuickBattleModMode::LegacyRoster;
  case encounter::BattleMode::veterancy:
    return QuickBattleModMode::LegacyVeterancy;
  case encounter::BattleMode::power:
    return QuickBattleModMode::LegacyPower;
  case encounter::BattleMode::standard:
    return QuickBattleModMode::LegacyStandard;
  }
  return QuickBattleModMode::LegacyRoster;
}

QVector<QString> defaultWizardNames() {
  return {
      QStringLiteral("The Initiate"),    QStringLiteral("The Magus"),
      QStringLiteral("The Archmage"),    QStringLiteral("The Druid"),
      QStringLiteral("The Witch"),       QStringLiteral("The Apprentice"),
      QStringLiteral("The Enchantress"), QStringLiteral("The Archon"),
      QStringLiteral("The Paladin"),     QStringLiteral("The Overlord"),
      QStringLiteral("The Sorceror"),    QStringLiteral("The Warlock"),
  };
}

int snapToRange(int value, int minVal, int maxVal, int step) {
  const int clamped = std::clamp(value, minVal, maxVal);
  return minVal + ((clamped - minVal + step / 2) / step) * step;
}

bool isFullSpellbookNonSummonIngredient(unsigned id) {
  switch (id) {
  case 1u:
  case 2u:
  case 5u:
  case 6u:
  case 7u:
  case 8u:
  case 12u:
  case 13u:
  case 14u:
  case 15u:
  case 16u:
  case 17u:
  case 18u:
    return true;
  default:
    return false;
  }
}

std::array<mnm::game::Pe32QuickBattleMitemEntry, mnm::game::kPe32QuickBattleMitemCount>
buildQuickBattleMitemEntries(const std::filesystem::path &assetsRoot, bool restrictedRoster,
                             bool sp1Balance) {
  auto entries = mnm::game::canonicalPe32QuickBattleMitemTable();
  if (!assetsRoot.empty()) {
    auto storeRes = mnm::assets::AssetStore::create(assetsRoot);
    if (const auto *store = std::get_if<mnm::assets::AssetStore>(&storeRes)) {
      auto recipesRes = mnm::assets::loadSpellRecipeCatalog(*store, nullptr, sp1Balance);
      if (const auto *recipes = std::get_if<mnm::assets::SpellRecipeCatalog>(&recipesRes)) {
        for (std::size_t i = 0u; i < entries.size(); ++i) {
          const auto &rec = recipes->ingredients[i];
          entries[i].selectionWeight = rec.selectionWeight;
          entries[i].spellIds = rec.spells;
          for (std::size_t a = 0u; a < 3u; ++a) {
            const std::uint32_t sid = rec.spells[a];
            if (sid < mnm::game::kPe32MitemNoSpellSentinel) {
              if (const auto *sp = recipes->findSpell(sid))
                entries[i].spellManaCosts[a] =
                    sp->manaCost > 0 ? static_cast<std::uint32_t>(sp->manaCost) : 0u;
            }
          }
        }
      }
    }
  }
  if (restrictedRoster) {
    // When the player selected a restricted/custom creature roster, exclude the 8
    // summon-producing ingredients so we do not silently add extra summons beyond the roster.
    for (std::size_t i = 0u; i < entries.size(); ++i) {
      if (!isFullSpellbookNonSummonIngredient(static_cast<unsigned>(i)))
        entries[i].selectionWeight = 0;
    }
  }
  return entries;
}

const std::vector<unsigned> &fullSpellbookExtraSpells() {
  static const std::vector<unsigned> kSpells = {
      33u, 34u, 38u, 43u, 46u, 52u, 54u, 55u, 58u, 65u, 69u, 70u, 71u,
      72u, 74u, 78u, 80u, 82u, 83u, 84u, 85u, 86u, 87u, 88u, 91u,
  };
  return kSpells;
}

} // namespace

bool isLegacyQuickBattleMode(QuickBattleModMode mode) {
  switch (mode) {
  case QuickBattleModMode::LegacyRoster:
  case QuickBattleModMode::LegacyVeterancy:
  case QuickBattleModMode::LegacyPower:
  case QuickBattleModMode::LegacyStandard:
    return true;
  case QuickBattleModMode::FullSpellbook:
  case QuickBattleModMode::ClassicRealm:
  case QuickBattleModMode::PlacesOfPower:
    return false;
  }
  return false;
}

QString quickBattleRealmFilterName(QuickBattleRealmFilter filter) {
  switch (filter) {
  case QuickBattleRealmFilter::All:
    return QStringLiteral("All Realms");
  case QuickBattleRealmFilter::Celtic:
    return QStringLiteral("Celtic");
  case QuickBattleRealmFilter::Greek:
    return QStringLiteral("Greek");
  case QuickBattleRealmFilter::Medieval:
    return QStringLiteral("Medieval");
  case QuickBattleRealmFilter::Legacy:
    return QStringLiteral("Legacy 32x32");
  case QuickBattleRealmFilter::Multiplayer:
    return QStringLiteral("Multiplayer Maps");
  }
  return QStringLiteral("All Realms");
}

QString quickBattleTeamModeName(QuickBattleTeamMode mode) {
  switch (mode) {
  case QuickBattleTeamMode::FreeForAll:
    return QStringLiteral("Free-for-All");
  case QuickBattleTeamMode::TwoTeams:
    return QStringLiteral("2 Teams");
  case QuickBattleTeamMode::PlayerVsAll:
    return QStringLiteral("1 vs All AI");
  }
  return QStringLiteral("Free-for-All");
}

QString quickBattleRosterPresetName(QuickBattleRosterPreset preset) {
  switch (preset) {
  case QuickBattleRosterPreset::MapDefault:
    return QStringLiteral("Map Default");
  case QuickBattleRosterPreset::All23:
    return QStringLiteral("All 23 Species (S5)");
  case QuickBattleRosterPreset::Classic9:
    return QStringLiteral("Classic 9 Ground");
  case QuickBattleRosterPreset::CelticWoodland:
    return QStringLiteral("Celtic Woodland");
  case QuickBattleRosterPreset::MythicFlyers:
    return QStringLiteral("Mythic Flyers & Giants");
  case QuickBattleRosterPreset::UndeadLegion:
    return QStringLiteral("Undead Legion");
  case QuickBattleRosterPreset::Custom:
    return QStringLiteral("Custom CSV...");
  }
  return QStringLiteral("Map Default");
}

QString quickBattleModModeName(QuickBattleModMode mode) {
  switch (mode) {
  case QuickBattleModMode::FullSpellbook:
    return QStringLiteral("Full Spellbook (S5+S6)");
  case QuickBattleModMode::ClassicRealm:
    return QStringLiteral("Classic Realm Skirmish");
  case QuickBattleModMode::PlacesOfPower:
    return QStringLiteral("Places of Power (Mana Control)");
  case QuickBattleModMode::LegacyRoster:
    return QStringLiteral("Legacy 32x32: Roster");
  case QuickBattleModMode::LegacyVeterancy:
    return QStringLiteral("Legacy 32x32: Veterancy");
  case QuickBattleModMode::LegacyPower:
    return QStringLiteral("Legacy 32x32: Place of Power");
  case QuickBattleModMode::LegacyStandard:
    return QStringLiteral("Legacy 32x32: Standard");
  }
  return QStringLiteral("Full Spellbook (S5+S6)");
}

QString quickBattleDifficultyName(int difficulty,
                                  const assets::CfgStringTable *interfaceStrings) {
  const int clamped = std::clamp(difficulty, 0, 3);
  if (interfaceStrings) {
    // CFG/interface screens text.cfg STR_79..STR_82: Initiate, Apprentice, Adept, Wizard.
    if (const auto *s = interfaceStrings->find(79u + std::uint32_t(clamped)); s && !s->empty())
      return QString::fromStdString(*s);
  }
  switch (clamped) {
  case 0:
    return QStringLiteral("Initiate");
  case 1:
    return QStringLiteral("Apprentice");
  case 2:
    return QStringLiteral("Adept");
  case 3:
    return QStringLiteral("Wizard");
  default:
    return QStringLiteral("Apprentice");
  }
}

std::optional<assets::QuickBattleSetupConfig> loadQuickBattleSetupDefaults(
    const std::filesystem::path &assetsRoot) {
  auto storeRes = assets::AssetStore::create(assetsRoot);
  if (!std::holds_alternative<assets::AssetStore>(storeRes))
    return std::nullopt;
  auto cfgRes = assets::loadQuickBattleSetupConfig(std::get<assets::AssetStore>(storeRes));
  if (auto *cfg = std::get_if<assets::QuickBattleSetupConfig>(&cfgRes))
    return *cfg;
  return std::nullopt;
}

assets::QuickBattleDefaults clampQuickBattleDefaults(
    const assets::QuickBattleDefaults &raw) {
  // Exact PE32 0x004addc0 / 0x004ba850 slider bounds (regionIndex left unclamped).
  assets::QuickBattleDefaults out = raw;
  out.mana = std::clamp(raw.mana, 50, 200);
  out.health = std::clamp(raw.health, 100, 800);
  out.magicItems = std::clamp(raw.magicItems, 0, 21);
  out.artefacts = std::clamp(raw.artefacts, 0, 50);
  out.placesOfPower = std::clamp(raw.placesOfPower, 0, 15);
  out.manaSprites = std::clamp(raw.manaSprites, 0, 50);
  out.lawTalisman = std::clamp(raw.lawTalisman, 0, 7);
  out.neutralTalisman = std::clamp(raw.neutralTalisman, 0, 7);
  out.chaosTalisman = std::clamp(raw.chaosTalisman, 0, 7);
  out.selectionTime = std::clamp(raw.selectionTime, 30, 3000);
  out.gameTime = std::clamp(raw.gameTime, 0, 240);
  out.lives = std::clamp(raw.lives, 1, 20);
  out.controlLimit = std::clamp(raw.controlLimit, 0, 30);
  return out;
}

std::string legacyScenarioIdForMode(QuickBattleModMode mode) {
  switch (mode) {
  case QuickBattleModMode::LegacyRoster:
    return "legacy:roster";
  case QuickBattleModMode::LegacyVeterancy:
    return "legacy:veterancy";
  case QuickBattleModMode::LegacyPower:
    return "legacy:power";
  case QuickBattleModMode::LegacyStandard:
    return "legacy:standard";
  case QuickBattleModMode::FullSpellbook:
  case QuickBattleModMode::ClassicRealm:
  case QuickBattleModMode::PlacesOfPower:
    return "legacy:roster";
  }
  return "legacy:roster";
}

QVector<QString> loadQuickBattleWizardNames(const std::filesystem::path &assetsRoot) {
  QVector<QString> names = defaultWizardNames();
  const auto cfgPath = assetsRoot / "Interface" / "SinglePlayerBattle" / "wizardnames.cfg";
  QFile file(QString::fromStdString(cfgPath.string()));
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    return names;
  QTextStream in(&file);
  const QRegularExpression lineRe(QStringLiteral("^\\s*STR_(\\d+)\\s*=\\s*(.+?)\\s*$"));
  while (!in.atEnd()) {
    const QString line = in.readLine();
    const auto match = lineRe.match(line);
    if (!match.hasMatch())
      continue;
    bool ok = false;
    const int idx = match.captured(1).toInt(&ok);
    const QString value = match.captured(2).trimmed();
    if (ok && idx >= 0 && idx < names.size() && !value.isEmpty())
      names[idx] = value;
  }
  return names;
}

QVector<QString> quickBattleColourNames() {
  return {
      QStringLiteral("Green"),  QStringLiteral("Red"),    QStringLiteral("Blue"),
      QStringLiteral("Purple"), QStringLiteral("Teal"),   QStringLiteral("Orange"),
      QStringLiteral("Gold"),   QStringLiteral("Silver"),
  };
}

std::vector<QuickBattleMapEntry> catalogQuickBattleMaps(const std::filesystem::path &assetsRoot) {
  const auto raw = discoverPureNativeScenarios(assetsRoot);
  std::set<std::string> nonSpellbookRealmKeys;
  for (const auto &sc : raw) {
    if (sc.isRealmBattle && !sc.fullSpellbook)
      nonSpellbookRealmKeys.insert(lowerAscii(sc.realm + "/" + sc.section));
  }

  std::vector<QuickBattleMapEntry> out;
  out.reserve(raw.size());
  for (const auto &sc : raw) {
    if (sc.isRealmBattle && sc.fullSpellbook) {
      const std::string key = lowerAscii(sc.realm + "/" + sc.section);
      if (nonSpellbookRealmKeys.count(key) != 0)
        continue;
    }
    QuickBattleMapEntry entry;
    entry.id = QString::fromStdString(sc.id);
    entry.displayName = QString::fromStdString(sc.displayName);
    entry.isRealmBattle = sc.isRealmBattle;
    entry.isMultiplayerMap = sc.isMultiplayerMap;
    entry.multiplayerRegionId = sc.multiplayerRegionId;
    entry.realm = QString::fromStdString(sc.realm);
    entry.section = QString::fromStdString(sc.section);
    entry.realmFilter = classifyScenarioRealm(sc);
    entry.legacyMode = classifyScenarioLegacyMode(sc);
    out.push_back(std::move(entry));
  }
  return out;
}

std::optional<QuickBattleMapEntry> findQuickBattleMap(
    const std::vector<QuickBattleMapEntry> &maps, const QString &mapId) {
  const std::string raw = mapId.trimmed().toStdString();
  if (raw.empty())
    return std::nullopt;
  const std::string needle = lowerAscii(raw);
  const std::string stripped = lowerAscii(stripSpellbookPrefix(raw));
  for (const auto &entry : maps) {
    if (lowerAscii(entry.id.toStdString()) == needle)
      return entry;
  }
  for (const auto &entry : maps) {
    if (entry.isRealmBattle && lowerAscii(entry.section.toStdString()) == stripped)
      return entry;
    if (!entry.isRealmBattle && lowerAscii(entry.id.toStdString()) == "legacy:" + needle)
      return entry;
  }
  return std::nullopt;
}

QVector<MapSelectionWidget::Map> filterQuickBattleMaps(
    const std::vector<QuickBattleMapEntry> &maps, QuickBattleRealmFilter filter) {
  QVector<MapSelectionWidget::Map> out;
  for (const auto &entry : maps) {
    if (filter != QuickBattleRealmFilter::All && entry.realmFilter != filter)
      continue;
    out.push_back({entry.id, entry.displayName});
  }
  return out;
}

std::optional<std::vector<unsigned>> resolveQuickBattleRoster(
    QuickBattleRosterPreset preset, const QString &customCsv, QString *errorOut) {
  if (errorOut)
    errorOut->clear();
  switch (preset) {
  case QuickBattleRosterPreset::MapDefault:
    return std::vector<unsigned>{};
  case QuickBattleRosterPreset::All23:
    return encounter::allCreatureSpecies();
  case QuickBattleRosterPreset::Classic9:
    return encounter::ordinaryGroundSpecies();
  case QuickBattleRosterPreset::CelticWoodland:
    return std::vector<unsigned>{1u, 2u, 3u, 7u, 17u, 19u};
  case QuickBattleRosterPreset::MythicFlyers:
    return std::vector<unsigned>{4u, 6u, 9u, 12u, 18u, 21u, 23u};
  case QuickBattleRosterPreset::UndeadLegion:
    return std::vector<unsigned>{8u, 10u, 13u, 14u, 15u, 20u};
  case QuickBattleRosterPreset::Custom: {
    const QString trimmed = customCsv.trimmed();
    if (trimmed.isEmpty()) {
      if (errorOut)
        *errorOut = QStringLiteral("Enter comma-separated species IDs (1..23), 'all', or 'all23'.");
      return std::nullopt;
    }
    const auto parsed = parseBattleSpeciesCsv(trimmed.toStdString());
    if (!parsed) {
      if (errorOut) {
        *errorOut = QStringLiteral(
            "Invalid species roster '%1' — use 'all', 'all23', or comma-separated IDs (1..23).")
                        .arg(trimmed);
      }
      return std::nullopt;
    }
    return parsed;
  }
  }
  return std::vector<unsigned>{};
}

PureNativeQuickBattleConfig createDefaultQuickBattleConfig(
    const std::vector<QuickBattleMapEntry> &maps, const QVector<QString> &wizardNames,
    const assets::QuickBattleDefaults *defaults) {
  PureNativeQuickBattleConfig cfg;
  const auto names = wizardNames.size() >= 12 ? wizardNames : defaultWizardNames();
  const auto colours = quickBattleColourNames();

  const assets::QuickBattleDefaults qb =
      defaults ? clampQuickBattleDefaults(*defaults)
               : clampQuickBattleDefaults(assets::QuickBattleDefaults{});
  const QuickBattleMapEntry *initialMap = nullptr;
  // Exact PE32 0x004ae652: honor QuickBattleSetup.cfg regionIndex when defaults are
  // supplied, matching multiplayerRegionId first or indexing playable realm maps.
  if (defaults && qb.regionIndex >= 0) {
    const unsigned wantedRegion = static_cast<unsigned>(qb.regionIndex);
    for (const auto &entry : maps) {
      if (entry.multiplayerRegionId && *entry.multiplayerRegionId == wantedRegion) {
        initialMap = &entry;
        break;
      }
    }
    if (!initialMap) {
      std::size_t realmIdx = 0;
      for (const auto &entry : maps) {
        if (!entry.isRealmBattle)
          continue;
        if (realmIdx == static_cast<std::size_t>(qb.regionIndex)) {
          initialMap = &entry;
          break;
        }
        ++realmIdx;
      }
    }
  }
  if (!initialMap) {
    for (const auto &entry : maps) {
      if (entry.isRealmBattle) {
        initialMap = &entry;
        break;
      }
    }
  }
  if (!initialMap && !maps.empty())
    initialMap = &maps.front();

  if (initialMap) {
    cfg.mapId = initialMap->id;
    cfg.mapName = initialMap->displayName;
    cfg.realmFilter = QuickBattleRealmFilter::All;
    if (initialMap->legacyMode)
      cfg.modMode = *initialMap->legacyMode;
  } else {
    cfg.mapId = QStringLiteral("legacy:roster");
    cfg.mapName = QStringLiteral("Legacy 32x32 — Celtic Plains (Roster)");
    cfg.realmFilter = QuickBattleRealmFilter::Legacy;
    cfg.modMode = QuickBattleModMode::LegacyRoster;
  }

  cfg.rosterPreset = QuickBattleRosterPreset::All23;
  cfg.difficulty = 1; // Apprentice
  cfg.startingMana = unsigned(std::clamp(int(qb.mana), 50, 1000));
  cfg.wizardHealth = unsigned(snapToRange(int(qb.health), 100, 800, 20));
  cfg.controlLimit = unsigned(std::clamp(int(qb.controlLimit), 0, 30));
  cfg.magicItems = unsigned(std::clamp(int(qb.magicItems), 0, 21));
  cfg.placesOfPower = unsigned(std::clamp(int(qb.placesOfPower), 0, 15));
  cfg.manaSprites = unsigned(std::clamp(int(qb.manaSprites), 0, 50));
  cfg.artefacts = unsigned(snapToRange(int(qb.artefacts), 0, 50, 5));
  cfg.lives = unsigned(std::clamp(int(qb.lives), 1, 20));
  cfg.gameTime = unsigned(snapToRange(int(qb.gameTime), 0, 240, 5));
  cfg.talismans = {
      unsigned(std::clamp(int(qb.lawTalisman), 0, 7)),
      unsigned(std::clamp(int(qb.neutralTalisman), 0, 7)),
      unsigned(std::clamp(int(qb.chaosTalisman), 0, 7)),
  };
  cfg.seed = 17;
  cfg.commander = true;

  SinglePlayerBattleWidget::Setup setup;
  setup.mapId = cfg.mapId;
  setup.mapName = cfg.mapName;
  // Slot 0: Human wizard (Blue, portrait 0)
  setup.players[0].active = true;
  setup.players[0].name = names[0];
  setup.players[0].portraitId = QStringLiteral("wizard-0");
  setup.players[0].portraitText = QStringLiteral("W1");
  setup.players[0].portraitIndex = 0;
  setup.players[0].colourId = QStringLiteral("colour-2");
  setup.players[0].colourText = colours[2];
  setup.players[0].colourIndex = 2;
  setup.players[0].handicap = 0;

  // Slot 1: AI opponent wizard (Red, portrait 9 - The Overlord)
  setup.players[1].active = true;
  setup.players[1].name = names[9];
  setup.players[1].portraitId = QStringLiteral("wizard-9");
  setup.players[1].portraitText = QStringLiteral("W10");
  setup.players[1].portraitIndex = 9;
  setup.players[1].colourId = QStringLiteral("colour-1");
  setup.players[1].colourText = colours[1];
  setup.players[1].colourIndex = 1;
  setup.players[1].handicap = 0;

  // Slots 2 & 3 inactive by default (1v1 duel); raise wizardCount up to 8 for multi-wizard battles.
  setup.players[2].active = false;
  setup.players[2].name = names[2];
  setup.players[2].portraitId = QStringLiteral("wizard-2");
  setup.players[2].portraitText = QStringLiteral("W3");
  setup.players[2].portraitIndex = 2;
  setup.players[2].colourId = QStringLiteral("colour-3");
  setup.players[2].colourText = colours[3];
  setup.players[2].colourIndex = 3;
  setup.players[3].active = false;
  setup.players[3].name = names[3];
  setup.players[3].portraitId = QStringLiteral("wizard-3");
  setup.players[3].portraitText = QStringLiteral("W4");
  setup.players[3].portraitIndex = 3;
  setup.players[3].colourId = QStringLiteral("colour-6");
  setup.players[3].colourText = colours[6];
  setup.players[3].colourIndex = 6;

  // Values: Mana, Health, MagicItems, SelectionTime, Law, Neutral, Chaos,
  // GameTime, Lives, PlacesOfPower, ManaSprites, Artefacts, ControlLimit.
  // Snapped to installed screen (Single Player Battle).cfg slider ranges & steps.
  setup.values = {
      snapToRange(int(std::min(cfg.startingMana, 200u)), 50, 200, 10),
      snapToRange(int(qb.health), 100, 800, 20),
      std::clamp(int(cfg.magicItems), 0, 21),
      snapToRange(int(qb.selectionTime), 30, 3000, 10),
      std::clamp(int(cfg.talismans[0]), 0, 7),
      std::clamp(int(cfg.talismans[1]), 0, 7),
      std::clamp(int(cfg.talismans[2]), 0, 7),
      snapToRange(int(qb.gameTime), 0, 240, 5),
      std::clamp(int(qb.lives), 1, 20),
      std::clamp(int(qb.placesOfPower), 0, 15),
      std::clamp(int(qb.manaSprites), 0, 50),
      snapToRange(int(qb.artefacts), 0, 50, 5),
      std::clamp(int(cfg.controlLimit), 0, 30),
  };
  cfg.widgetSetup = std::move(setup);
  return cfg;
}

MultiplayerLobbyWidget::Lobby createDefaultMultiplayerLobby(
    const std::vector<QuickBattleMapEntry> &maps,
    const assets::QuickBattleDefaults *defaults) {
  MultiplayerLobbyWidget::Lobby lobby;
  const assets::QuickBattleDefaults qb =
      defaults ? clampQuickBattleDefaults(*defaults)
               : clampQuickBattleDefaults(assets::QuickBattleDefaults{});

  const QuickBattleMapEntry *initialMap = nullptr;
  if (defaults && qb.regionIndex >= 0) {
    const unsigned wantedRegion = static_cast<unsigned>(qb.regionIndex);
    for (const auto &entry : maps) {
      if (entry.multiplayerRegionId && *entry.multiplayerRegionId == wantedRegion) {
        initialMap = &entry;
        break;
      }
    }
    if (!initialMap) {
      std::size_t realmIdx = 0;
      for (const auto &entry : maps) {
        if (!entry.isRealmBattle)
          continue;
        if (realmIdx == static_cast<std::size_t>(qb.regionIndex)) {
          initialMap = &entry;
          break;
        }
        ++realmIdx;
      }
    }
  }
  if (!initialMap) {
    for (const auto &entry : maps) {
      if (entry.isRealmBattle) {
        initialMap = &entry;
        break;
      }
    }
  }
  if (!initialMap && !maps.empty())
    initialMap = &maps.front();

  if (initialMap) {
    lobby.mapId = initialMap->id;
    lobby.mapName = initialMap->displayName;
  }

  // Exact Chaos.exe 0x004ba850 slider order & clamped/snapped bounds.
  lobby.values = {
      snapToRange(int(qb.mana), 50, 200, 10),
      snapToRange(int(qb.health), 100, 800, 20),
      std::clamp(int(qb.magicItems), 0, 21),
      snapToRange(int(qb.selectionTime), 30, 3000, 10),
      std::clamp(int(qb.lawTalisman), 0, 7),
      std::clamp(int(qb.neutralTalisman), 0, 7),
      std::clamp(int(qb.chaosTalisman), 0, 7),
      snapToRange(int(qb.gameTime), 0, 240, 5),
      std::clamp(int(qb.lives), 1, 20),
      std::clamp(int(qb.placesOfPower), 0, 15),
      std::clamp(int(qb.manaSprites), 0, 50),
      snapToRange(int(qb.artefacts), 0, 50, 5),
      std::clamp(int(qb.controlLimit), 0, 30),
  };
  return lobby;
}

void syncConfigFromWidgetSetup(PureNativeQuickBattleConfig &config,
                               const SinglePlayerBattleWidget::Setup &setup) {
  config.widgetSetup = setup;
  if (!setup.mapId.isEmpty()) {
    config.mapId = setup.mapId;
    config.mapName = setup.mapName;
  }
  const int sliderMana = setup.values[int(SinglePlayerBattleWidget::Rule::Mana)];
  // Preserve extended starting mana (>200) when the widget slider remains pinned at 200.
  if (sliderMana < 200 || config.startingMana <= 200u)
    config.startingMana = unsigned(std::clamp(sliderMana, 50, 1000));
  config.wizardHealth =
      unsigned(std::clamp(setup.values[int(SinglePlayerBattleWidget::Rule::Health)], 100, 800));
  config.magicItems =
      unsigned(std::clamp(setup.values[int(SinglePlayerBattleWidget::Rule::MagicItems)], 0, 21));
  config.talismans[0] =
      unsigned(std::clamp(setup.values[int(SinglePlayerBattleWidget::Rule::LawTalismans)], 0, 7));
  config.talismans[1] = unsigned(
      std::clamp(setup.values[int(SinglePlayerBattleWidget::Rule::NeutralTalismans)], 0, 7));
  config.talismans[2] =
      unsigned(std::clamp(setup.values[int(SinglePlayerBattleWidget::Rule::ChaosTalismans)], 0, 7));
  config.controlLimit =
      unsigned(std::clamp(setup.values[int(SinglePlayerBattleWidget::Rule::ControlLimit)], 0, 30));
  config.placesOfPower =
      unsigned(std::clamp(setup.values[int(SinglePlayerBattleWidget::Rule::PlacesOfPower)], 0, 15));
  config.manaSprites =
      unsigned(std::clamp(setup.values[int(SinglePlayerBattleWidget::Rule::ManaSprites)], 0, 50));
  config.artefacts =
      unsigned(std::clamp(setup.values[int(SinglePlayerBattleWidget::Rule::Artefacts)], 0, 50));
  config.lives =
      unsigned(std::clamp(setup.values[int(SinglePlayerBattleWidget::Rule::Lives)], 1, 20));
  config.gameTime =
      unsigned(std::clamp(setup.values[int(SinglePlayerBattleWidget::Rule::GameTime)], 0, 240));
  for (unsigned i = 0u; i < 4u; ++i)
    config.handicaps[i] = unsigned(std::clamp(setup.players[i].handicap, 0, 50));
  unsigned widgetActive = 0u;
  for (const auto &p : setup.players)
    if (p.active)
      ++widgetActive;
  widgetActive = std::max(2u, widgetActive);
  // Preserve 5..8 wizard counts when all 4 widget slots are active.
  if (widgetActive < 4u || config.wizardCount <= 4u)
    config.wizardCount = std::clamp(widgetActive, 2u, 8u);
}

void syncWidgetSetupFromConfig(PureNativeQuickBattleConfig &config) {
  config.wizardCount = std::clamp(config.wizardCount, 2u, 8u);
  const auto names = defaultWizardNames();
  const auto colours = quickBattleColourNames();
  const unsigned visibleActive = std::min(config.wizardCount, 4u);
  for (unsigned i = 0u; i < 4u; ++i) {
    auto &p = config.widgetSetup.players[i];
    p.active = (i < visibleActive);
    if (p.active && p.name.isEmpty()) {
      const int idx = int(i % unsigned(names.size()));
      p.portraitIndex = idx;
      p.portraitId = QStringLiteral("wizard-%1").arg(idx);
      p.portraitText = QStringLiteral("W%1").arg(idx + 1);
      p.name = names[idx];
    }
    if (p.active && p.colourText.isEmpty()) {
      const int cidx = int((i + 2u) % unsigned(colours.size()));
      p.colourIndex = cidx;
      p.colourId = QStringLiteral("colour-%1").arg(cidx);
      p.colourText = colours[cidx];
    }
  }
  config.widgetSetup.mapId = config.mapId;
  config.widgetSetup.mapName = config.mapName;
  for (unsigned i = 0u; i < 4u; ++i)
    config.widgetSetup.players[i].handicap = std::clamp(int(config.handicaps[i]), 0, 50);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::Mana)] =
      snapToRange(int(std::min(config.startingMana, 200u)), 50, 200, 10);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::Health)] =
      snapToRange(int(config.wizardHealth), 100, 800, 20);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::MagicItems)] =
      std::clamp(int(config.magicItems), 0, 21);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::LawTalismans)] =
      std::clamp(int(config.talismans[0]), 0, 7);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::NeutralTalismans)] =
      std::clamp(int(config.talismans[1]), 0, 7);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::ChaosTalismans)] =
      std::clamp(int(config.talismans[2]), 0, 7);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::GameTime)] =
      snapToRange(int(config.gameTime), 0, 240, 5);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::Lives)] =
      std::clamp(int(config.lives), 1, 20);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::ControlLimit)] =
      std::clamp(int(config.controlLimit), 0, 30);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::PlacesOfPower)] =
      std::clamp(int(config.placesOfPower), 0, 15);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::ManaSprites)] =
      std::clamp(int(config.manaSprites), 0, 50);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::Artefacts)] =
      snapToRange(int(config.artefacts), 0, 50, 5);
}

std::vector<unsigned> sampleQuickBattleIngredients(const PureNativeQuickBattleConfig &config,
                                                   const std::filesystem::path &assetsRoot,
                                                   bool sp1Balance) {
  const unsigned mana = std::clamp(config.startingMana, 50u, 1000u);
  const bool restrictedRoster =
      config.rosterPreset != QuickBattleRosterPreset::All23 &&
      config.rosterPreset != QuickBattleRosterPreset::MapDefault;
  const auto mitemTable = buildQuickBattleMitemEntries(assetsRoot, restrictedRoster, sp1Balance);
  std::uint32_t rngState = config.seed != 0u ? config.seed : 0x6d6e6d31u;
  auto nextRng = [&rngState]() -> std::uint32_t {
    rngState = rngState * 1664525u + 1013904223u;
    return rngState;
  };
  const auto sampled = mnm::game::pe32SampleQuickBattleMagicItems(
      mitemTable, static_cast<std::int32_t>(config.magicItems), mana, nextRng);
  std::vector<unsigned> result;
  result.reserve(sampled.pickedIds.size());
  for (const std::uint32_t id : sampled.pickedIds)
    result.push_back(static_cast<unsigned>(id));
  return result;
}

bool buildQuickBattleEmbeddedSpec(const PureNativeQuickBattleConfig &config,
                                  const std::vector<QuickBattleMapEntry> &maps,
                                  const std::filesystem::path &assetsRoot,
                                  bool enableAudio,
                                  bool silentAudio,
                                  GlViewport::Scaling scaling,
                                  PureNativeEmbeddedBattleSpec *specOut,
                                  QString *errorOut,
                                  bool sp1Balance) {
  if (errorOut)
    errorOut->clear();
  if (!specOut) {
    if (errorOut)
      *errorOut = QStringLiteral("Missing Quick Battle output specification.");
    return false;
  }

  const auto roster = resolveQuickBattleRoster(config.rosterPreset, config.customSpeciesCsv, errorOut);
  if (!roster)
    return false;

  PureNativeEmbeddedBattleSpec spec;
  spec.assetsRoot = assetsRoot;
  spec.seed = config.seed;
  spec.commander = config.commander;
  spec.enableAudio = enableAudio;
  spec.silentAudio = silentAudio;
  spec.scaling = scaling;
  spec.exitButtonText = QStringLiteral("Return to Setup");

  if (isLegacyQuickBattleMode(config.modMode)) {
    spec.realmScenario = legacyScenarioIdForMode(config.modMode);
    spec.spellbox.enabled = false;
    *specOut = std::move(spec);
    return true;
  }

  // Realm battle: resolve selected realm map (falling back to first realm map if current mapId is legacy).
  auto matched = findQuickBattleMap(maps, config.mapId);
  if (!matched || !matched->isRealmBattle) {
    matched.reset();
    for (const auto &entry : maps) {
      if (entry.isRealmBattle) {
        matched = entry;
        break;
      }
    }
  }
  if (!matched || !matched->isRealmBattle) {
    if (errorOut)
      *errorOut = QStringLiteral("No playable realm battle map found in installation assets.");
    return false;
  }

  const int diff = std::clamp(config.difficulty, 0, 3);
  const unsigned mana = std::clamp(config.startingMana, 50u, 1000u);
  const unsigned wizCount = std::clamp(config.wizardCount, 2u, 8u);

  spec.realmScenario = matched->id.toStdString();
  spec.multiplayerRegionId = matched->multiplayerRegionId;
  spec.summonRoster = *roster;
  spec.startingManaOverride = mana;
  const unsigned basePool = 16u + unsigned(diff) * 4u; // 16 / 20 / 24 / 28
  const unsigned minMultiPool = wizCount * 2u + 4u;
  spec.poolCapacityOverride = std::clamp(std::max(basePool, minMultiPool), 16u, 32u);
  spec.powerPointsOnlyOverride = (config.modMode == QuickBattleModMode::PlacesOfPower);
  spec.quickBattlePlacesOfPower = std::clamp(config.placesOfPower, 0u, 15u);
  spec.quickBattleManaSprites = std::clamp(config.manaSprites, 0u, 50u);
  spec.quickBattleArtefacts = std::clamp(config.artefacts, 0u, 50u);
  spec.quickBattleHealth = std::clamp(config.wizardHealth, 100u, 800u);
  spec.quickBattleControlLimit = std::clamp(config.controlLimit, 0u, 30u);
  spec.quickBattleLives = std::clamp(config.lives, 1u, 20u);
  spec.quickBattleGameTime = std::clamp(config.gameTime, 0u, 240u);
  std::array<unsigned, 8> hc8{};
  for (std::size_t i = 0u; i < 8u; ++i)
    hc8[i] = std::min(config.handicaps[i], 50u);
  spec.quickBattleHandicaps = hc8;
  spec.quickBattleNoInitialGuards = true;

  // Propagate Quick Battle Setup wizard names (slots 0..3 from widgetSetup, slots 4..7 from
  // installed wizardnames.cfg / default pool without duplicating earlier names).
  const auto fallbackNames = loadQuickBattleWizardNames(assetsRoot);
  spec.wizardDisplayNames.clear();
  spec.wizardDisplayNames.reserve(wizCount);
  spec.wizardPortraitIndices.clear();
  spec.wizardPortraitIndices.reserve(wizCount);
  spec.wizardColourIndices.clear();
  spec.wizardColourIndices.reserve(wizCount);
  std::set<std::string> usedNames;
  std::set<int> usedPortraits;
  std::set<int> usedColours;
  for (unsigned i = 0u; i < wizCount; ++i) {
    std::string chosen;
    int portraitIdx = -1;
    int colourIdx = -1;
    if (i < 4u) {
      const auto &pw = config.widgetSetup.players[i];
      const QString trimmed = pw.name.trimmed();
      if (!trimmed.isEmpty())
        chosen = trimmed.toStdString();
      if (pw.portraitIndex >= 0 && pw.portraitIndex < 12)
        portraitIdx = pw.portraitIndex;
      if (pw.colourIndex >= 0 && pw.colourIndex < 8)
        colourIdx = pw.colourIndex;
    }
    if (chosen.empty() && !fallbackNames.isEmpty()) {
      for (int step = 0; step < fallbackNames.size(); ++step) {
        const std::string cand =
            fallbackNames[(int(i) + step) % fallbackNames.size()].trimmed().toStdString();
        if (!cand.empty() && usedNames.count(cand) == 0u) {
          chosen = cand;
          break;
        }
      }
      if (chosen.empty())
        chosen = fallbackNames[int(i) % fallbackNames.size()].trimmed().toStdString();
    }
    if (portraitIdx < 0) {
      for (int step = 0; step < 12; ++step) {
        const int cand = (int(i) + step) % 12;
        if (usedPortraits.count(cand) == 0u) {
          portraitIdx = cand;
          break;
        }
      }
      if (portraitIdx < 0)
        portraitIdx = int(i % 12u);
    }
    if (colourIdx < 0) {
      for (int step = 0; step < 8; ++step) {
        const int cand = (int(i) + 2 + step) % 8;
        if (usedColours.count(cand) == 0u) {
          colourIdx = cand;
          break;
        }
      }
      if (colourIdx < 0)
        colourIdx = int((i + 2u) % 8u);
    }
    if (!chosen.empty())
      usedNames.insert(chosen);
    usedPortraits.insert(portraitIdx);
    usedColours.insert(colourIdx);
    spec.wizardDisplayNames.push_back(std::move(chosen));
    spec.wizardPortraitIndices.push_back(portraitIdx);
    spec.wizardColourIndices.push_back(colourIdx);
  }

  if (wizCount > 2u || config.teamMode != QuickBattleTeamMode::FreeForAll) {
    spec.wizards.clear();
    spec.wizards.reserve(wizCount);
    const bool useAuthentic = (config.modMode != QuickBattleModMode::FullSpellbook);
    for (unsigned i = 0u; i < wizCount; ++i) {
      PureNativeWizardSlot ws;
      ws.human = (i == 0u);
      ws.useAuthenticSpellbook = (i > 0u) && useAuthentic;
      switch (config.teamMode) {
      case QuickBattleTeamMode::FreeForAll:
        ws.team = i;
        break;
      case QuickBattleTeamMode::TwoTeams:
        ws.team = (i % 2u);
        break;
      case QuickBattleTeamMode::PlayerVsAll:
        ws.team = (i == 0u) ? 0u : 1u;
        break;
      }
      spec.wizards.push_back(std::move(ws));
    }
  }

  if (config.modMode == QuickBattleModMode::FullSpellbook) {
    spec.fullSpellbookOverride = true;
    spec.strategicAiOverride = true;
    spec.spellbox.enabled = true;
    spec.spellbox.startingMana = mana;
    spec.spellbox.controlLimit = config.controlLimit > 0u ? config.controlLimit : 12u;
    spec.spellbox.defaultCastWindup = unsigned(std::max(2, 5 - diff)); // 5 / 4 / 3 / 2
    spec.spellbox.talismans = {
        std::clamp(config.talismans[0], 0u, 7u),
        std::clamp(config.talismans[1], 0u, 7u),
        std::clamp(config.talismans[2], 0u, 7u),
    };
    // Exact PE32 0x005751b0 + 0x004ae710..0x004ae749 weighted without-replacement
    // sampling over mitems.cfg, truncated by slot 0's handicap percentage:
    // count - (count * handicap[0]) / 100.
    spec.spellbox.grantIngredients =
        sampleQuickBattleIngredients(config, assetsRoot, sp1Balance);
    {
      const unsigned h0 = std::min(config.handicaps[0], 50u);
      const unsigned baseCount = static_cast<unsigned>(spec.spellbox.grantIngredients.size());
      const unsigned grantedCount = baseCount - (baseCount * h0) / 100u;
      spec.spellbox.grantIngredients.resize(grantedCount);
    }
    const bool hasExplicitTalismanLoadout =
        config.talismanAssignments.has_value() &&
        std::any_of(config.talismanAssignments->begin(), config.talismanAssignments->end(),
                    [](int ing) { return ing >= 0 && ing < 21; });
    if (hasExplicitTalismanLoadout) {
      spec.spellbox.talismanAssignments = *config.talismanAssignments;
      spec.spellbox.extraSpells.clear();
      const bool restrictedRoster =
          config.rosterPreset != QuickBattleRosterPreset::All23 &&
          config.rosterPreset != QuickBattleRosterPreset::MapDefault;
      auto addUnique = [](std::vector<unsigned> &vec, unsigned v) {
        if (std::find(vec.begin(), vec.end(), v) == vec.end())
          vec.push_back(v);
      };
      for (unsigned align = 0u; align < 3u; ++align) {
        const unsigned maxSlots = std::min(spec.spellbox.talismans[align], 21u);
        for (unsigned slot = 0u; slot < maxSlots; ++slot) {
          const int ing = (*config.talismanAssignments)[align * 21u + slot];
          if (ing < 0 || ing >= 21)
            continue;
          addUnique(spec.spellbox.grantIngredients, unsigned(ing));
          if (const auto *itemSpec = findCampaignSpellboxIngredientByMitemId(unsigned(ing))) {
            const unsigned spellId = itemSpec->spellIds[align];
            if (spellId >= 1u && spellId <= 23u) {
              if (!restrictedRoster)
                addUnique(spec.summonRoster, spellId);
              addUnique(spec.spellbox.extraSpells, spellId);
            } else if (spellId > 23u && spellId <= 103u) {
              addUnique(spec.spellbox.extraSpells, spellId);
            }
          }
        }
      }
    } else {
      spec.spellbox.extraSpells = fullSpellbookExtraSpells();
    }
  } else {
    spec.fullSpellbookOverride = false;
    spec.strategicAiOverride = (diff >= 1);
    spec.spellbox.enabled = false;
  }

  *specOut = std::move(spec);
  return true;
}

bool saveQuickBattleConfig(const std::filesystem::path &saveDir,
                           const PureNativeQuickBattleConfig &config,
                           QString *errorOut) {
  if (saveDir.empty()) {
    if (errorOut)
      *errorOut = QStringLiteral("Save directory is empty");
    return false;
  }
  std::error_code ec;
  std::filesystem::create_directories(saveDir, ec);
  if (ec) {
    if (errorOut)
      *errorOut = QStringLiteral("Could not create save directory");
    return false;
  }
  const auto path = saveDir / "quick_battle.json";
  const auto st = std::filesystem::symlink_status(path, ec);
  if (!ec && std::filesystem::is_symlink(st)) {
    if (errorOut)
      *errorOut = QStringLiteral("Refusing to write quick_battle.json through a symlink");
    return false;
  }

  QJsonObject obj;
  obj.insert(QStringLiteral("version"), 1);
  obj.insert(QStringLiteral("realmFilter"), int(config.realmFilter));
  obj.insert(QStringLiteral("mapId"), config.mapId);
  obj.insert(QStringLiteral("rosterPreset"), int(config.rosterPreset));
  obj.insert(QStringLiteral("customSpeciesCsv"), config.customSpeciesCsv.left(256));
  obj.insert(QStringLiteral("difficulty"), std::clamp(config.difficulty, 0, 3));
  obj.insert(QStringLiteral("modMode"), int(config.modMode));
  obj.insert(QStringLiteral("wizardCount"), int(std::clamp(config.wizardCount, 2u, 8u)));
  obj.insert(QStringLiteral("teamMode"), int(config.teamMode));
  obj.insert(QStringLiteral("startingMana"), int(std::clamp(config.startingMana, 50u, 1000u)));
  obj.insert(QStringLiteral("wizardHealth"), int(std::clamp(config.wizardHealth, 100u, 800u)));
  obj.insert(QStringLiteral("controlLimit"), int(std::clamp(config.controlLimit, 0u, 30u)));
  obj.insert(QStringLiteral("magicItems"), int(std::clamp(config.magicItems, 0u, 21u)));
  obj.insert(QStringLiteral("placesOfPower"), int(std::clamp(config.placesOfPower, 0u, 15u)));
  obj.insert(QStringLiteral("manaSprites"), int(std::clamp(config.manaSprites, 0u, 50u)));
  obj.insert(QStringLiteral("artefacts"), int(std::clamp(config.artefacts, 0u, 50u)));
  obj.insert(QStringLiteral("lives"), int(std::clamp(config.lives, 1u, 20u)));
  obj.insert(QStringLiteral("gameTime"), int(std::clamp(config.gameTime, 0u, 240u)));
  obj.insert(
      QStringLiteral("selectionTime"),
      snapToRange(config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::SelectionTime)],
                  30, 3000, 10));
  obj.insert(QStringLiteral("seed"), qint64(std::min<std::uint32_t>(config.seed, 999999u)));
  obj.insert(QStringLiteral("commander"), config.commander);

  QJsonArray talismans;
  for (unsigned t : config.talismans)
    talismans.append(int(std::clamp(t, 0u, 7u)));
  obj.insert(QStringLiteral("talismans"), talismans);

  QJsonArray handicaps;
  for (unsigned h : config.handicaps)
    handicaps.append(int(std::clamp(h, 0u, 50u)));
  obj.insert(QStringLiteral("handicaps"), handicaps);

  QJsonArray players;
  for (unsigned i = 0u; i < 4u; ++i) {
    const auto &p = config.widgetSetup.players[i];
    QJsonObject pobj;
    pobj.insert(QStringLiteral("active"), p.active);
    pobj.insert(QStringLiteral("name"), p.name.left(64));
    pobj.insert(QStringLiteral("portraitIndex"), p.portraitIndex);
    pobj.insert(QStringLiteral("colourIndex"), p.colourIndex);
    pobj.insert(QStringLiteral("handicap"), std::clamp(p.handicap, 0, 50));
    players.append(pobj);
  }
  obj.insert(QStringLiteral("players"), players);

  QSaveFile file(QString::fromStdString(path.string()));
  if (!file.open(QIODevice::WriteOnly)) {
    if (errorOut)
      *errorOut = file.errorString();
    return false;
  }
  const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Indented);
  if (file.write(payload) != payload.size() || !file.commit()) {
    if (errorOut)
      *errorOut = file.errorString();
    return false;
  }
  return true;
}

bool loadQuickBattleConfig(const std::filesystem::path &saveDir,
                           const std::vector<QuickBattleMapEntry> &maps,
                           const QVector<QString> &wizardNames,
                           PureNativeQuickBattleConfig &configOut,
                           QString *errorOut) {
  if (saveDir.empty())
    return false;
  const auto path = saveDir / "quick_battle.json";
  std::error_code ec;
  const auto st = std::filesystem::symlink_status(path, ec);
  if (ec || !std::filesystem::exists(st) || std::filesystem::is_symlink(st) ||
      !std::filesystem::is_regular_file(st)) {
    return false;
  }
  constexpr std::uintmax_t kMaxQuickBattleBytes = 64u * 1024u;
  const auto sz = std::filesystem::file_size(path, ec);
  if (ec || sz == 0u || sz > kMaxQuickBattleBytes) {
    if (errorOut)
      *errorOut = QStringLiteral("quick_battle.json size out of bounds");
    return false;
  }
  QFile file(QString::fromStdString(path.string()));
  if (!file.open(QIODevice::ReadOnly)) {
    if (errorOut)
      *errorOut = file.errorString();
    return false;
  }
  const QByteArray payload = file.read(static_cast<qint64>(kMaxQuickBattleBytes) + 1);
  if (payload.size() > static_cast<qint64>(kMaxQuickBattleBytes))
    return false;
  QJsonParseError parseErr{};
  const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseErr);
  if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
    if (errorOut)
      *errorOut = QStringLiteral("Invalid JSON in quick_battle.json");
    return false;
  }

  const QJsonObject obj = doc.object();
  const int version = obj.value(QStringLiteral("version")).toInt(0);
  if (version != 1) {
    if (errorOut)
      *errorOut = QStringLiteral("Unsupported quick_battle.json version");
    return false;
  }

  PureNativeQuickBattleConfig loaded = configOut;
  if (obj.contains(QStringLiteral("realmFilter"))) {
    loaded.realmFilter = QuickBattleRealmFilter(
        std::clamp(obj.value(QStringLiteral("realmFilter")).toInt(int(loaded.realmFilter)), 0, 5));
  }
  if (obj.contains(QStringLiteral("mapId"))) {
    const QString savedMapId = obj.value(QStringLiteral("mapId")).toString().trimmed();
    if (!savedMapId.isEmpty()) {
      if (const auto found = findQuickBattleMap(maps, savedMapId)) {
        loaded.mapId = found->id;
        loaded.mapName = found->displayName;
      }
    }
  }
  if (obj.contains(QStringLiteral("rosterPreset"))) {
    loaded.rosterPreset = QuickBattleRosterPreset(std::clamp(
        obj.value(QStringLiteral("rosterPreset")).toInt(int(loaded.rosterPreset)), 0, 6));
  }
  if (obj.contains(QStringLiteral("customSpeciesCsv"))) {
    loaded.customSpeciesCsv = obj.value(QStringLiteral("customSpeciesCsv")).toString().left(256);
  }
  if (obj.contains(QStringLiteral("difficulty"))) {
    loaded.difficulty =
        std::clamp(obj.value(QStringLiteral("difficulty")).toInt(loaded.difficulty), 0, 3);
  }
  if (obj.contains(QStringLiteral("modMode"))) {
    loaded.modMode = QuickBattleModMode(
        std::clamp(obj.value(QStringLiteral("modMode")).toInt(int(loaded.modMode)), 0, 6));
  }
  if (obj.contains(QStringLiteral("wizardCount"))) {
    loaded.wizardCount = unsigned(
        std::clamp(obj.value(QStringLiteral("wizardCount")).toInt(int(loaded.wizardCount)), 2, 8));
  }
  if (obj.contains(QStringLiteral("teamMode"))) {
    loaded.teamMode = QuickBattleTeamMode(
        std::clamp(obj.value(QStringLiteral("teamMode")).toInt(int(loaded.teamMode)), 0, 2));
  }
  if (obj.contains(QStringLiteral("startingMana"))) {
    loaded.startingMana = unsigned(std::clamp(
        obj.value(QStringLiteral("startingMana")).toInt(int(loaded.startingMana)), 50, 1000));
  }
  if (obj.contains(QStringLiteral("wizardHealth"))) {
    loaded.wizardHealth = unsigned(snapToRange(
        obj.value(QStringLiteral("wizardHealth")).toInt(int(loaded.wizardHealth)), 100, 800, 20));
  }
  if (obj.contains(QStringLiteral("controlLimit"))) {
    loaded.controlLimit = unsigned(std::clamp(
        obj.value(QStringLiteral("controlLimit")).toInt(int(loaded.controlLimit)), 0, 30));
  }
  if (obj.contains(QStringLiteral("magicItems"))) {
    loaded.magicItems = unsigned(
        std::clamp(obj.value(QStringLiteral("magicItems")).toInt(int(loaded.magicItems)), 0, 21));
  }
  if (obj.contains(QStringLiteral("placesOfPower"))) {
    loaded.placesOfPower = unsigned(std::clamp(
        obj.value(QStringLiteral("placesOfPower")).toInt(int(loaded.placesOfPower)), 0, 15));
  }
  if (obj.contains(QStringLiteral("manaSprites"))) {
    loaded.manaSprites = unsigned(
        std::clamp(obj.value(QStringLiteral("manaSprites")).toInt(int(loaded.manaSprites)), 0, 50));
  }
  if (obj.contains(QStringLiteral("artefacts"))) {
    loaded.artefacts = unsigned(snapToRange(
        obj.value(QStringLiteral("artefacts")).toInt(int(loaded.artefacts)), 0, 50, 5));
  }
  if (obj.contains(QStringLiteral("lives"))) {
    loaded.lives =
        unsigned(std::clamp(obj.value(QStringLiteral("lives")).toInt(int(loaded.lives)), 1, 20));
  }
  if (obj.contains(QStringLiteral("gameTime"))) {
    loaded.gameTime = unsigned(snapToRange(
        obj.value(QStringLiteral("gameTime")).toInt(int(loaded.gameTime)), 0, 240, 5));
  }
  if (obj.contains(QStringLiteral("seed"))) {
    const qint64 rawSeed = obj.value(QStringLiteral("seed")).toInteger(qint64(loaded.seed));
    loaded.seed = std::uint32_t(std::clamp<qint64>(rawSeed, 0, 999999));
  }
  if (obj.contains(QStringLiteral("commander"))) {
    loaded.commander = obj.value(QStringLiteral("commander")).toBool(loaded.commander);
  }
  if (const auto tVal = obj.value(QStringLiteral("talismans")); tVal.isArray()) {
    const QJsonArray arr = tVal.toArray();
    for (int i = 0; i < 3 && i < arr.size(); ++i)
      loaded.talismans[std::size_t(i)] =
          unsigned(std::clamp(arr[i].toInt(int(loaded.talismans[std::size_t(i)])), 0, 7));
  }
  if (const auto hVal = obj.value(QStringLiteral("handicaps")); hVal.isArray()) {
    const QJsonArray arr = hVal.toArray();
    for (int i = 0; i < 8 && i < arr.size(); ++i)
      loaded.handicaps[std::size_t(i)] =
          unsigned(std::clamp(arr[i].toInt(int(loaded.handicaps[std::size_t(i)])), 0, 50));
  }

  // Reconcile legacy map/mode pairing when the saved map is a legacy scenario.
  if (const auto found = findQuickBattleMap(maps, loaded.mapId)) {
    if (found->legacyMode)
      loaded.modMode = *found->legacyMode;
  }

  const QVector<QString> names = wizardNames.isEmpty() ? defaultWizardNames() : wizardNames;
  const QVector<QString> colours = quickBattleColourNames();
  if (const auto pVal = obj.value(QStringLiteral("players")); pVal.isArray()) {
    const QJsonArray arr = pVal.toArray();
    for (int i = 0; i < 4 && i < arr.size(); ++i) {
      if (!arr[i].isObject())
        continue;
      const QJsonObject pobj = arr[i].toObject();
      auto &p = loaded.widgetSetup.players[std::size_t(i)];
      const int pIdx = std::clamp(pobj.value(QStringLiteral("portraitIndex")).toInt(p.portraitIndex),
                                  0, std::max(0, int(names.size()) - 1));
      const int cIdx = std::clamp(pobj.value(QStringLiteral("colourIndex")).toInt(p.colourIndex),
                                  0, std::max(0, int(colours.size()) - 1));
      const QString savedName = pobj.value(QStringLiteral("name")).toString().trimmed().left(64);
      p.portraitIndex = pIdx;
      p.portraitId = QStringLiteral("wizard-%1").arg(pIdx);
      p.portraitText = QStringLiteral("W%1").arg(pIdx + 1);
      p.name = savedName.isEmpty() ? names[pIdx] : savedName;
      p.colourIndex = cIdx;
      p.colourId = QStringLiteral("colour-%1").arg(cIdx);
      p.colourText = colours[cIdx];
      p.handicap = std::clamp(pobj.value(QStringLiteral("handicap")).toInt(p.handicap), 0, 50);
      loaded.handicaps[std::size_t(i)] = unsigned(p.handicap);
    }
  }

  syncWidgetSetupFromConfig(loaded);
  if (obj.contains(QStringLiteral("selectionTime"))) {
    loaded.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::SelectionTime)] = snapToRange(
        obj.value(QStringLiteral("selectionTime"))
            .toInt(loaded.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::SelectionTime)]),
        30, 3000, 10);
  }

  configOut = std::move(loaded);
  return true;
}

} // namespace mnm::shell
