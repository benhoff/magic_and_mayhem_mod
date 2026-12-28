#pragma push_macro("slots")
#undef slots
#include "../native-encounter/campaign_mission.hpp"
#pragma pop_macro("slots")
#include "pure_native_campaign.hpp"
#include "pure_native_campaign_state_internal.hpp"
#include <QComboBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QShortcut>
#include <QStatusBar>
#include <QVBoxLayout>
#include <algorithm>
#include <stdexcept>
#include <utility>

void PureNativeCampaignWindow::refreshReplayBrowserList() {
  savedReplays_ = scanSavedBattleReplays(replaysDir());
  applyReplayBrowserFilter();
}

QString PureNativeCampaignWindow::replayBrowserDetailText() const {
  return replayBrowserDetail_ ? replayBrowserDetail_->text() : QString{};
}

void PureNativeCampaignWindow::applyReplayBrowserFilter() {
  if (!replayBrowserList_)
    return;
  const QString query =
      replayBrowserFilterEdit_ ? replayBrowserFilterEdit_->text().trimmed() : QString();
  const int typeFilter =
      replayBrowserTypeCombo_ ? replayBrowserTypeCombo_->currentIndex() : 0;
  // typeFilter: 0=All, 1=Single-Player, 2=Multiplayer
  const int outcomeFilter =
      replayBrowserOutcomeCombo_ ? replayBrowserOutcomeCombo_->currentIndex() : 0;
  // outcomeFilter: 0=All, 1=Victory, 2=Defeat, 3=In Progress/Draw

  replayBrowserList_->clear();
  for (std::size_t idx = 0; idx < savedReplays_.size(); ++idx) {
    const auto &s = savedReplays_[idx];
    const bool isMp = (s.playerCount > 1u || s.mode == "multiplayer");
    if (typeFilter == 1 && isMp)
      continue;
    if (typeFilter == 2 && !isMp)
      continue;
    if (outcomeFilter == 1 && s.outcome != 1u)
      continue;
    if (outcomeFilter == 2 && s.outcome != 2u)
      continue;
    if (outcomeFilter == 3 && (s.outcome == 1u || s.outcome == 2u))
      continue;
    const char *outcomeStr = "In Progress";
    switch (s.outcome) {
    case 1u:
      outcomeStr = "Victory";
      break;
    case 2u:
      outcomeStr = "Defeat";
      break;
    case 3u:
      outcomeStr = "Draw";
      break;
    default:
      break;
    }
    const std::uint32_t hz = s.tickRateHz > 0 ? s.tickRateHz : 20u;
    const std::uint32_t sec = s.finalTick / hz;
    const QString playersBadge =
        isMp ? QStringLiteral("[%1P MP]").arg(s.playerCount) : QStringLiteral("[1P]");
    const QString label = QStringLiteral("%1 %2 • %3 • %4 • %5t (%6:%7) • seed %8 • %9 cmds")
                              .arg(playersBadge)
                              .arg(QString::fromStdString(s.scenarioId))
                              .arg(QString::fromStdString(s.mode))
                              .arg(QString::fromLatin1(outcomeStr))
                              .arg(s.finalTick)
                              .arg(sec / 60u)
                              .arg(sec % 60u, 2, 10, QLatin1Char('0'))
                              .arg(s.seed)
                              .arg(s.inputCount);
    const QString fname = QString::fromStdString(s.filename);
    const QString roster = QString::fromStdString(s.playersSummary);
    if (!query.isEmpty() && !label.contains(query, Qt::CaseInsensitive) &&
        !fname.contains(query, Qt::CaseInsensitive) &&
        !roster.contains(query, Qt::CaseInsensitive)) {
      continue;
    }
    auto *item = new QListWidgetItem(label, replayBrowserList_);
    item->setData(Qt::UserRole, QString::fromStdString(s.path.string()));
    item->setData(Qt::UserRole + 1, qulonglong(idx));
    if (!s.recordedUtc.empty())
      item->setToolTip(QString::fromStdString(s.recordedUtc + " — " + s.filename));
  }
  if (replayBrowserList_->count() > 0)
    replayBrowserList_->setCurrentRow(0);
  if (replayBrowserWatchButton_)
    replayBrowserWatchButton_->setEnabled(replayBrowserList_->count() > 0);
  if (replayBrowserDeleteButton_)
    replayBrowserDeleteButton_->setEnabled(replayBrowserList_->count() > 0);
  if (replayBrowserStatus_) {
    if (savedReplays_.empty()) {
      replayBrowserStatus_->setText(
          QStringLiteral("No saved replays found in %1 yet. Complete or save a battle to record one.")
              .arg(QString::fromStdString(replaysDir().string())));
    } else if (!query.isEmpty() || outcomeFilter != 0 || typeFilter != 0) {
      replayBrowserStatus_->setText(
          QStringLiteral("Showing %1 of %2 saved replay(s) in %3")
              .arg(replayBrowserList_->count())
              .arg(savedReplays_.size())
              .arg(QString::fromStdString(replaysDir().string())));
    } else {
      replayBrowserStatus_->setText(
          QStringLiteral("%1 saved replay(s) in %2")
              .arg(savedReplays_.size())
              .arg(QString::fromStdString(replaysDir().string())));
    }
  }
  if (replayBrowserDetail_) {
    auto *cur = replayBrowserList_->currentItem();
    if (!cur) {
      replayBrowserDetail_->setText(
          QStringLiteral("Select a replay to inspect map, players, duration, and file metadata."));
    } else {
      const auto idx = static_cast<std::size_t>(cur->data(Qt::UserRole + 1).toULongLong());
      if (idx < savedReplays_.size()) {
        const auto &s = savedReplays_[idx];
        const std::uint32_t hz = s.tickRateHz > 0 ? s.tickRateHz : 20u;
        const std::uint32_t sec = s.finalTick / hz;
        const double kib = double(s.fileSizeBytes) / 1024.0;
        const QString playersLine =
            s.playersSummary.empty()
                ? QStringLiteral("%1 wizard(s)").arg(s.playerCount)
                : QStringLiteral("%1 (%2P)")
                      .arg(QString::fromStdString(s.playersSummary))
                      .arg(s.playerCount);
        replayBrowserDetail_->setText(
            QStringLiteral("File: %1 (%2 KiB)  •  Recorded: %3\n"
                           "Map: %4  •  Mode: %5  •  Players: %6\n"
                           "Duration: %7:%8 (%9 ticks @ %10 Hz)  •  Seed: %11  •  Commands: %12  •  Keyframes: %13")
                .arg(QString::fromStdString(s.filename))
                .arg(kib, 0, 'f', 1)
                .arg(s.recordedUtc.empty() ? QStringLiteral("unknown")
                                           : QString::fromStdString(s.recordedUtc))
                .arg(QString::fromStdString(s.scenarioId))
                .arg(QString::fromStdString(s.mode))
                .arg(playersLine)
                .arg(sec / 60u)
                .arg(sec % 60u, 2, 10, QLatin1Char('0'))
                .arg(s.finalTick)
                .arg(hz)
                .arg(s.seed)
                .arg(s.inputCount)
                .arg(s.checkpointCount));
      }
    }
  }
}

