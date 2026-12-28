#include "gameplay_hud.hpp"
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <algorithm>

namespace mnm::hud {

GameplayHudWidget::GameplayHudWidget(QWidget *viewport, QWidget *parent)
    : QWidget(parent), viewport_(viewport) {
  setObjectName(QStringLiteral("gameplayHud"));
  setAttribute(Qt::WA_StyledBackground, true);
  setStyleSheet(QStringLiteral("QWidget#gameplayHud { background:#0d121b; color:#efe6cf; }"));

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(3, 2, 3, 2);
  root->setSpacing(2);

  // Top bar: Mission controls, speed/pause, tick summary, objectives, feedback/alerts.
  missionOverlay_ = new MissionOverlay(this);
  root->addWidget(missionOverlay_);

  // Center viewport stage with floating overlays (dialogue card, victory/defeat banner, hover tooltip).
  viewportStage_ = new QWidget(this);
  viewportStage_->setObjectName(QStringLiteral("hudViewportStage"));
  auto *stageLayout = new QVBoxLayout(viewportStage_);
  stageLayout->setContentsMargins(0, 0, 0, 0);
  stageLayout->setSpacing(0);
  if (viewport_) {
    viewport_->setParent(viewportStage_);
    if (viewport_->sizePolicy().horizontalPolicy() == QSizePolicy::Expanding ||
        viewport_->sizePolicy().verticalPolicy() == QSizePolicy::Expanding) {
      stageLayout->addWidget(viewport_, 1);
    } else {
      stageLayout->addWidget(viewport_, 0, Qt::AlignLeft | Qt::AlignTop);
    }
    viewport_->installEventFilter(this);
  }
  viewportStage_->installEventFilter(this);
  if (viewport_ && (viewport_->sizePolicy().horizontalPolicy() == QSizePolicy::Expanding ||
                    viewport_->sizePolicy().verticalPolicy() == QSizePolicy::Expanding)) {
    viewportStage_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    root->addWidget(viewportStage_, 1);
  } else {
    root->addWidget(viewportStage_, 0, Qt::AlignLeft);
  }

  dialogueCard_ = new DialogueCardWidget(viewportStage_);
  outcomeBanner_ = new OutcomeBannerWidget(viewportStage_);
  hoverTooltip_ = new HoverTooltipWidget(viewportStage_);

  // Bottom HUD dock: Minimap on left, Selection + Wizard/Spell bar stacked on right.
  auto *dockFrame = new QWidget(this);
  dockFrame->setObjectName(QStringLiteral("hudBottomDock"));
  dockFrame->setStyleSheet(QStringLiteral(
      "QWidget#hudBottomDock { background:#111723; border:1px solid #59482a; border-radius:4px; }"));
  auto *dockLayout = new QHBoxLayout(dockFrame);
  dockLayout->setContentsMargins(4, 3, 4, 3);
  dockLayout->setSpacing(6);

  minimap_ = new MinimapWidget(dockFrame);
  dockLayout->addWidget(minimap_, 0, Qt::AlignTop);

  auto *rightDock = new QVBoxLayout;
  rightDock->setContentsMargins(0, 0, 0, 0);
  rightDock->setSpacing(2);

  selectionPanel_ = new SelectionPanel(dockFrame);
  rightDock->addWidget(selectionPanel_);

  wizardSpellBar_ = new WizardSpellBar(dockFrame);
  rightDock->addWidget(wizardSpellBar_);

  dockLayout->addLayout(rightDock, 1);

  manaOrb_ = new ManaOrbWidget(dockFrame);
  dockLayout->addWidget(manaOrb_, 0, Qt::AlignVCenter);
  root->addWidget(dockFrame);

  controlsHint_ = new QLabel(QStringLiteral(
      "Blue allies • Red foes   |   L-click/drag select • R-click order/cast (Shift queue) • "
      "WASD/Arrows pan • Q/E rotate • 1-9 spells • Ctrl/Alt+1-9 groups • Tab idle • F1 controls • F4 grimoire • Esc cancel"));
  controlsHint_->setObjectName(QStringLiteral("hudControlsHint"));
  controlsHint_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  controlsHint_->setFixedHeight(15);
  controlsHint_->setStyleSheet(
      QStringLiteral("background:#0d121b; color:#8b99ae; font-size:10px; padding:0px 2px;"));
  controlsHint_->setToolTip(QStringLiteral(
      "Blue allies • Red enemies • Left-click select/cancel spell • Box-drag multi-select • "
      "Right-click move/attack/cast (Shift queues) • Arrows/WASD/Mid-drag pan • Q/E or ,/. rotate • "
      "1-9 spells • Ctrl/Alt+1-9 groups • Tab/F2 idle • F1 controls • F4 grimoire • F5/F8 quick save/load • F9 fullscreen • Esc menu/cancel"));
  root->addWidget(controlsHint_);

  // Wire sub-widget signals to unified GameplayHudWidget signals.
  connect(minimap_, &MinimapWidget::cameraMoveRequested, this,
          &GameplayHudWidget::cameraMoveToCellRequested);
  connect(minimap_, &MinimapWidget::minimapOrderRequested, this,
          &GameplayHudWidget::minimapOrderRequested);
  connect(minimap_, &MinimapWidget::minimapPingRequested, this,
          &GameplayHudWidget::minimapPingRequested);

  connect(wizardSpellBar_, &WizardSpellBar::spellRequested, this,
          &GameplayHudWidget::spellCastRequested);
  connect(wizardSpellBar_, &WizardSpellBar::spellInspectRequested, this,
          &GameplayHudWidget::spellInspectRequested);
  connect(wizardSpellBar_, &WizardSpellBar::targetingCancelled, this,
          &GameplayHudWidget::targetingCancelled);
  connect(wizardSpellBar_, &WizardSpellBar::focusWizardRequested, this,
          &GameplayHudWidget::focusWizardRequested);
  connect(manaOrb_, &ManaOrbWidget::focusWizardRequested, this,
          &GameplayHudWidget::focusWizardRequested);

  connect(selectionPanel_, &SelectionPanel::selectAllRequested, this,
          &GameplayHudWidget::selectAllRequested);
  connect(selectionPanel_, &SelectionPanel::rosterUnitClicked, this,
          &GameplayHudWidget::rosterUnitClicked);
  connect(selectionPanel_, &SelectionPanel::formationSelected, this,
          &GameplayHudWidget::formationSelected);
  connect(selectionPanel_, &SelectionPanel::stanceSelected, this,
          &GameplayHudWidget::stanceSelected);
  connect(selectionPanel_, &SelectionPanel::directiveSelected, this,
          &GameplayHudWidget::directiveSelected);
  connect(selectionPanel_, &SelectionPanel::controlGroupSelected, this,
          &GameplayHudWidget::controlGroupSelected);
  connect(selectionPanel_, &SelectionPanel::cycleIdleCreatureRequested, this,
          &GameplayHudWidget::cycleIdleCreatureRequested);

  connect(dialogueCard_, &DialogueCardWidget::skipRequested, this,
          &GameplayHudWidget::dialogueSkipRequested);
  connect(outcomeBanner_, &OutcomeBannerWidget::continueRequested, this,
          &GameplayHudWidget::outcomeContinueRequested);
  connect(outcomeBanner_, &OutcomeBannerWidget::restartRequested, this,
          &GameplayHudWidget::restartRequested);
  connect(outcomeBanner_, &OutcomeBannerWidget::loadRequested, this,
          &GameplayHudWidget::loadRequested);

  connect(missionOverlay_, &MissionOverlay::playPauseToggled, this,
          &GameplayHudWidget::playPauseToggled);
  connect(missionOverlay_, &MissionOverlay::stepRequested, this,
          &GameplayHudWidget::stepRequested);
  connect(missionOverlay_, &MissionOverlay::speedChanged, this,
          &GameplayHudWidget::speedChanged);
  connect(missionOverlay_, &MissionOverlay::restartRequested, this,
          &GameplayHudWidget::restartRequested);
  connect(missionOverlay_, &MissionOverlay::saveRequested, this,
          &GameplayHudWidget::saveRequested);
  connect(missionOverlay_, &MissionOverlay::loadRequested, this,
          &GameplayHudWidget::loadRequested);
  updateCompactChrome();
}

void GameplayHudWidget::applySnapshot(const HudSnapshot &snapshot) {
  missionOverlay_->applySnapshot(snapshot);
  minimap_->applySnapshot(snapshot.minimap, snapshot.units, snapshot.placesOfPower);
  wizardSpellBar_->applySnapshot(snapshot.wizard, snapshot.placesOfPower, snapshot.outcome,
                                 snapshot.aimingSpellId);
  manaOrb_->applySnapshot(snapshot.wizard, snapshot.aimingSpellId);
  selectionPanel_->applySnapshot(snapshot);
  dialogueCard_->applyDialogue(snapshot.dialogue);
  outcomeBanner_->applyOutcome(snapshot.outcome, snapshot.outcomeTitle, snapshot.outcomeDetail);

  const QRect bounds = viewport_ ? viewport_->geometry() : viewportStage_->rect();
  const QPoint hoverPos =
      viewport_ ? viewport_->mapTo(viewportStage_, snapshot.hoverScreenPos) : snapshot.hoverScreenPos;
  hoverTooltip_->applyHover(snapshot.hoveredUnit, hoverPos, bounds);
  repositionFloatingOverlays();
}

bool GameplayHudWidget::triggerSpellHotkey(const QString &hotkey) {
  return wizardSpellBar_->triggerHotkey(hotkey);
}

bool GameplayHudWidget::triggerDialogueSkip() { return dialogueCard_->triggerSkip(); }

bool GameplayHudWidget::eventFilter(QObject *watched, QEvent *event) {
  if ((watched == viewport_ || watched == viewportStage_) &&
      (event->type() == QEvent::Resize || event->type() == QEvent::Move ||
       event->type() == QEvent::Show)) {
    repositionFloatingOverlays();
  }
  return QWidget::eventFilter(watched, event);
}

void GameplayHudWidget::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  updateCompactChrome();
  repositionFloatingOverlays();
}

