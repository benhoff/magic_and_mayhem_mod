#pragma push_macro("slots")
#undef slots
#include "../../assets/asset_file.hpp"
#include "../native-encounter/campaign_mission.hpp"
#pragma pop_macro("slots")
#include "pure_native_campaign_internal.hpp"
#include "pure_native_campaign_entry.hpp"
#include "../lockstep-net/lan_discovery.hpp"
#include "../lockstep-net/lockstep_transport.hpp"
#include "../lockstep-net/nat_port_mapper.hpp"
#include "../lockstep-net/relay_server.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QSaveFile>
#include <QSpinBox>
#include <QStatusBar>
#include <QTimer>
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <utility>

using mnm::shell::campaign_detail::difficultyDisplayName;

PureNativeCampaignWindow::PureNativeCampaignWindow(PureNativeCampaignOptions options,
                                                   QWidget *parent)
    : QMainWindow(parent),
      options_(std::move(options)),
      assetsRootQt_(QString::fromStdString(options_.assetsRoot.string())) {
  if (options_.saveDir.empty())
    options_.saveDir = std::filesystem::path("working/pure-native-saves");

  nativeOptions_.scaling = PreferencesWidget::Scaling(std::clamp(int(options_.scaling), 0, 2));
  nativeOptions_.fullscreen = options_.fullscreen;
  nativeOptions_.difficulty = 0;

  stack_ = new QStackedWidget(this);
  setCentralWidget(stack_);
  resize(1024, 740);
  setWindowTitle(QStringLiteral("Magic & Mayhem • Pure Native Campaign"));

  mainMenu_ = new MainMenuWidget(stack_);
  mainMenu_->setCommandLineBattleVisible(false);
  mainMenu_->setVersionText(QStringLiteral("Pure Native Campaign"));
  stack_->addWidget(mainMenu_);

  statusBar()->setStyleSheet(QStringLiteral(
      "QStatusBar { background:#14100c; color:#e6d5b2; border-top:1px solid #5c482a; font-size:11px; }"
      "QStatusBar::item { border:none; }"
      "QStatusBar QPushButton { background:#231b13; color:#f2e2be; border:1px solid #7d6236;"
      " border-radius:3px; padding:2px 8px; font-size:11px; font-weight:600; }"
      "QStatusBar QPushButton:hover { background:#352719; border-color:#c8a45c; }"
      "QStatusBar QPushButton:checked { background:#3a2c18; color:#fff2cc; border-color:#d8b464; }"
      "QStatusBar QPushButton:disabled { color:#7a6f5e; background:#19140f; border-color:#3a3022; }"));

  quickSaveButton_ = new QPushButton(QStringLiteral("Save Campaign"), this);
  quickSaveButton_->setObjectName(QStringLiteral("campaignQuickSave"));
  quickSaveButton_->setFocusPolicy(Qt::NoFocus);
  quickSaveButton_->setVisible(false);
  statusBar()->addPermanentWidget(quickSaveButton_);
  connect(quickSaveButton_, &QPushButton::clicked, this, [this] {
    QString err;
    if (!openSaveGame(&err))
      statusBar()->showMessage(QStringLiteral("Save screen failed: %1").arg(err));
  });

  tutorialButton_ = new QPushButton(QStringLiteral("Tutorial"), this);
  tutorialButton_->setObjectName(QStringLiteral("campaignTutorialButton"));
  tutorialButton_->setFocusPolicy(Qt::NoFocus);
  tutorialButton_->setToolTip(
      QStringLiteral("Play the interactive Celtic Region 9 Tutorial with Hermes."));
  statusBar()->addPermanentWidget(tutorialButton_);
  connect(tutorialButton_, &QPushButton::clicked, this, [this] {
    QString err;
    if (!launchTutorial(&err))
      statusBar()->showMessage(QStringLiteral("Tutorial launch failed: %1").arg(err));
  });

  saveLibraryButton_ = new QPushButton(QStringLiteral("Save Library"), this);
  saveLibraryButton_->setObjectName(QStringLiteral("campaignSaveLibraryButton"));
  saveLibraryButton_->setFocusPolicy(Qt::NoFocus);
  saveLibraryButton_->setToolTip(
      QStringLiteral("Inspect, open, rename, export, or delete campaigns, autosaves, checkpoints, and replays."));
  statusBar()->addPermanentWidget(saveLibraryButton_);
  connect(saveLibraryButton_, &QPushButton::clicked, this, [this] {
    QString err;
    if (!openSaveLibrary(&err))
      statusBar()->showMessage(QStringLiteral("Save library failed: %1").arg(err));
  });

  replaysButton_ = new QPushButton(QStringLiteral("Replays"), this);
  replaysButton_->setObjectName(QStringLiteral("campaignReplaysButton"));
  replaysButton_->setFocusPolicy(Qt::NoFocus);
  replaysButton_->setToolTip(QStringLiteral("Browse and watch saved MNMREP01 battle replays (.mnr)."));
  statusBar()->addPermanentWidget(replaysButton_);
  connect(replaysButton_, &QPushButton::clicked, this, [this] {
    QString err;
    if (!openReplayBrowser(&err))
      statusBar()->showMessage(QStringLiteral("Replay browser failed: %1").arg(err));
  });

  musicToggleButton_ = new QPushButton(options_.enableAudio ? QStringLiteral("Music On")
                                                            : QStringLiteral("Music Off"),
                                       this);
  musicToggleButton_->setObjectName(QStringLiteral("campaignMusicToggle"));
  musicToggleButton_->setCheckable(true);
  musicToggleButton_->setChecked(options_.enableAudio);
  musicToggleButton_->setFocusPolicy(Qt::NoFocus);
  musicToggleButton_->setToolTip(QStringLiteral("Toggle pure-native campaign music."));
  statusBar()->addPermanentWidget(musicToggleButton_);
  connect(musicToggleButton_, &QPushButton::toggled, this, [this](bool enabled) {
    if (music_)
      music_->setMuted(!enabled);
    musicToggleButton_->setText(enabled ? QStringLiteral("Music On")
                                        : QStringLiteral("Music Off"));
  });

  connect(mainMenu_, &MainMenuWidget::actionRequested, this,
          [this](MainMenuWidget::Action action) {
            playUiSfx(UiSfx::Click);
            QString err;
            switch (action) {
            case MainMenuWidget::Action::NewGame:
              if (!startNewCampaign(&err))
                statusBar()->showMessage(QStringLiteral("Campaign start failed: %1").arg(err));
              break;
            case MainMenuWidget::Action::LoadGame:
              if (!openLoadGame(&err))
                statusBar()->showMessage(QStringLiteral("Load Game failed: %1").arg(err));
              break;
            case MainMenuWidget::Action::QuickBattle:
              if (!openQuickBattleMenu(&err))
                statusBar()->showMessage(QStringLiteral("Quick Battle menu failed: %1").arg(err));
              break;
            case MainMenuWidget::Action::Preferences:
              auxiliaryReturnScreen_ = Screen::MainMenu;
              if (!openPreferences(&err))
                statusBar()->showMessage(QStringLiteral("Preferences failed: %1").arg(err));
              break;
            case MainMenuWidget::Action::Quit:
              requestConfirm(QStringLiteral("Are you sure you want to quit?"),
                             QStringLiteral("Yes"), QStringLiteral("No"), [this] { close(); });
              break;
            case MainMenuWidget::Action::CommandLineBattle:
              break;
            }
          });

  confirmModal_ = new NativeConfirmModal(this);
  connect(confirmModal_, &NativeConfirmModal::answerRequested, this,
          [this](std::uint32_t answer, std::uint32_t seq) {
            if (seq != confirmModalSeq_)
              return;
            playUiSfx(UiSfx::Click);
            auto onYes = std::move(pendingConfirmYes_);
            auto onNo = std::move(pendingConfirmNo_);
            pendingConfirmYes_ = {};
            pendingConfirmNo_ = {};
            confirmModal_->clearModal();
            if (answer == 0u) {
              if (onYes)
                onYes();
            } else if (onNo) {
              onNo();
            }
          });

  if (qApp)
    qApp->installEventFilter(this);
}