bool PureNativeCampaignWindow::openReplayBrowser(QString *error) {
  (void)error;
  if (screen_ != Screen::Replays && screen_ != Screen::Battle && screen_ != Screen::Cutscene)
    auxiliaryReturnScreen_ = screen_;
  teardownActiveBattle();
  if (!replayBrowserPage_) {
    replayBrowserPage_ = new QWidget(stack_);
    replayBrowserPage_->setObjectName(QStringLiteral("replayBrowserPage"));
    replayBrowserPage_->setStyleSheet(QStringLiteral(
        "QWidget#replayBrowserPage { background:#14110e; color:#ece1c8; }"
        "QWidget#replayBrowserPage QLabel { color:#ece1c8; }"
        "QWidget#replayBrowserPage QListWidget { background:#1d1813; color:#f2e7cf; "
        "  border:1px solid #6b5a3e; padding:4px; font-size:13px; }"
        "QWidget#replayBrowserPage QListWidget::item { padding:6px 8px; }"
        "QWidget#replayBrowserPage QListWidget::item:selected { background:#4b3d27; color:#fff8e6; }"
        "QWidget#replayBrowserPage QComboBox, QWidget#replayBrowserPage QLineEdit {"
        "  background:#241d16; color:#f4e9cf; border:1px solid #6b5a3e; padding:4px 8px; }"
        "QWidget#replayBrowserPage QPushButton { background:#2d251b; color:#f2e7cf; "
        "  border:1px solid #6b5a3e; padding:6px 14px; border-radius:3px; font-weight:600; }"
        "QWidget#replayBrowserPage QPushButton:hover { background:#3c3123; }"
        "QWidget#replayBrowserPage QPushButton:disabled { color:#7a6f5c; }"));
    auto *vbox = new QVBoxLayout(replayBrowserPage_);
    vbox->setContentsMargins(28, 22, 28, 22);
    vbox->setSpacing(12);

    auto *title = new QLabel(QStringLiteral("Saved Battle Replays (MNMREP01)"), replayBrowserPage_);
    title->setStyleSheet(QStringLiteral("font-size:20px; font-weight:700; color:#f4e3b8;"));
    vbox->addWidget(title);

    auto *filterRow = new QHBoxLayout;
    filterRow->setSpacing(8);
    filterRow->addWidget(new QLabel(QStringLiteral("Search:"), replayBrowserPage_));
    replayBrowserFilterEdit_ = new QLineEdit(replayBrowserPage_);
    replayBrowserFilterEdit_->setObjectName(QStringLiteral("replayBrowserFilterEdit"));
    replayBrowserFilterEdit_->setPlaceholderText(
        QStringLiteral("Filter by map, mode, outcome, seed, or filename..."));
    replayBrowserFilterEdit_->setClearButtonEnabled(true);
    connect(replayBrowserFilterEdit_, &QLineEdit::textChanged, this,
            [this](const QString &) { applyReplayBrowserFilter(); });
    filterRow->addWidget(replayBrowserFilterEdit_, 1);
    filterRow->addWidget(new QLabel(QStringLiteral("Match:"), replayBrowserPage_));
    replayBrowserTypeCombo_ = new QComboBox(replayBrowserPage_);
    replayBrowserTypeCombo_->setObjectName(QStringLiteral("replayBrowserTypeCombo"));
    replayBrowserTypeCombo_->addItems({
        QStringLiteral("All Replays"),
        QStringLiteral("Single-Player (1P)"),
        QStringLiteral("Multiplayer (2–8P)"),
    });
    connect(replayBrowserTypeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int) { applyReplayBrowserFilter(); });
    filterRow->addWidget(replayBrowserTypeCombo_);
    filterRow->addWidget(new QLabel(QStringLiteral("Outcome:"), replayBrowserPage_));
    replayBrowserOutcomeCombo_ = new QComboBox(replayBrowserPage_);
    replayBrowserOutcomeCombo_->setObjectName(QStringLiteral("replayBrowserOutcomeCombo"));
    replayBrowserOutcomeCombo_->addItems({
        QStringLiteral("All Outcomes"),
        QStringLiteral("Victory"),
        QStringLiteral("Defeat"),
        QStringLiteral("In Progress / Draw"),
    });
    connect(replayBrowserOutcomeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int) { applyReplayBrowserFilter(); });
    filterRow->addWidget(replayBrowserOutcomeCombo_);
    vbox->addLayout(filterRow);

    replayBrowserStatus_ = new QLabel(replayBrowserPage_);
    replayBrowserStatus_->setObjectName(QStringLiteral("replayBrowserStatus"));
    replayBrowserStatus_->setWordWrap(true);
    vbox->addWidget(replayBrowserStatus_);

    replayBrowserList_ = new QListWidget(replayBrowserPage_);
    replayBrowserList_->setObjectName(QStringLiteral("replayBrowserList"));
    connect(replayBrowserList_, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem *cur, QListWidgetItem *) {
              if (!replayBrowserDetail_)
                return;
              if (!cur) {
                replayBrowserDetail_->setText(QStringLiteral(
                    "Select a replay to inspect map, players, duration, and file metadata."));
                return;
              }
              const auto idx =
                  static_cast<std::size_t>(cur->data(Qt::UserRole + 1).toULongLong());
              if (idx >= savedReplays_.size())
                return;
              const auto &s = savedReplays_[idx];
              const std::uint32_t hz = s.tickRateHz > 0 ? s.tickRateHz : 20u;
              const std::uint32_t sec = s.finalTick / hz;
              const double kib = double(s.fileSizeBytes) / 1024.0;
              const QString playersLine =
                  s.playersSummary.empty()
                      ? QStringLiteral("%1 wizard(s)").arg(s.playerCount)
                      : QStringLiteral("%1 (%2P)")
                            .arg(QString::fromStdString(s.playersSummary))
                            .arg(s.playerCount);
              replayBrowserDetail_->setText(
                  QStringLiteral("File: %1 (%2 KiB)  •  Recorded: %3\n"
                                 "Map: %4  •  Mode: %5  •  Players: %6\n"
                                 "Duration: %7:%8 (%9 ticks @ %10 Hz)  •  Seed: %11  •  Commands: %12  •  Keyframes: %13")
                      .arg(QString::fromStdString(s.filename))
                      .arg(kib, 0, 'f', 1)
                      .arg(s.recordedUtc.empty() ? QStringLiteral("unknown")
                                                 : QString::fromStdString(s.recordedUtc))
                      .arg(QString::fromStdString(s.scenarioId))
                      .arg(QString::fromStdString(s.mode))
                      .arg(playersLine)
                      .arg(sec / 60u)
                      .arg(sec % 60u, 2, 10, QLatin1Char('0'))
                      .arg(s.finalTick)
                      .arg(hz)
                      .arg(s.seed)
                      .arg(s.inputCount)
                      .arg(s.checkpointCount));
            });
    connect(replayBrowserList_, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *item) {
              if (!item)
                return;
              QString err;
              if (!watchReplay(item->data(Qt::UserRole).toString().toStdString(), &err))
                statusBar()->showMessage(QStringLiteral("Replay open failed: %1").arg(err));
            });
    vbox->addWidget(replayBrowserList_, 1);

    replayBrowserDetail_ = new QLabel(replayBrowserPage_);
    replayBrowserDetail_->setObjectName(QStringLiteral("replayBrowserDetail"));
    replayBrowserDetail_->setWordWrap(true);
    replayBrowserDetail_->setStyleSheet(QStringLiteral(
        "QLabel#replayBrowserDetail { background:#1c1712; border:1px solid #594932; "
        "  border-radius:4px; padding:8px 10px; color:#e6d9ba; font-size:12px; }"));
    vbox->addWidget(replayBrowserDetail_);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(10);

    replayBrowserWatchButton_ = new QPushButton(QStringLiteral("Watch Replay"), replayBrowserPage_);
    replayBrowserWatchButton_->setObjectName(QStringLiteral("replayBrowserWatchButton"));
    connect(replayBrowserWatchButton_, &QPushButton::clicked, this, [this] {
      auto *item = replayBrowserList_ ? replayBrowserList_->currentItem() : nullptr;
      if (!item)
        return;
      QString err;
      if (!watchReplay(item->data(Qt::UserRole).toString().toStdString(), &err))
        statusBar()->showMessage(QStringLiteral("Replay open failed: %1").arg(err));
    });
    buttons->addWidget(replayBrowserWatchButton_);

    auto *openFileBtn = new QPushButton(QStringLiteral("Open .mnr File..."), replayBrowserPage_);
    openFileBtn->setObjectName(QStringLiteral("replayBrowserOpenFileButton"));
    connect(openFileBtn, &QPushButton::clicked, this, [this] {
      QFileDialog dialog(this, QStringLiteral("Open Battle Replay"));
      dialog.setOption(QFileDialog::DontUseNativeDialog);
      dialog.setAcceptMode(QFileDialog::AcceptOpen);
      dialog.setFileMode(QFileDialog::ExistingFile);
      dialog.setNameFilter(QStringLiteral("Native battle replay (*.mnr)"));
      std::error_code ec;
      if (std::filesystem::is_directory(replaysDir(), ec))
        dialog.setDirectory(QString::fromStdString(replaysDir().string()));
      if (!dialog.exec())
        return;
      QString err;
      if (!watchReplay(dialog.selectedFiles().first().toStdString(), &err))
        statusBar()->showMessage(QStringLiteral("Replay open failed: %1").arg(err));
    });
    buttons->addWidget(openFileBtn);

    replayBrowserDeleteButton_ = new QPushButton(QStringLiteral("Delete"), replayBrowserPage_);
    replayBrowserDeleteButton_->setObjectName(QStringLiteral("replayBrowserDeleteButton"));
    connect(replayBrowserDeleteButton_, &QPushButton::clicked, this, [this] {
      auto *item = replayBrowserList_ ? replayBrowserList_->currentItem() : nullptr;
      if (!item)
        return;
      const auto path = std::filesystem::path(item->data(Qt::UserRole).toString().toStdString());
      const QString fname = QString::fromStdString(path.filename().string());
      requestConfirm(QStringLiteral("Delete replay '%1'?").arg(fname),
                     QStringLiteral("Yes"), QStringLiteral("No"), [this, path, fname] {
                       mnm::game::CommitResult res;
                       try {
                         res = mnm::game::deleteSaveEntry(path.parent_path(),
                                                          path.filename().string());
                       } catch (const std::exception &e) {
                         res.durable = false;
                         res.detail = e.what();
                       }
                       refreshReplayBrowserList();
                       statusBar()->showMessage(
                           res.durable ? QStringLiteral("Deleted replay '%1'.").arg(fname)
                                       : QStringLiteral("Delete failed: %1")
                                             .arg(QString::fromStdString(res.detail)));
                     });
    });
    buttons->addWidget(replayBrowserDeleteButton_);

    auto *refreshBtn = new QPushButton(QStringLiteral("Refresh"), replayBrowserPage_);
    refreshBtn->setObjectName(QStringLiteral("replayBrowserRefreshButton"));
    connect(refreshBtn, &QPushButton::clicked, this, [this] { refreshReplayBrowserList(); });
    buttons->addWidget(refreshBtn);

    buttons->addStretch(1);

    auto *backBtn = new QPushButton(QStringLiteral("Back"), replayBrowserPage_);
    backBtn->setObjectName(QStringLiteral("replayBrowserBackButton"));
    connect(backBtn, &QPushButton::clicked, this, [this] { returnFromAuxiliary(); });
    buttons->addWidget(backBtn);

    vbox->addLayout(buttons);
    auto *escShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), replayBrowserPage_);
    escShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escShortcut, &QShortcut::activated, this, [this] {
      if (confirmModal_ && confirmModal_->isVisible())
        return;
      playUiSfx(UiSfx::Click);
      returnFromAuxiliary();
    });
    stack_->addWidget(replayBrowserPage_);
  }

  refreshReplayBrowserList();
  setActiveScreen(Screen::Replays, replayBrowserPage_,
                  QStringLiteral("Magic & Mayhem • Battle Replays"));
  if (replayBrowserList_)
    replayBrowserList_->setFocus(Qt::OtherFocusReason);
  statusBar()->showMessage(QStringLiteral(
      "Battle Replays — double-click or click Watch Replay to view, or press Escape to return."));
  return true;
}

