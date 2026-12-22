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
  if (owner == 0)
    return true;
  if (status && !status->wizards.empty() && owner > 0 &&
      std::size_t(owner) < status->wizards.size()) {
    return status->wizards[std::size_t(owner)].team == status->wizards[0].team;
  }
  return false;
}

inline QColor ownerFactionColor(int owner, bool alliedToLocal) {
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
