#pragma push_macro("slots")
#undef slots
#include "../../assets/asset_file.hpp"
#include "../native-encounter/campaign_mission.hpp"
#pragma pop_macro("slots")
#include "pure_native_campaign.hpp"
#include "pure_native_campaign_entry.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <utility>

namespace {

QString difficultyDisplayName(int diff) {
  switch (diff) {
  case 0: return QStringLiteral("Initiate");
  case 1: return QStringLiteral("Apprentice");
  case 2: return QStringLiteral("Adept");
  case 3: return QStringLiteral("Wizard");
  default: return QStringLiteral("Initiate");
  }
}

std::uint32_t deterministicRegionSeed(const mnm::shell::CampaignRegionRecord &region, int difficulty) {
  return std::uint32_t(100u + region.realmIndex * 100u + region.regionNumber * 7u + difficulty * 13u);
}

} // namespace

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
              if (!openQuickBattleSetup(&err))
                statusBar()->showMessage(QStringLiteral("Quick Battle setup failed: %1").arg(err));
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
}

PureNativeCampaignWindow::~PureNativeCampaignWindow() {
  stopActiveCutscene();
  if (music_)
    music_->stop();
  teardownActiveBattle();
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
    pe32ManaRules_ = mnm::shell::loadPe32ManaSystemRulesFromAssets(options_.assetsRoot);
    state_ = mnm::shell::createNewPureNativeCampaign(regions_, pe32ManaRules_);
    quickBattleMaps_ = mnm::shell::catalogQuickBattleMaps(options_.assetsRoot);
    quickBattleWizardNames_ = mnm::shell::loadQuickBattleWizardNames(options_.assetsRoot);
    quickBattleConfig_ = mnm::shell::createDefaultQuickBattleConfig(
        quickBattleMaps_, quickBattleWizardNames_,
        uiConfig_ ? &uiConfig_->quickBattle.singlePlayer : nullptr);
    if (!mnm::shell::isLegacyQuickBattleMode(quickBattleConfig_.modMode))
      lastRealmQuickBattleMapId_ = quickBattleConfig_.mapId;
  } catch (const std::exception &e) {
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }
  QString adapterErr;
  grimoireAdapter_.load(options_.assetsRoot, &adapterErr);
  loadSavedPreferences();
  applyCurrentPreferences();
  if (options_.enableAudio) {
    music_ = std::make_unique<mnm::shell::PureNativeMusicHost>(this);
    music_->setMasterVolumeAttenuation(preferences_.musicLevel);
    music_->start(options_.assetsRoot, {}, options_.silentAudio || options_.smokeTest);
    music_->setMuted(musicToggleButton_ && !musicToggleButton_->isChecked());
  }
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
  QFile file(QString::fromStdString(path.string()));
  if (!file.open(QIODevice::ReadOnly))
    return;
  const auto doc = QJsonDocument::fromJson(file.readAll());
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
  if (obj.contains(QStringLiteral("scaling")))
    nativeOptions_.scaling = PreferencesWidget::Scaling(
        std::clamp(obj.value(QStringLiteral("scaling")).toInt(int(nativeOptions_.scaling)), 0, 2));
  if (obj.contains(QStringLiteral("fullscreen")))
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
  const auto path = options_.saveDir / "preferences.json";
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
  if (music_)
    music_->setMasterVolumeAttenuation(preferences_.musicLevel);
  if (battle_) {
    applyEmbeddedPureNativeBattlePreferences(battle_, preferences_, creatureTitlesVisible_);
    applyEmbeddedPureNativeBattleNativeOptions(battle_, nativeOptions_);
    setEmbeddedPureNativeBattleScaling(battle_, options_.scaling);
  }
  if (isVisible()) {
    if (options_.fullscreen && !isFullScreen())
      showFullScreen();
    else if (!options_.fullscreen && isFullScreen())
      showNormal();
  } else {
    if (options_.fullscreen)
      setWindowState(windowState() | Qt::WindowFullScreen);
    else
      setWindowState(windowState() & ~Qt::WindowFullScreen);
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
  const bool showSaveBtn = (screen_ == Screen::RealmViewer || screen_ == Screen::RegionEntry);
  if (quickSaveButton_)
    quickSaveButton_->setVisible(showSaveBtn);
  if (tutorialButton_) {
    tutorialButton_->setVisible(screen_ != Screen::Battle && screen_ != Screen::Cutscene);
    tutorialButton_->setText(state_.tutorialCompleted ? QStringLiteral("Tutorial (Done)")
                                                      : QStringLiteral("Tutorial"));
  }
  if (saveLibraryButton_)
    saveLibraryButton_->setVisible(screen_ != Screen::SaveLibrary && screen_ != Screen::Battle &&
                                   screen_ != Screen::Cutscene);
  if (replaysButton_)
    replaysButton_->setVisible(screen_ != Screen::Replays && screen_ != Screen::Battle &&
                               screen_ != Screen::Cutscene);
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
    statusBar()->showMessage(QStringLiteral("Save failed: %1").arg(err));
    return;
  }
  returnFromAuxiliary();
  statusBar()->showMessage(QStringLiteral("Saved campaign '%1' cleanly.").arg(savedId));
}

void PureNativeCampaignWindow::showMainMenu() {
  stopActiveCutscene();
  teardownActiveBattle();
  if (music_)
    music_->enterMainMenu(0);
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

RealmViewerWidget::Campaign PureNativeCampaignWindow::buildRealmViewerModel() const {
  RealmViewerWidget::Campaign model;
  model.id = state_.campaignId;
  model.name = QStringLiteral("%1 • Lvl %2 • %3")
                   .arg(state_.wizardName)
                   .arg(state_.wizardLevel())
                   .arg(state_.wizardRating());
  model.realm = RealmViewerWidget::Realm(std::clamp(state_.activeRealm, 0, 2));
  model.selectedRegionIds = state_.selectedRegionIds;
  // Spellbox, Grimoire, Character, Options(Save), SpellResearch
  model.auxiliaryAvailable = {true, true, true, true, true};

  for (int r = 0; r < 3; ++r) {
    model.realmAvailable[std::size_t(r)] = state_.isRealmUnlocked(r);
    model.regionLimits[std::size_t(r)] = int(regions_[std::size_t(r)].size());
    for (const auto &rec : regions_[std::size_t(r)]) {
      RealmViewerWidget::Region uiReg;
      uiReg.id = rec.id;
      uiReg.name = rec.name;
      uiReg.artworkNumber = rec.regionNumber;
      uiReg.flagPosition = rec.flagPosition;
      const bool unlocked = state_.isRegionUnlocked(r, rec.regionNumber);
      const bool completed = state_.isRegionCompleted(rec.id);
      uiReg.available = unlocked;
      uiReg.completed = completed;
      uiReg.completionKnown = true;
      uiReg.replayAvailable = completed;
      uiReg.flagArtworkIndex = completed ? 1 : 0;
      uiReg.auxiliaryAvailable = {true, true, true};
      const auto progIt = state_.regionProgress.find(rec.id);
      if (progIt != state_.regionProgress.end() && progIt->second.victories > 0) {
        uiReg.result = RealmViewerWidget::Result{progIt->second.bestExperience,
                                                 progIt->second.highestDifficulty};
      }
      model.regions[std::size_t(r)].push_back(std::move(uiReg));
    }
  }
  return model;
}

void PureNativeCampaignWindow::refreshRealmViewerModel() {
  if (!realmViewer_)
    return;
  QString err;
  realmViewer_->setCampaign(buildRealmViewerModel(), &err);
}

bool PureNativeCampaignWindow::openRealmViewer(QString *error) {
  teardownActiveBattle();
  if (!realmViewer_) {
    realmViewer_ = new RealmViewerWidget(stack_);
    stack_->addWidget(realmViewer_);
    connect(realmViewer_, &RealmViewerWidget::cancelled, this,
            &PureNativeCampaignWindow::showMainMenu);
    connect(realmViewer_, &RealmViewerWidget::realmChanged, this,
            [this](RealmViewerWidget::Realm realm) { state_.activeRealm = int(realm); });
    connect(realmViewer_, &RealmViewerWidget::selectionChanged, this, [this](const QString &id) {
      if (state_.activeRealm >= 0 && state_.activeRealm <= 2)
        state_.selectedRegionIds[std::size_t(state_.activeRealm)] = id;
    });
    auto handleRegionOpen = [this](const RealmViewerWidget::Request &req) {
      QString err;
      if (!openRegionEntry(req.regionId, &err))
        statusBar()->showMessage(QStringLiteral("Region Entry failed: %1").arg(err));
    };
    connect(realmViewer_, &RealmViewerWidget::regionRequested, this, handleRegionOpen);
    connect(realmViewer_, &RealmViewerWidget::replayRequested, this, handleRegionOpen);
    connect(realmViewer_, &RealmViewerWidget::auxiliaryRequested, this,
            [this](RealmViewerWidget::AuxiliaryAction action) {
              auxiliaryReturnScreen_ = Screen::RealmViewer;
              QString err;
              bool ok = false;
              switch (action) {
              case RealmViewerWidget::AuxiliaryAction::Spellbox:
                ok = openSpellbox(&err);
                break;
              case RealmViewerWidget::AuxiliaryAction::Grimoire:
                ok = openGrimoire(&err);
                break;
              case RealmViewerWidget::AuxiliaryAction::Character:
                ok = openCharacterScreen(&err);
                break;
              case RealmViewerWidget::AuxiliaryAction::Options:
                ok = openSaveGame(&err);
                break;
              case RealmViewerWidget::AuxiliaryAction::SpellResearch:
                ok = openSpellResearch(&err);
                break;
              }
              if (!ok)
                statusBar()->showMessage(QStringLiteral("Screen failed: %1").arg(err));
            });
  }

  if (!realmViewer_->loadAssets(assetsRootQt_, error))
    return false;
  if (!realmViewer_->setCampaign(buildRealmViewerModel(), error))
    return false;

  if (music_)
    music_->enterRealmMap(150);
  setActiveScreen(Screen::RealmViewer, realmViewer_,
                  QStringLiteral("Magic & Mayhem • Realm Viewer"));
  realmViewer_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("%1 (%2) • %3 XP • %4 regions cleared — Select a region flag to enter battle.")
          .arg(state_.wizardName, state_.wizardRating())
          .arg(state_.experiencePoints)
          .arg(qulonglong(state_.completedRegionCount())));
  return true;
}