bool PureNativeCampaignWindow::watchReplay(const std::filesystem::path &path, QString *error) {
  if (error)
    error->clear();
  const auto meta = mnm::game::inspectSaveFile(path);
  if (!meta.valid || meta.format != mnm::game::SaveFormatKind::battleReplay) {
    if (error) {
      *error = QStringLiteral("Invalid replay file: %1")
                   .arg(QString::fromStdString(
                       meta.errorDetail.empty() ? std::string("unsupported replay format")
                                                : meta.errorDetail));
    }
    return false;
  }
  teardownActiveBattle();
  replayViewerActive_ = true;

  PureNativeEmbeddedBattleSpec spec;
  spec.assetsRoot = options_.assetsRoot;
  spec.replayPath = path;
  spec.enableAudio = options_.enableAudio;
  spec.silentAudio = options_.silentAudio;
  spec.scaling = options_.scaling;
  spec.initialPreferences = preferences_;
  spec.initialNativeOptions = nativeOptions_;
  spec.creatureTitlesVisible = creatureTitlesVisible_;
  spec.exitButtonText = QStringLiteral("Return to Replays");
  spec.onExitRequested = [this] {
    QString err;
    openReplayBrowser(&err);
  };
  spec.onMenuRequested = [this] {
    QString err;
    openReplayBrowser(&err);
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
    replayViewerActive_ = false;
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }

  stack_->addWidget(battle_);
  setActiveScreen(Screen::Battle, battle_,
                  QStringLiteral("Magic & Mayhem • Replay — %1")
                      .arg(QString::fromStdString(path.filename().string())));
  return true;
}

