#pragma once

#include "hud_snapshot.hpp"
#include "minimap_widget.hpp"
#include "mission_overlay.hpp"
#include "selection_panel.hpp"
#include "wizard_spell_bar.hpp"
#include <QWidget>

class QFrame;

namespace mnm::hud {

// Composable top-level native gameplay HUD widget.
// Wraps a caller-supplied viewport widget (QLabel, GlViewport, etc.) and composes:
// - Top MissionOverlay (play/pause/speed/tick/objectives/alerts)
// - Floating in-world overlays (DialogueCardWidget, OutcomeBannerWidget, HoverTooltipWidget)
// - Bottom HUD dock: MinimapWidget + WizardSpellBar + SelectionPanel
// Purely presentation-driven via applySnapshot(const HudSnapshot &).
class GameplayHudWidget final : public QWidget {
  Q_OBJECT

public:
  explicit GameplayHudWidget(QWidget *viewport, QWidget *parent = nullptr);

  void applySnapshot(const HudSnapshot &snapshot);

  QWidget *viewport() const { return viewport_; }
  MissionOverlay *missionOverlay() const { return missionOverlay_; }
  MinimapWidget *minimap() const { return minimap_; }
  WizardSpellBar *wizardSpellBar() const { return wizardSpellBar_; }
  ManaOrbWidget *manaOrb() const { return manaOrb_; }
  SelectionPanel *selectionPanel() const { return selectionPanel_; }
  DialogueCardWidget *dialogueCard() const { return dialogueCard_; }
  OutcomeBannerWidget *outcomeBanner() const { return outcomeBanner_; }
  HoverTooltipWidget *hoverTooltip() const { return hoverTooltip_; }

  bool triggerSpellHotkey(const QString &hotkey);
  bool triggerDialogueSkip();

Q_SIGNALS:
  void cameraMoveToCellRequested(mnm::hud::CellCoord cell);
  void minimapOrderRequested(mnm::hud::CellCoord cell, bool queued);
  void minimapPingRequested(mnm::hud::CellCoord cell);
  void spellCastRequested(unsigned spellId);
  void spellInspectRequested(unsigned spellId);
  void targetingCancelled();
  void focusWizardRequested();
  void selectAllRequested();
  void rosterUnitClicked(mnm::hud::UnitId id, bool toggle);
  void formationSelected(mnm::hud::Formation formation);
  void stanceSelected(mnm::hud::Stance stance);
  void directiveSelected(mnm::hud::CommanderDirective directive);
  void controlGroupSelected(int group, bool focusCamera);
  void cycleIdleCreatureRequested();
  void dialogueSkipRequested(std::uint32_t sequence, std::uint32_t conversation, std::uint32_t page);
  void playPauseToggled();
  void stepRequested();
  void speedChanged(double multiplier);
  void outcomeContinueRequested();
  void restartRequested();
  void saveRequested();
  void loadRequested();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  void updateCompactChrome();
  void repositionFloatingOverlays();

  QWidget *viewport_ = nullptr;
  QWidget *viewportStage_ = nullptr;
  MissionOverlay *missionOverlay_ = nullptr;
  MinimapWidget *minimap_ = nullptr;
  WizardSpellBar *wizardSpellBar_ = nullptr;
  ManaOrbWidget *manaOrb_ = nullptr;
  SelectionPanel *selectionPanel_ = nullptr;
  DialogueCardWidget *dialogueCard_ = nullptr;
  OutcomeBannerWidget *outcomeBanner_ = nullptr;
  HoverTooltipWidget *hoverTooltip_ = nullptr;
  QLabel *controlsHint_ = nullptr;
};

} // namespace mnm::hud