PureNativeCampaignWindow::~PureNativeCampaignWindow() {
  if (qApp)
    qApp->removeEventFilter(this);
  stopActiveCutscene();
  if (music_)
    music_->stop();
  if (uiAudio_)
    uiAudio_->stop();
  teardownActiveBattle();
  teardownMultiplayerSession();
}

void PureNativeCampaignWindow::resizeEvent(QResizeEvent *event) {
  QMainWindow::resizeEvent(event);
  if (realmTutorialCard_ && realmViewer_ && realmTutorialIndex_ >= 0 &&
      realmTutorialIndex_ < realmTutorialDialogs_.size()) {
    showRealmTutorialCardAt(realmTutorialIndex_);
  }
}

bool PureNativeCampaignWindow::eventFilter(QObject *watched, QEvent *event) {
  if (event && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress ||
                event->type() == QEvent::KeyRelease)) {
    if (const auto *w = qobject_cast<const QWidget *>(watched); w && w->window() == this) {
      const auto *ke = static_cast<const QKeyEvent *>(event);
      if (ke->key() == Qt::Key_F9 && ke->modifiers() == Qt::NoModifier) {
        if (event->type() == QEvent::KeyPress && !ke->isAutoRepeat())
          toggleFullscreen();
        event->accept();
        return true;
      }
    }
  }
  const bool tutorialOpen = realmTutorialCard_ && realmTutorialIndex_ >= 0 &&
                            realmTutorialIndex_ < realmTutorialDialogs_.size();
  if (watched == realmViewer_ && event && event->type() == QEvent::Resize && tutorialOpen) {
    showRealmTutorialCardAt(realmTutorialIndex_);
  }
  if (tutorialOpen && event && event->type() == QEvent::KeyPress &&
      (watched == realmViewer_ || watched == realmTutorialCard_)) {
    auto *ke = static_cast<QKeyEvent *>(event);
    if (ke->isAutoRepeat())
      return true;
    const int key = ke->key();
    if (key == Qt::Key_Space || key == Qt::Key_Return || key == Qt::Key_Enter) {
      playUiSfx(UiSfx::PageTurn);
      if (realmTutorialIndex_ + 1 < realmTutorialDialogs_.size())
        showRealmTutorialCardAt(realmTutorialIndex_ + 1);
      else
        dismissRealmTutorial(true);
      return true;
    }
    if (key == Qt::Key_Escape) {
      playUiSfx(UiSfx::Click);
      dismissRealmTutorial(true);
      return true;
    }
    if (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up ||
        key == Qt::Key_Down || key == Qt::Key_Tab || key == Qt::Key_Backtab) {
      return true;
    }
  }
  return QMainWindow::eventFilter(watched, event);
}

