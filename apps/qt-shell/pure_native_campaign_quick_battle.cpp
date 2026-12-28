#include "pure_native_campaign.hpp"
#include "../lockstep-net/lockstep_transport.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStatusBar>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

bool PureNativeCampaignWindow::openQuickBattleSetup(QString *error) {
  teardownActiveBattle();
  if (!quickBattleSetupContainer_) {
    quickBattleSetupContainer_ = new QWidget(stack_);
    auto *outer = new QVBoxLayout(quickBattleSetupContainer_);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto *bar = new QFrame(quickBattleSetupContainer_);
    bar->setObjectName(QStringLiteral("quickBattleSkirmishBar"));
    bar->setStyleSheet(QStringLiteral(
        "QFrame#quickBattleSkirmishBar { background:#231b13; border-bottom:1px solid #8a6f42; }"
        "QFrame#quickBattleSkirmishBar QLabel { color:#f2e4c4; font-size:11px; font-weight:600; }"
        "QFrame#quickBattleSkirmishBar QCheckBox { color:#f2e4c4; font-size:11px; font-weight:600; }"
        "QFrame#quickBattleSkirmishBar QComboBox, QFrame#quickBattleSkirmishBar QSpinBox,"
        "QFrame#quickBattleSkirmishBar QLineEdit {"
        "  background:#36291c; color:#fff5d6; border:1px solid #8a6f42; padding:1px 4px; font-size:11px; }"));
    auto *grid = new QGridLayout(bar);
    grid->setContentsMargins(6, 4, 6, 4);
    grid->setHorizontalSpacing(6);
    grid->setVerticalSpacing(3);

    auto configureCompactCombo = [](QComboBox *combo) {
      combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
      combo->setMinimumContentsLength(5);
      combo->setMinimumWidth(0);
      combo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    };

    // Row 0: Realm filter, Species Roster (+ custom CSV), Difficulty.
    grid->addWidget(new QLabel(QStringLiteral("Realm"), bar), 0, 0);
    quickBattleRealmCombo_ = new QComboBox(bar);
    quickBattleRealmCombo_->setObjectName(QStringLiteral("quickBattleRealm"));
    configureCompactCombo(quickBattleRealmCombo_);
    for (int i = 0; i <= 5; ++i) {
      const auto f = mnm::shell::QuickBattleRealmFilter(i);
      quickBattleRealmCombo_->addItem(mnm::shell::quickBattleRealmFilterName(f), i);
    }
    grid->addWidget(quickBattleRealmCombo_, 0, 1);

    grid->addWidget(new QLabel(QStringLiteral("Roster"), bar), 0, 2);
    quickBattleRosterCombo_ = new QComboBox(bar);
    quickBattleRosterCombo_->setObjectName(QStringLiteral("quickBattleRoster"));
    configureCompactCombo(quickBattleRosterCombo_);
    for (int i = 0; i <= 6; ++i) {
      const auto p = mnm::shell::QuickBattleRosterPreset(i);
      quickBattleRosterCombo_->addItem(mnm::shell::quickBattleRosterPresetName(p), i);
    }
    grid->addWidget(quickBattleRosterCombo_, 0, 3);

    quickBattleCustomSpeciesEdit_ = new QLineEdit(bar);
    quickBattleCustomSpeciesEdit_->setObjectName(QStringLiteral("quickBattleCustomSpecies"));
    quickBattleCustomSpeciesEdit_->setPlaceholderText(QStringLiteral("Species IDs e.g. 1,4,11,18"));
    quickBattleCustomSpeciesEdit_->setToolTip(
        QStringLiteral("Comma-separated species IDs (1..23), 'all', or 'all23'."));
    quickBattleCustomSpeciesEdit_->setMinimumWidth(0);
    quickBattleCustomSpeciesEdit_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    quickBattleCustomSpeciesEdit_->setVisible(false);
    grid->addWidget(quickBattleCustomSpeciesEdit_, 0, 4);

    grid->addWidget(new QLabel(QStringLiteral("Difficulty"), bar), 0, 5);
    quickBattleDifficultyCombo_ = new QComboBox(bar);
    quickBattleDifficultyCombo_->setObjectName(QStringLiteral("quickBattleDifficulty"));
    configureCompactCombo(quickBattleDifficultyCombo_);
    const mnm::assets::CfgStringTable *ifaceStrings =
        uiConfig_ ? &uiConfig_->interfaceScreensText : nullptr;
    for (int d = 0; d <= 3; ++d)
      quickBattleDifficultyCombo_->addItem(
          mnm::shell::quickBattleDifficultyName(d, ifaceStrings), d);
    grid->addWidget(quickBattleDifficultyCombo_, 0, 6);

    // Row 1: Mode / Spellbook, Starting Mana, Seed, Commander Orders.
    grid->addWidget(new QLabel(QStringLiteral("Mode"), bar), 1, 0);
    quickBattleModeCombo_ = new QComboBox(bar);
    quickBattleModeCombo_->setObjectName(QStringLiteral("quickBattleMode"));
    configureCompactCombo(quickBattleModeCombo_);
    for (int m = 0; m <= 6; ++m) {
      const auto mode = mnm::shell::QuickBattleModMode(m);
      quickBattleModeCombo_->addItem(mnm::shell::quickBattleModModeName(mode), m);
    }
    grid->addWidget(quickBattleModeCombo_, 1, 1, 1, 2);

    auto *manaRow = new QHBoxLayout;
    manaRow->setContentsMargins(0, 0, 0, 0);
    manaRow->setSpacing(4);
    manaRow->addWidget(new QLabel(QStringLiteral("Mana"), bar));
    quickBattleManaSpin_ = new QSpinBox(bar);
    quickBattleManaSpin_->setObjectName(QStringLiteral("quickBattleStartingMana"));
    quickBattleManaSpin_->setRange(50, 1000);
    quickBattleManaSpin_->setSingleStep(10);
    quickBattleManaSpin_->setSuffix(QStringLiteral(" MP"));
    quickBattleManaSpin_->setMinimumWidth(68);
    quickBattleManaSpin_->setToolTip(
        QStringLiteral("Starting mana for both wizards (synced with the Mana slider below)."));
    manaRow->addWidget(quickBattleManaSpin_);
    grid->addLayout(manaRow, 1, 3);

    auto *seedRow = new QHBoxLayout;
    seedRow->setContentsMargins(0, 0, 0, 0);
    seedRow->setSpacing(4);
    seedRow->addWidget(new QLabel(QStringLiteral("Seed"), bar));
    quickBattleSeedSpin_ = new QSpinBox(bar);
    quickBattleSeedSpin_->setObjectName(QStringLiteral("quickBattleSeed"));
    quickBattleSeedSpin_->setRange(0, 999999);
    quickBattleSeedSpin_->setMinimumWidth(58);
    seedRow->addWidget(quickBattleSeedSpin_);
    grid->addLayout(seedRow, 1, 4);

    quickBattleCommanderCheck_ = new QCheckBox(QStringLiteral("Commander"), bar);
    quickBattleCommanderCheck_->setObjectName(QStringLiteral("quickBattleCommander"));
    quickBattleCommanderCheck_->setToolTip(
        QStringLiteral("Enable native formation, stance, and commander directives in battle."));
    grid->addWidget(quickBattleCommanderCheck_, 1, 5, 1, 2);

    // Row 2: Multi-wizard count (2..8) and Team Mode (FFA / 2 Teams / 1 vs All).
    grid->addWidget(new QLabel(QStringLiteral("Wizards"), bar), 2, 0);
    quickBattleWizardsSpin_ = new QSpinBox(bar);
    quickBattleWizardsSpin_->setObjectName(QStringLiteral("quickBattleWizards"));
    quickBattleWizardsSpin_->setRange(2, 8);
    quickBattleWizardsSpin_->setSuffix(QStringLiteral(" wiz"));
    quickBattleWizardsSpin_->setMinimumWidth(64);
    quickBattleWizardsSpin_->setToolTip(
        QStringLiteral("Total wizards in skirmish (2..8; slots 1-4 also shown below)."));
    grid->addWidget(quickBattleWizardsSpin_, 2, 1);

    grid->addWidget(new QLabel(QStringLiteral("Teams"), bar), 2, 2);
    quickBattleTeamModeCombo_ = new QComboBox(bar);
    quickBattleTeamModeCombo_->setObjectName(QStringLiteral("quickBattleTeamMode"));
    configureCompactCombo(quickBattleTeamModeCombo_);
    for (int tm = 0; tm <= 2; ++tm) {
      const auto mode = mnm::shell::QuickBattleTeamMode(tm);
      quickBattleTeamModeCombo_->addItem(mnm::shell::quickBattleTeamModeName(mode), tm);
    }
    grid->addWidget(quickBattleTeamModeCombo_, 2, 3, 1, 2);

    quickBattleSpellboxButton_ = new QPushButton(QStringLiteral("Spell Box…"), bar);
    quickBattleSpellboxButton_->setObjectName(QStringLiteral("quickBattleSpellbox"));
    quickBattleSpellboxButton_->setStyleSheet(QStringLiteral(
        "QPushButton { background:#443220; color:#fff5d6; border:1px solid #ac915a; padding:2px 8px; font-size:11px; font-weight:600; }"
        "QPushButton:hover { background:#5c442c; }"
        "QPushButton:disabled { color:#888; background:#2b2118; }"));
    quickBattleSpellboxButton_->setToolTip(
        QStringLiteral("Open the Portmanteau to assign sampled Quick Battle ingredients to talismans."));
    grid->addWidget(quickBattleSpellboxButton_, 2, 5, 1, 2);
    connect(quickBattleSpellboxButton_, &QPushButton::clicked, this, [this] {
      playUiSfx(UiSfx::Click);
      QString err;
      if (!openQuickBattleSpellbox(&err))
        statusBar()->showMessage(QStringLiteral("Quick Battle Spell Box failed: %1").arg(err));
    });

    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(3, 1);
    grid->setColumnStretch(4, 1);
    grid->setColumnStretch(6, 1);
    outer->addWidget(bar);

    quickBattleSetup_ = new SinglePlayerBattleWidget(quickBattleSetupContainer_);
    outer->addWidget(quickBattleSetup_, 1);
    stack_->addWidget(quickBattleSetupContainer_);

    // Wire SinglePlayerBattleWidget semantic signals.
    connect(quickBattleSetup_, &SinglePlayerBattleWidget::cancelled, this, [this] {
      playUiSfx(UiSfx::Click);
      mnm::shell::syncConfigFromWidgetSetup(quickBattleConfig_, quickBattleSetup_->setup());
      (void)mnm::shell::saveQuickBattleConfig(options_.saveDir, quickBattleConfig_);
      showMainMenu();
    });
    connect(quickBattleSetup_, &SinglePlayerBattleWidget::mapRequested, this, [this] {
      playUiSfx(UiSfx::Click);
      mnm::shell::syncConfigFromWidgetSetup(quickBattleConfig_, quickBattleSetup_->setup());
      QString err;
      if (!openQuickBattleMapSelection(&err))
        statusBar()->showMessage(QStringLiteral("Map Selection failed: %1").arg(err));
    });
    connect(quickBattleSetup_, &SinglePlayerBattleWidget::startRequested, this,
            [this](const SinglePlayerBattleWidget::Setup &setup) {
              playUiSfx(UiSfx::RegionSelect);
              mnm::shell::syncConfigFromWidgetSetup(quickBattleConfig_, setup);
              (void)mnm::shell::saveQuickBattleConfig(options_.saveDir, quickBattleConfig_);
              QString err;
              if (quickBattleConfig_.modMode == mnm::shell::QuickBattleModMode::FullSpellbook) {
                if (!openQuickBattleSpellbox(&err))
                  statusBar()->showMessage(
                      QStringLiteral("Quick Battle Spell Box failed: %1").arg(err));
                return;
              }
              if (!launchQuickBattle(quickBattleConfig_, &err))
                statusBar()->showMessage(QStringLiteral("Quick Battle launch failed: %1").arg(err));
            });
    connect(quickBattleSetup_, &SinglePlayerBattleWidget::playerChangeRequested, this,
            [this](int slot) {
              if (slot < 0 || slot > 3)
                return;
              playUiSfx(UiSfx::Click);
              auto setup = quickBattleSetup_->setup();
              auto &player = setup.players[std::size_t(slot)];
              const int count = std::max(1, int(quickBattleWizardNames_.size()));
              const int next = player.active ? ((player.portraitIndex + 1) % count)
                                             : (slot % count);
              player.active = true;
              player.portraitIndex = next;
              player.portraitId = QStringLiteral("wizard-%1").arg(next);
              player.portraitText = QStringLiteral("W%1").arg(next + 1);
              player.name = quickBattleWizardNames_[next];
              if (player.colourText.isEmpty()) {
                const auto colours = mnm::shell::quickBattleColourNames();
                const int cidx = (slot + 2) % int(colours.size());
                player.colourIndex = cidx;
                player.colourId = QStringLiteral("colour-%1").arg(cidx);
                player.colourText = colours[cidx];
              }
              if (quickBattleSetup_->setSetup(setup)) {
                mnm::shell::syncConfigFromWidgetSetup(quickBattleConfig_, setup);
                syncQuickBattleControlsFromConfig();
                updateQuickBattleStatusMessage();
              }
            });
    connect(quickBattleSetup_, &SinglePlayerBattleWidget::colourChangeRequested, this,
            [this](int slot) {
              if (slot < 0 || slot > 3)
                return;
              auto setup = quickBattleSetup_->setup();
              auto &player = setup.players[std::size_t(slot)];
              if (!player.active)
                return;
              const auto colours = mnm::shell::quickBattleColourNames();
              int next = (std::max(0, player.colourIndex) + 1) % int(colours.size());
              for (int tries = 0; tries < colours.size(); ++tries) {
                bool clash = false;
                for (int other = 0; other < 4; ++other) {
                  if (other != slot && setup.players[std::size_t(other)].active &&
                      setup.players[std::size_t(other)].colourIndex == next) {
                    clash = true;
                    break;
                  }
                }
                if (!clash)
                  break;
                next = (next + 1) % int(colours.size());
              }
              player.colourIndex = next;
              player.colourId = QStringLiteral("colour-%1").arg(next);
              player.colourText = colours[next];
              if (quickBattleSetup_->setSetup(setup))
                mnm::shell::syncConfigFromWidgetSetup(quickBattleConfig_, setup);
            });
    connect(quickBattleSetup_, &SinglePlayerBattleWidget::playerRemovalRequested, this,
            [this](int slot) {
              if (slot < 2 || slot > 3)
                return;
              auto setup = quickBattleSetup_->setup();
              setup.players[std::size_t(slot)].active = false;
              if (quickBattleSetup_->setSetup(setup)) {
                mnm::shell::syncConfigFromWidgetSetup(quickBattleConfig_, setup);
                syncQuickBattleControlsFromConfig();
                updateQuickBattleStatusMessage();
              }
            });

    // Bidirectional sync for Starting Mana with SinglePlayerBattleWidget Mana slider.
    if (auto *manaSlider =
            quickBattleSetup_->findChild<QSlider *>(QStringLiteral("singlePlayerSlider1"))) {
      connect(manaSlider, &QSlider::valueChanged, this, [this](int) {
        const int snapped =
            quickBattleSetup_->setup().values[int(SinglePlayerBattleWidget::Rule::Mana)];
        quickBattleConfig_.startingMana = unsigned(std::clamp(snapped, 50, 1000));
        if (quickBattleManaSpin_) {
          QSignalBlocker block(quickBattleManaSpin_);
          quickBattleManaSpin_->setValue(int(quickBattleConfig_.startingMana));
        }
        updateQuickBattleStatusMessage();
      });
    }

    // Wire Skirmish Configurator bar controls.
    connect(quickBattleRealmCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int idx) {
              if (idx < 0 || idx > 5)
                return;
              const auto filter = mnm::shell::QuickBattleRealmFilter(idx);
              quickBattleConfig_.realmFilter = filter;
              const auto filtered = mnm::shell::filterQuickBattleMaps(quickBattleMaps_, filter);
              bool currentMatches = false;
              for (const auto &m : filtered) {
                if (m.id == quickBattleConfig_.mapId) {
                  currentMatches = true;
                  break;
                }
              }
              if (!currentMatches && !filtered.isEmpty()) {
                quickBattleConfig_.mapId = filtered.front().id;
                quickBattleConfig_.mapName = filtered.front().name;
                if (const auto sc =
                        mnm::shell::findQuickBattleMap(quickBattleMaps_, quickBattleConfig_.mapId)) {
                  if (sc->legacyMode) {
                    quickBattleConfig_.modMode = *sc->legacyMode;
                  } else {
                    lastRealmQuickBattleMapId_ = quickBattleConfig_.mapId;
                    if (mnm::shell::isLegacyQuickBattleMode(quickBattleConfig_.modMode))
                      quickBattleConfig_.modMode = mnm::shell::QuickBattleModMode::FullSpellbook;
                  }
                }
              }
              syncQuickBattleControlsFromConfig();
              updateQuickBattleStatusMessage();
            });

    connect(quickBattleRosterCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int idx) {
              if (idx < 0 || idx > 6)
                return;
              quickBattleConfig_.rosterPreset = mnm::shell::QuickBattleRosterPreset(idx);
              const bool custom =
                  (quickBattleConfig_.rosterPreset == mnm::shell::QuickBattleRosterPreset::Custom);
              quickBattleCustomSpeciesEdit_->setVisible(custom);
              updateQuickBattleStatusMessage();
            });

    connect(quickBattleCustomSpeciesEdit_, &QLineEdit::textChanged, this,
            [this](const QString &text) {
              quickBattleConfig_.customSpeciesCsv = text;
              updateQuickBattleStatusMessage();
            });

    connect(quickBattleDifficultyCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int idx) {
              quickBattleConfig_.difficulty = std::clamp(idx, 0, 3);
              updateQuickBattleStatusMessage();
            });

    connect(quickBattleModeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int idx) {
              if (idx < 0 || idx > 6)
                return;
              const auto mode = mnm::shell::QuickBattleModMode(idx);
              quickBattleConfig_.modMode = mode;
              if (mnm::shell::isLegacyQuickBattleMode(mode)) {
                const QString legacyId =
                    QString::fromStdString(mnm::shell::legacyScenarioIdForMode(mode));
                if (const auto sc = mnm::shell::findQuickBattleMap(quickBattleMaps_, legacyId)) {
                  quickBattleConfig_.mapId = sc->id;
                  quickBattleConfig_.mapName = sc->displayName;
                }
              } else {
                const auto cur =
                    mnm::shell::findQuickBattleMap(quickBattleMaps_, quickBattleConfig_.mapId);
                if (!cur || !cur->isRealmBattle) {
                  auto restored =
                      mnm::shell::findQuickBattleMap(quickBattleMaps_, lastRealmQuickBattleMapId_);
                  if (!restored || !restored->isRealmBattle) {
                    for (const auto &sc : quickBattleMaps_) {
                      if (sc.isRealmBattle) {
                        restored = sc;
                        break;
                      }
                    }
                  }
                  if (restored) {
                    quickBattleConfig_.mapId = restored->id;
                    quickBattleConfig_.mapName = restored->displayName;
                    lastRealmQuickBattleMapId_ = quickBattleConfig_.mapId;
                    if (quickBattleConfig_.realmFilter == mnm::shell::QuickBattleRealmFilter::Legacy)
                      quickBattleConfig_.realmFilter = mnm::shell::QuickBattleRealmFilter::All;
                  }
                }
              }
              syncQuickBattleControlsFromConfig();
              updateQuickBattleStatusMessage();
            });

    connect(quickBattleManaSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
      quickBattleConfig_.startingMana = unsigned(std::clamp(val, 50, 1000));
      mnm::shell::syncWidgetSetupFromConfig(quickBattleConfig_);
      if (quickBattleSetup_) {
        QSignalBlocker block(quickBattleSetup_);
        if (auto *manaSlider =
                quickBattleSetup_->findChild<QSlider *>(QStringLiteral("singlePlayerSlider1"))) {
          QSignalBlocker sblock(manaSlider);
          quickBattleSetup_->setSetup(quickBattleConfig_.widgetSetup);
        } else {
          quickBattleSetup_->setSetup(quickBattleConfig_.widgetSetup);
        }
      }
      updateQuickBattleStatusMessage();
    });

    connect(quickBattleSeedSpin_, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int val) { quickBattleConfig_.seed = std::uint32_t(std::max(0, val)); });

    connect(quickBattleCommanderCheck_, &QCheckBox::toggled, this,
            [this](bool checked) { quickBattleConfig_.commander = checked; });

    connect(quickBattleWizardsSpin_, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int val) {
              quickBattleConfig_.wizardCount = unsigned(std::clamp(val, 2, 8));
              syncQuickBattleControlsFromConfig();
              updateQuickBattleStatusMessage();
            });

    connect(quickBattleTeamModeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int idx) {
              if (idx < 0 || idx > 2)
                return;
              quickBattleConfig_.teamMode = mnm::shell::QuickBattleTeamMode(idx);
              updateQuickBattleStatusMessage();
            });
  }

  if (!quickBattleSetup_->loadAssets(assetsRootQt_, error))
    return false;
  syncQuickBattleControlsFromConfig();
  if (!quickBattleSetup_->setSetup(quickBattleConfig_.widgetSetup, error))
    return false;

  if (music_)
    music_->enterMainMenu(150);
  setActiveScreen(Screen::QuickBattleSetup, quickBattleSetupContainer_,
                  QStringLiteral("Magic & Mayhem • Pure Native Quick Battle Setup"));
  quickBattleSetup_->focusFirstControl();
  updateQuickBattleStatusMessage();
  return true;
}