void GameplayHudWidget::updateCompactChrome() {
  const bool tiny = width() <= 720 || height() <= 520;
  const bool classic800 = !tiny && (width() <= 860 || height() <= 640);
  if (minimap_) {
    if (tiny) {
      minimap_->setFixedSize(104, 104);
    } else if (classic800) {
      minimap_->setFixedSize(112, 112);
    } else {
      minimap_->setMinimumSize(136, 136);
      minimap_->setMaximumSize(168, 168);
    }
  }
  if (manaOrb_) {
    const int orbSz = tiny ? 76 : (classic800 ? 80 : 96);
    if (manaOrb_->width() != orbSz || manaOrb_->height() != orbSz)
      manaOrb_->setFixedSize(orbSz, orbSz);
  }
}

void GameplayHudWidget::repositionFloatingOverlays() {
  const QRect stage =
      viewport_ && !viewport_->size().isEmpty() ? viewport_->geometry() : viewportStage_->rect();
  if (stage.width() <= 0 || stage.height() <= 0)
    return;

  if (dialogueCard_->isVisible()) {
    const int cardW = std::min(560, std::max(260, stage.width() - 32));
    dialogueCard_->setFixedWidth(cardW);
    dialogueCard_->adjustSize();
    const int x = stage.left() + (stage.width() - dialogueCard_->width()) / 2;
    const int y = std::max(stage.top() + 8, stage.bottom() - dialogueCard_->height() - 12);
    dialogueCard_->move(x, y);
    dialogueCard_->raise();
  }

  if (outcomeBanner_->isVisible()) {
    const int bannerW = std::min(440, std::max(260, stage.width() - 40));
    outcomeBanner_->setFixedWidth(bannerW);
    outcomeBanner_->adjustSize();
    const int x = stage.left() + (stage.width() - outcomeBanner_->width()) / 2;
    const int y = stage.top() + std::max(16, (stage.height() - outcomeBanner_->height()) / 4);
    outcomeBanner_->move(x, y);
    outcomeBanner_->raise();
  }
}

} // namespace mnm::hud