void PureNativeCampaignWindow::playUiSfx(UiSfx cue) {
  if (!uiAudio_ || screen_ == Screen::Battle)
    return;
  switch (cue) {
  case UiSfx::Click:
    uiAudio_->playClick();
    break;
  case UiSfx::RegionSelect:
    uiAudio_->playRegionSelect();
    break;
  case UiSfx::InterfaceEnter:
    uiAudio_->playInterfaceEnter();
    break;
  case UiSfx::PageTurn:
    uiAudio_->playPageTurn();
    break;
  case UiSfx::Blocked:
    uiAudio_->playBlocked();
    break;
  }
}

bool PureNativeCampaignWindow::loadAssets(QString *error) {
  if (!mainMenu_->loadAssets(assetsRootQt_, error))
    return false;
  if (confirmModal_)
    confirmModal_->loadAssets(assetsRootQt_);
  uiConfig_.reset();
  if (auto storeRes = mnm::assets::AssetStore::create(options_.assetsRoot);
      std::holds_alternative<mnm::assets::AssetStore>(storeRes)) {
    if (auto bundleRes =
            mnm::assets::loadUiConfigBundle(std::get<mnm::assets::AssetStore>(storeRes));
        std::holds_alternative<mnm::assets::UiConfigBundle>(bundleRes)) {
      uiConfig_ = std::move(std::get<mnm::assets::UiConfigBundle>(bundleRes));
    }
  }
  try {
    regions_ = mnm::shell::discoverCampaignRegions(options_.assetsRoot);
    realmTutorialDialogs_ = mnm::ui::loadRealmTutorialDialogs(assetsRootQt_);
    pe32ManaRules_ = mnm::shell::loadPe32ManaSystemRulesFromAssets(options_.assetsRoot);
    state_ = mnm::shell::createNewPureNativeCampaign(regions_, pe32ManaRules_);
    quickBattleMaps_ = mnm::shell::catalogQuickBattleMaps(options_.assetsRoot);
    quickBattleWizardNames_ = mnm::shell::loadQuickBattleWizardNames(options_.assetsRoot);
    quickBattleConfig_ = mnm::shell::createDefaultQuickBattleConfig(
        quickBattleMaps_, quickBattleWizardNames_,
        uiConfig_ ? &uiConfig_->quickBattle.singlePlayer : nullptr);
    (void)mnm::shell::loadQuickBattleConfig(options_.saveDir, quickBattleMaps_,
                                            quickBattleWizardNames_, quickBattleConfig_);
    if (!mnm::shell::isLegacyQuickBattleMode(quickBattleConfig_.modMode))
      lastRealmQuickBattleMapId_ = quickBattleConfig_.mapId;
  } catch (const std::exception &e) {
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }
  loadSavedPreferences();
  QString adapterErr;
  grimoireAdapter_.load(options_.assetsRoot, &adapterErr, nativeOptions_.sp1Balance);
  if (options_.enableAudio) {
    music_ = std::make_unique<mnm::shell::PureNativeMusicHost>(this);
    music_->setMasterVolumeAttenuation(preferences_.musicLevel);
    music_->start(options_.assetsRoot, {}, options_.silentAudio || options_.smokeTest);
    music_->setMuted(musicToggleButton_ && !musicToggleButton_->isChecked());

    uiAudio_ = std::make_unique<PureNativeUiAudio>(this);
    uiAudio_->setMasterVolume(preferences_.soundLevel);
    uiAudio_->setUiChannelVolume(nativeOptions_.uiLevel);
    uiAudio_->start(options_.assetsRoot, options_.silentAudio || options_.smokeTest);
  }
  applyCurrentPreferences();
  if (options_.startTutorial) {
    return launchTutorial(error);
  }
  if (options_.enableCutscenes && !options_.smokeTest) {
    if (playIntroCutscene([this] { showMainMenu(); }))
      return true;
  }
  showMainMenu();
  return true;
}