void PureNativeCampaignWindow::syncQuickBattleControlsFromConfig() {
  mnm::shell::syncWidgetSetupFromConfig(quickBattleConfig_);
  if (quickBattleRealmCombo_) {
    QSignalBlocker b(quickBattleRealmCombo_);
    quickBattleRealmCombo_->setCurrentIndex(int(quickBattleConfig_.realmFilter));
  }
  if (quickBattleRosterCombo_) {
    QSignalBlocker b(quickBattleRosterCombo_);
    quickBattleRosterCombo_->setCurrentIndex(int(quickBattleConfig_.rosterPreset));
  }
  if (quickBattleCustomSpeciesEdit_) {
    QSignalBlocker b(quickBattleCustomSpeciesEdit_);
    quickBattleCustomSpeciesEdit_->setText(quickBattleConfig_.customSpeciesCsv);
    quickBattleCustomSpeciesEdit_->setVisible(
        quickBattleConfig_.rosterPreset == mnm::shell::QuickBattleRosterPreset::Custom);
  }
  if (quickBattleDifficultyCombo_) {
    QSignalBlocker b(quickBattleDifficultyCombo_);
    quickBattleDifficultyCombo_->setCurrentIndex(std::clamp(quickBattleConfig_.difficulty, 0, 3));
  }
  if (quickBattleModeCombo_) {
    QSignalBlocker b(quickBattleModeCombo_);
    quickBattleModeCombo_->setCurrentIndex(int(quickBattleConfig_.modMode));
  }
  if (quickBattleManaSpin_) {
    QSignalBlocker b(quickBattleManaSpin_);
    quickBattleManaSpin_->setValue(int(std::clamp(quickBattleConfig_.startingMana, 50u, 1000u)));
  }
  if (quickBattleSeedSpin_) {
    QSignalBlocker b(quickBattleSeedSpin_);
    quickBattleSeedSpin_->setValue(int(std::min<std::uint32_t>(quickBattleConfig_.seed, 999999u)));
  }
  if (quickBattleCommanderCheck_) {
    QSignalBlocker b(quickBattleCommanderCheck_);
    quickBattleCommanderCheck_->setChecked(quickBattleConfig_.commander);
  }
  if (quickBattleWizardsSpin_) {
    QSignalBlocker b(quickBattleWizardsSpin_);
    quickBattleWizardsSpin_->setValue(int(std::clamp(quickBattleConfig_.wizardCount, 2u, 8u)));
  }
  if (quickBattleTeamModeCombo_) {
    QSignalBlocker b(quickBattleTeamModeCombo_);
    quickBattleTeamModeCombo_->setCurrentIndex(int(quickBattleConfig_.teamMode));
  }
  if (quickBattleSpellboxButton_) {
    quickBattleSpellboxButton_->setEnabled(
        quickBattleConfig_.modMode == mnm::shell::QuickBattleModMode::FullSpellbook);
  }
  if (quickBattleSetup_) {
    if (auto *manaSlider =
            quickBattleSetup_->findChild<QSlider *>(QStringLiteral("singlePlayerSlider1"))) {
      QSignalBlocker sb(manaSlider);
      quickBattleSetup_->setSetup(quickBattleConfig_.widgetSetup);
    } else {
      quickBattleSetup_->setSetup(quickBattleConfig_.widgetSetup);
    }
  }
}

