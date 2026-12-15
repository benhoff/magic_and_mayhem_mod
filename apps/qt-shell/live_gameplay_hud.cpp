#include "live_gameplay_hud.hpp"
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>

namespace {
std::uint16_t packRgb565(int r, int g, int b) {
    const unsigned r5 = unsigned(std::clamp(r, 0, 255) >> 3);
    const unsigned g6 = unsigned(std::clamp(g, 0, 255) >> 2);
    const unsigned b5 = unsigned(std::clamp(b, 0, 255) >> 3);
    return std::uint16_t((r5 << 11) | (g6 << 5) | b5);
}

QPushButton* makeHudButton(const QString& text, const QString& objectName, const QString& tooltip,
                           QWidget* parent) {
    auto* btn = new QPushButton(text, parent);
    btn->setObjectName(objectName);
    btn->setToolTip(tooltip);
    btn->setFocusPolicy(Qt::NoFocus);
    btn->setStyleSheet(QStringLiteral(
        "QPushButton { background:#1b2636; color:#efe6cf; border:1px solid #5a4b32; "
        "border-radius:3px; padding:3px 8px; font-weight:600; }"
        "QPushButton:hover { background:#27374f; border:1px solid #ffe086; }"
        "QPushButton:disabled { background:#141a24; color:#636d7d; border:1px solid #2b3340; }"));
    return btn;
}
} // namespace

LiveGameplayHud::LiveGameplayHud(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("liveGameplayHud"));
    setStyleSheet(QStringLiteral(
        "QWidget#liveGameplayHud { background:#111723; border-top:1px solid #59482a; color:#efe6cf; }"));

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(6, 4, 6, 4);
    root->setSpacing(8);

    minimap_ = new mnm::hud::MinimapWidget(this);
    minimap_->setFixedSize(128, 108);
    root->addWidget(minimap_, 0, Qt::AlignVCenter);

    auto* right = new QVBoxLayout;
    right->setContentsMargins(0, 0, 0, 0);
    right->setSpacing(4);

    auto* controls = new QHBoxLayout;
    controls->setSpacing(6);

    pauseButton_ = makeHudButton(QStringLiteral("Pause"), QStringLiteral("liveHudPause"),
                                 QStringLiteral("Toggle World pause"), this);
    stopButton_ = makeHudButton(QStringLiteral("Stop"), QStringLiteral("liveHudStop"),
                                QStringLiteral("Stop selected creatures"), this);
    rotCcwButton_ = makeHudButton(QStringLiteral("Rot CCW"), QStringLiteral("liveHudRotCcw"),
                                  QStringLiteral("Rotate camera counter-clockwise"), this);
    rotCwButton_ = makeHudButton(QStringLiteral("Rot CW"), QStringLiteral("liveHudRotCw"),
                                 QStringLiteral("Rotate camera clockwise"), this);
    menuButton_ = makeHudButton(QStringLiteral("Menu"), QStringLiteral("liveHudMenu"),
                                QStringLiteral("Open in-game Mini Menu"), this);

    statusLabel_ = new QLabel(QStringLiteral("Waiting for World…"), this);
    statusLabel_->setObjectName(QStringLiteral("liveHudStatus"));
    statusLabel_->setStyleSheet(QStringLiteral("color:#c7d3e6; font-size:11px;"));

    controls->addWidget(pauseButton_);
    controls->addWidget(stopButton_);
    controls->addWidget(rotCcwButton_);
    controls->addWidget(rotCwButton_);
    controls->addWidget(menuButton_);
    controls->addSpacing(8);
    controls->addWidget(statusLabel_, 1);
    right->addLayout(controls);

    spellBar_ = new mnm::hud::WizardSpellBar(this);
    right->addWidget(spellBar_);
    root->addLayout(right, 1);

    connect(minimap_, &mnm::hud::MinimapWidget::cameraMoveRequested, this,
            &LiveGameplayHud::cameraMoveToCellRequested);
    connect(spellBar_, &mnm::hud::WizardSpellBar::spellRequested, this,
            [this](unsigned slotIndex) { Q_EMIT spellSlotRequested(slotIndex); });
    connect(spellBar_, &mnm::hud::WizardSpellBar::targetingCancelled, this,
            &LiveGameplayHud::cancelSpellRequested);
    connect(spellBar_, &mnm::hud::WizardSpellBar::focusWizardRequested, this,
            &LiveGameplayHud::focusWizardRequested);
    connect(pauseButton_, &QPushButton::clicked, this, &LiveGameplayHud::togglePauseRequested);
    connect(stopButton_, &QPushButton::clicked, this, &LiveGameplayHud::stopSelectionRequested);
    connect(rotCcwButton_, &QPushButton::clicked, this,
            [this] { Q_EMIT cameraRotateRequested(false); });
    connect(rotCwButton_, &QPushButton::clicked, this,
            [this] { Q_EMIT cameraRotateRequested(true); });
    connect(menuButton_, &QPushButton::clicked, this, &LiveGameplayHud::openMenuRequested);
}