bool PureNativeCampaignWindow::resumeCheckpoint(const std::filesystem::path &path, QString *error) {
  if (error)
    error->clear();
  const auto meta = mnm::game::inspectSaveFile(path);
  const bool loadable =
      meta.valid && (meta.format == mnm::game::SaveFormatKind::missionCheckpoint ||
                     meta.format == mnm::game::SaveFormatKind::realmBattleSnapshot ||
                     meta.format == mnm::game::SaveFormatKind::skirmishSnapshot ||
                     meta.format == mnm::game::SaveFormatKind::wizardEncounterSnapshot ||
                     meta.format == mnm::game::SaveFormatKind::worldSnapshot);
  if (!loadable) {
    if (error) {
      *error = QStringLiteral("Invalid checkpoint file: %1")
                   .arg(QString::fromStdString(
                       meta.errorDetail.empty() ? std::string("unsupported format")
                                                : meta.errorDetail));
    }
    return false;
  }

  teardownActiveBattle();
  quickBattleActive_ = (meta.format != mnm::game::SaveFormatKind::missionCheckpoint);
  PureNativeEmbeddedBattleSpec spec;
  spec.assetsRoot = options_.assetsRoot;
  spec.checkpoint = path;
  spec.checkpointDir = checkpointsDir();
  spec.autoSaveReplayDir = replaysDir();
  spec.enableAudio = options_.enableAudio;
  spec.silentAudio = options_.silentAudio;
  spec.scaling = options_.scaling;
  spec.initialPreferences = preferences_;
  spec.initialNativeOptions = nativeOptions_;
  spec.creatureTitlesVisible = creatureTitlesVisible_;
  if (meta.format == mnm::game::SaveFormatKind::missionCheckpoint) {
    spec.mission.enabled = true;
    spec.powerPointsOnlyOverride = true;
    spec.mission.realm = meta.realm.empty() ? std::string("Celtic") : meta.realm;
    spec.mission.regionId = 1;
    spec.mission.difficulty = std::clamp(int(meta.difficulty), 0, 3);
    static const std::array<const char *, 3> kRealmLabels{"Celtic", "Greek", "Medieval"};
    int preferredRealmIdx = -1;
    for (int r = 0; r < 3; ++r) {
      if (QString::fromLatin1(kRealmLabels[std::size_t(r)])
              .compare(QString::fromStdString(spec.mission.realm), Qt::CaseInsensitive) == 0) {
        preferredRealmIdx = r;
        break;
      }
    }
    const QString metaRegionQ = QString::fromStdString(meta.region);
    bool matchedRegion = false;
    for (int r = 0; r < 3; ++r) {
      if (preferredRealmIdx >= 0 && r != preferredRealmIdx)
        continue;
      for (const auto &rec : regions_[std::size_t(r)]) {
        const QString regionNumLabel = QStringLiteral("Region %1").arg(rec.regionNumber);
        if (rec.name.compare(metaRegionQ, Qt::CaseInsensitive) == 0 ||
            regionNumLabel.compare(metaRegionQ, Qt::CaseInsensitive) == 0) {
          spec.mission.regionId = rec.regionNumber;
          activeBattleRegion_ = rec;
          activeBattleDifficulty_ = spec.mission.difficulty;
          matchedRegion = true;
          break;
        }
      }
      if (matchedRegion)
        break;
    }
    if (!matchedRegion && metaRegionQ.startsWith(QStringLiteral("Region "), Qt::CaseInsensitive)) {
      bool ok = false;
      const int parsedNum = metaRegionQ.mid(7).trimmed().toInt(&ok);
      if (ok && parsedNum >= 1 && parsedNum <= 20)
        spec.mission.regionId = parsedNum;
    }
  }
  spec.onOutcomeContinued = [this](bool victory, std::uint32_t ticksElapsed) {
    finishActiveBattle(victory, ticksElapsed);
  };
  spec.onExitRequested = [this] {
    QString err;
    openSaveLibrary(&err);
  };
  spec.onMenuRequested = [this] {
    QString err;
    if (!openMiniMenu(&err))
      statusBar()->showMessage(QStringLiteral("Battle menu failed: %1").arg(err));
  };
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
    activeBattleRegion_.reset();
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }

  stack_->addWidget(battle_);
  if (music_) {
    const std::string musicLabel =
        activeBattleRegion_ ? activeBattleRegion_->scenarioId
                            : (spec.mission.realm.empty() ? std::string("Celtic")
                                                          : spec.mission.realm);
    music_->enterBattleForLabel(musicLabel, 150);
  }
  setActiveScreen(Screen::Battle, battle_,
                  QStringLiteral("Magic & Mayhem • Checkpoint — %1")
                      .arg(QString::fromStdString(path.filename().string())));
  return true;
}