void PureNativeCampaignWindow::updateQuickBattleStatusMessage() {
  QString rosterSummary = mnm::shell::quickBattleRosterPresetName(quickBattleConfig_.rosterPreset);
  if (quickBattleConfig_.rosterPreset == mnm::shell::QuickBattleRosterPreset::Custom) {
    QString err;
    const auto parsed = mnm::shell::resolveQuickBattleRoster(quickBattleConfig_.rosterPreset,
                                                             quickBattleConfig_.customSpeciesCsv,
                                                             &err);
    if (!parsed) {
      statusBar()->showMessage(err);
      return;
    }
    rosterSummary = parsed->empty()
                        ? QStringLiteral("Custom (Default 9)")
                        : QStringLiteral("Custom (%1 species)").arg(parsed->size());
  }
  statusBar()->showMessage(
      QStringLiteral("Quick Battle: %1 • %2 wizards (%3) • %4 • %5 • %6 • %7 MP — Click Map or Start.")
          .arg(quickBattleConfig_.mapName)
          .arg(quickBattleConfig_.wizardCount)
          .arg(mnm::shell::quickBattleTeamModeName(quickBattleConfig_.teamMode),
               mnm::shell::quickBattleModModeName(quickBattleConfig_.modMode),
               mnm::shell::quickBattleDifficultyName(quickBattleConfig_.difficulty), rosterSummary)
          .arg(quickBattleConfig_.startingMana));
}

