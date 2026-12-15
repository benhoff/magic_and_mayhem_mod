#pragma once
#include "../gameplay-hud/hud_snapshot.hpp"
#include "../gameplay-hud/minimap_widget.hpp"
#include "../gameplay-hud/selection_panel.hpp"
#include "../gameplay-hud/wizard_spell_bar.hpp"
#include "creature_hover_channel.hpp"
#include "dialogue_card_channel.hpp"
#include "gameplay_fps_channel.hpp"
#include "hud_actions_channel.hpp"
#include "live_hud_assets.hpp"
#include <QWidget>
#include <array>
#include <optional>
#include <vector>

class QLabel;
class QPushButton;

// Composable native Qt live-world HUD dock reusing apps/gameplay-hud widgets
// (MinimapWidget, WizardSpellBar, SelectionPanel). Pure presentation: consumes
// semantic HudActionsState / HudMinimapSnapshot / LiveHudAssets values and emits
// semantic signals (never PE32 addresses, wire offsets, or raw HUD pixel clicks).
class LiveGameplayHud final : public QWidget {
    Q_OBJECT

public:
    explicit LiveGameplayHud(QWidget* parent = nullptr);

    void setAssets(const LiveHudAssets* assets) { assets_ = assets; }

    void applyState(const std::optional<HudActionsState>& state,
                    const std::optional<CreatureHover>& hover = std::nullopt,
                    const std::optional<GameplayFpsProgress>& progress = std::nullopt,
                    const std::optional<mnm::hud::HudMinimapSnapshot>& minimap = std::nullopt,
                    const std::optional<DialogueCard>& dialogue = std::nullopt);

    // Pure semantic conversion of HudActionsState::hoverTarget into a presentation
    // HudUnitSnapshot suitable for HoverTooltipWidget.
    std::optional<mnm::hud::HudUnitSnapshot> buildHoveredUnit(const HudActionsState& state) const;

Q_SIGNALS:
    void spellSlotRequested(std::uint32_t slotIndex);
    void cancelSpellRequested();
    void focusWizardRequested();
    void cameraMoveToCellRequested(mnm::hud::CellCoord cell);
    void minimapOrderRequested(mnm::hud::CellCoord cell);
    void cameraRotateRequested(bool clockwise);
    void stopSelectionRequested();
    void selectAllRequested();
    void selectGroupRequested(std::uint32_t group, bool focus);
    void selectIdleRequested();
    void skipDialogueRequested();
    void rosterUnitClicked(std::uint32_t actorSlot, bool toggle);
    void togglePauseRequested();
    void openMenuRequested();

private:
    const LiveHudAssets* assets_ = nullptr;
    mnm::hud::MinimapWidget* minimap_ = nullptr;
    mnm::hud::WizardSpellBar* spellBar_ = nullptr;
    mnm::hud::SelectionPanel* selectionPanel_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QLabel* alertLabel_ = nullptr;
    QPushButton* skipDialogueButton_ = nullptr;
    QPushButton* pauseButton_ = nullptr;
    QPushButton* stopButton_ = nullptr;
    QPushButton* idleButton_ = nullptr;
    QPushButton* rotCcwButton_ = nullptr;
    QPushButton* rotCwButton_ = nullptr;
    QPushButton* menuButton_ = nullptr;
    std::array<QPushButton*, 9> groupButtons_{};
    std::uint64_t revision_ = 0;
    std::vector<std::uint32_t> visibleSpellSlotIndices_;
};
