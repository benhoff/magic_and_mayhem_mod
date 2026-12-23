#pragma once

#include "hud_snapshot.hpp"
#include <QElapsedTimer>
#include <QWidget>
#include <array>
#include <optional>
#include <vector>

class QButtonGroup;
class QHBoxLayout;
class QLabel;
class QProgressBar;
class QPushButton;
class QScrollArea;

namespace mnm::hud {

// Floating creature hover tooltip (non-interactive overlay): displays creature title,
// faction, HP, rank, and active status effects near the hovered cursor position.
class HoverTooltipWidget final : public QWidget {
  Q_OBJECT

public:
  explicit HoverTooltipWidget(QWidget *parent = nullptr);

  void applyHover(const std::optional<HudUnitSnapshot> &hovered,
                  const QPoint &viewportPos,
                  const QRect &viewportBounds);

  QString titleText() const;

private:
  QLabel *titleLabel_ = nullptr;
  QProgressBar *hpBar_ = nullptr;
  QLabel *metaLabel_ = nullptr;
};

// Selection & Unit panel:
// - Single selection: portrait, title, HP bar, status effects, veterancy rank/XP, active/queued orders
// - Multi-selection: clickable unit roster with mini HP/status/order chips
// - Commander orders bar: Select all, Formation (Line/Column/Wedge/Box),
//   Stance (Aggressive/Defensive/Hold), Guard/Escort, Patrol, Stop
class SelectionPanel final : public QWidget {
  Q_OBJECT

public:
  explicit SelectionPanel(QWidget *parent = nullptr);

  void applySnapshot(const HudSnapshot &snapshot);

  QLabel *selectionSummaryLabel() const { return selectionSummaryLabel_; }
  QWidget *commanderBar() const { return commanderBar_; }
  QWidget *controlGroupsBar() const { return controlGroupsBar_; }
  QPushButton *idleCreaturesButton() const { return idleCreaturesButton_; }
  bool isCommanderVisible() const;

Q_SIGNALS:
  void selectAllRequested();
  void rosterUnitClicked(mnm::hud::UnitId id, bool toggle);
  void formationSelected(mnm::hud::Formation formation);
  void stanceSelected(mnm::hud::Stance stance);
  void directiveSelected(mnm::hud::CommanderDirective directive);
  void controlGroupSelected(int group, bool focusCamera);
  void cycleIdleCreatureRequested();

private:
  void rebuildRoster(const std::vector<const HudUnitSnapshot *> &selectedUnits);
  void rebuildStatuses(const std::vector<HudStatusEffect> &statuses);
  void syncHeaderLayout();
  QPixmap renderPortrait(const HudUnitSnapshot &unit) const;

  // Commander orders strip
  QWidget *commanderBar_ = nullptr;
  QButtonGroup *formationGroup_ = nullptr;
  QPushButton *lineButton_ = nullptr;
  QPushButton *columnButton_ = nullptr;
  QPushButton *wedgeButton_ = nullptr;
  QPushButton *boxButton_ = nullptr;
  QButtonGroup *stanceGroup_ = nullptr;
  QPushButton *aggressiveButton_ = nullptr;
  QPushButton *defensiveButton_ = nullptr;
  QPushButton *holdButton_ = nullptr;
  QPushButton *guardButton_ = nullptr;
  QPushButton *patrolButton_ = nullptr;
  QPushButton *stopButton_ = nullptr;
  QLabel *commandHint_ = nullptr;

  // Control-group & idle-creature strip
  QWidget *controlGroupsBar_ = nullptr;
  std::array<QPushButton *, 9> groupButtons_{};
  QPushButton *idleCreaturesButton_ = nullptr;
  int lastClickedGroup_ = 0;
  QElapsedTimer lastGroupClickTimer_;

  // Unit inspection / roster strip
  QLabel *portraitLabel_ = nullptr;
  QScrollArea *headerScroll_ = nullptr;
  QWidget *headerHost_ = nullptr;
  QLabel *selectionSummaryLabel_ = nullptr;
  QProgressBar *unitHpBar_ = nullptr;
  QLabel *veterancyLabel_ = nullptr;
  QProgressBar *veterancyBar_ = nullptr;
  QScrollArea *subRowScroll_ = nullptr;
  QWidget *statusContainer_ = nullptr;
  QHBoxLayout *statusLayout_ = nullptr;
  QWidget *rosterContainer_ = nullptr;
  QHBoxLayout *rosterLayout_ = nullptr;

  std::vector<QString> lastRosterKeys_;
  std::vector<QString> lastStatusKeys_;
  QString lastPortraitKey_;
  QPixmap cachedPortraitPixmap_;
  QString cachedPortraitCacheKey_;
};

} // namespace mnm::hud