void PureNativeCampaignWindow::populateQuickBattleMapList(
    mnm::shell::QuickBattleRealmFilter filter, QString *error) {
  if (!quickBattleMapSelection_)
    return;
  auto filtered = mnm::shell::filterQuickBattleMaps(quickBattleMaps_, filter);
  if (filtered.isEmpty())
    filtered = mnm::shell::filterQuickBattleMaps(quickBattleMaps_,
                                                 mnm::shell::QuickBattleRealmFilter::All);
  QString selectedId = quickBattleConfig_.mapId;
  bool found = false;
  for (const auto &m : filtered) {
    if (m.id == selectedId) {
      found = true;
      break;
    }
  }
  if (!found && !filtered.isEmpty())
    selectedId = filtered.front().id;
  quickBattleMapSelection_->setMaps(filtered, selectedId, error);
}

bool PureNativeCampaignWindow::openQuickBattleMapSelection(QString *error) {
  if (!quickBattleSetupContainer_ && !openQuickBattleSetup(error))
    return false;

  if (!quickBattleMapContainer_) {
    quickBattleMapContainer_ = new QWidget(stack_);
    auto *outer = new QVBoxLayout(quickBattleMapContainer_);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto *bar = new QFrame(quickBattleMapContainer_);
    bar->setObjectName(QStringLiteral("quickBattleMapFilterBar"));
    bar->setStyleSheet(QStringLiteral(
        "QFrame#quickBattleMapFilterBar { background:#231b13; border-bottom:1px solid #8a6f42; }"
        "QFrame#quickBattleMapFilterBar QLabel { color:#f2e4c4; font-weight:600; }"
        "QFrame#quickBattleMapFilterBar QComboBox {"
        "  background:#36291c; color:#fff5d6; border:1px solid #8a6f42; padding:2px 6px; }"));
    auto *row = new QHBoxLayout(bar);
    row->setContentsMargins(10, 6, 10, 6);
    row->setSpacing(10);
    row->addWidget(new QLabel(QStringLiteral("Filter Realm"), bar));
    quickBattleMapRealmCombo_ = new QComboBox(bar);
    quickBattleMapRealmCombo_->setObjectName(QStringLiteral("quickBattleMapRealmFilter"));
    for (int i = 0; i <= 5; ++i) {
      const auto f = mnm::shell::QuickBattleRealmFilter(i);
      quickBattleMapRealmCombo_->addItem(mnm::shell::quickBattleRealmFilterName(f), i);
    }
    row->addWidget(quickBattleMapRealmCombo_);
    row->addStretch(1);
    outer->addWidget(bar);

    quickBattleMapSelection_ = new MapSelectionWidget(quickBattleMapContainer_);
    outer->addWidget(quickBattleMapSelection_, 1);
    stack_->addWidget(quickBattleMapContainer_);

    connect(quickBattleMapRealmCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int idx) {
              if (idx < 0 || idx > 5)
                return;
              const auto filter = mnm::shell::QuickBattleRealmFilter(idx);
              QString err;
              populateQuickBattleMapList(filter, &err);
              statusBar()->showMessage(
                  QStringLiteral("Choose a realm map or legacy skirmish mode (%1 shown). OK confirms; Cancel returns.")
                      .arg(mnm::shell::filterQuickBattleMaps(quickBattleMaps_, filter).size()));
            });

    connect(quickBattleMapSelection_, &MapSelectionWidget::cancelled, this, [this] {
      playUiSfx(UiSfx::Click);
      if (mpSelectingMap_) {
        mpSelectingMap_ = false;
        if (mpHostLobby_) {
          setActiveScreen(Screen::MultiplayerLobby, mpHostLobby_,
                          QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Host)"));
          mpHostLobby_->focusFirstControl();
        }
        return;
      }
      syncQuickBattleControlsFromConfig();
      setActiveScreen(Screen::QuickBattleSetup, quickBattleSetupContainer_,
                      QStringLiteral("Magic & Mayhem • Pure Native Quick Battle Setup"));
      if (auto *mapBtn =
              quickBattleSetup_->findChild<QPushButton *>(QStringLiteral("singlePlayerMap"))) {
        mapBtn->setFocus(Qt::OtherFocusReason);
      }
      updateQuickBattleStatusMessage();
    });

    connect(quickBattleMapSelection_, &MapSelectionWidget::mapSelected, this,
            [this](const QString &id) {
              playUiSfx(UiSfx::RegionSelect);
              if (mpSelectingMap_) {
                mpSelectingMap_ = false;
                if (mpHostLobby_) {
                  auto lobby = mpHostLobby_->lobby();
                  if (const auto sc = mnm::shell::findQuickBattleMap(quickBattleMaps_, id)) {
                    lobby.mapId = sc->id;
                    lobby.mapName = sc->displayName;
                    mpHostLobby_->setLobby(lobby);
                    broadcastMultiplayerLobbyState(QStringLiteral("sync"));
                  }
                  setActiveScreen(Screen::MultiplayerLobby, mpHostLobby_,
                                  QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Host)"));
                  mpHostLobby_->focusFirstControl();
                }
                return;
              }
              if (quickBattleMapRealmCombo_) {
                quickBattleConfig_.realmFilter =
                    mnm::shell::QuickBattleRealmFilter(quickBattleMapRealmCombo_->currentIndex());
              }
              if (const auto sc = mnm::shell::findQuickBattleMap(quickBattleMaps_, id)) {
                quickBattleConfig_.mapId = sc->id;
                quickBattleConfig_.mapName = sc->displayName;
                if (sc->legacyMode) {
                  quickBattleConfig_.modMode = *sc->legacyMode;
                } else {
                  lastRealmQuickBattleMapId_ = quickBattleConfig_.mapId;
                  if (mnm::shell::isLegacyQuickBattleMode(quickBattleConfig_.modMode))
                    quickBattleConfig_.modMode = mnm::shell::QuickBattleModMode::FullSpellbook;
                }
              }
              syncQuickBattleControlsFromConfig();
              setActiveScreen(Screen::QuickBattleSetup, quickBattleSetupContainer_,
                              QStringLiteral("Magic & Mayhem • Pure Native Quick Battle Setup"));
              if (auto *mapBtn =
                      quickBattleSetup_->findChild<QPushButton *>(QStringLiteral("singlePlayerMap"))) {
                mapBtn->setFocus(Qt::OtherFocusReason);
              }
              updateQuickBattleStatusMessage();
            });
  }

  if (!quickBattleMapSelection_->loadAssets(assetsRootQt_, error))
    return false;
  if (quickBattleMapRealmCombo_) {
    QSignalBlocker b(quickBattleMapRealmCombo_);
    quickBattleMapRealmCombo_->setCurrentIndex(int(quickBattleConfig_.realmFilter));
  }
  QString mapErr;
  populateQuickBattleMapList(quickBattleConfig_.realmFilter, &mapErr);
  if (!mapErr.isEmpty()) {
    if (error)
      *error = mapErr;
    return false;
  }

  setActiveScreen(Screen::QuickBattleMapSelection, quickBattleMapContainer_,
                  QStringLiteral("Magic & Mayhem • Quick Battle Map Selection"));
  quickBattleMapSelection_->focusSelection();
  statusBar()->showMessage(
      QStringLiteral("Choose a realm map or legacy skirmish mode (%1 shown). OK confirms; Cancel returns.")
          .arg(mnm::shell::filterQuickBattleMaps(quickBattleMaps_, quickBattleConfig_.realmFilter)
                   .size()));
  return true;
}

