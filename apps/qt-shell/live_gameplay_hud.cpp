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

mnm::hud::Faction toHudFaction(std::uint32_t faction) {
    switch (faction) {
    case MNM_HUD_FACTION_FRIENDLY: return mnm::hud::Faction::friendly;
    case MNM_HUD_FACTION_ENEMY:    return mnm::hud::Faction::enemy;
    default:                       return mnm::hud::Faction::neutral;
    }
}

std::vector<mnm::hud::HudStatusEffect> buildStatuses(const HudActionUnit& u) {
    std::vector<mnm::hud::HudStatusEffect> out;
    if (u.producing()) {
        out.push_back({QStringLiteral("mana"), QStringLiteral("Mana"), 0u, true, QColor("#4fcaff")});
    }
    if (u.haste()) {
        out.push_back({QStringLiteral("haste"), QStringLiteral("Haste"), 0u, true, QColor("#ffd859")});
    }
    if (u.shield()) {
        out.push_back({QStringLiteral("shield"), QStringLiteral("Shield"), 0u, true, QColor("#7cc6ff")});
    }
    if (u.invisible()) {
        out.push_back({QStringLiteral("invis"), QStringLiteral("Invisible"), 0u, true, QColor("#b7a6ff")});
    }
    if (u.levitate()) {
        out.push_back({QStringLiteral("lev"), QStringLiteral("Levitate"), 0u, true, QColor("#9be7d8")});
    }
    if (u.poison()) {
        out.push_back({QStringLiteral("poison"), QStringLiteral("Afflicted"), 0u, false, QColor("#f26d7d")});
    }
    return out;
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
    minimap_->setFixedSize(148, 128);
    root->addWidget(minimap_, 0, Qt::AlignVCenter);

    auto* center = new QVBoxLayout;
    center->setContentsMargins(0, 0, 0, 0);
    center->setSpacing(4);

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
    center->addLayout(controls);

    spellBar_ = new mnm::hud::WizardSpellBar(this);
    center->addWidget(spellBar_);
    root->addLayout(center, 2);

    selectionPanel_ = new mnm::hud::SelectionPanel(this);
    selectionPanel_->setMinimumWidth(220);
    selectionPanel_->setMaximumWidth(340);
    root->addWidget(selectionPanel_, 1);

    connect(minimap_, &mnm::hud::MinimapWidget::cameraMoveRequested, this,
            &LiveGameplayHud::cameraMoveToCellRequested);
    connect(minimap_, &mnm::hud::MinimapWidget::minimapOrderRequested, this,
            [this](mnm::hud::CellCoord cell, bool) { Q_EMIT minimapOrderRequested(cell); });
    connect(spellBar_, &mnm::hud::WizardSpellBar::spellRequested, this,
            [this](unsigned slotIndex) { Q_EMIT spellSlotRequested(slotIndex); });
    connect(spellBar_, &mnm::hud::WizardSpellBar::targetingCancelled, this,
            &LiveGameplayHud::cancelSpellRequested);
    connect(spellBar_, &mnm::hud::WizardSpellBar::focusWizardRequested, this,
            &LiveGameplayHud::focusWizardRequested);
    connect(selectionPanel_, &mnm::hud::SelectionPanel::selectAllRequested, this,
            &LiveGameplayHud::selectAllRequested);
    connect(selectionPanel_, &mnm::hud::SelectionPanel::rosterUnitClicked, this,
            [this](mnm::hud::UnitId id, bool toggle) { Q_EMIT rosterUnitClicked(id.slot, toggle); });
    connect(selectionPanel_, &mnm::hud::SelectionPanel::directiveSelected, this,
            [this](mnm::hud::CommanderDirective dir) {
                if (dir == mnm::hud::CommanderDirective::stop) Q_EMIT stopSelectionRequested();
            });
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
                                 const std::optional<GameplayFpsProgress>& progress,
                                 const std::optional<mnm::hud::HudMinimapSnapshot>& minimap,
                                 const std::optional<DialogueCard>& dialogue) {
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
    if (dialogue && dialogue->sequence > 0u) {
        status += QStringLiteral(" • Dialogue active (F12 skip)");
    }
    statusLabel_->setText(status);

    // 1. Build real wizard snapshot (HP, MaxHP, Mana, MaxMana, Control Limit, Enemy HP, Spells & Items).
    mnm::hud::HudWizardSnapshot wiz;
    wiz.name = QStringLiteral("Wizard");
    if (state->wizardSlot != MNM_HUD_SLOT_NONE) {
        wiz.id = mnm::hud::UnitId{0u, state->wizardSlot, 0u};
    }
    wiz.health = state->wizardHealth;
    wiz.maxHealth = std::max(1u, state->wizardMaxHealth > 0u ? state->wizardMaxHealth : state->wizardHealth);
    wiz.mana = state->wizardMana;
    wiz.maxMana = std::max(1u, state->wizardMaxMana > 0u ? state->wizardMaxMana : state->wizardMana);
    if (state->manaRate > 0u && state->manaPeriod > 0u && state->manaProducers > 0u) {
        wiz.manaRegenPerPulse = int(state->manaRate * state->manaProducers);
        wiz.manaPulsePeriod = state->manaPeriod;
    }
    wiz.controlledCreatures = state->controlUsed;
    wiz.controlLimit = state->controlLimit;
    wiz.enemyWizardHealth = state->enemyWizardHealth;
    wiz.enemyWizardMaxHealth = state->enemyWizardMaxHealth;

    std::optional<unsigned> aimingSlot;
    visibleSpellSlotIndices_.clear();
    unsigned hotkeyNum = 1u;
    for (std::uint32_t s = 0; s < state->barSlots.size(); ++s) {
        const auto& rec = state->barSlots[s];
        if (rec.kind != MNM_HUD_SLOT_KIND_SPELL && rec.kind != MNM_HUD_SLOT_KIND_ITEM) continue;
        const bool isItem = (rec.kind == MNM_HUD_SLOT_KIND_ITEM);

        mnm::hud::HudSpellSlot slot;
        // Carry the live bar slot index as spellId so WizardSpellBar::spellRequested
        // directly activates that exact semantic bar slot (spell or item).
        slot.spellId = s;
        slot.isItem = isItem;
        slot.chargeCount = rec.count;
        slot.manaCost = isItem ? 0u : rec.manaCost;

        QString resolvedName;
        if (assets_ && assets_->loaded()) {
            const std::uint32_t tipId = rec.tooltipId > 0u
                ? rec.tooltipId
                : (isItem ? (rec.id + 0x62u) : (rec.id + 5u));
            resolvedName = assets_->tooltipName(tipId);
            const std::uint32_t frameIdx = rec.iconFrame > 0u
                ? rec.iconFrame
                : (isItem ? (rec.id + 0x86u) : (rec.id + 2u));
            slot.icon = assets_->icon(frameIdx);
            if (!isItem) {
                slot.description = assets_->spellSummary(rec.id);
            }
        }
        slot.name = !resolvedName.isEmpty()
            ? resolvedName
            : (isItem ? QStringLiteral("Item #%1").arg(rec.id)
                      : QStringLiteral("Spell #%1").arg(rec.id));
        if (!isItem && hotkeyNum <= 9u) {
            slot.hotkey = QString::number(hotkeyNum++);
        }
        slot.alignment = isItem ? mnm::hud::SpellAlignment::neutral
                                : LiveHudAssets::spellAlignment(rec.id);
        slot.visible = true;
        slot.unlocked = true;
        slot.ready = !rec.disabled();
        slot.hasEnoughMana = isItem || rec.affordable();
        slot.requiresTarget = !isItem;
        slot.targetPrompt = isItem
            ? QStringLiteral("Use %1").arg(slot.name)
            : QStringLiteral("Targeting %1 • Click World or Cancel").arg(slot.name);
        if (!isItem && (rec.selected() || s == state->activeSpellSlot)) {
            aimingSlot = s;
        }
        visibleSpellSlotIndices_.push_back(s);
        wiz.spells.push_back(std::move(slot));
    }

    // 2. Build real units, selection, and active Places of Power from live state->units.
    std::vector<mnm::hud::HudUnitSnapshot> units;
    std::vector<mnm::hud::UnitId> selection;
    std::vector<mnm::hud::HudPlaceOfPower> placesOfPower;
    units.reserve(state->units.size());
    for (const auto& u : state->units) {
        mnm::hud::HudUnitSnapshot unit;
        unit.id = mnm::hud::UnitId{0u, u.slot, 0u};
        unit.type = u.type;
        const QString baseName = creatureTypeTitle(u.type);
        unit.name = !baseName.isEmpty() ? baseName : QStringLiteral("Creature");
        unit.faction = toHudFaction(u.faction);
        const QString ownerPrefix = unit.faction == mnm::hud::Faction::friendly
            ? QStringLiteral("Your ")
            : (unit.faction == mnm::hud::Faction::enemy ? QStringLiteral("Enemy ") : QString());
        unit.title = QStringLiteral("%1%2 #%3").arg(ownerPrefix, unit.name).arg(u.slot);
        unit.isWizard = u.wizard();
        unit.selectable = (unit.faction == mnm::hud::Faction::friendly);
        unit.selected = u.selected();
        unit.alive = (u.health > 0u);
        unit.health = u.health;
        unit.maxHealth = std::max(1u, u.maxHealth);
        unit.cell = mnm::hud::CellCoord{u.cellX, u.cellY, u.cellZ};
        unit.statuses = buildStatuses(u);
        if (unit.selected) {
            selection.push_back(unit.id);
        }
        if (u.producing()) {
            mnm::hud::HudPlaceOfPower site;
            site.cell = unit.cell;
            site.owner = unit.faction;
            site.holder = unit.id;
            site.rate = state->manaRate;
            site.period = state->manaPeriod;
            placesOfPower.push_back(site);
        }
        units.push_back(std::move(unit));
    }

    spellBar_->applySnapshot(wiz, placesOfPower, mnm::hud::BattleOutcome::playing, aimingSlot);

    // 3. Populate SelectionPanel (single-unit inspect + clickable multi-unit roster + Select All/Stop).
    mnm::hud::HudSnapshot panelSnap;
    panelSnap.revision = ++revision_;
    panelSnap.tick = progress ? std::uint32_t(progress->ticks) : 0u;
    panelSnap.paused = state->paused;
    panelSnap.outcome = mnm::hud::BattleOutcome::playing;
    panelSnap.commanderEnabled = false;
    panelSnap.wizard = wiz;
    panelSnap.units = units;
    panelSnap.selection = selection;
    panelSnap.placesOfPower = placesOfPower;
    selectionPanel_->applySnapshot(panelSnap);

    // 4. Populate MinimapWidget with live terrain/fog (when available) + real units & Places of Power.
    mnm::hud::HudMinimapSnapshot mm;
    if (minimap && minimap->mapWidth > 0 && minimap->mapHeight > 0) {
        mm = *minimap;
        mm.orientation = state->cameraView & 3u;
        if (state->cameraCellX >= 0 && state->cameraCellY >= 0 &&
            state->cameraCellX < mm.mapWidth && state->cameraCellY < mm.mapHeight) {
            const double dx = double(state->cameraCellX) - double(mm.cameraCenter.x);
            const double dy = double(state->cameraCellY) - double(mm.cameraCenter.y);
            mm.cameraCenter = mnm::hud::CellCoord{state->cameraCellX, state->cameraCellY, 0};
            if (!mm.cameraViewportCells.isEmpty() && (dx != 0.0 || dy != 0.0)) {
                mm.cameraViewportCells.translate(dx, dy);
            }
            if (mm.cameraViewportQuad && (dx != 0.0 || dy != 0.0)) {
                for (auto& pt : *mm.cameraViewportQuad) {
                    pt += QPointF(dx, dy);
                }
            }
        }
    } else {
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
    }
    minimap_->applySnapshot(mm, units, placesOfPower);
}