void PureNativeCampaignWindow::refreshSaveLibraryList() {
  std::filesystem::path legacySaveDir;
  if (!options_.assetsRoot.empty()) {
    std::error_code ec;
    const auto candidate = options_.assetsRoot / "Save";
    if (std::filesystem::is_directory(candidate, ec))
      legacySaveDir = candidate;
  }
  saveLibraryReport_ = mnm::shell::scanUnifiedSaveLibrary(options_.saveDir, legacySaveDir);
  applySaveLibraryFilter();
}

void PureNativeCampaignWindow::applySaveLibraryFilter() {
  if (!saveLibraryList_)
    return;
  const int filterIdx = saveLibraryFilterCombo_ ? saveLibraryFilterCombo_->currentIndex() : 0;
  const auto filterCat = mnm::shell::SaveLibraryCategory(std::clamp(filterIdx, 0, 6));
  const QString query =
      saveLibrarySearchEdit_ ? saveLibrarySearchEdit_->text().trimmed() : QString();

  saveLibraryList_->clear();
  saveLibraryVisibleIndices_.clear();
  for (std::size_t i = 0; i < saveLibraryReport_.items.size(); ++i) {
    const auto &item = saveLibraryReport_.items[i];
    if (filterCat != mnm::shell::SaveLibraryCategory::All && item.category != filterCat)
      continue;
    const QString fname = QString::fromStdString(item.filename);
    if (!query.isEmpty() && !item.displayTitle.contains(query, Qt::CaseInsensitive) &&
        !item.summary.contains(query, Qt::CaseInsensitive) &&
        !item.formatLabel.contains(query, Qt::CaseInsensitive) &&
        !fname.contains(query, Qt::CaseInsensitive)) {
      continue;
    }
    saveLibraryVisibleIndices_.push_back(i);
    const QString rowText = QStringLiteral("[%1] %2 — %3")
                                .arg(item.valid ? item.formatLabel : QStringLiteral("INVALID"),
                                     item.displayTitle, item.summary);
    auto *row = new QListWidgetItem(rowText, saveLibraryList_);
    row->setData(Qt::UserRole, qulonglong(i));
    if (!item.valid)
      row->setForeground(QColor(QStringLiteral("#ff8a80")));
  }
  if (saveLibraryList_->count() > 0)
    saveLibraryList_->setCurrentRow(0);
  if (saveLibraryStatus_) {
    const QString base =
        QStringLiteral("%1 valid • %2 invalid/corrupt • %3 symlink(s) skipped • Root: %4")
            .arg(qulonglong(saveLibraryReport_.validCount))
            .arg(qulonglong(saveLibraryReport_.invalidCount))
            .arg(qulonglong(saveLibraryReport_.skippedSymlinks))
            .arg(QString::fromStdString(options_.saveDir.string()));
    saveLibraryStatus_->setText(
        !query.isEmpty()
            ? QStringLiteral("Showing %1 match(es) • %2").arg(saveLibraryList_->count()).arg(base)
            : base);
  }
  updateSaveLibrarySelectionUi();
}

void PureNativeCampaignWindow::updateSaveLibrarySelectionUi() {
  auto *cur = saveLibraryList_ ? saveLibraryList_->currentItem() : nullptr;
  if (!cur) {
    if (saveLibraryDetail_)
      saveLibraryDetail_->setText(QStringLiteral("No save entries match the selected filter."));
    if (saveLibraryRenameEdit_)
      saveLibraryRenameEdit_->clear();
    if (saveLibraryOpenButton_) {
      saveLibraryOpenButton_->setText(QStringLiteral("Open / Load"));
      saveLibraryOpenButton_->setEnabled(false);
    }
    if (saveLibraryRenameButton_)
      saveLibraryRenameButton_->setEnabled(false);
    if (saveLibraryExportButton_)
      saveLibraryExportButton_->setEnabled(false);
    if (saveLibraryDeleteButton_)
      saveLibraryDeleteButton_->setEnabled(false);
    return;
  }
  const std::size_t idx = std::size_t(cur->data(Qt::UserRole).toULongLong());
  if (idx >= saveLibraryReport_.items.size())
    return;
  const auto &item = saveLibraryReport_.items[idx];
  if (saveLibraryDetail_)
    saveLibraryDetail_->setText(item.detailText);
  if (saveLibraryRenameEdit_) {
    saveLibraryRenameEdit_->setText(
        item.isJsonCampaign ? item.campaignSaveId : QString::fromStdString(item.filename));
  }
  const bool isExternalLegacy =
      item.category == mnm::shell::SaveLibraryCategory::LegacySaves &&
      !options_.assetsRoot.empty() &&
      item.directory == (options_.assetsRoot / "Save");
  if (saveLibraryOpenButton_) {
    saveLibraryOpenButton_->setText(
        item.category == mnm::shell::SaveLibraryCategory::LegacySaves
            ? QStringLiteral("Import .sav")
            : QStringLiteral("Open / Load"));
    saveLibraryOpenButton_->setEnabled(item.valid);
  }
  if (saveLibraryRenameButton_)
    saveLibraryRenameButton_->setEnabled(item.valid && !isExternalLegacy);
  if (saveLibraryExportButton_)
    saveLibraryExportButton_->setEnabled(item.valid);
  if (saveLibraryDeleteButton_)
    saveLibraryDeleteButton_->setEnabled(!isExternalLegacy);
}

