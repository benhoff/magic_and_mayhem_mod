#pragma once

#include "encounter_hud_adapter.hpp"
#include <QColor>
#include <QString>
#include <optional>
#include <vector>

namespace mnm::scene::detail {

inline QString speciesName(unsigned type) {
  if (type == 0)
    return QStringLiteral("wizard");
  return QString::fromLatin1(encounter::creatureName(type));
}

inline bool ownerIsAlliedToLocal(int owner, const std::optional<BattleStatus> &status) {
  const int localOwner = status ? status->localOwner : 0;
  if (owner == localOwner)
    return true;
  if (status && localOwner >= 0 && std::size_t(localOwner) < status->wizards.size() &&
      owner >= 0 && std::size_t(owner) < status->wizards.size()) {
    return status->wizards[std::size_t(owner)].team ==
           status->wizards[std::size_t(localOwner)].team;
  }
  return false;
}

inline QColor quickBattlePaletteColor(int colourIndex) {
  // Matches quickBattleColourNames() / MultiPBattle Screen buttons 800-600.spr indices 0..7:
  // 0=Green, 1=Red, 2=Blue, 3=Purple, 4=Teal, 5=Orange, 6=Gold, 7=Silver.
  static constexpr const char *kQuickBattleColours[8] = {
      "#5ee08a", // Green
      "#ff675a", // Red
      "#4fcaff", // Blue
      "#c678ff", // Purple
      "#42d9c8", // Teal
      "#ff944d", // Orange
      "#ffd166", // Gold
      "#d0d8e4", // Silver
  };
  return QColor(QString::fromLatin1(kQuickBattleColours[unsigned(colourIndex) % 8u]));
}

inline QColor ownerFactionColor(int owner, bool alliedToLocal,
                                const std::vector<int> *wizardColourIndices = nullptr) {
  if (wizardColourIndices && owner >= 0 &&
      std::size_t(owner) < wizardColourIndices->size()) {
    const int cidx = (*wizardColourIndices)[std::size_t(owner)];
    if (cidx >= 0 && cidx < 8)
      return quickBattlePaletteColor(cidx);
  }
  if (owner <= 0)
    return QColor(QStringLiteral("#4fcaff")); // Player Cyan-Blue
  if (alliedToLocal)
    return QColor(QStringLiteral("#5ee0a0")); // Allied Teammate Emerald
  static constexpr const char *kHostilePalette[7] = {
      "#ff675a", // Owner 1: Crimson
      "#c678ff", // Owner 2: Violet
      "#ffd166", // Owner 3: Gold
      "#42d9c8", // Owner 4: Teal
      "#ff944d", // Owner 5: Orange
      "#d0d8e4", // Owner 6: Silver
      "#9be043", // Owner 7: Lime
  };
  return QColor(QString::fromLatin1(kHostilePalette[unsigned(owner - 1) % 7u]));
}

hud::HudMinimapSnapshot buildEncounterMinimap(const EncounterScene &scene);

void paintWorldProjectedOverlays(QPainter &painter,
                                 const EncounterScene &scene,
                                 const std::vector<SceneIdentity> &selection,
                                 const std::optional<BattleStatus> &status,
                                 double sceneW,
                                 double sceneH);

} // namespace mnm::scene::detail