bool PureNativeCampaignWindow::openRegionEntry(const QString &regionId, QString *error) {
  const auto *rec = findRegion(regionId);
  if (!rec) {
    if (error)
      *error = QStringLiteral("Unknown campaign region: %1").arg(regionId);
    return false;
  }
  if (!state_.isRegionUnlocked(rec->realmIndex, rec->regionNumber)) {
    if (error)
      *error = QStringLiteral("Region %1 is locked until previous regions are cleared").arg(rec->name);
    return false;
  }

  if (!regionEntry_) {
    regionEntry_ = new RegionEntryWidget(stack_);
    stack_->addWidget(regionEntry_);
    connect(regionEntry_, &RegionEntryWidget::cancelled, this, [this] {
      const auto current = regionEntry_->region();
      state_.regionDifficulties[current.id] = int(current.difficulty);
      QString err;
      openRealmViewer(&err);
    });
    connect(regionEntry_, &RegionEntryWidget::difficultyChanged, this,
            [this](RegionEntryWidget::Difficulty diff) {
              state_.regionDifficulties[regionEntry_->region().id] = int(diff);
            });
    connect(regionEntry_, &RegionEntryWidget::enterRequested, this,
            [this](const RegionEntryWidget::Request &req) {
              QString err;
              if (!launchRegionBattle(req.regionId, int(req.difficulty), &err))
                statusBar()->showMessage(QStringLiteral("Battle launch failed: %1").arg(err));
            });
    connect(regionEntry_, &RegionEntryWidget::auxiliaryRequested, this,
            [this](RegionEntryWidget::AuxiliaryAction action) {
              auxiliaryReturnScreen_ = Screen::RegionEntry;
              QString err;
              bool ok = false;
              switch (action) {
              case RegionEntryWidget::AuxiliaryAction::Grimoire:
                ok = openGrimoire(&err);
                break;
              case RegionEntryWidget::AuxiliaryAction::Spellbox:
                ok = openSpellbox(&err);
                break;
              case RegionEntryWidget::AuxiliaryAction::Character:
                ok = openCharacterScreen(&err);
                break;
              }
              if (!ok)
                statusBar()->showMessage(QStringLiteral("Screen failed: %1").arg(err));
            });
  }

  RegionEntryWidget::Region uiRegion;
  uiRegion.id = rec->id;
  uiRegion.name = rec->name;
  uiRegion.artworkRealm = RegionEntryWidget::Realm(rec->realmIndex);
  uiRegion.artworkNumber = rec->regionNumber;
  const auto diffIt = state_.regionDifficulties.find(rec->id);
  uiRegion.difficulty = RegionEntryWidget::Difficulty(
      diffIt != state_.regionDifficulties.end() ? diffIt->second : state_.defaultDifficulty);
  uiRegion.enterAvailable = true;
  uiRegion.auxiliaryAvailable = {true, true, true};

  if (!regionEntry_->loadAssets(assetsRootQt_, uiRegion, error))
    return false;

  state_.activeRealm = rec->realmIndex;
  state_.selectedRegionIds[std::size_t(rec->realmIndex)] = rec->id;
  setActiveScreen(Screen::RegionEntry, regionEntry_,
                  QStringLiteral("Magic & Mayhem • %1").arg(rec->name));
  regionEntry_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("%1 • Scenario: %2 — Pick difficulty and press Enter to start pure-native battle.")
          .arg(rec->name, QString::fromStdString(rec->scenarioId)));
  return true;
}

void PureNativeCampaignWindow::teardownActiveBattle() {
  if (music_)
    music_->setDucked(false);
  if (battle_) {
    stack_->removeWidget(battle_);
    delete battle_;
    battle_ = nullptr;
  }
  activeBattleRegion_.reset();
  quickBattleActive_ = false;
  tutorialActive_ = false;
  replayViewerActive_ = false;
}

