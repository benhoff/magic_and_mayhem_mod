#pragma once
#include "pure_native_battle.hpp"
#include <QGuiApplication>
#include <QScreen>
#include <algorithm>
#include <cmath>

namespace mnm::shell::battle_detail {

inline double resolveTargetRenderHz(const QWidget *widget, double requestedHz) {
  if (std::isfinite(requestedHz) && requestedHz > 0.0)
    return std::clamp(requestedHz, 20.0, 240.0);
  const QScreen *scr = widget ? widget->screen() : nullptr;
  if (!scr)
    scr = QGuiApplication::primaryScreen();
  if (scr) {
    const double refresh = scr->refreshRate();
    if (std::isfinite(refresh) && refresh >= 30.0)
      return std::clamp(std::round(refresh), 30.0, 120.0);
  }
  return 60.0;
}

inline int renderTimerIntervalMs(double renderHz) {
  const double clamped = std::clamp(renderHz, 20.0, 240.0);
  return std::max(4, int(std::floor(1000.0 / clamped)));
}

inline int modeComboIndex(mnm::encounter::BattleMode mode) {
  switch (mode) {
  case mnm::encounter::BattleMode::standard:
    return 0;
  case mnm::encounter::BattleMode::power:
    return 1;
  case mnm::encounter::BattleMode::veterancy:
    return 2;
  case mnm::encounter::BattleMode::roster:
    return 3;
  }
  return 3;
}

inline mnm::encounter::BattleMode modeFromComboIndex(int index) {
  switch (index) {
  case 0:
    return mnm::encounter::BattleMode::standard;
  case 1:
    return mnm::encounter::BattleMode::power;
  case 2:
    return mnm::encounter::BattleMode::veterancy;
  case 3:
  default:
    return mnm::encounter::BattleMode::roster;
  }
}

} // namespace mnm::shell::battle_detail