void PureNativeCampaignWindow::openSelectedSaveLibraryItem() {
  auto *cur = saveLibraryList_ ? saveLibraryList_->currentItem() : nullptr;
  if (!cur)
    return;
  const std::size_t idx = std::size_t(cur->data(Qt::UserRole).toULongLong());
  if (idx >= saveLibraryReport_.items.size())
    return;
  const auto &item = saveLibraryReport_.items[idx];
  if (!item.valid) {
    statusBar()->showMessage(QStringLiteral("Cannot open invalid save file: %1")
                                 .arg(QString::fromStdString(item.metadata.errorDetail)));
    return;
  }

  QString err;
  if (item.category == mnm::shell::SaveLibraryCategory::Campaigns ||
      item.category == mnm::shell::SaveLibraryCategory::Autosaves) {
    std::optional<mnm::shell::PureNativeCampaignState> loaded;
    if (item.isJsonCampaign)
      loaded = mnm::shell::loadPureNativeCampaignFile(item.path, &err);
    else
      loaded = mnm::shell::loadPureNativeCampaignFromMnmc(item.path, regions_, &err);
    if (!loaded) {
      statusBar()->showMessage(QStringLiteral("Load campaign failed: %1").arg(err));
      return;
    }
    teardownActiveBattle();
    state_ = *loaded;
    state_.pe32ManaRules = pe32ManaRules_;
    nativeOptions_.difficulty = std::clamp(state_.defaultDifficulty, 0, 3);
    if (!openRealmViewer(&err)) {
      statusBar()->showMessage(QStringLiteral("Failed to open loaded campaign: %1").arg(err));
      return;
    }
    statusBar()->showMessage(QStringLiteral("Loaded '%1' (%2 XP, %3 regions cleared).")
                                 .arg(item.displayTitle)
                                 .arg(state_.experiencePoints)
                                 .arg(qulonglong(state_.completedRegionCount())));
    return;
  }
  if (item.category == mnm::shell::SaveLibraryCategory::Checkpoints) {
    if (!resumeCheckpoint(item.path, &err))
      statusBar()->showMessage(QStringLiteral("Checkpoint load failed: %1").arg(err));
    return;
  }
  if (item.category == mnm::shell::SaveLibraryCategory::Replays) {
    if (!watchReplay(item.path, &err))
      statusBar()->showMessage(QStringLiteral("Replay open failed: %1").arg(err));
    return;
  }
  if (item.category == mnm::shell::SaveLibraryCategory::LegacySaves) {
    (void)importOriginalSave(item.path, false, &err);
  }
}

bool PureNativeCampaignWindow::renameSaveLibraryItem(std::size_t itemIndex,
                                                     const QString &newName,
                                                     QString *error) {
  if (error)
    error->clear();
  if (itemIndex >= saveLibraryReport_.items.size()) {
    if (error)
      *error = QStringLiteral("Invalid save library index");
    return false;
  }
  const auto item = saveLibraryReport_.items[itemIndex];
  const bool exactSanitizedJson =
      item.isJsonCampaign &&
      !item.campaignSaveId.isEmpty() &&
      mnm::shell::campaign_detail::sanitizeSaveId(item.campaignSaveId) == item.campaignSaveId &&
      item.filename == (item.campaignSaveId.toStdString() + ".json");
  if (exactSanitizedJson) {
    QString newId;
    if (!mnm::shell::renamePureNativeCampaignSave(item.directory, item.campaignSaveId, newName,
                                                  &newId, error)) {
      return false;
    }
    refreshSaveLibraryList();
    return true;
  }
  const std::string target = newName.trimmed().toStdString();
  if (!mnm::game::isValidSaveFilename(target)) {
    if (error)
      *error = QStringLiteral("Invalid target filename");
    return false;
  }
  mnm::game::CommitResult res;
  try {
    res = mnm::game::renameSaveEntry(item.directory, item.filename, target, false);
  } catch (const std::exception &e) {
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }
  if (!res.durable) {
    if (error)
      *error = QString::fromStdString(res.detail);
    return false;
  }
  refreshSaveLibraryList();
  return true;
}

bool PureNativeCampaignWindow::exportSaveLibraryItem(std::size_t itemIndex,
                                                     const std::filesystem::path &destPath,
                                                     bool overwrite,
                                                     QString *error) {
  if (error)
    error->clear();
  if (itemIndex >= saveLibraryReport_.items.size()) {
    if (error)
      *error = QStringLiteral("Invalid save library index");
    return false;
  }
  const auto &item = saveLibraryReport_.items[itemIndex];
  const bool exactSanitizedJson =
      item.isJsonCampaign &&
      !item.campaignSaveId.isEmpty() &&
      mnm::shell::campaign_detail::sanitizeSaveId(item.campaignSaveId) == item.campaignSaveId &&
      item.filename == (item.campaignSaveId.toStdString() + ".json");
  if (exactSanitizedJson) {
    return mnm::shell::exportPureNativeCampaignSave(item.directory, item.campaignSaveId, destPath,
                                                    overwrite, error);
  }
  mnm::game::CommitResult res;
  try {
    res = mnm::game::exportSaveEntry(item.path, destPath, overwrite);
  } catch (const std::exception &e) {
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }
  if (!res.durable) {
    if (error)
      *error = QString::fromStdString(res.detail);
    return false;
  }
  return true;
}