void PureNativeCampaignWindow::loadSavedPreferences() {
  const auto path = options_.saveDir / "preferences.json";
  std::error_code ec;
  const auto st = std::filesystem::symlink_status(path, ec);
  if (ec || !std::filesystem::exists(st) || std::filesystem::is_symlink(st) ||
      !std::filesystem::is_regular_file(st)) {
    return;
  }
  constexpr std::uintmax_t kMaxPrefsBytes = 256u * 1024u;
  const auto sz = std::filesystem::file_size(path, ec);
  if (ec || sz == 0u || sz > kMaxPrefsBytes)
    return;
  QFile file(QString::fromStdString(path.string()));
  if (!file.open(QIODevice::ReadOnly))
    return;
  const QByteArray payload = file.read(static_cast<qint64>(kMaxPrefsBytes) + 1);
  if (payload.size() > static_cast<qint64>(kMaxPrefsBytes))
    return;
  const auto doc = QJsonDocument::fromJson(payload);
  if (!doc.isObject())
    return;
  const auto obj = doc.object();
  PreferencesWidget::Settings loaded = preferences_;
  if (obj.contains(QStringLiteral("musicLevel")))
    loaded.musicLevel = std::clamp(obj.value(QStringLiteral("musicLevel")).toInt(loaded.musicLevel), -5000, 0);
  if (obj.contains(QStringLiteral("soundLevel")))
    loaded.soundLevel = std::clamp(obj.value(QStringLiteral("soundLevel")).toInt(loaded.soundLevel), -5000, 0);
  if (obj.contains(QStringLiteral("resolution")))
    loaded.resolution = PreferencesWidget::Resolution(
        std::clamp(obj.value(QStringLiteral("resolution")).toInt(0), 0, 1));
  if (obj.contains(QStringLiteral("animation")))
    loaded.animation = PreferencesWidget::Animation(
        std::clamp(obj.value(QStringLiteral("animation")).toInt(0), 0, 1));
  if (obj.contains(QStringLiteral("dialogueSpeed")))
    loaded.dialogueSpeed = PreferencesWidget::Speed(
        std::clamp(obj.value(QStringLiteral("dialogueSpeed")).toInt(1), 0, 2));
  if (obj.contains(QStringLiteral("gameSpeed")))
    loaded.gameSpeed = PreferencesWidget::Speed(
        std::clamp(obj.value(QStringLiteral("gameSpeed")).toInt(1), 0, 2));
  if (obj.contains(QStringLiteral("borderPicture")))
    loaded.borderPicture = obj.value(QStringLiteral("borderPicture")).toBool(true);
  creatureTitlesVisible_ = obj.value(QStringLiteral("creatureTitles")).toBool(true);
  if (!options_.scalingExplicit && obj.contains(QStringLiteral("scaling")))
    nativeOptions_.scaling = PreferencesWidget::Scaling(
        std::clamp(obj.value(QStringLiteral("scaling")).toInt(int(nativeOptions_.scaling)), 0, 2));
  if (!options_.fullscreenExplicit && obj.contains(QStringLiteral("fullscreen")))
    nativeOptions_.fullscreen = obj.value(QStringLiteral("fullscreen")).toBool(nativeOptions_.fullscreen);
  if (obj.contains(QStringLiteral("difficulty")))
    nativeOptions_.difficulty =
        std::clamp(obj.value(QStringLiteral("difficulty")).toInt(nativeOptions_.difficulty), 0, 3);
  if (obj.contains(QStringLiteral("uiLevel")))
    nativeOptions_.uiLevel =
        std::clamp(obj.value(QStringLiteral("uiLevel")).toInt(nativeOptions_.uiLevel), -5000, 0);
  if (obj.contains(QStringLiteral("spellsLevel")))
    nativeOptions_.spellsLevel =
        std::clamp(obj.value(QStringLiteral("spellsLevel")).toInt(nativeOptions_.spellsLevel), -5000, 0);
  if (obj.contains(QStringLiteral("creaturesLevel")))
    nativeOptions_.creaturesLevel =
        std::clamp(obj.value(QStringLiteral("creaturesLevel")).toInt(nativeOptions_.creaturesLevel), -5000, 0);
  if (obj.contains(QStringLiteral("ambientLevel")))
    nativeOptions_.ambientLevel =
        std::clamp(obj.value(QStringLiteral("ambientLevel")).toInt(nativeOptions_.ambientLevel), -5000, 0);
  if (obj.contains(QStringLiteral("frameRateLimit"))) {
    const int fps = obj.value(QStringLiteral("frameRateLimit")).toInt(nativeOptions_.frameRateLimit);
    nativeOptions_.frameRateLimit = (fps == 30 || fps == 60 || fps == 120) ? fps : 0;
  }
  if (obj.contains(QStringLiteral("edgeScrolling")))
    nativeOptions_.edgeScrolling =
        obj.value(QStringLiteral("edgeScrolling")).toBool(nativeOptions_.edgeScrolling);
  if (obj.contains(QStringLiteral("showPerformanceHud")))
    nativeOptions_.showPerformanceHud =
        obj.value(QStringLiteral("showPerformanceHud")).toBool(nativeOptions_.showPerformanceHud);
  if (obj.contains(QStringLiteral("sp1Balance")))
    nativeOptions_.sp1Balance =
        obj.value(QStringLiteral("sp1Balance")).toBool(nativeOptions_.sp1Balance);
  preferences_ = loaded;
  options_.scaling = GlViewport::Scaling(std::clamp(int(nativeOptions_.scaling), 0, 2));
  options_.fullscreen = nativeOptions_.fullscreen;
  state_.defaultDifficulty = nativeOptions_.difficulty;
}

