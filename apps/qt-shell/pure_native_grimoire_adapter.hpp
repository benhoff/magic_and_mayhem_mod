#pragma once

#include "../../assets/grimoire_catalog.hpp"
#include "../../assets/ui_config_catalog.hpp"
#pragma push_macro("slots")
#undef slots
#include "../../game/simulation/campaign_progression.hpp"
#include "../../game/simulation/grimoire_research.hpp"
#pragma pop_macro("slots")
#include "grimoire_assets.hpp"
#include "spell_research_widget.hpp"
#include <QMap>
#include <QPair>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <filesystem>
#include <optional>

namespace mnm::shell {

// Pure-native adapter bridging installed GrimoireCatalog / GrimoireStatTable /
// SpellRecipeCatalog and CampaignProgression / GrimoireKnowledgeBook into
// presentation-only GrimoireWidget and SpellResearchWidget models.
class PureNativeGrimoireAdapter {
public:
  bool load(const std::filesystem::path &assetsRoot, QString *error = nullptr,
            bool sp1Balance = false);
  bool loaded() const { return loaded_; }
  bool sp1Balance() const { return sp1Balance_; }

  const assets::GrimoireCatalog &grimoireCatalog() const { return grimoireCatalog_; }
  const assets::GrimoireStatTable &statTable() const { return statTable_; }
  const assets::SpellRecipeCatalog &recipeCatalog() const { return recipeCatalog_; }

  // Precomputed resolved ~D stat values keyed by "chapter/section/level".
  const QMap<QString, QStringList> &dynamicStatValues() const { return dynamicStatValues_; }

  // Maps MNMCAMP v6 Grimoire entries from CampaignProgression into
  // GrimoireWidget::setUnlockedEntries({chapter, section} -> 0-based level).
  QMap<QPair<int, int>, int> buildUnlockedEntries(
      const game::CampaignProgression &progression,
      const ui::GrimoireBook &uiBook) const;

  // Builds a SpellResearchWidget::Catalog from installed mitems.cfg/spells.cfg
  // recipes and current CampaignProgression ownership, talismans, and XP.
  SpellResearchWidget::Catalog buildSpellResearchCatalog(
      const game::CampaignProgression &progression,
      const QString &ownerId,
      const QString &selectedSpellId = {},
      game::SpellDiscoveryMode mode = game::SpellDiscoveryMode::nativeXpResearch) const;

  // Parses "spell-<id>" back to a numeric spell ID.
  static std::optional<std::uint32_t> parseResearchSpellId(const QString &widgetSpellId);

  // Executes native spell research against CampaignProgression.
  game::SpellResearchReceipt performResearch(
      game::CampaignProgression &progression,
      const QString &widgetSpellId,
      game::SpellDiscoveryMode mode = game::SpellDiscoveryMode::nativeXpResearch) const;

  QString ingredientName(std::uint32_t ingredientId) const;
  QString artifactName(std::uint32_t objectId) const;
  QString spellName(std::uint32_t spellId) const;

private:
  void rebuildDynamicStatValues();

  bool loaded_ = false;
  bool sp1Balance_ = false;
  assets::GrimoireCatalog grimoireCatalog_{};
  assets::GrimoireStatTable statTable_{};
  assets::SpellRecipeCatalog recipeCatalog_{};
  assets::CfgStringTable magicItemNames_{};
  assets::CfgStringTable spellSummaries_{};
  QMap<QString, QStringList> dynamicStatValues_;
};

} // namespace mnm::shell