bool PureNativeCampaignWindow::deleteSaveLibraryItem(std::size_t itemIndex, QString *error) {
  if (error)
    error->clear();
  if (itemIndex >= saveLibraryReport_.items.size()) {
    if (error)
      *error = QStringLiteral("Invalid save library index");
    return false;
  }
  const auto item = saveLibraryReport_.items[itemIndex];
  const bool exactSanitizedJson =
      item.isJsonCampaign &&
      !item.campaignSaveId.isEmpty() &&
      mnm::shell::campaign_detail::sanitizeSaveId(item.campaignSaveId) == item.campaignSaveId &&
      item.filename == (item.campaignSaveId.toStdString() + ".json");
  if (exactSanitizedJson) {
    if (!mnm::shell::deletePureNativeCampaignSave(item.directory, item.campaignSaveId, error))
      return false;
    refreshSaveLibraryList();
    return true;
  }
  mnm::game::CommitResult res;
  try {
    res = mnm::game::deleteSaveEntry(item.directory, item.filename);
  } catch (const std::exception &e) {
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }
  if (!res.durable) {
    if (error)
      *error = QString::fromStdString(res.detail);
    return false;
  }
  refreshSaveLibraryList();
  return true;
}

bool PureNativeCampaignWindow::openSaveLibrary(QString *error) {
  (void)error;
  if (screen_ != Screen::SaveLibrary && screen_ != Screen::Battle && screen_ != Screen::Cutscene)
    auxiliaryReturnScreen_ = screen_;
  teardownActiveBattle();
  if (!saveLibraryPage_) {
    saveLibraryPage_ = new QWidget(stack_);
    saveLibraryPage_->setObjectName(QStringLiteral("saveLibraryPage"));
    saveLibraryPage_->setStyleSheet(QStringLiteral(
        "QWidget#saveLibraryPage { background:#14110e; color:#ece1c8; }"
        "QWidget#saveLibraryPage QLabel { color:#ece1c8; }"
        "QWidget#saveLibraryPage QListWidget { background:#1d1813; color:#f2e7cf; "
        "  border:1px solid #6b5a3e; padding:4px; font-size:13px; }"
        "QWidget#saveLibraryPage QListWidget::item { padding:6px 8px; }"
        "QWidget#saveLibraryPage QListWidget::item:selected { background:#4b3d27; color:#fff8e6; }"
        "QWidget#saveLibraryPage QComboBox, QWidget#saveLibraryPage QLineEdit {"
        "  background:#241d16; color:#f4e9cf; border:1px solid #6b5a3e; padding:4px 8px; }"
        "QWidget#saveLibraryPage QPushButton { background:#2d251b; color:#f2e7cf; "
        "  border:1px solid #6b5a3e; padding:6px 12px; border-radius:3px; font-weight:600; }"
        "QWidget#saveLibraryPage QPushButton:hover { background:#3c3123; }"
        "QWidget#saveLibraryPage QPushButton:disabled { color:#7a6f5c; }"));
    auto *vbox = new QVBoxLayout(saveLibraryPage_);
    vbox->setContentsMargins(24, 18, 24, 18);
    vbox->setSpacing(10);

    auto *header = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("Unified Save, Checkpoint & Replay Library"),
                             saveLibraryPage_);
    title->setStyleSheet(QStringLiteral("font-size:19px; font-weight:700; color:#f4e3b8;"));
    header->addWidget(title);
    header->addStretch(1);
    header->addWidget(new QLabel(QStringLiteral("Search:"), saveLibraryPage_));
    saveLibrarySearchEdit_ = new QLineEdit(saveLibraryPage_);
    saveLibrarySearchEdit_->setObjectName(QStringLiteral("saveLibrarySearchEdit"));
    saveLibrarySearchEdit_->setPlaceholderText(QStringLiteral("Filter saves, maps, or files..."));
    saveLibrarySearchEdit_->setClearButtonEnabled(true);
    saveLibrarySearchEdit_->setMinimumWidth(180);
    connect(saveLibrarySearchEdit_, &QLineEdit::textChanged, this,
            [this](const QString &) { applySaveLibraryFilter(); });
    header->addWidget(saveLibrarySearchEdit_);
    header->addWidget(new QLabel(QStringLiteral("Filter:"), saveLibraryPage_));
    saveLibraryFilterCombo_ = new QComboBox(saveLibraryPage_);
    saveLibraryFilterCombo_->setObjectName(QStringLiteral("saveLibraryFilterCombo"));
    saveLibraryFilterCombo_->addItems({
        QStringLiteral("All"),
        QStringLiteral("Campaigns"),
        QStringLiteral("Autosaves"),
        QStringLiteral("Checkpoints"),
        QStringLiteral("Replays"),
        QStringLiteral("Legacy .sav"),
        QStringLiteral("Invalid / Corrupt"),
    });
    connect(saveLibraryFilterCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int) { applySaveLibraryFilter(); });
    header->addWidget(saveLibraryFilterCombo_);
    vbox->addLayout(header);

    saveLibraryStatus_ = new QLabel(saveLibraryPage_);
    saveLibraryStatus_->setObjectName(QStringLiteral("saveLibraryStatus"));
    saveLibraryStatus_->setWordWrap(true);
    vbox->addWidget(saveLibraryStatus_);

    saveLibraryList_ = new QListWidget(saveLibraryPage_);
    saveLibraryList_->setObjectName(QStringLiteral("saveLibraryList"));
    connect(saveLibraryList_, &QListWidget::currentRowChanged, this,
            [this](int) { updateSaveLibrarySelectionUi(); });
    connect(saveLibraryList_, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *) { openSelectedSaveLibraryItem(); });
    vbox->addWidget(saveLibraryList_, 1);

    saveLibraryDetail_ = new QLabel(saveLibraryPage_);
    saveLibraryDetail_->setObjectName(QStringLiteral("saveLibraryDetail"));
    saveLibraryDetail_->setWordWrap(true);
    saveLibraryDetail_->setStyleSheet(
        QStringLiteral("background:#1c1712; border:1px solid #594b34; padding:8px; font-family:monospace;"));
    vbox->addWidget(saveLibraryDetail_);

    auto *renameRow = new QHBoxLayout;
    renameRow->setSpacing(8);
    renameRow->addWidget(new QLabel(QStringLiteral("Rename to:"), saveLibraryPage_));
    saveLibraryRenameEdit_ = new QLineEdit(saveLibraryPage_);
    saveLibraryRenameEdit_->setObjectName(QStringLiteral("saveLibraryRenameEdit"));
    renameRow->addWidget(saveLibraryRenameEdit_, 1);
    saveLibraryRenameButton_ = new QPushButton(QStringLiteral("Rename"), saveLibraryPage_);
    saveLibraryRenameButton_->setObjectName(QStringLiteral("saveLibraryRenameButton"));
    connect(saveLibraryRenameButton_, &QPushButton::clicked, this, [this] {
      auto *cur = saveLibraryList_ ? saveLibraryList_->currentItem() : nullptr;
      if (!cur)
        return;
      const std::size_t idx = std::size_t(cur->data(Qt::UserRole).toULongLong());
      QString err;
      if (!renameSaveLibraryItem(idx, saveLibraryRenameEdit_->text(), &err))
        statusBar()->showMessage(QStringLiteral("Rename failed: %1").arg(err));
      else
        statusBar()->showMessage(QStringLiteral("Renamed save entry cleanly."));
    });
    renameRow->addWidget(saveLibraryRenameButton_);
    vbox->addLayout(renameRow);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(10);

    saveLibraryOpenButton_ = new QPushButton(QStringLiteral("Open / Load"), saveLibraryPage_);
    saveLibraryOpenButton_->setObjectName(QStringLiteral("saveLibraryOpenButton"));
    connect(saveLibraryOpenButton_, &QPushButton::clicked, this,
            [this] { openSelectedSaveLibraryItem(); });
    buttons->addWidget(saveLibraryOpenButton_);

    saveLibraryImportSavButton_ = new QPushButton(QStringLiteral("Import .sav..."), saveLibraryPage_);
    saveLibraryImportSavButton_->setObjectName(QStringLiteral("saveLibraryImportSavButton"));
    saveLibraryImportSavButton_->setToolTip(
        QStringLiteral("Browse and import an original 1998 Magic & Mayhem .sav or .vas save into a pure-native campaign slot."));
    connect(saveLibraryImportSavButton_, &QPushButton::clicked, this,
            [this] { browseAndImportOriginalSave(); });
    buttons->addWidget(saveLibraryImportSavButton_);

    saveLibraryExportButton_ = new QPushButton(QStringLiteral("Export..."), saveLibraryPage_);
    saveLibraryExportButton_->setObjectName(QStringLiteral("saveLibraryExportButton"));
    connect(saveLibraryExportButton_, &QPushButton::clicked, this, [this] {
      auto *cur = saveLibraryList_ ? saveLibraryList_->currentItem() : nullptr;
      if (!cur)
        return;
      const std::size_t idx = std::size_t(cur->data(Qt::UserRole).toULongLong());
      if (idx >= saveLibraryReport_.items.size())
        return;
      QFileDialog dialog(this, QStringLiteral("Export Save Entry"));
      dialog.setOption(QFileDialog::DontUseNativeDialog);
      dialog.setAcceptMode(QFileDialog::AcceptSave);
      dialog.setFileMode(QFileDialog::AnyFile);
      dialog.selectFile(QString::fromStdString(saveLibraryReport_.items[idx].filename));
      if (!dialog.exec())
        return;
      QString err;
      if (!exportSaveLibraryItem(idx, dialog.selectedFiles().first().toStdString(), true, &err))
        statusBar()->showMessage(QStringLiteral("Export failed: %1").arg(err));
      else
        statusBar()->showMessage(QStringLiteral("Exported save entry cleanly."));
    });
    buttons->addWidget(saveLibraryExportButton_);

    saveLibraryDeleteButton_ = new QPushButton(QStringLiteral("Delete"), saveLibraryPage_);
    saveLibraryDeleteButton_->setObjectName(QStringLiteral("saveLibraryDeleteButton"));
    connect(saveLibraryDeleteButton_, &QPushButton::clicked, this, [this] {
      auto *cur = saveLibraryList_ ? saveLibraryList_->currentItem() : nullptr;
      if (!cur)
        return;
      const std::size_t idx = std::size_t(cur->data(Qt::UserRole).toULongLong());
      if (idx >= saveLibraryReport_.items.size())
        return;
      const QString titleStr = saveLibraryReport_.items[idx].displayTitle;
      requestConfirm(QStringLiteral("Delete '%1' permanently?").arg(titleStr),
                     QStringLiteral("Yes"), QStringLiteral("No"), [this, idx, titleStr] {
                       QString err;
                       if (!deleteSaveLibraryItem(idx, &err))
                         statusBar()->showMessage(QStringLiteral("Delete failed: %1").arg(err));
                       else
                         statusBar()->showMessage(QStringLiteral("Deleted '%1'.").arg(titleStr));
                     });
    });
    buttons->addWidget(saveLibraryDeleteButton_);

    auto *refreshBtn = new QPushButton(QStringLiteral("Refresh"), saveLibraryPage_);
    refreshBtn->setObjectName(QStringLiteral("saveLibraryRefreshButton"));
    connect(refreshBtn, &QPushButton::clicked, this, [this] { refreshSaveLibraryList(); });
    buttons->addWidget(refreshBtn);

    buttons->addStretch(1);

    auto *backBtn = new QPushButton(QStringLiteral("Back"), saveLibraryPage_);
    backBtn->setObjectName(QStringLiteral("saveLibraryBackButton"));
    connect(backBtn, &QPushButton::clicked, this, [this] { returnFromAuxiliary(); });
    buttons->addWidget(backBtn);

    vbox->addLayout(buttons);
    auto *escShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), saveLibraryPage_);
    escShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escShortcut, &QShortcut::activated, this, [this] {
      if (confirmModal_ && confirmModal_->isVisible())
        return;
      playUiSfx(UiSfx::Click);
      returnFromAuxiliary();
    });
    stack_->addWidget(saveLibraryPage_);
  }

  refreshSaveLibraryList();
  setActiveScreen(Screen::SaveLibrary, saveLibraryPage_,
                  QStringLiteral("Magic & Mayhem • Save Library"));
  if (saveLibraryList_)
    saveLibraryList_->setFocus(Qt::OtherFocusReason);
  statusBar()->showMessage(QStringLiteral(
      "Save Library — open, import, rename, export, or delete saves, or press Escape to return."));
  return true;
}