bool PureNativeCampaignWindow::launchQuickBattle(QString *error) {
  if (quickBattleSetup_)
    mnm::shell::syncConfigFromWidgetSetup(quickBattleConfig_, quickBattleSetup_->setup());
  return launchQuickBattle(quickBattleConfig_, error);
}

bool PureNativeCampaignWindow::launchQuickBattle(
    const mnm::shell::PureNativeQuickBattleConfig &config, QString *error) {
  PureNativeEmbeddedBattleSpec spec;
  if (!mnm::shell::buildQuickBattleEmbeddedSpec(config, quickBattleMaps_, options_.assetsRoot,
                                                options_.enableAudio, options_.silentAudio,
                                                options_.scaling, &spec, error,
                                                nativeOptions_.sp1Balance)) {
    return false;
  }

  teardownActiveBattle();
  quickBattleConfig_ = config;
  (void)mnm::shell::saveQuickBattleConfig(options_.saveDir, quickBattleConfig_);
  if (!mnm::shell::isLegacyQuickBattleMode(quickBattleConfig_.modMode) &&
      !quickBattleConfig_.mapId.isEmpty()) {
    lastRealmQuickBattleMapId_ = quickBattleConfig_.mapId;
  }
  quickBattleActive_ = true;

  const std::string musicLabel = spec.realmScenario;
  spec.initialPreferences = preferences_;
  spec.initialNativeOptions = nativeOptions_;
  spec.creatureTitlesVisible = creatureTitlesVisible_;
  spec.onOutcomeContinued = [this](bool victory, std::uint32_t ticksElapsed) {
    finishActiveBattle(victory, ticksElapsed);
  };
  spec.onExitRequested = [this] {
    confirmLeaveActiveBattle(
        QStringLiteral("Abandon this Quick Battle and return to Quick Battle Setup?"), [this] {
          QString err;
          if (!openQuickBattleSetup(&err))
            showMainMenu();
        });
  };
  spec.onMenuRequested = [this] {
    QString err;
    if (!openMiniMenu(&err))
      statusBar()->showMessage(QStringLiteral("Battle menu failed: %1").arg(err));
  };
  spec.checkpointDir = checkpointsDir();
  spec.autoSaveReplayDir = replaysDir();
  spec.onReplaySaved = [this](const std::filesystem::path &savedPath) {
    lastSavedReplayPath_ = savedPath;
  };
  spec.onCheckpointSaved = [this](const std::filesystem::path &savedPath) {
    lastSavedCheckpointPath_ = savedPath;
  };
  spec.onDialogueActiveChanged = [this](bool active) {
    if (music_)
      music_->setDucked(active);
  };
  spec.onFullscreenToggled = [this](bool fs) {
    if (nativeOptions_.fullscreen != fs || options_.fullscreen != fs) {
      nativeOptions_.fullscreen = fs;
      options_.fullscreen = fs;
      savePreferences();
    }
  };
  spec.onPerformanceHudToggled = [this](bool vis) {
    if (nativeOptions_.showPerformanceHud != vis) {
      nativeOptions_.showPerformanceHud = vis;
      savePreferences();
    }
  };
  spec.onAudioMuteToggled = [this](bool muted) { setCampaignMusicMuted(muted); };

  try {
    battle_ = createEmbeddedPureNativeBattle(std::move(spec), stack_);
  } catch (const std::exception &e) {
    quickBattleActive_ = false;
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }

  stack_->addWidget(battle_);
  playUiSfx(UiSfx::InterfaceEnter);
  if (music_)
    music_->enterBattleForLabel(musicLabel, 150);

  setActiveScreen(
      Screen::Battle, battle_,
      QStringLiteral("Magic & Mayhem • Quick Battle — %1 (%2, %3)")
          .arg(quickBattleConfig_.mapName,
               mnm::shell::quickBattleDifficultyName(quickBattleConfig_.difficulty),
               mnm::shell::quickBattleModModeName(quickBattleConfig_.modMode)));
  return true;
}

