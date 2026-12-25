#include "pure_native_grimoire_adapter.hpp"
#include "../../assets/asset_file.hpp"
#include "../../game/simulation/difficulty_artifacts.hpp"
#include <algorithm>

namespace mnm::shell {
namespace {

QString alignmentDisplayName(std::uint32_t alignment) {
  switch (alignment) {
  case 0u: return QStringLiteral("Law");
  case 1u: return QStringLiteral("Neutral");
  case 2u: return QStringLiteral("Chaos");
  default: return QStringLiteral("Neutral");
  }
}

QString formatDynamicValue(const assets::GrimoireDynamicField &field, std::int32_t value) {
  switch (field.kind) {
  case assets::GrimoireDynamicKind::manaCost:
    return QStringLiteral("%1 mana").arg(value);
  case assets::GrimoireDynamicKind::magicResist:
    return QStringLiteral("%1%").arg(value);
  default:
    return QString::number(value);
  }
}

} // namespace

bool PureNativeGrimoireAdapter::load(const std::filesystem::path &assetsRoot, QString *error,
                                     bool sp1Balance) {
  if (error)
    error->clear();
  loaded_ = false;
  sp1Balance_ = sp1Balance;
  dynamicStatValues_.clear();

  auto storeResult = assets::AssetStore::create(assetsRoot);
  if (auto *err = std::get_if<assets::Error>(&storeResult)) {
    if (error)
      *error = QString::fromStdString(err->detail);
    return false;
  }
  const auto &store = std::get<assets::AssetStore>(storeResult);

  auto catalogResult = assets::loadGrimoireCatalog(store);
  if (auto *err = std::get_if<assets::PersistenceError>(&catalogResult)) {
    if (error)
      *error = QString::fromStdString(err->detail);
    return false;
  }
  grimoireCatalog_ = std::move(std::get<assets::GrimoireCatalog>(catalogResult));

  auto statsResult = assets::loadGrimoireStatTable(store, sp1Balance);
  if (auto *err = std::get_if<assets::PersistenceError>(&statsResult)) {
    if (error)
      *error = QString::fromStdString(err->detail);
    return false;
  }
  statTable_ = std::move(std::get<assets::GrimoireStatTable>(statsResult));

  auto recipesResult = assets::loadSpellRecipeCatalog(store, &grimoireCatalog_, sp1Balance);
  if (auto *recipes = std::get_if<assets::SpellRecipeCatalog>(&recipesResult)) {
    recipeCatalog_ = std::move(*recipes);
  } else {
    recipeCatalog_ = game::canonicalInstalledSpellRecipes();
  }

  magicItemNames_ = {};
  if (auto mittRes = assets::loadCfgStringTable(store, "CFG/mitt.cfg");
      std::holds_alternative<assets::CfgStringTable>(mittRes)) {
    magicItemNames_ = std::move(std::get<assets::CfgStringTable>(mittRes));
  }
  spellSummaries_ = {};
  if (auto sumRes = assets::loadCfgStringTable(store, "CFG/Spell Summaries.cfg");
      std::holds_alternative<assets::CfgStringTable>(sumRes)) {
    spellSummaries_ = std::move(std::get<assets::CfgStringTable>(sumRes));
  }

  rebuildDynamicStatValues();
  loaded_ = true;
  return true;
}

void PureNativeGrimoireAdapter::rebuildDynamicStatValues() {
  dynamicStatValues_.clear();
  for (const auto &chapter : grimoireCatalog_.chapters) {
    for (const auto &section : chapter.sections) {
      for (const auto &[levelNum, content] : section.levels) {
        if (content.dynamicFields.empty())
          continue;
        QStringList values;
        values.reserve(int(content.dynamicFields.size()));
        for (const auto &field : content.dynamicFields) {
          const auto resolved = assets::resolveGrimoireDynamicValue(statTable_, field);
          if (resolved.has_value())
            values.push_back(formatDynamicValue(field, *resolved));
          else
            values.push_back(QStringLiteral("—"));
        }
        const QString key =
            QStringLiteral("%1/%2/%3").arg(chapter.index).arg(section.section).arg(levelNum);
        dynamicStatValues_.insert(key, std::move(values));
      }
    }
  }
}

QMap<QPair<int, int>, int> PureNativeGrimoireAdapter::buildUnlockedEntries(
    const game::CampaignProgression &progression,
    const ui::GrimoireBook &uiBook) const {
  QMap<QPair<int, int>, int> entries;
  // Always keep Chapter 0 (Introduction / Story) cover reachable.
  entries.insert({0, 0}, 0);

  for (const auto &rec : progression.spellbook().grimoire) {
    if (rec.level == 0 || rec.index >= assets::kGrimoireMaxFlatIndex)
      continue;
    const int chapter = int(rec.index / assets::kGrimoireSectionStride);
    const int section = int(rec.index % assets::kGrimoireSectionStride);
    if (chapter < 0 || chapter >= uiBook.chapters.size() || section <= 0)
      continue;

    const ui::GrimoireEntry *matched = nullptr;
    for (const auto &uiEntry : uiBook.chapters[chapter].entries) {
      if (uiEntry.section == section) {
        matched = &uiEntry;
        break;
      }
    }
    if (!matched || matched->levels.isEmpty())
      continue;

    // MNMCAMP v6 stores levels 1..4; Grimoire.txt uses 0-based levels 0..3.
    const int desiredLevel = std::max(0, int(rec.level) - 1);
    int resolvedLevel = matched->levels.firstKey();
    for (auto it = matched->levels.cbegin(); it != matched->levels.cend(); ++it) {
      if (it.key() <= desiredLevel)
        resolvedLevel = it.key();
    }

    entries.insert({chapter, 0}, 0);
    const QPair<int, int> key{chapter, section};
    if (!entries.contains(key) || resolvedLevel > entries.value(key))
      entries.insert(key, resolvedLevel);
  }

  return entries;
}

SpellResearchWidget::Catalog PureNativeGrimoireAdapter::buildSpellResearchCatalog(
    const game::CampaignProgression &progression,
    const QString &ownerId,
    const QString &selectedSpellId,
    game::SpellDiscoveryMode mode) const {
  SpellResearchWidget::Catalog catalog;
  catalog.ownerId = ownerId.trimmed().isEmpty() ? QStringLiteral("cornelius") : ownerId.trimmed();

  const auto candidates = game::listSpellResearchCandidates(progression, recipeCatalog_, mode);
  QString firstResearchableId;
  bool keptSelection = false;

  for (const auto &c : candidates) {
    SpellResearchWidget::Spell item;
    item.id = QStringLiteral("spell-%1").arg(c.spellId);
    const QString baseName = c.name.empty() ? QStringLiteral("Spell #%1").arg(c.spellId)
                                            : QString::fromStdString(c.name);
    const QString alignName = alignmentDisplayName(c.alignment);
    item.name = QStringLiteral("%1 [%2]").arg(baseName, alignName);
    item.available = c.canResearch;
    item.learned = c.alreadyLearned;

    QStringList lines;
    lines.push_back(QStringLiteral("Alignment: %1").arg(alignName));
    lines.push_back(QStringLiteral("Ingredient: %1 (%2)")
                        .arg(c.ingredientName.empty()
                                 ? QStringLiteral("Ingredient #%1").arg(c.ingredientId)
                                 : QString::fromStdString(c.ingredientName),
                             c.hasIngredient ? QStringLiteral("owned")
                                             : QStringLiteral("not yet found")));
    if (c.manaCost > 0)
      lines.push_back(QStringLiteral("Mana Cost: %1").arg(c.manaCost));
    if (mode == game::SpellDiscoveryMode::pe32FreePortmanteau) {
      lines.push_back(QStringLiteral("Research Cost: 0 XP (PE32 Portmanteau discovery)"));
    } else {
      lines.push_back(QStringLiteral("Research Cost: %1 XP (You have %2 XP)")
                          .arg(qulonglong(c.xpCost))
                          .arg(qulonglong(progression.experience())));
    }

    if (c.alreadyLearned) {
      lines.push_back(QStringLiteral("Status: Already learned and ready for Spell Box."));
    } else if (c.canResearch) {
      lines.push_back(QStringLiteral("Status: Ready to research."));
    } else {
      QStringList missing;
      if (!c.hasIngredient)
        missing.push_back(QStringLiteral("obtain required ingredient"));
      if (!c.hasTalisman)
        missing.push_back(QStringLiteral("need a %1 talisman").arg(alignName));
      if (!c.hasExperience)
        missing.push_back(QStringLiteral("need %1 XP").arg(qulonglong(c.xpCost)));
      lines.push_back(QStringLiteral("Requirements: %1").arg(missing.join(QStringLiteral(", "))));
    }

    QString resolvedSummary;
    if (!c.summary.empty()) {
      resolvedSummary = QString::fromStdString(c.summary);
    } else if (const auto *cfgSum = spellSummaries_.find(c.spellId); cfgSum && !cfgSum->empty()) {
      const QString text = QString::fromStdString(*cfgSum).trimmed();
      if (text.compare(QStringLiteral("Unused"), Qt::CaseInsensitive) != 0 &&
          text.compare(QStringLiteral("NA"), Qt::CaseInsensitive) != 0) {
        resolvedSummary = text;
      }
    }
    if (!resolvedSummary.isEmpty()) {
      lines.push_back(QString());
      lines.push_back(resolvedSummary);
    }

    if (loaded_) {
      if (const auto flat = game::grimoireSpellIndex(c.spellId)) {
        if (const auto *sec = grimoireCatalog_.findByFlatIndex(*flat);
            sec && !sec->levels.empty()) {
          const auto &lvl = sec->levels.begin()->second;
          if (!lvl.pages.empty() && !lvl.pages.front().empty()) {
            lines.push_back(QString());
            lines.push_back(QString::fromStdString(lvl.pages.front()));
          }
        }
      }
    }

    item.description = lines.join(QLatin1Char('\n'));

    if (item.available && !item.learned && firstResearchableId.isEmpty())
      firstResearchableId = item.id;
    if (!selectedSpellId.isEmpty() && item.id == selectedSpellId)
      keptSelection = true;

    catalog.spells.push_back(std::move(item));
  }

  if (keptSelection)
    catalog.selectedSpellId = selectedSpellId;
  else if (!firstResearchableId.isEmpty())
    catalog.selectedSpellId = firstResearchableId;
  else if (!catalog.spells.isEmpty())
    catalog.selectedSpellId = catalog.spells.front().id;

  return catalog;
}

std::optional<std::uint32_t> PureNativeGrimoireAdapter::parseResearchSpellId(
    const QString &widgetSpellId) {
  static const QString kPrefix = QStringLiteral("spell-");
  if (!widgetSpellId.startsWith(kPrefix))
    return std::nullopt;
  bool ok = false;
  const auto id = widgetSpellId.mid(kPrefix.size()).toUInt(&ok);
  if (!ok || id > 103u)
    return std::nullopt;
  return std::uint32_t(id);
}

game::SpellResearchReceipt PureNativeGrimoireAdapter::performResearch(
    game::CampaignProgression &progression,
    const QString &widgetSpellId,
    game::SpellDiscoveryMode mode) const {
  const auto spellId = parseResearchSpellId(widgetSpellId);
  if (!spellId)
    return {};
  return game::researchSpell(progression, *spellId, recipeCatalog_, mode);
}

QString PureNativeGrimoireAdapter::ingredientName(std::uint32_t ingredientId) const {
  if (const auto *cfgName = magicItemNames_.find(ingredientId); cfgName && !cfgName->empty()) {
    return QString::fromStdString(*cfgName);
  }
  if (ingredientId < assets::kIngredientCount &&
      !recipeCatalog_.ingredients[ingredientId].name.empty()) {
    return QString::fromStdString(recipeCatalog_.ingredients[ingredientId].name);
  }
  return QStringLiteral("Ingredient #%1").arg(ingredientId);
}

QString PureNativeGrimoireAdapter::artifactName(std::uint32_t objectId) const {
  if (objectId >= 97u && objectId <= 117u)
    return ingredientName(objectId - 97u);
  static const auto kCatalog = game::canonicalInstalledArtifactCatalog();
  if (const auto *spec = kCatalog.find(objectId); spec && !spec->name.empty())
    return QString::fromStdString(spec->name);
  return QStringLiteral("Artifact #%1").arg(objectId);
}

QString PureNativeGrimoireAdapter::spellName(std::uint32_t spellId) const {
  if (const auto *entry = recipeCatalog_.findSpell(spellId); entry && !entry->name.empty())
    return QString::fromStdString(entry->name);
  return QStringLiteral("Spell #%1").arg(spellId);
}

} // namespace mnm::shell
