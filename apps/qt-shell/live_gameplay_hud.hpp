#pragma once
#include "../gameplay-hud/hud_snapshot.hpp"
#include "../gameplay-hud/minimap_widget.hpp"
#include "../gameplay-hud/wizard_spell_bar.hpp"
#include "creature_hover_channel.hpp"
#include "gameplay_fps_channel.hpp"
#include "hud_actions_channel.hpp"
#include <QWidget>
#include <optional>

class QLabel;
class QPushButton;

// Composable native Qt live-world HUD dock reusing apps/gameplay-hud widgets.
// Pure presentation: consumes HudActionsState / semantic values and emits
// semantic signals (never PE32 addresses, wire offsets, or raw HUD pixel clicks).
class LiveGameplayHud final : public QWidget {
    Q_OBJECT

public:
    explicit LiveGameplayHud(QWidget* parent = nullptr);

    void applyState(const std::optional<HudActionsState>& state,
                    const std::optional<CreatureHover>& hover = std::nullopt,
                    const std::optional<GameplayFpsProgress>& progress = std::nullopt);

Q_SIGNALS:
    void spellSlotRequested(std::uint32_t slotIndex);
    void cancelSpellRequested();
    void focusWizardRequested();
    void cameraMoveToCellRequested(mnm::hud::CellCoord cell);
    void cameraRotateRequested(bool clockwise);
    void stopSelectionRequested();
    void togglePauseRequested();
    void openMenuRequested();

private:
    mnm::hud::MinimapWidget* minimap_ = nullptr;
    mnm::hud::WizardSpellBar* spellBar_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QPushButton* pauseButton_ = nullptr;
    QPushButton* stopButton_ = nullptr;
    QPushButton* rotCcwButton_ = nullptr;
    QPushButton* rotCwButton_ = nullptr;
    QPushButton* menuButton_ = nullptr;
    std::uint64_t revision_ = 0;
    std::vector<std::uint32_t> visibleSpellSlotIndices_;
};
