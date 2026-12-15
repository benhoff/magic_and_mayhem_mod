// Include native encounter/scenario headers before Qt headers so Qt's `slots`
// macro never collides with C++ members named `slots`.
#include "../native-encounter/encounter.hpp"
#include "pure_native_scenarios.hpp"

#include "pure_native_quick_battle.hpp"
#include <QFile>
#include <QRegularExpression>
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

const std::vector<unsigned> &fullSpellbookIngredientOrder() {
  static const std::vector<unsigned> kOrder = {
      1u, 2u, 5u, 6u, 7u, 8u, 12u, 13u, 14u, 15u, 16u,
      17u, 18u, 0u, 3u, 4u, 9u, 10u, 11u, 19u, 20u,
  };
  return kOrder;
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
  }
  return QStringLiteral("All Realms");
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

QString quickBattleDifficultyName(int difficulty) {
  switch (std::clamp(difficulty, 0, 3)) {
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
    const std::vector<QuickBattleMapEntry> &maps, const QVector<QString> &wizardNames) {
  PureNativeQuickBattleConfig cfg;
  const auto names = wizardNames.size() >= 12 ? wizardNames : defaultWizardNames();
  const auto colours = quickBattleColourNames();

  const QuickBattleMapEntry *initialMap = nullptr;
  for (const auto &entry : maps) {
    if (entry.isRealmBattle) {
      initialMap = &entry;
      break;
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
  cfg.startingMana = 150;
  cfg.controlLimit = 12;
  cfg.magicItems = 8;
  cfg.talismans = {3u, 3u, 3u};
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

  // Slots 2 & 3 inactive by default (native skirmish simulates 1v1 duels).
  setup.players[2].active = false;
  setup.players[3].active = false;

  // Values: Mana, Health, MagicItems, SelectionTime, Law, Neutral, Chaos,
  // GameTime, Lives, PlacesOfPower, ManaSprites, Artefacts, ControlLimit.
  setup.values = {150, 200, 8, 60, 3, 3, 3, 0, 1, 3, 10, 10, 12};
  cfg.widgetSetup = std::move(setup);
  return cfg;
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
}

void syncWidgetSetupFromConfig(PureNativeQuickBattleConfig &config) {
  config.widgetSetup.mapId = config.mapId;
  config.widgetSetup.mapName = config.mapName;
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::Mana)] =
      snapToRange(int(std::min(config.startingMana, 200u)), 50, 200, 10);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::MagicItems)] =
      std::clamp(int(config.magicItems), 0, 21);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::LawTalismans)] =
      std::clamp(int(config.talismans[0]), 0, 7);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::NeutralTalismans)] =
      std::clamp(int(config.talismans[1]), 0, 7);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::ChaosTalismans)] =
      std::clamp(int(config.talismans[2]), 0, 7);
  config.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::ControlLimit)] =
      std::clamp(int(config.controlLimit), 0, 30);
}

bool buildQuickBattleEmbeddedSpec(const PureNativeQuickBattleConfig &config,
                                  const std::vector<QuickBattleMapEntry> &maps,
                                  const std::filesystem::path &assetsRoot,
                                  bool enableAudio,
                                  bool silentAudio,
                                  GlViewport::Scaling scaling,
                                  PureNativeEmbeddedBattleSpec *specOut,
                                  QString *errorOut) {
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

  spec.realmScenario = matched->id.toStdString();
  spec.summonRoster = *roster;
  spec.startingManaOverride = mana;
  spec.poolCapacityOverride = 16u + unsigned(diff) * 4u; // 16 / 20 / 24 / 28
  spec.powerPointsOnlyOverride = (config.modMode == QuickBattleModMode::PlacesOfPower);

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
    const auto &order = fullSpellbookIngredientOrder();
    const std::size_t grantCount = std::min<std::size_t>(config.magicItems, order.size());
    spec.spellbox.grantIngredients.assign(order.begin(), order.begin() + std::ptrdiff_t(grantCount));
    spec.spellbox.extraSpells = fullSpellbookExtraSpells();
  } else {
    spec.fullSpellbookOverride = false;
    spec.strategicAiOverride = (diff >= 1);
    spec.spellbox.enabled = false;
  }

  *specOut = std::move(spec);
  return true;
}

} // namespace mnm::shell