bool PureNativeCampaignWindow::launchTutorial(QString *error) {
  stopActiveCutscene();
  teardownActiveBattle();
  tutorialActive_ = true;
  quickBattleActive_ = false;
  replayViewerActive_ = false;

  PureNativeEmbeddedBattleSpec spec;
  spec.assetsRoot = options_.assetsRoot;
  spec.realmScenario = "Celtic/Forest/CFsec01";
  spec.mission.enabled = true;
  spec.mission.realm = "Celtic";
  spec.mission.regionId = 9;
  spec.mission.difficulty = 0;
  spec.powerPointsOnlyOverride = true;
  // Authentic Tutorial spellbox matching CelticScript9.CFG & _start.wzd:
  // Mandrake (3) + Law -> Brownie (1), Brimstone (1) + Neutral -> Fireball (71),
  // Holly (4) + Chaos -> Zombie (14).
  spec.summonRoster = {1u, 14u};
  spec.spellbox.enabled = true;
  spec.spellbox.startingMana = 50u;
  spec.spellbox.maxHealth = 200u;
  spec.spellbox.controlLimit = 15u;
  spec.spellbox.defaultCastWindup = 3u;
  spec.spellbox.talismans = {1u, 1u, 1u};
  spec.spellbox.grantIngredients = {1u, 3u, 4u};
  spec.spellbox.extraSpells = {71u};
  std::array<int, 63> tutorialSlots{};
  tutorialSlots.fill(-1);
  tutorialSlots[0] = 3;  // Law slot 0: Mandrake -> Summon Brownie (1)
  tutorialSlots[21] = 1; // Neutral slot 0: Brimstone -> Fireball (71)
  tutorialSlots[42] = 4; // Chaos slot 0: Holly -> Summon Zombie (14)
  spec.spellbox.talismanAssignments = tutorialSlots;
  spec.seed = 909u;
  spec.commander = true;
  spec.exitButtonText = QStringLiteral("Exit Tutorial");
  spec.enableAudio = options_.enableAudio;
  spec.silentAudio = options_.silentAudio;
  spec.scaling = options_.scaling;
  spec.initialPreferences = preferences_;
  spec.initialNativeOptions = nativeOptions_;
  spec.creatureTitlesVisible = creatureTitlesVisible_;
  // Leave spec.openingDialogue unset so CelticScript9.CFG [EVENT_1] drives Hermes's opening.
  spec.onOutcomeContinued = [this](bool victory, std::uint32_t ticksElapsed) {
    finishActiveBattle(victory, ticksElapsed);
  };
  spec.onExitRequested = [this] {
    confirmLeaveActiveBattle(QStringLiteral("Leave the Tutorial and return to the Realm Viewer?"),
                             [this] {
                               QString err;
                               if (!openRealmViewer(&err))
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

  try {
    battle_ = createEmbeddedPureNativeBattle(std::move(spec), stack_);
  } catch (const std::exception &e) {
    tutorialActive_ = false;
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }

  stack_->addWidget(battle_);
  if (music_)
    music_->enterBattleForLabel("Celtic/Tutorial", 150);

  setActiveScreen(Screen::Battle, battle_,
                  QStringLiteral("Magic & Mayhem • Tutorial (Celtic Region 9)"));
  return true;
}

bool PureNativeCampaignWindow::launchRegionBattle(const QString &regionId,
                                                  int difficulty,
                                                  QString *error) {
  const auto *rec = findRegion(regionId);
  if (!rec) {
    if (error)
      *error = QStringLiteral("Unknown campaign region: %1").arg(regionId);
    return false;
  }

  teardownActiveBattle();
  activeBattleRegion_ = *rec;
  activeBattleDifficulty_ = std::clamp(difficulty, 0, 3);
  quickBattleActive_ = false;
  state_.regionDifficulties[rec->id] = activeBattleDifficulty_;
  if (!options_.smokeTest)
    (void)mnm::shell::autosavePureNativeCampaign(options_.saveDir, state_, 3u);

  const auto loadout = state_.resolveBattleLoadout();
  static constexpr std::array<const char *, 3> kMissionRealmNames{"Celtic", "Greek", "Medieval"};
  PureNativeEmbeddedBattleSpec spec;
  spec.assetsRoot = options_.assetsRoot;
  spec.realmScenario = rec->scenarioId;
  spec.summonRoster = loadout.summonRoster;
  spec.powerPointsOnlyOverride = true;
  spec.spellbox.enabled = true;
  spec.spellbox.startingMana = loadout.startingMana;
  spec.spellbox.maxHealth = loadout.maxHealth;
  spec.spellbox.controlLimit = loadout.controlLimit;
  spec.spellbox.defaultCastWindup = 3;
  spec.spellbox.talismans = loadout.talismans;
  spec.spellbox.grantIngredients = loadout.grantIngredients;
  spec.spellbox.extraSpells = loadout.extraSpells;
  spec.spellbox.talismanAssignments = loadout.talismanAssignments;
  if (rec->realmIndex >= 0 && rec->realmIndex < 3 && rec->regionNumber >= 1) {
    spec.mission.enabled = true;
    spec.mission.realm = kMissionRealmNames[std::size_t(rec->realmIndex)];
    spec.mission.regionId = rec->regionNumber;
    spec.mission.difficulty = activeBattleDifficulty_;
  }
  spec.seed = deterministicRegionSeed(*rec, activeBattleDifficulty_);
  spec.enableAudio = options_.enableAudio;
  spec.silentAudio = options_.silentAudio;
  spec.scaling = options_.scaling;
  spec.initialPreferences = preferences_;
  spec.initialNativeOptions = nativeOptions_;
  spec.creatureTitlesVisible = creatureTitlesVisible_;
  if (!options_.smokeTest) {
    HudDialogueCardSnapshot card;
    card.active = true;
    card.eventId = std::uint32_t(std::max(1, rec->regionNumber));
    card.style = 2u;
    card.panel = QRect(145, 210, 510, 180);
    card.canvas = QSize(800, 600);
    card.heading = QStringLiteral("Hermes");
    card.portrait = QStringLiteral("Hermes");
    card.body = QStringLiteral(
                    "Welcome to %1 (%2), %3. Defeat the rival wizard and claim the Place of "
                    "Power to advance your quest.")
                    .arg(rec->name, difficultyDisplayName(activeBattleDifficulty_),
                         state_.wizardName);
    spec.openingDialogue = std::move(card);
  }
  spec.onOutcomeContinued = [this](bool victory, std::uint32_t ticksElapsed) {
    finishActiveBattle(victory, ticksElapsed);
  };
  spec.onExitRequested = [this] {
    confirmLeaveActiveBattle(QStringLiteral("Abandon this battle and return to the Realm Viewer?"),
                             [this] {
                               QString err;
                               openRealmViewer(&err);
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

  try {
    battle_ = createEmbeddedPureNativeBattle(std::move(spec), stack_);
  } catch (const std::exception &e) {
    activeBattleRegion_.reset();
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }

  stack_->addWidget(battle_);
  if (music_)
    music_->enterBattleForLabel(rec->scenarioId, 150);

  setActiveScreen(Screen::Battle, battle_,
                  QStringLiteral("Magic & Mayhem • %1 (%2)")
                      .arg(rec->name, difficultyDisplayName(activeBattleDifficulty_)));
  return true;
}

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
        "QFrame#quickBattleSkirmishBar QLabel { color:#f2e4c4; font-weight:600; }"
        "QFrame#quickBattleSkirmishBar QCheckBox { color:#f2e4c4; font-weight:600; }"
        "QFrame#quickBattleSkirmishBar QComboBox, QFrame#quickBattleSkirmishBar QSpinBox,"
        "QFrame#quickBattleSkirmishBar QLineEdit {"
        "  background:#36291c; color:#fff5d6; border:1px solid #8a6f42; padding:2px 6px; }"));
    auto *grid = new QGridLayout(bar);
    grid->setContentsMargins(10, 6, 10, 6);
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(4);

    // Row 0: Realm filter, Species Roster (+ custom CSV), Difficulty.
    grid->addWidget(new QLabel(QStringLiteral("Realm"), bar), 0, 0);
    quickBattleRealmCombo_ = new QComboBox(bar);
    quickBattleRealmCombo_->setObjectName(QStringLiteral("quickBattleRealm"));
    for (int i = 0; i <= 5; ++i) {
      const auto f = mnm::shell::QuickBattleRealmFilter(i);
      quickBattleRealmCombo_->addItem(mnm::shell::quickBattleRealmFilterName(f), i);
    }
    grid->addWidget(quickBattleRealmCombo_, 0, 1);

    grid->addWidget(new QLabel(QStringLiteral("Roster"), bar), 0, 2);
    quickBattleRosterCombo_ = new QComboBox(bar);
    quickBattleRosterCombo_->setObjectName(QStringLiteral("quickBattleRoster"));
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
    quickBattleCustomSpeciesEdit_->setVisible(false);
    grid->addWidget(quickBattleCustomSpeciesEdit_, 0, 4);

    grid->addWidget(new QLabel(QStringLiteral("Difficulty"), bar), 0, 5);
    quickBattleDifficultyCombo_ = new QComboBox(bar);
    quickBattleDifficultyCombo_->setObjectName(QStringLiteral("quickBattleDifficulty"));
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
    for (int m = 0; m <= 6; ++m) {
      const auto mode = mnm::shell::QuickBattleModMode(m);
      quickBattleModeCombo_->addItem(mnm::shell::quickBattleModModeName(mode), m);
    }
    grid->addWidget(quickBattleModeCombo_, 1, 1, 1, 2);

    auto *manaRow = new QHBoxLayout;
    manaRow->setContentsMargins(0, 0, 0, 0);
    manaRow->setSpacing(6);
    manaRow->addWidget(new QLabel(QStringLiteral("Starting Mana"), bar));
    quickBattleManaSpin_ = new QSpinBox(bar);
    quickBattleManaSpin_->setObjectName(QStringLiteral("quickBattleStartingMana"));
    quickBattleManaSpin_->setRange(50, 1000);
    quickBattleManaSpin_->setSingleStep(10);
    quickBattleManaSpin_->setSuffix(QStringLiteral(" MP"));
    quickBattleManaSpin_->setToolTip(
        QStringLiteral("Starting mana for both wizards (synced with the Mana slider below)."));
    manaRow->addWidget(quickBattleManaSpin_);
    grid->addLayout(manaRow, 1, 3);

    auto *seedRow = new QHBoxLayout;
    seedRow->setContentsMargins(0, 0, 0, 0);
    seedRow->setSpacing(6);
    seedRow->addWidget(new QLabel(QStringLiteral("Seed"), bar));
    quickBattleSeedSpin_ = new QSpinBox(bar);
    quickBattleSeedSpin_->setObjectName(QStringLiteral("quickBattleSeed"));
    quickBattleSeedSpin_->setRange(0, 999999);
    seedRow->addWidget(quickBattleSeedSpin_);
    grid->addLayout(seedRow, 1, 4);

    quickBattleCommanderCheck_ = new QCheckBox(QStringLiteral("Commander Orders"), bar);
    quickBattleCommanderCheck_->setObjectName(QStringLiteral("quickBattleCommander"));
    quickBattleCommanderCheck_->setToolTip(
        QStringLiteral("Enable native formation, stance, and commander directives in battle."));
    grid->addWidget(quickBattleCommanderCheck_, 1, 5, 1, 2);

    // Row 2: Multi-wizard count (2..8) and Team Mode (FFA / 2 Teams / 1 vs All).
    grid->addWidget(new QLabel(QStringLiteral("Wizards"), bar), 2, 0);
    quickBattleWizardsSpin_ = new QSpinBox(bar);
    quickBattleWizardsSpin_->setObjectName(QStringLiteral("quickBattleWizards"));
    quickBattleWizardsSpin_->setRange(2, 8);
    quickBattleWizardsSpin_->setSuffix(QStringLiteral(" wizards"));
    quickBattleWizardsSpin_->setToolTip(
        QStringLiteral("Total wizards in skirmish (2..8; slots 1-4 also shown below)."));
    grid->addWidget(quickBattleWizardsSpin_, 2, 1);

    grid->addWidget(new QLabel(QStringLiteral("Teams"), bar), 2, 2);
    quickBattleTeamModeCombo_ = new QComboBox(bar);
    quickBattleTeamModeCombo_->setObjectName(QStringLiteral("quickBattleTeamMode"));
    for (int tm = 0; tm <= 2; ++tm) {
      const auto mode = mnm::shell::QuickBattleTeamMode(tm);
      quickBattleTeamModeCombo_->addItem(mnm::shell::quickBattleTeamModeName(mode), tm);
    }
    grid->addWidget(quickBattleTeamModeCombo_, 2, 3, 1, 2);

    grid->setColumnStretch(3, 1);
    grid->setColumnStretch(4, 1);
    outer->addWidget(bar);

    quickBattleSetup_ = new SinglePlayerBattleWidget(quickBattleSetupContainer_);
    outer->addWidget(quickBattleSetup_, 1);
    stack_->addWidget(quickBattleSetupContainer_);

    // Wire SinglePlayerBattleWidget semantic signals.
    connect(quickBattleSetup_, &SinglePlayerBattleWidget::cancelled, this, [this] {
      mnm::shell::syncConfigFromWidgetSetup(quickBattleConfig_, quickBattleSetup_->setup());
      showMainMenu();
    });
    connect(quickBattleSetup_, &SinglePlayerBattleWidget::mapRequested, this, [this] {
      mnm::shell::syncConfigFromWidgetSetup(quickBattleConfig_, quickBattleSetup_->setup());
      QString err;
      if (!openQuickBattleMapSelection(&err))
        statusBar()->showMessage(QStringLiteral("Map Selection failed: %1").arg(err));
    });
    connect(quickBattleSetup_, &SinglePlayerBattleWidget::startRequested, this,
            [this](const SinglePlayerBattleWidget::Setup &setup) {
              mnm::shell::syncConfigFromWidgetSetup(quickBattleConfig_, setup);
              QString err;
              if (!launchQuickBattle(quickBattleConfig_, &err))
                statusBar()->showMessage(QStringLiteral("Quick Battle launch failed: %1").arg(err));
            });
    connect(quickBattleSetup_, &SinglePlayerBattleWidget::playerChangeRequested, this,
            [this](int slot) {
              if (slot < 0 || slot > 3)
                return;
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
                                                options_.scaling, &spec, error)) {
    return false;
  }

  teardownActiveBattle();
  quickBattleConfig_ = config;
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

  try {
    battle_ = createEmbeddedPureNativeBattle(std::move(spec), stack_);
  } catch (const std::exception &e) {
    quickBattleActive_ = false;
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }

  stack_->addWidget(battle_);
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
  teardownActiveBattle();
  if (!quickBattleResult_) {
    quickBattleResult_ = new QuickBattleResultWidget(stack_);
    stack_->addWidget(quickBattleResult_);
    connect(quickBattleResult_, &QuickBattleResultWidget::actionRequested, this,
            [this](QuickBattleResultWidget::Action action) {
              if (action == QuickBattleResultWidget::Action::Continue) {
                QString err;
                if (!openQuickBattleSetup(&err))
                  showMainMenu();
                return;
              }
              if (action == QuickBattleResultWidget::Action::Quit) {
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

  const auto &p0 = quickBattleConfig_.widgetSetup.players[0];
  const auto &p1 = quickBattleConfig_.widgetSetup.players[1];
  const int diffBonus = std::clamp(quickBattleConfig_.difficulty, 0, 3) * 25;
  const int speedBonus = victory ? int(std::max<std::uint32_t>(10u, 200u - std::min<std::uint32_t>(ticksElapsed / 5u, 190u))) : 0;

  display.players[0].active = true;
  display.players[0].name = p0.name.isEmpty() ? QStringLiteral("Player") : p0.name;
  display.players[0].portraitText = p0.portraitText.isEmpty() ? QStringLiteral("P1") : p0.portraitText;
  display.players[0].kills = victory ? QStringLiteral("1") : QStringLiteral("0");
  display.players[0].deaths = victory ? QStringLiteral("0") : QStringLiteral("1");
  display.players[0].handicapBonus = QString::number(p0.handicap);
  display.players[0].score = QString::number(victory ? (100 + diffBonus + speedBonus + p0.handicap) : p0.handicap);

  display.players[1].active = true;
  display.players[1].name = p1.name.isEmpty() ? QStringLiteral("AI Wizard") : p1.name;
  display.players[1].portraitText = p1.portraitText.isEmpty() ? QStringLiteral("AI") : p1.portraitText;
  display.players[1].kills = victory ? QStringLiteral("0") : QStringLiteral("1");
  display.players[1].deaths = victory ? QStringLiteral("1") : QStringLiteral("0");
  display.players[1].handicapBonus = QString::number(p1.handicap);
  display.players[1].score = QString::number(victory ? p1.handicap : (100 + p1.handicap));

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
      QStringLiteral("Quick Battle %1 on %2 (%3 ticks). Continue returns to Setup; Quit returns to Main Menu.")
          .arg(victory ? QStringLiteral("Victory") : QStringLiteral("Defeat"),
               quickBattleConfig_.mapName)
          .arg(ticksElapsed));
}

void PureNativeCampaignWindow::finishActiveBattle(
    bool victory, std::uint32_t ticksElapsed,
    std::optional<mnm::shell::CampaignMissionLoot> missionLootOverride) {
  if (quickBattleActive_) {
    showQuickBattleResult(victory, ticksElapsed);
    return;
  }
  if (tutorialActive_) {
    teardownActiveBattle();
    if (victory) {
      state_.tutorialCompleted = true;
      if (!options_.smokeTest)
        (void)mnm::shell::autosavePureNativeCampaign(options_.saveDir, state_, 3u);
      QString err;
      if (!openRealmViewer(&err))
        showMainMenu();
      statusBar()->showMessage(
          QStringLiteral("Tutorial complete! Ready to begin your quest in Celtic Region 1."));
      if (!options_.smokeTest) {
        requestConfirm(
            QStringLiteral(
                "Tutorial complete! Begin your quest in The Forest of Pain (Celtic Region 1)?"),
            QStringLiteral("Enter Region 1"), QStringLiteral("Stay on Map"), [this] {
              QString regionErr;
              if (!openRegionEntry(QStringLiteral("celtic-region-1"), &regionErr))
                statusBar()->showMessage(
                    QStringLiteral("Could not open Celtic Region 1: %1").arg(regionErr));
            });
      }
    } else {
      showMainMenu();
      statusBar()->showMessage(
          QStringLiteral("Tutorial ended. Click Tutorial in the status bar anytime to try again."));
    }
    return;
  }
  if (!activeBattleRegion_) {
    showMainMenu();
    return;
  }

  mnm::shell::CampaignMissionLoot missionLoot;
  if (missionLootOverride) {
    missionLoot = *missionLootOverride;
  } else if (battle_) {
    const auto carryover = inspectEmbeddedPureNativeBattleCarryover(battle_);
    if (carryover.isMission) {
      missionLoot.exitedViaPortal = carryover.exitedViaPortal;
      missionLoot.scriptedExperience =
          carryover.scriptedExperience > 0
              ? std::uint32_t(std::min<std::int64_t>(carryover.scriptedExperience, 5000))
              : 0u;
      missionLoot.awardedIngredients = carryover.awardedIngredients;
      missionLoot.gainedItems = carryover.gainedItems;
    }
  }

  const auto region = *activeBattleRegion_;
  const int difficulty = activeBattleDifficulty_;
  lastBattleRegionId_ = region.id;
  lastBattleDifficulty_ = difficulty;
  const std::array<int, 3> counts{
      int(regions_[0].size()),
      int(regions_[1].size()),
      int(regions_[2].size()),
  };
  const auto summary = state_.recordBattleOutcome(
      region.id, region.name, region.realmIndex, region.regionNumber, difficulty, victory,
      ticksElapsed, counts, missionLoot);
  if (!options_.smokeTest)
    (void)mnm::shell::autosavePureNativeCampaign(options_.saveDir, state_, 3u);
  if (summary.newlyUnlockedRealmIndex.has_value())
    pendingRealmCutscene_ = summary.newlyUnlockedRealmIndex;
  else
    pendingRealmCutscene_.reset();

  teardownActiveBattle();

  if (!battleResult_) {
    battleResult_ = new BattleResultWidget(stack_);
    stack_->addWidget(battleResult_);
    connect(battleResult_, &BattleResultWidget::continueRequested, this, [this] {
      const auto realmCutscene = pendingRealmCutscene_;
      pendingRealmCutscene_.reset();
      if (realmCutscene.has_value() && options_.enableCutscenes && !options_.smokeTest) {
        const int targetRealm = *realmCutscene;
        if (playRealmCutscene(targetRealm, [this, targetRealm] {
              state_.activeRealm = std::clamp(targetRealm, 0, 2);
              QString err;
              openRealmViewer(&err);
            })) {
          return;
        }
      }
      QString err;
      openRealmViewer(&err);
    });
  }

  const auto outcome =
      victory ? BattleResultWidget::Outcome::Victory : BattleResultWidget::Outcome::Defeat;
  QString err;
  if (!battleResult_->loadAssets(assetsRootQt_, outcome, &err)) {
    openRealmViewer(&err);
    statusBar()->showMessage(QStringLiteral("Battle Result artwork failed: %1").arg(err));
    return;
  }

  BattleResultWidget::Results display;
  if (victory && summary.campaignCompleted) {
    display.title = QStringLiteral("Campaign Complete — %1").arg(region.name);
  } else {
    display.title = victory ? QStringLiteral("Victory — %1").arg(region.name)
                            : QStringLiteral("Defeat — %1").arg(region.name);
  }
  int row = 0;
  display.rewards[std::size_t(row++)] = {
      victory ? QStringLiteral("Region conquered") : QStringLiteral("Battle experience"),
      QString::number(summary.baseExperience),
  };
  if (summary.difficultyBonus > 0) {
    display.rewards[std::size_t(row++)] = {
        QStringLiteral("Difficulty bonus (%1)").arg(difficultyDisplayName(summary.difficulty)),
        QString::number(summary.difficultyBonus),
    };
  }
  if (summary.firstClearBonus > 0) {
    display.rewards[std::size_t(row++)] = {
        QStringLiteral("First clear bonus"),
        QString::number(summary.firstClearBonus),
    };
  }
  if (summary.scriptedExperience > 0 && row < 7) {
    display.rewards[std::size_t(row++)] = {
        QStringLiteral("Mission quest bonus"),
        QString::number(summary.scriptedExperience),
    };
  }
  for (std::uint32_t ingId : summary.newlyGainedIngredients) {
    if (row >= 7)
      break;
    display.rewards[std::size_t(row++)] = {
        QStringLiteral("Ingredient: %1").arg(grimoireAdapter_.ingredientName(ingId)),
        QStringLiteral("NEW"),
    };
  }
  if (summary.newlyUnlockedGrimoireCount > 0 && row < 7) {
    display.rewards[std::size_t(row++)] = {
        QStringLiteral("Grimoire entries discovered"),
        QStringLiteral("+%1").arg(qulonglong(summary.newlyUnlockedGrimoireCount)),
    };
  }
  for (const auto &unlocked : summary.newlyUnlockedRegions) {
    if (row >= 7)
      break;
    display.rewards[std::size_t(row++)] = {
        QStringLiteral("Unlocked: %1").arg(unlocked),
        QStringLiteral("NEW"),
    };
  }
  display.totalPoints = QString::number(summary.totalAwarded);
  display.maximumPoints = QString::number(summary.maximumExperience);
  if (victory && summary.campaignCompleted) {
    display.summary =
        QStringLiteral("%1 has conquered all realms and mastered Magic & Mayhem! "
                       "(%2 regions cleared • %3 XP • %4 Grimoire entries • %5 spells learned)")
            .arg(state_.wizardName)
            .arg(qulonglong(state_.completedRegionCount()))
            .arg(state_.experiencePoints)
            .arg(qulonglong(state_.progression.spellbook().grimoire.size()))
            .arg(qulonglong(state_.progression.spellbook().unlockedSpells.size()));
    display.rating = QStringLiteral("Master of Magic & Mayhem");
  } else {
    QString defeatReason;
    if (!victory && uiConfig_) {
      const std::string formatted = mnm::assets::formatBattleDefeatMessage(
          uiConfig_->battleDefeatMessages, 1u, state_.wizardName.toStdString());
      if (!formatted.empty())
        defeatReason = QString::fromStdString(formatted) + QLatin1Char(' ');
    }
    display.summary =
        victory
            ? (summary.exitedViaPortal
                   ? QStringLiteral("%1 exited through the portal and now holds %2 XP (%3).")
                         .arg(state_.wizardName)
                         .arg(state_.experiencePoints)
                         .arg(state_.wizardRating())
                   : QStringLiteral("%1 now holds %2 XP (%3).")
                         .arg(state_.wizardName)
                         .arg(state_.experiencePoints)
                         .arg(state_.wizardRating()))
            : QStringLiteral("%1%2 withdrew from %3 with +%4 XP earned. "
                             "Return to Realm Viewer to regroup or retry.")
                  .arg(defeatReason, state_.wizardName, region.name)
                  .arg(summary.totalAwarded);
    display.rating = state_.wizardRating();
  }

  battleResult_->setResults(display);
  if (music_) {
    if (victory)
      music_->enterVictory(100);
    else
      music_->enterDefeat(100);
  }
  setActiveScreen(Screen::BattleResult, battleResult_,
                  (victory && summary.campaignCompleted)
                      ? QStringLiteral("Magic & Mayhem • Campaign Complete")
                      : (victory ? QStringLiteral("Magic & Mayhem • Victory")
                                 : QStringLiteral("Magic & Mayhem • Defeat")));
  battleResult_->focusContinue();
  statusBar()->showMessage(
      QStringLiteral("Awarded +%1 XP (%2 total available). Press Continue to return to the Realm Viewer.")
          .arg(summary.totalAwarded)
          .arg(state_.experiencePoints));
}

CharacterScreenWidget::Character PureNativeCampaignWindow::buildCharacterModel() const {
  CharacterScreenWidget::Character ch;
  ch.id = QStringLiteral("cornelius");
  ch.name = state_.wizardName;
  ch.portraitText = state_.wizardName;
  ch.portraitIndex = std::clamp(state_.activeRealm, 0, 2);
  ch.rating = state_.wizardRating();
  ch.experiencePoints = state_.experiencePoints;
  for (std::size_t i = 0; i < 6; ++i) {
    ch.stats[i].value = state_.stats[i];
    ch.stats[i].upgradeCosts = state_.characterUpgradeCosts(i);
    ch.stats[i].upgradeAvailable = !ch.stats[i].upgradeCosts.isEmpty();
  }
  return ch;
}

bool PureNativeCampaignWindow::openCharacterScreen(QString *error) {
  if (!characterScreen_) {
    characterScreen_ = new CharacterScreenWidget(stack_);
    stack_->addWidget(characterScreen_);
    connect(characterScreen_, &CharacterScreenWidget::cancelled, this,
            &PureNativeCampaignWindow::returnFromAuxiliary);
    connect(characterScreen_, &CharacterScreenWidget::characterAccepted, this,
            [this](const CharacterScreenWidget::Request &req) {
              state_.applyCharacterStats(req.remainingExperience, req.values);
              returnFromAuxiliary();
              statusBar()->showMessage(
                  QStringLiteral("Upgraded %1 — %2 XP remaining (Mana %3, Health %4, Control %5).")
                      .arg(state_.wizardName)
                      .arg(state_.experiencePoints)
                      .arg(state_.stats[0])
                      .arg(state_.stats[1])
                      .arg(state_.stats[2]));
            });
  }
  if (!characterScreen_->loadAssets(assetsRootQt_, error))
    return false;
  if (!characterScreen_->setCharacter(buildCharacterModel(), error))
    return false;
  setActiveScreen(Screen::Character, characterScreen_,
                  QStringLiteral("Magic & Mayhem • Character Screen"));
  characterScreen_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("Spend earned XP (%1 available) to upgrade wizard stats.").arg(state_.experiencePoints));
  return true;
}

SpellboxWidget::Inventory PureNativeCampaignWindow::buildSpellboxModel() const {
  SpellboxWidget::Inventory inv;
  inv.ownerId = QStringLiteral("cornelius");

  for (const auto &spec : mnm::shell::campaignSpellboxCatalog()) {
    SpellboxWidget::Item item;
    item.id = QLatin1String(spec.id);
    item.name = QLatin1String(spec.name);
    item.artworkIndex = spec.artIndex;
    item.quantity = 2;
    for (int a = 0; a < 3; ++a) {
      item.spells[std::size_t(a)] = {
          QStringLiteral("%1-a%2").arg(item.id).arg(a),
          QLatin1String(spec.spellNames[std::size_t(a)]),
          spec.spellArt[std::size_t(a)],
      };
    }
    inv.items.push_back(std::move(item));
  }

  for (int a = 0; a < 3; ++a) {
    const int count = std::clamp(state_.stats[std::size_t(3 + a)], 1, 7);
    for (int t = 0; t < count; ++t) {
      const QString tid = QStringLiteral("talisman-%1-%2").arg(a).arg(t);
      QString assignedItem;
      for (const auto &saved : state_.talismanLoadout) {
        if (saved.talismanId == tid) {
          assignedItem = saved.itemId;
          break;
        }
      }
      inv.talismans.push_back({tid, SpellboxWidget::Alignment(a), assignedItem});
    }
  }
  return inv;
}

bool PureNativeCampaignWindow::openSpellbox(QString *error) {
  if (!spellbox_) {
    spellbox_ = new SpellboxWidget(stack_);
    stack_->addWidget(spellbox_);
    connect(spellbox_, &SpellboxWidget::cancelled, this,
            &PureNativeCampaignWindow::returnFromAuxiliary);
    connect(spellbox_, &SpellboxWidget::loadoutAccepted, this,
            [this](const SpellboxWidget::Request &req) {
              state_.talismanLoadout.clear();
              for (const auto &a : req.assignments) {
                state_.talismanLoadout.push_back(
                    {a.talismanId, a.itemId, a.spellId, int(a.alignment)});
              }
              returnFromAuxiliary();
              statusBar()->showMessage(
                  QStringLiteral("Saved %1 talisman assignment(s) to campaign state.")
                      .arg(state_.talismanLoadout.size()));
            });
  }
  if (!spellbox_->loadAssets(assetsRootQt_, error))
    return false;
  if (!spellbox_->setInventory(buildSpellboxModel(), error))
    return false;
  setActiveScreen(Screen::Spellbox, spellbox_, QStringLiteral("Magic & Mayhem • Spell Box"));
  spellbox_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("Assign ingredients to Law, Neutral, and Chaos talismans, then press OK."));
  return true;
}

bool PureNativeCampaignWindow::openGrimoire(QString *error) {
  if (!grimoire_) {
    grimoire_ = new GrimoireWidget(stack_);
    stack_->addWidget(grimoire_);
    connect(grimoire_, &GrimoireWidget::closed, this,
            &PureNativeCampaignWindow::returnFromAuxiliary);
  }
  if (!grimoire_->loadAssets(assetsRootQt_, error))
    return false;
  if (grimoireAdapter_.loaded()) {
    grimoire_->setDynamicStatValues(grimoireAdapter_.dynamicStatValues());
  }
  const auto unlocked =
      grimoireAdapter_.buildUnlockedEntries(state_.progression, grimoire_->book());
  grimoire_->setUnlockedEntries(unlocked, true);
  setActiveScreen(Screen::Grimoire, grimoire_, QStringLiteral("Magic & Mayhem • Grimoire"));
  grimoire_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("Grimoire — %1 discovered entries with live stats. Close or Escape to return.")
          .arg(qulonglong(state_.progression.spellbook().grimoire.size())));
  return true;
}

bool PureNativeCampaignWindow::openSpellResearch(QString *error) {
  if (!spellResearch_) {
    spellResearch_ = new SpellResearchWidget(stack_);
    stack_->addWidget(spellResearch_);
    connect(spellResearch_, &SpellResearchWidget::cancelled, this,
            &PureNativeCampaignWindow::returnFromAuxiliary);
    connect(spellResearch_, &SpellResearchWidget::researchRequested, this,
            [this](const SpellResearchWidget::Request &req) {
              const auto receipt = grimoireAdapter_.performResearch(
                  state_.progression, req.spellId, state_.spellDiscoveryMode);
              if (!receipt.researched) {
                statusBar()->showMessage(
                    QStringLiteral("Cannot research spell — check ingredient, talisman, and XP."));
                return;
              }
              state_.syncUiStateFromProgression();
              QString refreshErr;
              const auto refreshed = grimoireAdapter_.buildSpellResearchCatalog(
                  state_.progression, state_.wizardName, req.spellId, state_.spellDiscoveryMode);
              spellResearch_->setCatalog(refreshed, &refreshErr);
              refreshRealmViewerModel();
              statusBar()->showMessage(
                  QStringLiteral("Researched %1 (-%2 XP, %3 XP remaining).")
                      .arg(grimoireAdapter_.spellName(receipt.spellId))
                      .arg(qulonglong(receipt.xpSpent))
                      .arg(state_.experiencePoints));
            });
  }
  if (!spellResearch_->loadAssets(assetsRootQt_, error))
    return false;
  const auto catalog = grimoireAdapter_.buildSpellResearchCatalog(
      state_.progression, state_.wizardName, {}, state_.spellDiscoveryMode);
  if (!spellResearch_->setCatalog(catalog, error))
    return false;
  setActiveScreen(Screen::SpellResearch, spellResearch_,
                  QStringLiteral("Magic & Mayhem • Spell Research"));
  spellResearch_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("Spell Research — %1 XP available, %2 spells learned. Select a spell to research.")
          .arg(state_.experiencePoints)
          .arg(qulonglong(state_.progression.spellbook().unlockedSpells.size())));
  return true;
}

void PureNativeCampaignWindow::setSpellDiscoveryMode(mnm::game::SpellDiscoveryMode mode) {
  state_.spellDiscoveryMode = mode;
  if (screen_ == Screen::SpellResearch && spellResearch_) {
    QString err;
    const auto catalog = grimoireAdapter_.buildSpellResearchCatalog(
        state_.progression, state_.wizardName, {}, state_.spellDiscoveryMode);
    spellResearch_->setCatalog(catalog, &err);
  }
}

void PureNativeCampaignWindow::stopActiveCutscene() {
  pendingCutsceneFinished_ = {};
  if (fmvWidget_ && fmvWidget_->isPlaying())
    fmvWidget_->stop();
  if (music_ && screen_ == Screen::Cutscene)
    music_->setMuted(musicWasMutedBeforeCutscene_);
}

bool PureNativeCampaignWindow::playCutsceneSequence(const QStringList &relativePaths,
                                                    const QString &title,
                                                    std::function<void()> onFinished) {
  stopActiveCutscene();
  if (!fmvWidget_) {
    fmvWidget_ = new mnm::shell::PureNativeFmvWidget(stack_);
    stack_->addWidget(fmvWidget_);
    connect(fmvWidget_, &mnm::shell::PureNativeFmvWidget::sequenceFinished, this, [this](bool) {
      if (music_)
        music_->setMuted(musicWasMutedBeforeCutscene_);
      auto cb = std::move(pendingCutsceneFinished_);
      pendingCutsceneFinished_ = {};
      if (cb)
        cb();
    });
  }

  const bool audible = options_.enableAudio && !options_.silentAudio && !options_.smokeTest;
  const float volume = std::clamp(1.0f + float(preferences_.musicLevel) / 5000.0f, 0.0f, 1.0f);
  if (!fmvWidget_->startSequence(options_.assetsRoot, relativePaths, audible, volume)) {
    return false;
  }

  pendingCutsceneFinished_ = std::move(onFinished);
  if (music_) {
    musicWasMutedBeforeCutscene_ = music_->muted();
    music_->setMuted(true);
  }
  setActiveScreen(Screen::Cutscene, fmvWidget_, title);
  fmvWidget_->setFocus(Qt::OtherFocusReason);
  return true;
}

bool PureNativeCampaignWindow::playIntroCutscene(std::function<void()> onFinished) {
  return playCutsceneSequence(
      {QStringLiteral("FMV/Intro0.avi"), QStringLiteral("FMV/Intro1.avi")},
      QStringLiteral("Magic & Mayhem • Introduction"), std::move(onFinished));
}

bool PureNativeCampaignWindow::playRealmCutscene(int realmIndex,
                                                 std::function<void()> onFinished) {
  static const std::array<const char *, 3> kRealmFmv{
      "FMV/Celtic.avi",
      "FMV/Greek.avi",
      "FMV/Medieval.avi",
  };
  static const std::array<const char *, 3> kRealmTitles{
      "Magic & Mayhem • The Celtic Realm",
      "Magic & Mayhem • The Greek Realm",
      "Magic & Mayhem • The Medieval Realm",
  };
  const int idx = std::clamp(realmIndex, 0, 2);
  return playCutsceneSequence({QLatin1String(kRealmFmv[std::size_t(idx)])},
                              QLatin1String(kRealmTitles[std::size_t(idx)]),
                              std::move(onFinished));
}

void PureNativeCampaignWindow::skipActiveCutscene() {
  if (fmvWidget_ && fmvWidget_->isPlaying())
    fmvWidget_->skipAll();
}

bool PureNativeCampaignWindow::retryLastBattle(QString *error) {
  if (!lastBattleRegionId_.has_value()) {
    if (error)
      *error = QStringLiteral("No previous campaign battle to retry");
    return false;
  }
  return launchRegionBattle(*lastBattleRegionId_, lastBattleDifficulty_, error);
}

bool PureNativeCampaignWindow::openSaveGame(QString *error) {
  if (!saveGame_) {
    saveGame_ = new SaveGameWidget(stack_);
    stack_->addWidget(saveGame_);
    connect(saveGame_, &SaveGameWidget::cancelled, this,
            &PureNativeCampaignWindow::returnFromAuxiliary);
    connect(saveGame_, &SaveGameWidget::saveSelected, this, [this](const QString &id) {
      const auto saves = mnm::shell::listPureNativeCampaignSaves(options_.saveDir);
      for (const auto &entry : saves) {
        if (entry.id == id) {
          saveGame_->setSaveDetails(entry.summary);
          return;
        }
      }
      saveGame_->setSaveDetails({});
    });
    connect(saveGame_, &SaveGameWidget::saveRequested, this,
            [this](const QString &fileName, const QString &existingId) {
              const QString targetName = fileName.trimmed().isEmpty() ? existingId : fileName;
              const auto saves = mnm::shell::listPureNativeCampaignSaves(options_.saveDir);
              bool exists = false;
              const QString trimmed = targetName.trimmed();
              for (const auto &entry : saves) {
                if (entry.id.compare(trimmed, Qt::CaseInsensitive) == 0 ||
                    entry.fileName.compare(trimmed, Qt::CaseInsensitive) == 0) {
                  exists = true;
                  break;
                }
              }
              if (exists) {
                requestConfirm(QStringLiteral("Overwrite saved campaign '%1'?").arg(trimmed),
                               QStringLiteral("Yes"), QStringLiteral("No"),
                               [this, targetName] { performSaveCampaign(targetName); });
                return;
              }
              performSaveCampaign(targetName);
            });
    connect(saveGame_, &SaveGameWidget::deleteRequested, this, [this](const QString &id) {
      requestConfirm(QStringLiteral("Delete saved campaign '%1'?").arg(id),
                     QStringLiteral("Yes"), QStringLiteral("No"), [this, id] {
                       QString err;
                       if (!mnm::shell::deletePureNativeCampaignSave(options_.saveDir, id, &err)) {
                         statusBar()->showMessage(QStringLiteral("Delete failed: %1").arg(err));
                         return;
                       }
                       QString refreshErr;
                       openSaveGame(&refreshErr);
                       statusBar()->showMessage(QStringLiteral("Deleted campaign save '%1'.").arg(id));
                     });
    });
  }

  if (!saveGame_->loadAssets(assetsRootQt_, error))
    return false;
  const auto saves = mnm::shell::listPureNativeCampaignSaves(options_.saveDir);
  QVector<SaveGameWidget::Save> uiSaves;
  for (const auto &entry : saves)
    uiSaves.push_back({entry.id, entry.fileName});
  if (!saveGame_->setSaves(uiSaves, uiSaves.isEmpty() ? QString{} : uiSaves.front().id, error))
    return false;
  if (!saves.empty())
    saveGame_->setSaveDetails(saves.front().summary);
  else
    saveGame_->setSaveDetails(QStringLiteral("No campaign saves yet. Enter a name and click Save."));

  if (screen_ != Screen::SaveGame) {
    if (screen_ == Screen::MiniMenu)
      auxiliaryReturnScreen_ = Screen::MiniMenu;
    else
      auxiliaryReturnScreen_ =
          (screen_ == Screen::RegionEntry) ? Screen::RegionEntry : Screen::RealmViewer;
  }
  setActiveScreen(Screen::SaveGame, saveGame_, QStringLiteral("Magic & Mayhem • Save Campaign"));
  saveGame_->focusSelection();
  return true;
}

bool PureNativeCampaignWindow::openLoadGame(QString *error) {
  if (!loadGame_) {
    loadGame_ = new LoadGameWidget(stack_);
    loadGame_->setImportOriginalVisible(true);
    stack_->addWidget(loadGame_);
    connect(loadGame_, &LoadGameWidget::cancelled, this, [this] {
      if (auxiliaryReturnScreen_ == Screen::MiniMenu && miniMenu_ && battle_) {
        returnFromAuxiliary();
      } else {
        showMainMenu();
      }
    });
    connect(loadGame_, &LoadGameWidget::importOriginalRequested, this,
            &PureNativeCampaignWindow::browseAndImportOriginalSave);
    connect(loadGame_, &LoadGameWidget::saveSelected, this, [this](const QString &id) {
      const auto saves = mnm::shell::listPureNativeCampaignSaves(options_.saveDir);
      for (const auto &entry : saves) {
        if (entry.id == id) {
          loadGame_->setSaveDetails(entry.summary);
          return;
        }
      }
      loadGame_->setSaveDetails({});
    });
    connect(loadGame_, &LoadGameWidget::loadRequested, this, [this](const QString &id) {
      QString err;
      const auto loaded = mnm::shell::loadPureNativeCampaign(options_.saveDir, id, &err);
      if (!loaded) {
        statusBar()->showMessage(QStringLiteral("Load failed: %1").arg(err));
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
      statusBar()->showMessage(QStringLiteral("Loaded campaign '%1' (%2 XP, %3 regions cleared).")
                                   .arg(id)
                                   .arg(state_.experiencePoints)
                                   .arg(qulonglong(state_.completedRegionCount())));
    });
  }

  if (!loadGame_->loadAssets(assetsRootQt_, error))
    return false;
  const auto saves = mnm::shell::listPureNativeCampaignSaves(options_.saveDir);
  QVector<LoadGameWidget::Save> uiSaves;
  for (const auto &entry : saves)
    uiSaves.push_back({entry.id, entry.fileName});
  if (!loadGame_->setSaves(uiSaves, uiSaves.isEmpty() ? QString{} : uiSaves.front().id, error))
    return false;
  if (!saves.empty())
    loadGame_->setSaveDetails(saves.front().summary);
  else
    loadGame_->setSaveDetails(
        QStringLiteral("No pure-native campaign saves yet. Click 'Import Original .sav' to import an original save."));

  if (screen_ != Screen::LoadGame) {
    if (screen_ == Screen::MiniMenu)
      auxiliaryReturnScreen_ = Screen::MiniMenu;
    else
      auxiliaryReturnScreen_ = Screen::MainMenu;
  }
  setActiveScreen(Screen::LoadGame, loadGame_, QStringLiteral("Magic & Mayhem • Load Campaign"));
  loadGame_->focusSelection();
  return true;
}

void PureNativeCampaignWindow::browseAndImportOriginalSave() {
  QFileDialog dialog(this, QStringLiteral("Import Original Magic & Mayhem Campaign Save"));
  dialog.setOption(QFileDialog::DontUseNativeDialog);
  dialog.setAcceptMode(QFileDialog::AcceptOpen);
  dialog.setFileMode(QFileDialog::ExistingFile);
  dialog.setNameFilter(
      QStringLiteral("Original Magic & Mayhem saves (*.sav *.vas);;All files (*)"));
  std::error_code ec;
  const auto savesSubdir = options_.assetsRoot / "Saves";
  if (std::filesystem::is_directory(savesSubdir, ec))
    dialog.setDirectory(QString::fromStdString(savesSubdir.string()));
  else if (std::filesystem::is_directory(options_.assetsRoot, ec))
    dialog.setDirectory(assetsRootQt_);
  if (!dialog.exec())
    return;
  const auto files = dialog.selectedFiles();
  if (files.isEmpty())
    return;
  QString err;
  importOriginalSave(std::filesystem::path(files.first().toStdString()), false, &err);
}

bool PureNativeCampaignWindow::importOriginalSave(const std::filesystem::path &savPath,
                                                  bool allowStripActiveBattle,
                                                  QString *error) {
  if (error)
    error->clear();
  const auto imported =
      mnm::shell::importOriginalCampaignSaveFile(savPath, regions_, allowStripActiveBattle);
  if (imported.status == mnm::shell::OriginalSaveImportStatus::ActiveBattleRefused) {
    pendingImportSavPath_ = savPath;
    if (error)
      *error = imported.error;
    const QString mapLabel = imported.activeBattleMapPath.isEmpty()
                                 ? QStringLiteral("unknown map")
                                 : imported.activeBattleMapPath;
    if (imported.hasResumableBattle && imported.decodedWorld.has_value()) {
      std::size_t living = 0u;
      for (const auto &c : imported.decodedWorld->creatures) {
        if (c.health > 0)
          ++living;
      }
      requestConfirm(
          QStringLiteral("Original save was captured mid-battle (%1, %2 living unit(s)).\n"
                         "Import campaign and resume directly inside this active battle?")
              .arg(mapLabel)
              .arg(qulonglong(living)),
          QStringLiteral("Resume Battle"), QStringLiteral("Cancel"),
          [this] {
            const auto path = std::move(pendingImportSavPath_);
            pendingImportSavPath_.clear();
            QString importErr;
            if (!importOriginalSaveAndResumeBattle(path, &importErr))
              statusBar()->showMessage(
                  QStringLiteral("Mid-battle import failed: %1").arg(importErr));
          },
          [this] {
            pendingImportSavPath_.clear();
            statusBar()->showMessage(
                QStringLiteral("Cancelled import of active-battle original save."));
          });
      statusBar()->showMessage(
          QStringLiteral("Active-battle .sav detected — confirm modal to resume inside battle."));
    } else {
      requestConfirm(
          QStringLiteral("Original save was captured mid-battle (%1).\n"
                         "Strip active battle and import campaign progress only?")
              .arg(mapLabel),
          QStringLiteral("Import"), QStringLiteral("Cancel"),
          [this] {
            const auto path = std::move(pendingImportSavPath_);
            pendingImportSavPath_.clear();
            QString importErr;
            if (!importOriginalSave(path, true, &importErr))
              statusBar()->showMessage(QStringLiteral("Import failed: %1").arg(importErr));
          },
          [this] {
            pendingImportSavPath_.clear();
            statusBar()->showMessage(
                QStringLiteral("Cancelled import of active-battle original save."));
          });
      statusBar()->showMessage(
          QStringLiteral("Active-battle .sav refused by default — confirm modal to import campaign progress only."));
    }
    return false;
  }
  if (imported.status != mnm::shell::OriginalSaveImportStatus::Ok) {
    if (error)
      *error = imported.error;
    statusBar()->showMessage(QStringLiteral("Original .sav import failed: %1").arg(imported.error));
    return false;
  }

  QString savedId, saveErr;
  if (!mnm::shell::savePureNativeCampaignWithMnmcamp(options_.saveDir, imported.suggestedSaveId,
                                                     imported.state, imported.encodedMnmcamp,
                                                     &savedId, &saveErr)) {
    if (error)
      *error = saveErr;
    statusBar()->showMessage(QStringLiteral("Failed to save imported campaign: %1").arg(saveErr));
    return false;
  }

  teardownActiveBattle();
  state_ = imported.state;
  nativeOptions_.difficulty = std::clamp(state_.defaultDifficulty, 0, 3);
  QString openErr;
  if (!openRealmViewer(&openErr)) {
    if (error)
      *error = openErr;
    statusBar()->showMessage(
        QStringLiteral("Imported '%1', but failed to open Realm Viewer: %2").arg(savedId, openErr));
    return false;
  }
  statusBar()->showMessage(QStringLiteral("Imported '%1' • %2").arg(savedId, imported.summary));
  return true;
}

bool PureNativeCampaignWindow::importOriginalSaveAndResumeBattle(
    const std::filesystem::path &savPath, QString *error) {
  if (error)
    error->clear();
  const auto imported = mnm::shell::importOriginalCampaignSaveFile(savPath, regions_, true);
  if (imported.status != mnm::shell::OriginalSaveImportStatus::Ok) {
    if (error)
      *error = imported.error;
    statusBar()->showMessage(QStringLiteral("Original .sav import failed: %1").arg(imported.error));
    return false;
  }
  if (!imported.hasResumableBattle || !imported.decodedCampaign.has_value() ||
      !imported.decodedWorld.has_value()) {
    if (error)
      *error = QStringLiteral("Original save does not contain a complete resumable 0x17 battle world.");
    statusBar()->showMessage(*error);
    return false;
  }

  QString savedId, saveErr;
  if (!mnm::shell::savePureNativeCampaignWithMnmcamp(options_.saveDir, imported.suggestedSaveId,
                                                     imported.state, imported.encodedMnmcamp,
                                                     &savedId, &saveErr)) {
    if (error)
      *error = saveErr;
    statusBar()->showMessage(QStringLiteral("Failed to save imported campaign: %1").arg(saveErr));
    return false;
  }

  mnm::encounter::CampaignMissionSession::OriginalBattleImportReport battleReport;
  mnm::game::Bytes cpBytes;
  try {
    mnm::encounter::InstalledMissionLoadOptions opts;
    opts.autoCompleteDialogue = false;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    cpBytes = mnm::encounter::importOriginalBattleCheckpoint(
        options_.assetsRoot, *imported.decodedCampaign, *imported.decodedWorld, opts,
        &battleReport);
  } catch (const std::exception &e) {
    if (error)
      *error = QStringLiteral("Failed to convert PE32 battle world into native checkpoint: %1")
                   .arg(QString::fromUtf8(e.what()));
    statusBar()->showMessage(*error);
    return false;
  }

  std::error_code dirEc;
  std::filesystem::create_directories(checkpointsDir(), dirEc);
  const std::filesystem::path cpPath =
      checkpointsDir() / (savedId.toStdString() + "-battle.mnm");
  try {
    (void)mnm::encounter::writeMissionCheckpointFile(cpPath, cpBytes);
  } catch (const std::exception &e) {
    if (error)
      *error = QStringLiteral("Failed to persist converted battle checkpoint: %1")
                   .arg(QString::fromUtf8(e.what()));
    statusBar()->showMessage(*error);
    return false;
  }

  teardownActiveBattle();
  state_ = imported.state;
  nativeOptions_.difficulty = std::clamp(state_.defaultDifficulty, 0, 3);
  lastSavedCheckpointPath_ = cpPath;

  QString resumeErr;
  if (!resumeCheckpoint(cpPath, &resumeErr)) {
    if (error)
      *error = resumeErr;
    statusBar()->showMessage(
        QStringLiteral("Imported '%1', but failed to launch resumed battle: %2")
            .arg(savedId, resumeErr));
    return false;
  }
  statusBar()->showMessage(
      QStringLiteral("Resumed original .sav battle '%1' (%2 Region %3 • %4 wizard(s), %5 creature(s), HP %6/%7)")
          .arg(savedId, QString::fromStdString(battleReport.realm))
          .arg(battleReport.regionId)
          .arg(battleReport.restoredWizards)
          .arg(battleReport.restoredCreatures)
          .arg(battleReport.playerHealth)
          .arg(battleReport.playerMaxHealth));
  return true;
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
              if (battle_)
                previewEmbeddedPureNativeBattleAudio(battle_, channel, value);
            });
    connect(preferencesWidget_, &PreferencesWidget::channelLevelChanged, this,
            [this](int channel, int value) {
              if (battle_)
                previewEmbeddedPureNativeBattleChannelAudio(battle_, channel, value);
            });
    connect(preferencesWidget_, &PreferencesWidget::settingsApplied, this,
            [this](const PreferencesWidget::Settings &settings) {
              preferences_ = settings;
              creatureTitlesVisible_ = preferencesWidget_->creatureTitlesVisible();
              nativeOptions_ = preferencesWidget_->nativeOptions();
              savePreferences();
              applyCurrentPreferences();
              returnFromAuxiliary();
              statusBar()->showMessage(QStringLiteral("Saved pure-native preferences."));
            });
    connect(preferencesWidget_, &PreferencesWidget::cancelled, this, [this] {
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
  if (!battle_) {
    if (error)
      *error = QStringLiteral("No active battle for Mini Menu");
    return false;
  }
  if (!miniMenu_) {
    miniMenu_ = new MiniMenuWidget(stack_);
    stack_->addWidget(miniMenu_);
    connect(miniMenu_, &MiniMenuWidget::actionRequested, this,
            [this](MiniMenuWidget::Action act) {
              QString err;
              switch (act) {
              case MiniMenuWidget::Action::Cancel:
                resumeActiveBattle();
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
                requestConfirm(
                    QStringLiteral("Restart this battle from tick 0?"), QStringLiteral("Yes"),
                    QStringLiteral("No"), [this] {
                      QString restartErr;
                      if (quickBattleActive_) {
                        launchQuickBattle(&restartErr);
                      } else if (activeBattleRegion_) {
                        const QString rid = activeBattleRegion_->id;
                        const int diff = activeBattleDifficulty_;
                        launchRegionBattle(rid, diff, &restartErr);
                      }
                    });
                break;
              case MiniMenuWidget::Action::QuitBattle:
                if (quickBattleActive_) {
                  requestConfirm(
                      QStringLiteral("Abandon this Quick Battle and return to the Main Menu?"),
                      QStringLiteral("Yes"), QStringLiteral("No"), [this] { showMainMenu(); });
                } else {
                  requestConfirm(
                      QStringLiteral("Abandon this battle and return to the Realm Viewer?"),
                      QStringLiteral("Yes"), QStringLiteral("No"), [this] {
                        QString retErr;
                        openRealmViewer(&retErr);
                      });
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
  if (screen_ == Screen::Battle) {
    battleWasRunningBeforeMenu_ = isEmbeddedPureNativeBattleRunning(battle_);
    pauseEmbeddedPureNativeBattle(battle_);
    setEmbeddedPureNativeBattleInputSuspended(battle_, true);
  }
  miniMenu_->setMode(quickBattleActive_ ? MiniMenuWidget::Mode::Battle
                                        : MiniMenuWidget::Mode::Campaign);
  miniMenu_->setRestartAvailable(true, true);
  setActiveScreen(Screen::MiniMenu, miniMenu_, QStringLiteral("Magic & Mayhem • Battle Menu"));
  miniMenu_->focusFirstAction();
  return true;
}

void PureNativeCampaignWindow::resumeActiveBattle() {
  if (!battle_) {
    showMainMenu();
    return;
  }
  const QString title =
      (!quickBattleActive_ && activeBattleRegion_)
          ? QStringLiteral("Magic & Mayhem • %1 (%2)")
                .arg(activeBattleRegion_->name, difficultyDisplayName(activeBattleDifficulty_))
          : QStringLiteral("Magic & Mayhem • Pure Native Quick Battle");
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
  if (auxiliaryReturnScreen_ == Screen::MiniMenu && miniMenu_ && battle_) {
    setActiveScreen(Screen::MiniMenu, miniMenu_, QStringLiteral("Magic & Mayhem • Battle Menu"));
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
    realmViewer_->focusFirstControl();
    return;
  }
  showMainMenu();
}

void PureNativeCampaignWindow::refreshReplayBrowserList() {
  savedReplays_ = scanSavedBattleReplays(replaysDir());
  if (!replayBrowserList_)
    return;
  replayBrowserList_->clear();
  for (const auto &s : savedReplays_) {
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
    const QString label = QStringLiteral("%1 • %2 • %3 • %4t (%5:%6) • seed %7 • %8 cmds")
                              .arg(QString::fromStdString(s.scenarioId))
                              .arg(QString::fromStdString(s.mode))
                              .arg(QString::fromLatin1(outcomeStr))
                              .arg(s.finalTick)
                              .arg(sec / 60u)
                              .arg(sec % 60u, 2, 10, QLatin1Char('0'))
                              .arg(s.seed)
                              .arg(s.inputCount);
    auto *item = new QListWidgetItem(label, replayBrowserList_);
    item->setData(Qt::UserRole, QString::fromStdString(s.path.string()));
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
    replayBrowserStatus_->setText(
        savedReplays_.empty()
            ? QStringLiteral("No saved replays found in %1 yet. Complete or save a battle to record one.")
                  .arg(QString::fromStdString(replaysDir().string()))
            : QStringLiteral("%1 saved replay(s) in %2")
                  .arg(savedReplays_.size())
                  .arg(QString::fromStdString(replaysDir().string())));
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

    replayBrowserStatus_ = new QLabel(replayBrowserPage_);
    replayBrowserStatus_->setObjectName(QStringLiteral("replayBrowserStatus"));
    replayBrowserStatus_->setWordWrap(true);
    vbox->addWidget(replayBrowserStatus_);

    replayBrowserList_ = new QListWidget(replayBrowserPage_);
    replayBrowserList_->setObjectName(QStringLiteral("replayBrowserList"));
    connect(replayBrowserList_, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *item) {
              if (!item)
                return;
              QString err;
              if (!watchReplay(item->data(Qt::UserRole).toString().toStdString(), &err))
                statusBar()->showMessage(QStringLiteral("Replay open failed: %1").arg(err));
            });
    vbox->addWidget(replayBrowserList_, 1);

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
                       const auto res = mnm::game::deleteSaveEntry(path.parent_path(),
                                                                   path.filename().string());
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
    stack_->addWidget(replayBrowserPage_);
  }

  refreshReplayBrowserList();
  setActiveScreen(Screen::Replays, replayBrowserPage_,
                  QStringLiteral("Magic & Mayhem • Battle Replays"));
  return true;
}

bool PureNativeCampaignWindow::watchReplay(const std::filesystem::path &path, QString *error) {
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
          break;
        }
      }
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
  if (!saveLibraryList_)
    return;
  const int filterIdx = saveLibraryFilterCombo_ ? saveLibraryFilterCombo_->currentIndex() : 0;
  const auto filterCat = mnm::shell::SaveLibraryCategory(std::clamp(filterIdx, 0, 6));

  saveLibraryList_->clear();
  saveLibraryVisibleIndices_.clear();
  for (std::size_t i = 0; i < saveLibraryReport_.items.size(); ++i) {
    const auto &item = saveLibraryReport_.items[i];
    if (filterCat != mnm::shell::SaveLibraryCategory::All && item.category != filterCat)
      continue;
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
    saveLibraryStatus_->setText(
        QStringLiteral("%1 valid • %2 invalid/corrupt • %3 symlink(s) skipped • Root: %4")
            .arg(qulonglong(saveLibraryReport_.validCount))
            .arg(qulonglong(saveLibraryReport_.invalidCount))
            .arg(qulonglong(saveLibraryReport_.skippedSymlinks))
            .arg(QString::fromStdString(options_.saveDir.string())));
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
      loaded = mnm::shell::loadPureNativeCampaign(item.directory, item.campaignSaveId, &err);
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
  if (item.isJsonCampaign) {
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
  const auto res = mnm::game::renameSaveEntry(item.directory, item.filename, target, false);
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
  if (item.isJsonCampaign) {
    return mnm::shell::exportPureNativeCampaignSave(item.directory, item.campaignSaveId, destPath,
                                                    overwrite, error);
  }
  const auto res = mnm::game::exportSaveEntry(item.path, destPath, overwrite);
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
  if (item.isJsonCampaign) {
    if (!mnm::shell::deletePureNativeCampaignSave(item.directory, item.campaignSaveId, error))
      return false;
    refreshSaveLibraryList();
    return true;
  }
  const auto res = mnm::game::deleteSaveEntry(item.directory, item.filename);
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
            [this](int) { refreshSaveLibraryList(); });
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
    stack_->addWidget(saveLibraryPage_);
  }

  refreshSaveLibraryList();
  setActiveScreen(Screen::SaveLibrary, saveLibraryPage_,
                  QStringLiteral("Magic & Mayhem • Save Library"));
  return true;
}

int runPureNativeCampaign(QApplication &app,
                          const QString &assetsRoot,
                          const QString &saveDir,
                          bool enableAudio,
                          bool fullscreen,
                          GlViewport::Scaling scaling,
                          bool smokeTest,
                          bool startTutorial) {
  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot.toStdString();
  opts.saveDir = saveDir.isEmpty() ? std::filesystem::path("working/pure-native-saves")
                                   : std::filesystem::path(saveDir.toStdString());
  opts.enableAudio = enableAudio;
  opts.silentAudio = smokeTest;
  opts.fullscreen = fullscreen;
  opts.scaling = scaling;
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
    if (fullscreen)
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