void PureNativeCampaignWindow::savePreferences() const {
  std::error_code ec;
  std::filesystem::create_directories(options_.saveDir, ec);
  QJsonObject obj;
  obj[QStringLiteral("schema")] = 1;
  obj[QStringLiteral("musicLevel")] = preferences_.musicLevel;
  obj[QStringLiteral("soundLevel")] = preferences_.soundLevel;
  obj[QStringLiteral("resolution")] = int(preferences_.resolution);
  obj[QStringLiteral("animation")] = int(preferences_.animation);
  obj[QStringLiteral("dialogueSpeed")] = int(preferences_.dialogueSpeed);
  obj[QStringLiteral("gameSpeed")] = int(preferences_.gameSpeed);
  obj[QStringLiteral("borderPicture")] = preferences_.borderPicture;
  obj[QStringLiteral("creatureTitles")] = creatureTitlesVisible_;
  obj[QStringLiteral("scaling")] = int(nativeOptions_.scaling);
  obj[QStringLiteral("fullscreen")] = nativeOptions_.fullscreen;
  obj[QStringLiteral("difficulty")] = std::clamp(nativeOptions_.difficulty, 0, 3);
  obj[QStringLiteral("uiLevel")] = std::clamp(nativeOptions_.uiLevel, -5000, 0);
  obj[QStringLiteral("spellsLevel")] = std::clamp(nativeOptions_.spellsLevel, -5000, 0);
  obj[QStringLiteral("creaturesLevel")] = std::clamp(nativeOptions_.creaturesLevel, -5000, 0);
  obj[QStringLiteral("ambientLevel")] = std::clamp(nativeOptions_.ambientLevel, -5000, 0);
  obj[QStringLiteral("frameRateLimit")] =
      (nativeOptions_.frameRateLimit == 30 || nativeOptions_.frameRateLimit == 60 ||
       nativeOptions_.frameRateLimit == 120)
          ? nativeOptions_.frameRateLimit
          : 0;
  obj[QStringLiteral("edgeScrolling")] = nativeOptions_.edgeScrolling;
  obj[QStringLiteral("showPerformanceHud")] = nativeOptions_.showPerformanceHud;
  obj[QStringLiteral("sp1Balance")] = nativeOptions_.sp1Balance;
  const auto path = options_.saveDir / "preferences.json";
  const auto existingSt = std::filesystem::symlink_status(path, ec);
  if (!ec && std::filesystem::is_symlink(existingSt))
    return;
  QSaveFile out(QString::fromStdString(path.string()));
  if (out.open(QIODevice::WriteOnly)) {
    out.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    out.commit();
  }
}

void PureNativeCampaignWindow::applyCurrentPreferences() {
  options_.scaling = GlViewport::Scaling(std::clamp(int(nativeOptions_.scaling), 0, 2));
  options_.fullscreen = nativeOptions_.fullscreen;
  state_.defaultDifficulty = std::clamp(nativeOptions_.difficulty, 0, 3);
  if (grimoireAdapter_.loaded() && grimoireAdapter_.sp1Balance() != nativeOptions_.sp1Balance) {
    QString adapterErr;
    grimoireAdapter_.load(options_.assetsRoot, &adapterErr, nativeOptions_.sp1Balance);
  }
  if (music_)
    music_->setMasterVolumeAttenuation(preferences_.musicLevel);
  if (uiAudio_) {
    uiAudio_->setMasterVolume(preferences_.soundLevel);
    uiAudio_->setUiChannelVolume(nativeOptions_.uiLevel);
  }
  if (realmViewer_) {
    realmViewer_->setSmoothScaling(nativeOptions_.scaling == PreferencesWidget::Scaling::Smooth);
  }
  if (battle_) {
    applyEmbeddedPureNativeBattlePreferences(battle_, preferences_, creatureTitlesVisible_);
    applyEmbeddedPureNativeBattleNativeOptions(battle_, nativeOptions_);
    setEmbeddedPureNativeBattleScaling(battle_, options_.scaling);
  }
  if (isVisible()) {
    if (options_.fullscreen) {
      if (!isFullScreen())
        showFullScreen();
    } else if (isFullScreen()) {
      setWindowState(windowState() & ~Qt::WindowFullScreen);
      showNormal();
    }
  } else {
    if (options_.fullscreen)
      setWindowState(windowState() | Qt::WindowFullScreen);
    else
      setWindowState(windowState() & ~Qt::WindowFullScreen);
  }
}

void PureNativeCampaignWindow::toggleFullscreen() {
  nativeOptions_.fullscreen = !nativeOptions_.fullscreen;
  savePreferences();
  applyCurrentPreferences();
  if (preferencesWidget_ && screen_ == Screen::Preferences)
    preferencesWidget_->setNativeOptions(nativeOptions_);
}

void PureNativeCampaignWindow::setCampaignMusicMuted(bool muted) {
  if (music_)
    music_->setMuted(muted);
  if (musicToggleButton_) {
    QSignalBlocker block(musicToggleButton_);
    musicToggleButton_->setChecked(!muted);
    musicToggleButton_->setText(muted ? QStringLiteral("Music Off")
                                      : QStringLiteral("Music On"));
  }
}

const mnm::shell::CampaignRegionRecord *PureNativeCampaignWindow::findRegion(
    const QString &regionId) const {
  for (int r = 0; r < 3; ++r) {
    for (const auto &rec : regions_[std::size_t(r)]) {
      if (rec.id == regionId)
        return &rec;
    }
  }
  return nullptr;
}

void PureNativeCampaignWindow::setActiveScreen(Screen screen, QWidget *widget, const QString &title) {
  screen_ = screen;
  stack_->setCurrentWidget(widget);
  setWindowTitle(title);
  updateStatusChrome();
}

