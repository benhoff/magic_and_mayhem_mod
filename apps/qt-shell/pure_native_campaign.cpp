#include "pure_native_campaign.hpp"
#include "pure_native_campaign_entry.hpp"
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPushButton>
#include <QSaveFile>
#include <QStatusBar>
#include <QTimer>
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
              if (!launchQuickBattle(&err))
                statusBar()->showMessage(QStringLiteral("Quick Battle failed: %1").arg(err));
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
            auto cb = std::move(pendingConfirmYes_);
            pendingConfirmYes_ = {};
            confirmModal_->clearModal();
            if (answer == 0u && cb)
              cb();
          });
}

PureNativeCampaignWindow::~PureNativeCampaignWindow() {
  if (music_)
    music_->stop();
  teardownActiveBattle();
}

bool PureNativeCampaignWindow::loadAssets(QString *error) {
  if (!mainMenu_->loadAssets(assetsRootQt_, error))
    return false;
  if (confirmModal_)
    confirmModal_->loadAssets(assetsRootQt_);
  try {
    regions_ = mnm::shell::discoverCampaignRegions(options_.assetsRoot);
    state_ = mnm::shell::createNewPureNativeCampaign(regions_);
  } catch (const std::exception &e) {
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }
  loadSavedPreferences();
  if (options_.enableAudio) {
    music_ = std::make_unique<mnm::shell::PureNativeMusicHost>(this);
    music_->setMasterVolumeAttenuation(preferences_.musicLevel);
    music_->start(options_.assetsRoot, {}, options_.silentAudio || options_.smokeTest);
    music_->setMuted(musicToggleButton_ && !musicToggleButton_->isChecked());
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
  preferences_ = loaded;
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
  const auto path = options_.saveDir / "preferences.json";
  QSaveFile out(QString::fromStdString(path.string()));
  if (out.open(QIODevice::WriteOnly)) {
    out.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    out.commit();
  }
}

void PureNativeCampaignWindow::applyCurrentPreferences() {
  if (music_)
    music_->setMasterVolumeAttenuation(preferences_.musicLevel);
  if (battle_)
    applyEmbeddedPureNativeBattlePreferences(battle_, preferences_, creatureTitlesVisible_);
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
  if (screen_ == Screen::Battle) {
    statusBar()->setVisible(false);
  } else {
    statusBar()->setVisible(true);
  }
}

void PureNativeCampaignWindow::requestConfirm(const QString &prompt, const QString &yesLabel,
                                              const QString &noLabel,
                                              std::function<void()> onYes) {
  if (!confirmModal_)
    return;
  pendingConfirmYes_ = std::move(onYes);
  HudConfirmModalSnapshot modal;
  modal.active = true;
  modal.sequence = ++confirmModalSeq_;
  modal.buttonCount = noLabel.isEmpty() ? 1u : 2u;
  modal.prompt = prompt;
  modal.button0 = yesLabel.isEmpty() ? QStringLiteral("Yes") : yesLabel;
  modal.button1 = noLabel;
  confirmModal_->applyModal(modal);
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
  teardownActiveBattle();
  if (music_)
    music_->enterMainMenu(0);
  setActiveScreen(Screen::MainMenu, mainMenu_,
                  QStringLiteral("Magic & Mayhem • Pure Native Campaign"));
  statusBar()->showMessage(
      QStringLiteral("Pure Native Campaign — zero Wine, zero intro video. Select New Game, Load Game, or Quick Battle."));
}

bool PureNativeCampaignWindow::startNewCampaign(QString *error) {
  teardownActiveBattle();
  state_ = mnm::shell::createNewPureNativeCampaign(regions_);
  return openRealmViewer(error);
}

RealmViewerWidget::Campaign PureNativeCampaignWindow::buildRealmViewerModel() const {
  RealmViewerWidget::Campaign model;
  model.id = state_.campaignId;
  model.name = QStringLiteral("%1 (%2)").arg(state_.wizardName, state_.wizardRating());
  model.realm = RealmViewerWidget::Realm(std::clamp(state_.activeRealm, 0, 2));
  model.selectedRegionIds = state_.selectedRegionIds;
  // Spellbox, Grimoire, Character, Options(Save), SpellResearch(disabled for now)
  model.auxiliaryAvailable = {true, true, true, true, false};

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
                statusBar()->showMessage(
                    QStringLiteral("Spell Research unlocks in a later campaign stage."));
                return;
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
  uiRegion.difficulty =
      RegionEntryWidget::Difficulty(diffIt != state_.regionDifficulties.end() ? diffIt->second : 0);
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
  if (battle_) {
    stack_->removeWidget(battle_);
    delete battle_;
    battle_ = nullptr;
  }
  activeBattleRegion_.reset();
  quickBattleActive_ = false;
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

  const auto loadout = state_.resolveBattleLoadout();
  static constexpr std::array<const char *, 3> kMissionRealmNames{"Celtic", "Greek", "Medieval"};
  PureNativeEmbeddedBattleSpec spec;
  spec.assetsRoot = options_.assetsRoot;
  spec.realmScenario = rec->scenarioId;
  spec.summonRoster = loadout.summonRoster;
  spec.spellbox.enabled = true;
  spec.spellbox.startingMana = loadout.startingMana;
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
    requestConfirm(QStringLiteral("Abandon this battle and return to the Realm Viewer?"),
                   QStringLiteral("Yes"), QStringLiteral("No"), [this] {
                     QString err;
                     openRealmViewer(&err);
                   });
  };
  spec.onMenuRequested = [this] {
    QString err;
    if (!openMiniMenu(&err))
      statusBar()->showMessage(QStringLiteral("Battle menu failed: %1").arg(err));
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

bool PureNativeCampaignWindow::launchQuickBattle(QString *error) {
  teardownActiveBattle();
  quickBattleActive_ = true;

  PureNativeEmbeddedBattleSpec spec;
  spec.assetsRoot = options_.assetsRoot;
  spec.realmScenario = std::string("Celtic/Forest/CFsec01");
  spec.seed = 17;
  spec.enableAudio = options_.enableAudio;
  spec.silentAudio = options_.silentAudio;
  spec.scaling = options_.scaling;
  spec.initialPreferences = preferences_;
  spec.creatureTitlesVisible = creatureTitlesVisible_;
  spec.onOutcomeContinued = [this](bool, std::uint32_t) { showMainMenu(); };
  spec.onExitRequested = [this] {
    requestConfirm(QStringLiteral("Abandon this Quick Battle and return to the Main Menu?"),
                   QStringLiteral("Yes"), QStringLiteral("No"), [this] { showMainMenu(); });
  };
  spec.onMenuRequested = [this] {
    QString err;
    if (!openMiniMenu(&err))
      statusBar()->showMessage(QStringLiteral("Battle menu failed: %1").arg(err));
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
    music_->enterBattleForLabel("Celtic/Forest/CFsec01", 150);

  setActiveScreen(Screen::Battle, battle_,
                  QStringLiteral("Magic & Mayhem • Pure Native Quick Battle"));
  return true;
}

void PureNativeCampaignWindow::finishActiveBattle(bool victory, std::uint32_t ticksElapsed) {
  if (quickBattleActive_ || !activeBattleRegion_) {
    showMainMenu();
    return;
  }

  const auto region = *activeBattleRegion_;
  const int difficulty = activeBattleDifficulty_;
  const std::array<int, 3> counts{
      int(regions_[0].size()),
      int(regions_[1].size()),
      int(regions_[2].size()),
  };
  const auto summary = state_.recordBattleOutcome(
      region.id, region.name, region.realmIndex, region.regionNumber, difficulty, victory,
      ticksElapsed, counts);

  teardownActiveBattle();

  if (!battleResult_) {
    battleResult_ = new BattleResultWidget(stack_);
    stack_->addWidget(battleResult_);
    connect(battleResult_, &BattleResultWidget::continueRequested, this, [this] {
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
  display.title = victory ? QStringLiteral("Victory — %1").arg(region.name)
                          : QStringLiteral("Defeat — %1").arg(region.name);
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
  for (const auto &unlocked : summary.newlyUnlockedRegions) {
    if (row >= 7)
      break;
    display.rewards[std::size_t(row++)] = {
        QStringLiteral("Unlocked: %1").arg(unlocked),
        QStringLiteral("NEW"),
    };
  }
  display.totalPoints = QString::number(summary.totalAwarded);
  display.maximumPoints = QString::number(40u + 3u * 20u + 30u);
  display.summary = victory
                        ? QStringLiteral("%1 now holds %2 XP (%3).")
                              .arg(state_.wizardName)
                              .arg(state_.experiencePoints)
                              .arg(state_.wizardRating())
                        : QStringLiteral("%1 withdrew with %2 XP earned. Return to Realm Viewer to regroup.")
                              .arg(state_.wizardName)
                              .arg(summary.totalAwarded);
  display.rating = state_.wizardRating();

  battleResult_->setResults(display);
  if (music_) {
    if (victory)
      music_->enterVictory(100);
    else
      music_->enterDefeat(100);
  }
  setActiveScreen(Screen::BattleResult, battleResult_,
                  victory ? QStringLiteral("Magic & Mayhem • Victory")
                          : QStringLiteral("Magic & Mayhem • Defeat"));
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
  ch.portraitIndex = 0;
  ch.rating = state_.wizardRating();
  ch.experiencePoints = state_.experiencePoints;
  for (std::size_t i = 0; i < 6; ++i) {
    ch.stats[i].value = state_.stats[i];
    ch.stats[i].upgradeCosts = {10, 20, 30, 40, 50};
    ch.stats[i].upgradeAvailable = true;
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
  setActiveScreen(Screen::Grimoire, grimoire_, QStringLiteral("Magic & Mayhem • Grimoire"));
  grimoire_->focusFirstControl();
  statusBar()->showMessage(QStringLiteral("Installed Grimoire reference. Close or Escape to return."));
  return true;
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

  if (screen_ == Screen::MiniMenu)
    auxiliaryReturnScreen_ = Screen::MiniMenu;
  else
    auxiliaryReturnScreen_ =
        (screen_ == Screen::RegionEntry) ? Screen::RegionEntry : Screen::RealmViewer;
  setActiveScreen(Screen::SaveGame, saveGame_, QStringLiteral("Magic & Mayhem • Save Campaign"));
  saveGame_->focusSelection();
  return true;
}

bool PureNativeCampaignWindow::openLoadGame(QString *error) {
  if (!loadGame_) {
    loadGame_ = new LoadGameWidget(stack_);
    stack_->addWidget(loadGame_);
    connect(loadGame_, &LoadGameWidget::cancelled, this, [this] {
      if (auxiliaryReturnScreen_ == Screen::MiniMenu && miniMenu_ && battle_) {
        returnFromAuxiliary();
      } else {
        showMainMenu();
      }
    });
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
      state_ = *loaded;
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
    loadGame_->setSaveDetails(QStringLiteral("No pure-native campaign saves found yet."));

  if (screen_ == Screen::MiniMenu)
    auxiliaryReturnScreen_ = Screen::MiniMenu;
  else
    auxiliaryReturnScreen_ = Screen::MainMenu;
  setActiveScreen(Screen::LoadGame, loadGame_, QStringLiteral("Magic & Mayhem • Load Campaign"));
  loadGame_->focusSelection();
  return true;
}

bool PureNativeCampaignWindow::openPreferences(QString *error) {
  if (!preferencesWidget_) {
    preferencesWidget_ = new PreferencesWidget(stack_);
    stack_->addWidget(preferencesWidget_);
    connect(preferencesWidget_, &PreferencesWidget::audioLevelChanged, this,
            [this](int channel, int value) {
              if (channel == 0 && music_)
                music_->setMasterVolumeAttenuation(value);
              if (battle_)
                previewEmbeddedPureNativeBattleAudio(battle_, channel, value);
            });
    connect(preferencesWidget_, &PreferencesWidget::settingsApplied, this,
            [this](const PreferencesWidget::Settings &settings) {
              preferences_ = settings;
              creatureTitlesVisible_ = preferencesWidget_->creatureTitlesVisible();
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
  setActiveScreen(Screen::Preferences, preferencesWidget_,
                  QStringLiteral("Magic & Mayhem • Preferences"));
  preferencesWidget_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("Adjust Music/SFX levels and battle speed, then press OK to save."));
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

int runPureNativeCampaign(QApplication &app,
                          const QString &assetsRoot,
                          const QString &saveDir,
                          bool enableAudio,
                          bool fullscreen,
                          GlViewport::Scaling scaling,
                          bool smokeTest) {
  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot.toStdString();
  opts.saveDir = saveDir.isEmpty() ? std::filesystem::path("working/pure-native-saves")
                                   : std::filesystem::path(saveDir.toStdString());
  opts.enableAudio = enableAudio;
  opts.silentAudio = smokeTest;
  opts.fullscreen = fullscreen;
  opts.scaling = scaling;
  opts.smokeTest = smokeTest;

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