void LiveGameplayHud::applyState(const std::optional<HudActionsState>& state,
                                 const std::optional<CreatureHover>& hover,
                                 const std::optional<GameplayFpsProgress>& progress) {
    const bool ready = state && state->ready;
    pauseButton_->setEnabled(ready);
    stopButton_->setEnabled(ready && state->selectedCount > 0u);
    rotCcwButton_->setEnabled(ready);
    rotCwButton_->setEnabled(ready);
    menuButton_->setEnabled(ready);

    if (!ready) {
        statusLabel_->setText(QStringLiteral("Native HUD waiting for live World…"));
        return;
    }

    pauseButton_->setText(state->paused ? QStringLiteral("Resume") : QStringLiteral("Pause"));

    QString status = QStringLiteral("Selected: %1 • View %2%3")
                         .arg(state->selectedCount)
                         .arg(state->cameraView)
                         .arg(state->paused ? QStringLiteral(" • PAUSED") : QString());
    if (progress) {
        status += QStringLiteral(" • Tick %1").arg(progress->ticks);
    }
    if (hover && hover->slot > 0u) {
        const auto title = creatureTypeTitle(hover->type);
        status += QStringLiteral(" • Hover %1 #%2")
                      .arg(title.isEmpty() ? QStringLiteral("Creature") : title)
                      .arg(hover->slot);
    }
    statusLabel_->setText(status);

    mnm::hud::HudWizardSnapshot wiz;
    wiz.name = QStringLiteral("Wizard");
    wiz.health = state->wizardHealth;
    wiz.maxHealth = std::max(1u, state->wizardHealth);
    wiz.mana = 1u;
    wiz.maxMana = 1u;
    wiz.controlledCreatures = state->selectedCount;
    wiz.controlLimit = std::max(1u, state->selectedCount);

    std::optional<unsigned> aimingSlot;
    visibleSpellSlotIndices_.clear();
    unsigned hotkeyNum = 1u;
    for (std::uint32_t s = 0; s < state->barSlots.size(); ++s) {
        const auto& rec = state->barSlots[s];
        if (rec.kind != MNM_HUD_SLOT_KIND_SPELL) continue;
        mnm::hud::HudSpellSlot slot;
        // Carry the live bar slot index as spellId so WizardSpellBar::spellRequested
        // directly selects that exact semantic bar slot.
        slot.spellId = s;
        slot.name = QStringLiteral("Spell #%1").arg(rec.id);
        if (hotkeyNum <= 9u) {
            slot.hotkey = QString::number(hotkeyNum++);
        }
        slot.alignment = mnm::hud::SpellAlignment::neutral;
        slot.visible = true;
        slot.unlocked = true;
        slot.ready = true;
        slot.hasEnoughMana = true;
        slot.requiresTarget = true;
        slot.targetPrompt = QStringLiteral("Targeting Spell #%1 • Click World or Cancel").arg(rec.id);
        if (rec.selected() || s == state->activeSpellSlot) {
            aimingSlot = s;
        }
        visibleSpellSlotIndices_.push_back(s);
        wiz.spells.push_back(std::move(slot));
    }

    spellBar_->applySnapshot(wiz, {}, mnm::hud::BattleOutcome::playing, aimingSlot);

    mnm::hud::HudMinimapSnapshot mm;
    mm.mapWidth = int(state->mapWidth);
    mm.mapHeight = int(state->mapHeight);
    mm.orientation = state->cameraView & 3u;
    if (mm.mapWidth > 0 && mm.mapHeight > 0 && mm.mapWidth <= 256 && mm.mapHeight <= 256) {
        mm.terrainRgb565.assign(std::size_t(mm.mapWidth) * std::size_t(mm.mapHeight),
                                packRgb565(34, 54, 38));
        for (int y = 0; y < mm.mapHeight; ++y) {
            for (int x = 0; x < mm.mapWidth; ++x) {
                if (((x + y) & 3) == 0) {
                    mm.terrainRgb565[std::size_t(y) * std::size_t(mm.mapWidth) + std::size_t(x)] =
                        packRgb565(42, 66, 46);
                }
            }
        }
    }
    minimap_->applySnapshot(mm, {}, {});
    ++revision_;
}