void PureNativeCampaignWindow::updateStatusChrome() {
  const bool battleOpen = (battle_ != nullptr);
  const bool inMpLobby = (screen_ == Screen::MultiplayerLobby);
  const bool showSaveBtn = (screen_ == Screen::RealmViewer || screen_ == Screen::RegionEntry);
  if (quickSaveButton_)
    quickSaveButton_->setVisible(showSaveBtn);
  if (tutorialButton_) {
    tutorialButton_->setVisible(!battleOpen && !inMpLobby && screen_ != Screen::Battle &&
                                screen_ != Screen::Cutscene);
    tutorialButton_->setText(state_.tutorialCompleted ? QStringLiteral("Tutorial (Done)")
                                                      : QStringLiteral("Tutorial"));
  }
  if (saveLibraryButton_)
    saveLibraryButton_->setVisible(!battleOpen && !inMpLobby && screen_ != Screen::SaveLibrary &&
                                   screen_ != Screen::Battle && screen_ != Screen::Cutscene);
  if (replaysButton_)
    replaysButton_->setVisible(!battleOpen && !inMpLobby && screen_ != Screen::Replays &&
                               screen_ != Screen::Battle && screen_ != Screen::Cutscene);
  if (mpLobbyBar_) {
    mpLobbyBar_->setVisible(inMpLobby);
    if (mpLobbyAiLabel_)
      mpLobbyAiLabel_->setVisible(inMpLobby && mpIsHost_);
    if (mpLobbyAiSpin_)
      mpLobbyAiSpin_->setVisible(inMpLobby && mpIsHost_);
    if (mpLobbyTeamLabel_)
      mpLobbyTeamLabel_->setVisible(inMpLobby && mpIsHost_);
    if (mpLobbyTeamCombo_)
      mpLobbyTeamCombo_->setVisible(inMpLobby && mpIsHost_);
    if (mpLobbyMuteSpecCheck_)
      mpLobbyMuteSpecCheck_->setVisible(inMpLobby && mpIsHost_);
  }
  if (screen_ == Screen::Battle || screen_ == Screen::Cutscene) {
    statusBar()->setVisible(false);
  } else {
    statusBar()->setVisible(true);
  }
}

void PureNativeCampaignWindow::requestConfirm(const QString &prompt, const QString &yesLabel,
                                              const QString &noLabel,
                                              std::function<void()> onYes,
                                              std::function<void()> onNo) {
  if (!confirmModal_)
    return;
  pendingConfirmYes_ = std::move(onYes);
  pendingConfirmNo_ = std::move(onNo);
  HudConfirmModalSnapshot modal;
  modal.active = true;
  modal.sequence = ++confirmModalSeq_;
  modal.buttonCount = noLabel.isEmpty() ? 1u : 2u;
  modal.prompt = prompt.isEmpty() ? confirmModal_->defaultConfirmPrompt() : prompt;
  modal.button0 = yesLabel.isEmpty() ? confirmModal_->defaultYesLabel() : yesLabel;
  modal.button1 = noLabel;
  confirmModal_->applyModal(modal);
}

void PureNativeCampaignWindow::confirmLeaveActiveBattle(const QString &prompt,
                                                        std::function<void()> onYes) {
  const bool wasRunning = battle_ && isEmbeddedPureNativeBattleRunning(battle_);
  if (battle_) {
    pauseEmbeddedPureNativeBattle(battle_);
    setEmbeddedPureNativeBattleInputSuspended(battle_, true);
  }
  requestConfirm(
      prompt, QStringLiteral("Yes"), QStringLiteral("No"), std::move(onYes), [this, wasRunning] {
        if (battle_ && screen_ == Screen::Battle) {
          setEmbeddedPureNativeBattleInputSuspended(battle_, false);
          if (wasRunning)
            resumeEmbeddedPureNativeBattle(battle_);
        }
      });
}

void PureNativeCampaignWindow::performSaveCampaign(const QString &targetName) {
  QString savedId, err;
  if (!mnm::shell::savePureNativeCampaign(options_.saveDir, targetName, state_, &savedId, &err)) {
    playUiSfx(UiSfx::Blocked);
    statusBar()->showMessage(QStringLiteral("Save failed: %1").arg(err));
    return;
  }
  bool checkpointSaved = false;
  QString cpErr;
  if (battle_ != nullptr && !isEmbeddedPureNativeBattleReplayMode(battle_) &&
      isEmbeddedPureNativeBattleReady(battle_)) {
    checkpointSaved = quickSaveEmbeddedPureNativeBattle(battle_, &cpErr);
  }
  playUiSfx(UiSfx::RegionSelect);
  returnFromAuxiliary();
  if (checkpointSaved) {
    statusBar()->showMessage(
        QStringLiteral("Saved campaign '%1' and mid-battle checkpoint cleanly.").arg(savedId));
  } else {
    statusBar()->showMessage(QStringLiteral("Saved campaign '%1' cleanly.").arg(savedId));
  }
}

void PureNativeCampaignWindow::showMainMenu() {
  stopActiveCutscene();
  teardownActiveBattle();
  teardownMultiplayerSession();
  if (music_)
    music_->enterMainMenu(0);
  auxiliaryReturnScreen_ = Screen::MainMenu;
  setActiveScreen(Screen::MainMenu, mainMenu_,
                  QStringLiteral("Magic & Mayhem • Pure Native Campaign"));
  statusBar()->showMessage(
      QStringLiteral("Pure Native Campaign — zero Wine. Select New Game, Load Game, or Quick Battle."));
}

bool PureNativeCampaignWindow::startNewCampaign(QString *error) {
  stopActiveCutscene();
  teardownActiveBattle();
  pendingRealmCutscene_.reset();
  lastBattleRegionId_.reset();
  state_ = mnm::shell::createNewPureNativeCampaign(regions_, pe32ManaRules_);
  state_.defaultDifficulty = std::clamp(nativeOptions_.difficulty, 0, 3);
  if (options_.enableCutscenes && !options_.smokeTest) {
    if (playRealmCutscene(0, [this] {
          QString err;
          openRealmViewer(&err);
        })) {
      return true;
    }
  }
  return openRealmViewer(error);
}