void PureNativeCampaignWindow::showQuickBattleResult(bool victory, std::uint32_t ticksElapsed) {
  const auto liveScores = battle_ ? inspectEmbeddedPureNativeBattleQuickBattleScores(battle_)
                                  : std::vector<PureNativeQuickBattleWizardScore>{};
  const auto battleStats =
      battle_ ? inspectEmbeddedPureNativeBattleMatchStats(battle_) : PureNativeBattleMatchStats{};
  std::optional<std::filesystem::path> replayForResult = battleStats.replayPath;
  if (replayForResult && !std::filesystem::is_regular_file(*replayForResult))
    replayForResult.reset();
  lastResultReplayPath_ = replayForResult;
  teardownActiveBattle();
  if (!quickBattleResult_) {
    quickBattleResult_ = new QuickBattleResultWidget(stack_);
    stack_->addWidget(quickBattleResult_);
    connect(quickBattleResult_, &QuickBattleResultWidget::actionRequested, this,
            [this](QuickBattleResultWidget::Action action) {
              playUiSfx(UiSfx::Click);
              if (action == QuickBattleResultWidget::Action::WatchReplay) {
                if (!lastResultReplayPath_ ||
                    !std::filesystem::is_regular_file(*lastResultReplayPath_)) {
                  statusBar()->showMessage(
                      QStringLiteral("Recorded replay file is no longer available."));
                  return;
                }
                QString replayErr;
                if (!watchReplay(*lastResultReplayPath_, &replayErr)) {
                  statusBar()->showMessage(
                      QStringLiteral("Failed to open replay: %1").arg(replayErr));
                }
                return;
              }
              if (action == QuickBattleResultWidget::Action::Continue) {
                if (multiplayerActive_ && mpPeerClient_ && mpPeerClient_->isConnected()) {
                  returnToMultiplayerLobby();
                  return;
                }
                QString err;
                if (!openQuickBattleSetup(&err))
                  showMainMenu();
                return;
              }
              if (action == QuickBattleResultWidget::Action::Quit) {
                teardownMultiplayerSession();
                showMainMenu();
              }
            });
  }

  QString err;
  if (!quickBattleResult_->loadAssets(assetsRootQt_, &err)) {
    if (!openQuickBattleSetup(&err))
      showMainMenu();
    return;
  }

  QuickBattleResultWidget::Results display;
  display.primaryAction = QuickBattleResultWidget::PrimaryAction::Continue;
  display.canQuit = true;

  const bool wasMp = multiplayerActive_;
  const auto mpLobby = mpIsHost_ && mpHostLobby_ ? mpHostLobby_->lobby() : mpStartLobby_;
  unsigned mpActiveCount = 0u;
  if (wasMp) {
    for (int i = 0; i < MultiplayerLobbyWidget::kMaxPlayers; ++i) {
      if (mpLobby.players[i].active)
        mpActiveCount = unsigned(i + 1);
    }
  }
  const unsigned activeSlots =
      wasMp ? std::clamp(mpActiveCount, 2u, unsigned(QuickBattleResultWidget::kMaxPlayers))
            : std::clamp(quickBattleConfig_.wizardCount, 2u,
                         unsigned(QuickBattleResultWidget::kMaxPlayers));
  const bool haveRealScores = liveScores.size() >= activeSlots;
  bool anyRecordedCombat = false;
  for (const auto &sc : liveScores) {
    if (sc.kills > 0u || sc.deaths > 0u || sc.score != 0) {
      anyRecordedCombat = true;
      break;
    }
  }
  const int diffBonus = std::clamp(quickBattleConfig_.difficulty, 0, 3) * 25;
  const int speedBonus =
      victory ? int(std::max<std::uint32_t>(10u, 200u - std::min<std::uint32_t>(ticksElapsed / 5u, 190u)))
              : 0;

  static constexpr int kDefaultPortraits[8] = {0, 7, 4, 9, 2, 5, 6, 11};
  static constexpr int kDefaultColours[8] = {2, 1, 0, 3, 4, 5, 6, 7};
  for (unsigned i = 0u; i < activeSlots; ++i) {
    auto &out = display.players[i];
    out.active = true;
    int slotHandicap = 0;
    if (wasMp) {
      const auto &mp = mpLobby.players[i];
      out.name = mp.name.isEmpty()
                     ? (i == 0u ? QStringLiteral("HostWizard") : QStringLiteral("GuestWizard %1").arg(i))
                     : mp.name;
      out.portraitText = mp.portraitText.isEmpty() ? QStringLiteral("P%1").arg(i + 1u) : mp.portraitText;
      out.portraitIndex = mp.portraitIndex >= 0 ? mp.portraitIndex : kDefaultPortraits[i % 8u];
      out.colourIndex = mp.colourIndex >= 0 ? mp.colourIndex : kDefaultColours[i % 8u];
      slotHandicap = std::clamp(mp.handicap, 0, 50);
    } else if (i < 4u) {
      const auto &pw = quickBattleConfig_.widgetSetup.players[i];
      out.name = pw.name.isEmpty()
                     ? (i == 0u ? QStringLiteral("Player") : QStringLiteral("AI Wizard %1").arg(i))
                     : pw.name;
      out.portraitText = pw.portraitText.isEmpty() ? QStringLiteral("P%1").arg(i + 1u) : pw.portraitText;
      out.portraitIndex = pw.portraitIndex >= 0 ? pw.portraitIndex : kDefaultPortraits[i % 8u];
      out.colourIndex = pw.colourIndex >= 0 ? pw.colourIndex : kDefaultColours[i % 8u];
      slotHandicap = std::clamp(pw.handicap, 0, 50);
    } else {
      out.name = QStringLiteral("AI Wizard %1").arg(i);
      out.portraitText = QStringLiteral("P%1").arg(i + 1u);
      out.portraitIndex = kDefaultPortraits[i % 8u];
      out.colourIndex = kDefaultColours[i % 8u];
      slotHandicap = int(std::clamp(quickBattleConfig_.handicaps[i], 0u, 50u));
    }
    if (haveRealScores && anyRecordedCombat) {
      const auto &rt = liveScores[i];
      out.kills = QString::number(rt.kills);
      out.deaths = QString::number(rt.deaths);
      out.handicapBonus = QString::number(rt.handicapPct);
      const std::int64_t totalScore =
          static_cast<std::int64_t>(rt.score) + static_cast<std::int64_t>(rt.handicapPct);
      out.score = QString::number(totalScore);
    } else {
      const unsigned hc =
          haveRealScores ? liveScores[i].handicapPct : unsigned(slotHandicap);
      const unsigned localIdx =
          wasMp ? unsigned(std::clamp(mpLocalSlot_, 0, int(activeSlots) - 1)) : 0u;
      const bool wonSlot = (i == localIdx) ? victory : (!victory && i == (localIdx == 0u ? 1u : 0u));
      out.kills = wonSlot ? QStringLiteral("1") : QStringLiteral("0");
      out.deaths = wonSlot ? QStringLiteral("0") : QStringLiteral("1");
      out.handicapBonus = QString::number(hc);
      out.score = QString::number(
          wonSlot ? (int(hc) + (i == localIdx ? (100 + diffBonus + speedBonus) : 100)) : int(hc));
    }
  }

  const std::uint32_t effectiveTicks =
      battleStats.elapsedTicks > 0u ? battleStats.elapsedTicks : ticksElapsed;
  if (effectiveTicks > 0u || battleStats.spellsCast > 0u || battleStats.enemiesDefeated > 0u) {
    const unsigned totalSec = effectiveTicks / 20u;
    QStringList statParts;
    statParts.push_back(QStringLiteral("Duration %1:%2")
                            .arg(totalSec / 60u)
                            .arg(totalSec % 60u, 2, 10, QLatin1Char('0')));
    statParts.push_back(QStringLiteral("Spells %1").arg(battleStats.spellsCast));
    statParts.push_back(QStringLiteral("Summons %1").arg(battleStats.creaturesSummoned));
    statParts.push_back(QStringLiteral("Foes %1").arg(battleStats.enemiesDefeated));
    statParts.push_back(QStringLiteral("Lost %1").arg(battleStats.friendlyUnitsLost));
    display.matchStats = statParts.join(QStringLiteral("  •  "));
  }
  display.canWatchReplay =
      lastResultReplayPath_.has_value() && std::filesystem::is_regular_file(*lastResultReplayPath_);

  quickBattleResult_->setResults(display);
  if (music_) {
    if (victory)
      music_->enterVictory(100);
    else
      music_->enterDefeat(100);
  }
  setActiveScreen(Screen::QuickBattleResult, quickBattleResult_,
                  victory ? QStringLiteral("Magic & Mayhem • Quick Battle Victory")
                          : QStringLiteral("Magic & Mayhem • Quick Battle Defeat"));
  quickBattleResult_->focusFirstAction();
  statusBar()->showMessage(
      wasMp && mpPeerClient_ && mpPeerClient_->isConnected()
          ? QStringLiteral("Multiplayer %1 on %2 (%3 ticks). Continue returns to Lobby for rematch; Quit disconnects.")
                .arg(victory ? QStringLiteral("Victory") : QStringLiteral("Defeat"),
                     mpLobby.mapName)
                .arg(ticksElapsed)
          : QStringLiteral("Quick Battle %1 on %2 (%3 ticks). Continue returns to Setup; Quit returns to Main Menu.")
                .arg(victory ? QStringLiteral("Victory") : QStringLiteral("Defeat"),
                     quickBattleConfig_.mapName)
                .arg(ticksElapsed));
}