bool PureNativeCampaignWindow::openPreferences(QString *error) {
  if (!preferencesWidget_) {
    preferencesWidget_ = new PreferencesWidget(stack_);
    preferencesWidget_->setNativeOptionsVisible(true);
    stack_->addWidget(preferencesWidget_);
    connect(preferencesWidget_, &PreferencesWidget::audioLevelChanged, this,
            [this](int channel, int value) {
              if (channel == 0 && music_)
                music_->setMasterVolumeAttenuation(value);
              if (channel == 1 && uiAudio_) {
                uiAudio_->setMasterVolume(value);
                playUiSfx(UiSfx::Click);
              }
              if (battle_)
                previewEmbeddedPureNativeBattleAudio(battle_, channel, value);
            });
    connect(preferencesWidget_, &PreferencesWidget::channelLevelChanged, this,
            [this](int channel, int value) {
              if (channel == 0 && uiAudio_) {
                uiAudio_->setUiChannelVolume(value);
                playUiSfx(UiSfx::Click);
              }
              if (battle_)
                previewEmbeddedPureNativeBattleChannelAudio(battle_, channel, value);
            });
    connect(preferencesWidget_, &PreferencesWidget::settingsApplied, this,
            [this](const PreferencesWidget::Settings &settings) {
              playUiSfx(UiSfx::Click);
              preferences_ = settings;
              creatureTitlesVisible_ = preferencesWidget_->creatureTitlesVisible();
              nativeOptions_ = preferencesWidget_->nativeOptions();
              savePreferences();
              applyCurrentPreferences();
              returnFromAuxiliary();
              statusBar()->showMessage(QStringLiteral("Saved pure-native preferences."));
            });
    connect(preferencesWidget_, &PreferencesWidget::cancelled, this, [this] {
      playUiSfx(UiSfx::Click);
      applyCurrentPreferences();
      returnFromAuxiliary();
    });
  }
  if (!preferencesWidget_->loadAssets(assetsRootQt_, error))
    return false;
  if (!preferencesWidget_->setSettings(preferences_, error))
    return false;
  preferencesWidget_->setCreatureTitlesVisible(creatureTitlesVisible_);
  preferencesWidget_->setNativeOptions(nativeOptions_);
  setActiveScreen(Screen::Preferences, preferencesWidget_,
                  QStringLiteral("Magic & Mayhem • Preferences"));
  preferencesWidget_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("Adjust Music/SFX levels, Scaling, Fullscreen, and Campaign Difficulty, then press OK to save."));
  return true;
}

bool PureNativeCampaignWindow::openMiniMenu(QString *error) {
  const bool inBattle = (battle_ != nullptr);
  if (!inBattle && !realmViewer_) {
    if (error)
      *error = QStringLiteral("No active battle or campaign map for Mini Menu");
    return false;
  }
  if (!miniMenu_) {
    miniMenu_ = new MiniMenuWidget(stack_);
    stack_->addWidget(miniMenu_);
    connect(miniMenu_, &MiniMenuWidget::actionRequested, this,
            [this](MiniMenuWidget::Action act) {
              playUiSfx(UiSfx::Click);
              QString err;
              switch (act) {
              case MiniMenuWidget::Action::Cancel:
                if (battle_) {
                  resumeActiveBattle();
                } else {
                  openRealmViewer(&err);
                }
                break;
              case MiniMenuWidget::Action::Preferences:
                auxiliaryReturnScreen_ = Screen::MiniMenu;
                if (!openPreferences(&err))
                  statusBar()->showMessage(QStringLiteral("Preferences failed: %1").arg(err));
                break;
              case MiniMenuWidget::Action::SaveGame:
                if (!openSaveGame(&err))
                  statusBar()->showMessage(QStringLiteral("Save Game failed: %1").arg(err));
                break;
              case MiniMenuWidget::Action::LoadGame:
                if (!openLoadGame(&err))
                  statusBar()->showMessage(QStringLiteral("Load Game failed: %1").arg(err));
                break;
              case MiniMenuWidget::Action::RestartLevel:
                if (!battle_)
                  break;
                requestConfirm(
                    QStringLiteral("Restart this battle from tick 0?"), QStringLiteral("Yes"),
                    QStringLiteral("No"), [this] {
                      QString restartErr;
                      if (quickBattleActive_) {
                        launchQuickBattle(&restartErr);
                      } else if (tutorialActive_) {
                        launchTutorial(&restartErr);
                      } else if (activeBattleRegion_) {
                        const QString rid = activeBattleRegion_->id;
                        const int diff = activeBattleDifficulty_;
                        launchRegionBattle(rid, diff, &restartErr);
                      }
                      if (!restartErr.isEmpty())
                        statusBar()->showMessage(
                            QStringLiteral("Restart failed: %1").arg(restartErr));
                    });
                break;
              case MiniMenuWidget::Action::QuitBattle:
                if (quickBattleActive_) {
                  requestConfirm(
                      QStringLiteral("Abandon this Quick Battle and return to the Main Menu?"),
                      QStringLiteral("Yes"), QStringLiteral("No"), [this] { showMainMenu(); });
                } else if (battle_) {
                  requestConfirm(
                      QStringLiteral("Abandon this battle and return to the Realm Viewer?"),
                      QStringLiteral("Yes"), QStringLiteral("No"), [this] {
                        QString retErr;
                        openRealmViewer(&retErr);
                      });
                } else {
                  showMainMenu();
                }
                break;
              case MiniMenuWidget::Action::QuitGame:
                requestConfirm(QStringLiteral("Are you sure you want to quit?"),
                               QStringLiteral("Yes"), QStringLiteral("No"), [this] { close(); });
                break;
              }
            });
  }
  if (!miniMenu_->loadAssets(assetsRootQt_, error))
    return false;
  if (inBattle && screen_ == Screen::Battle) {
    battleWasRunningBeforeMenu_ = isEmbeddedPureNativeBattleRunning(battle_);
    pauseEmbeddedPureNativeBattle(battle_);
    setEmbeddedPureNativeBattleInputSuspended(battle_, true);
  }
  miniMenu_->setMode((inBattle && quickBattleActive_) ? MiniMenuWidget::Mode::Battle
                                                      : MiniMenuWidget::Mode::Campaign);
  miniMenu_->setRestartAvailable(inBattle, inBattle);
  setActiveScreen(Screen::MiniMenu, miniMenu_,
                  inBattle ? QStringLiteral("Magic & Mayhem • Battle Menu")
                           : QStringLiteral("Magic & Mayhem • Campaign Options"));
  statusBar()->showMessage(
      inBattle ? QStringLiteral("Battle Menu — Save, Load, Restart, adjust Preferences, or Cancel to resume.")
               : QStringLiteral("Campaign Menu — Load, Save, adjust Preferences, or Cancel to return."));
  miniMenu_->focusFirstAction();
  return true;
}

void PureNativeCampaignWindow::resumeActiveBattle() {
  if (!battle_) {
    showMainMenu();
    return;
  }
  const QString title =
      tutorialActive_
          ? QStringLiteral("Magic & Mayhem • Tutorial (Celtic Region 9)")
          : ((!quickBattleActive_ && activeBattleRegion_)
                 ? QStringLiteral("Magic & Mayhem • %1 (%2)")
                       .arg(activeBattleRegion_->name,
                            difficultyDisplayName(activeBattleDifficulty_))
                 : QStringLiteral("Magic & Mayhem • Pure Native Quick Battle"));
  setActiveScreen(Screen::Battle, battle_, title);
  setEmbeddedPureNativeBattleInputSuspended(battle_, false);
  if (battleWasRunningBeforeMenu_)
    resumeEmbeddedPureNativeBattle(battle_);
  battleWasRunningBeforeMenu_ = false;
}

void PureNativeCampaignWindow::returnFromAuxiliary() {
  if (auxiliaryReturnScreen_ == Screen::MainMenu) {
    showMainMenu();
    return;
  }
  if (auxiliaryReturnScreen_ == Screen::MiniMenu && miniMenu_) {
    setActiveScreen(Screen::MiniMenu, miniMenu_,
                    battle_ ? QStringLiteral("Magic & Mayhem • Battle Menu")
                            : QStringLiteral("Magic & Mayhem • Campaign Options"));
    miniMenu_->focusFirstAction();
    return;
  }
  if (auxiliaryReturnScreen_ == Screen::RegionEntry && regionEntry_) {
    setActiveScreen(Screen::RegionEntry, regionEntry_,
                    QStringLiteral("Magic & Mayhem • %1").arg(regionEntry_->region().name));
    regionEntry_->focusFirstControl();
    return;
  }
  refreshRealmViewerModel();
  if (realmViewer_) {
    if (music_)
      music_->enterRealmMap(150);
    setActiveScreen(Screen::RealmViewer, realmViewer_,
                    QStringLiteral("Magic & Mayhem • Realm Viewer"));
    updateRealmViewerTitleAndStatus();
    realmViewer_->focusFirstControl();
    return;
  }
  showMainMenu();
}

int runPureNativeCampaign(QApplication &app,
                          const QString &assetsRoot,
                          const QString &saveDir,
                          bool enableAudio,
                          bool fullscreen,
                          GlViewport::Scaling scaling,
                          bool smokeTest,
                          bool startTutorial,
                          bool fullscreenExplicit,
                          bool scalingExplicit) {
  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot.toStdString();
  opts.saveDir = saveDir.isEmpty() ? std::filesystem::path("working/pure-native-saves")
                                   : std::filesystem::path(saveDir.toStdString());
  opts.enableAudio = enableAudio;
  opts.silentAudio = smokeTest;
  opts.fullscreen = fullscreen;
  opts.fullscreenExplicit = fullscreenExplicit;
  opts.scaling = scaling;
  opts.scalingExplicit = scalingExplicit;
  opts.smokeTest = smokeTest;
  opts.enableCutscenes = !smokeTest && !startTutorial;
  opts.startTutorial = startTutorial;

  try {
    PureNativeCampaignWindow window(std::move(opts));
    QString err;
    if (!window.loadAssets(&err)) {
      std::fprintf(stderr, "Pure-native campaign asset error: %s\n", qPrintable(err));
      return 2;
    }
    if (window.options().fullscreen)
      window.showFullScreen();
    else
      window.show();
    if (smokeTest)
      QTimer::singleShot(150, &app, &QCoreApplication::quit);
    return app.exec();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "Pure-native campaign error: %s\n", error.what());
    return 2;
  }
}
