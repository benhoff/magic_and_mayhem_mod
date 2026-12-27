#include "pure_native_campaign_internal.hpp"
#include <QDir>
#include <QStatusBar>
#include <algorithm>
#include <set>
#include <utility>

using mnm::shell::campaign_detail::deterministicRegionSeed;
using mnm::shell::campaign_detail::difficultyDisplayName;

RealmViewerWidget::Campaign PureNativeCampaignWindow::buildRealmViewerModel() const {
  RealmViewerWidget::Campaign model;
  model.id = state_.campaignId;
  model.name = QStringLiteral("%1 • Lvl %2 • %3")
                   .arg(state_.wizardName)
                   .arg(state_.wizardLevel())
                   .arg(state_.wizardRating());
  model.realm = RealmViewerWidget::Realm(std::clamp(state_.activeRealm, 0, 2));
  model.selectedRegionIds = state_.selectedRegionIds;
  // Spellbox, Grimoire, Character, Options(MiniMenu), SpellResearch
  model.auxiliaryAvailable = {true, true, true, true, true};
  model.authenticChrome = true;
  model.regionLimits = {19, 19, 19};

  std::set<std::uint32_t> ownedIngredients;
  for (std::uint32_t ing : state_.progression.spellbook().ownedIngredients)
    ownedIngredients.insert(ing);
  for (unsigned ing : state_.importedOwnedIngredients)
    ownedIngredients.insert(std::uint32_t(ing));

  std::set<std::uint32_t> ownedArtifacts;
  for (std::uint32_t art : state_.progression.spellbook().otherInventory)
    ownedArtifacts.insert(art);

  for (int r = 0; r < 3; ++r) {
    model.realmAvailable[std::size_t(r)] = state_.isRealmUnlocked(r);
    int playerArtwork = state_.playerLocationByRealm[std::size_t(r)];
    bool playerOwnsLocation = false;

    for (const auto &rec : regions_[std::size_t(r)]) {
      RealmViewerWidget::Region uiReg;
      uiReg.id = rec.id;
      uiReg.name = rec.name;
      uiReg.artworkNumber = rec.regionNumber;
      uiReg.flagPosition = rec.flagPosition;
      uiReg.flagAnchor = rec.flagAnchor;
      uiReg.isShipNode = rec.isShipNode;
      uiReg.shipTargetRealm = rec.shipTargetRealm;

      const bool unlocked = state_.isRegionUnlocked(r, rec.regionNumber);
      const bool completed = !rec.isShipNode && state_.isRegionCompleted(rec.id);
      const bool isEntryShip = rec.isShipNode && rec.shipTargetRealm < 0;

      uiReg.available = unlocked && !isEntryShip;
      uiReg.completed = completed;
      uiReg.completionKnown = !rec.isShipNode;
      uiReg.replayAvailable = completed;
      uiReg.auxiliaryAvailable = {true, true, true};

      // Authentic flag selection (fixes backwards green flag bug!):
      //   Completed regions & player entry harbours -> animated green Cornelius flag (seq 0)
      //   Enemy-controlled frontier regions -> enemy banner from RealmView.cfg (seq 1..36)
      //   Exit ships -> green flag once unlocked (conquered), else hidden until unlocked
      if (completed || isEntryShip || (rec.isShipNode && unlocked)) {
        uiReg.flagAnimationSequence = 0;
        uiReg.flagArtworkIndex = 0;
        uiReg.showFlag = true;
        uiReg.ownerName = state_.wizardName;
      } else {
        uiReg.flagAnimationSequence = std::clamp(rec.initialFlagSequence, 1, 37);
        uiReg.flagArtworkIndex = std::clamp(10 + rec.initialFlagSequence, 0, 88);
        // Original frontier visibility: only owned and adjacent frontier regions show
        // banners & enemy wizards on the map; distant provinces stay clean parchment.
        uiReg.showFlag = unlocked;
        uiReg.ownerName = rec.isShipNode ? QString() : QStringLiteral("Rival Wizard");
      }

      if (rec.regionNumber == playerArtwork) {
        playerOwnsLocation = completed || isEntryShip;
      }

      const auto progIt = state_.regionProgress.find(rec.id);
      const std::uint32_t scriptRegionMaxXp =
          (!rec.isShipNode && rec.scriptMaxExperienceKnown) ? (130u + rec.scriptMaxExperience) : 0u;
      if (progIt != state_.regionProgress.end() && progIt->second.victories > 0) {
        const std::uint32_t resolvedMaxXp =
            std::max(progIt->second.maxExperience, scriptRegionMaxXp);
        uiReg.result = RealmViewerWidget::Result{progIt->second.bestExperience,
                                                 progIt->second.highestDifficulty,
                                                 resolvedMaxXp};
      }

      if (!rec.isShipNode && rec.scriptIngredientsKnown) {
        QVector<RealmViewerWidget::Ingredient> ings;
        for (std::uint32_t ingId : rec.scriptIngredients) {
          QString ingName = grimoireAdapter_.loaded()
                                ? grimoireAdapter_.ingredientName(ingId)
                                : QStringLiteral("Ingredient %1").arg(ingId);
          bool collected = ownedIngredients.count(ingId) > 0u;
          if (!collected && progIt != state_.regionProgress.end()) {
            const auto &col = progIt->second.collectedIngredients;
            collected = std::find(col.begin(), col.end(), ingId) != col.end();
          }
          ings.push_back({QStringLiteral("mitem-%1").arg(ingId), ingName, collected});
        }
        uiReg.ingredients = std::move(ings);
      }

      if (!rec.isShipNode && rec.scriptArtifactsKnown && !rec.scriptArtifacts.empty()) {
        QVector<RealmViewerWidget::Artifact> arts;
        for (std::uint32_t artId : rec.scriptArtifacts) {
          const QString artName = grimoireAdapter_.artifactName(artId);
          bool collected = ownedArtifacts.count(artId) > 0u;
          if (!collected && progIt != state_.regionProgress.end()) {
            const auto &col = progIt->second.collectedArtifacts;
            collected = std::find(col.begin(), col.end(), artId) != col.end();
          }
          arts.push_back({QStringLiteral("artifact-%1").arg(artId), artName, collected});
        }
        uiReg.artifacts = std::move(arts);
      }

      // Enemy wizard figure standing beside their banner on unlocked uncompleted regions.
      if (!rec.isShipNode && !completed && unlocked) {
        RealmViewerWidget::MapWizard enemy;
        enemy.wizardIndex = rec.initialOwnerWizard;
        enemy.iconIndex = std::clamp(rec.initialWizardIcon, 0, 7);
        enemy.locationArtwork = rec.regionNumber;
        enemy.isPlayer = false;
        enemy.ownsLocation = true;
        enemy.visible = true;
        model.wizards[std::size_t(r)].push_back(std::move(enemy));
      }

      model.regions[std::size_t(r)].push_back(std::move(uiReg));
    }

    // Player wizard figure (Young Cornelius in Celtic, Adult in Greek, Elder in Medieval).
    RealmViewerWidget::MapWizard player;
    player.wizardIndex = 0;
    player.iconIndex = r;
    player.locationArtwork = playerArtwork;
    player.isPlayer = true;
    player.ownsLocation = playerOwnsLocation;
    player.visible = true;
    player.name = state_.wizardName;
    model.wizards[std::size_t(r)].push_back(std::move(player));
  }
  return model;
}

void PureNativeCampaignWindow::refreshRealmViewerModel() {
  if (!realmViewer_)
    return;
  QString err;
  realmViewer_->setCampaign(buildRealmViewerModel(), &err);
}

void PureNativeCampaignWindow::updateRealmViewerTitleAndStatus() {
  static const std::array<const char *, 3> kRealmNames{"Celtic", "Greek", "Medieval"};
  const int realmIdx = std::clamp(state_.activeRealm, 0, 2);
  const QString realmName = QLatin1String(kRealmNames[std::size_t(realmIdx)]);
  setWindowTitle(QStringLiteral("Magic & Mayhem • Realm Viewer — %1").arg(realmName));
  if (state_.isCampaignCompleted()) {
    statusBar()->showMessage(
        QStringLiteral("Campaign Complete — All realms conquered! • %1 (%2) • %3 XP • %4/%5 regions cleared (%6 Realm)")
            .arg(state_.wizardName, state_.wizardRating())
            .arg(state_.experiencePoints)
            .arg(qulonglong(state_.completedRegionCount()))
            .arg(qulonglong(mnm::game::kTotalCampaignRegions))
            .arg(realmName));
  } else {
    statusBar()->showMessage(
        QStringLiteral("%1 Realm • %2 (%3) • %4 XP • %5 regions cleared — Select a region flag to enter battle.")
            .arg(realmName, state_.wizardName, state_.wizardRating())
            .arg(state_.experiencePoints)
            .arg(qulonglong(state_.completedRegionCount())));
  }
}

bool PureNativeCampaignWindow::openRealmViewer(QString *error) {
  teardownActiveBattle();
  if (!realmViewer_) {
    realmViewer_ = new RealmViewerWidget(stack_);
    realmViewer_->setInstantTravel(options_.smokeTest);
    realmViewer_->setSmoothScaling(nativeOptions_.scaling == PreferencesWidget::Scaling::Smooth);
    stack_->addWidget(realmViewer_);
    connect(realmViewer_, &RealmViewerWidget::cancelled, this, [this] {
      playUiSfx(UiSfx::Click);
      dismissRealmTutorial(false);
      showMainMenu();
    });
    connect(realmViewer_, &RealmViewerWidget::realmChanged, this,
            [this](RealmViewerWidget::Realm realm) {
              playUiSfx(UiSfx::PageTurn);
              state_.activeRealm = int(realm);
              updateRealmViewerTitleAndStatus();
            });
    connect(realmViewer_, &RealmViewerWidget::selectionChanged, this, [this](const QString &id) {
      playUiSfx(UiSfx::RegionSelect);
      if (state_.activeRealm >= 0 && state_.activeRealm <= 2) {
        state_.selectedRegionIds[std::size_t(state_.activeRealm)] = id;
        if (const auto *rec = findRegion(id);
            rec && state_.isRegionUnlocked(rec->realmIndex, rec->regionNumber)) {
          state_.playerLocationByRealm[std::size_t(state_.activeRealm)] = rec->regionNumber;
        }
      }
    });
    connect(realmViewer_, &RealmViewerWidget::regionBlocked, this, [this](const QString &) {
      playUiSfx(UiSfx::Blocked);
    });
    auto handleRegionOpen = [this](const RealmViewerWidget::Request &req) {
      playUiSfx(UiSfx::Click);
      dismissRealmTutorial(false);
      QString err;
      if (!openRegionEntry(req.regionId, &err))
        statusBar()->showMessage(QStringLiteral("Region Entry failed: %1").arg(err));
    };
    connect(realmViewer_, &RealmViewerWidget::regionRequested, this, handleRegionOpen);
    connect(realmViewer_, &RealmViewerWidget::replayRequested, this, handleRegionOpen);
    connect(realmViewer_, &RealmViewerWidget::shipTravelRequested, this,
            [this](RealmViewerWidget::Realm targetRealm) {
              const int targetIdx = std::clamp(int(targetRealm), 0, 2);
              if (!state_.isRealmUnlocked(targetIdx)) {
                playUiSfx(UiSfx::Blocked);
                return;
              }
              playUiSfx(UiSfx::PageTurn);
              dismissRealmTutorial(false);
              if (options_.enableCutscenes && !options_.smokeTest) {
                if (playRealmCutscene(targetIdx, [this, targetIdx] {
                      state_.activeRealm = targetIdx;
                      QString err;
                      openRealmViewer(&err);
                    })) {
                  return;
                }
              }
              state_.activeRealm = targetIdx;
              QString err;
              openRealmViewer(&err);
            });
    connect(realmViewer_, &RealmViewerWidget::auxiliaryRequested, this,
            [this](RealmViewerWidget::AuxiliaryAction action) {
              playUiSfx(UiSfx::Click);
              dismissRealmTutorial(false);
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
                ok = openMiniMenu(&err);
                break;
              case RealmViewerWidget::AuxiliaryAction::SpellResearch:
                ok = openSpellResearch(&err);
                break;
              }
              if (!ok)
                statusBar()->showMessage(QStringLiteral("Screen failed: %1").arg(err));
            });

    realmViewer_->installEventFilter(this);
    realmTutorialCard_ = new NativeDialogueCardWidget(realmViewer_);
    realmTutorialCard_->setFocusPolicy(Qt::StrongFocus);
    realmTutorialCard_->installEventFilter(this);
    realmTutorialCard_->loadAssets(assetsRootQt_);
    connect(realmTutorialCard_, &NativeDialogueCardWidget::advanceRequested, this,
            [this](std::uint32_t) {
              playUiSfx(UiSfx::PageTurn);
              if (realmTutorialIndex_ + 1 < realmTutorialDialogs_.size()) {
                showRealmTutorialCardAt(realmTutorialIndex_ + 1);
              } else {
                dismissRealmTutorial(true);
              }
            });
    connect(realmTutorialCard_, &NativeDialogueCardWidget::skipRequested, this, [this] {
      playUiSfx(UiSfx::Click);
      dismissRealmTutorial(true);
    });
  }

  realmViewer_->setSmoothScaling(nativeOptions_.scaling == PreferencesWidget::Scaling::Smooth);
  if (!realmViewer_->loadAssets(assetsRootQt_, error))
    return false;
  if (!realmViewer_->setCampaign(buildRealmViewerModel(), error))
    return false;

  if (music_)
    music_->enterRealmMap(150);
  auxiliaryReturnScreen_ = Screen::RealmViewer;
  setActiveScreen(Screen::RealmViewer, realmViewer_,
                  QStringLiteral("Magic & Mayhem • Realm Viewer"));
  updateRealmViewerTitleAndStatus();
  realmViewer_->focusFirstControl();
  if (!state_.realmTutorialSeen && !realmTutorialDialogs_.isEmpty() && !options_.smokeTest) {
    startRealmMapTutorial();
  } else {
    dismissRealmTutorial(false);
  }
  return true;
}

bool PureNativeCampaignWindow::startRealmMapTutorial() {
  if (!realmViewer_ || !realmTutorialCard_ || realmTutorialDialogs_.isEmpty())
    return false;
  showRealmTutorialCardAt(0);
  return true;
}

void PureNativeCampaignWindow::showRealmTutorialCardAt(int index) {
  if (!realmViewer_ || !realmTutorialCard_ || index < 0 ||
      index >= realmTutorialDialogs_.size()) {
    dismissRealmTutorial(true);
    return;
  }
  realmTutorialIndex_ = index;
  const auto &dlg = realmTutorialDialogs_[index];
  const QSize vpSize = realmViewer_->size().isEmpty() ? QSize(800, 600) : realmViewer_->size();
  const QRect canvas = realmViewer_->contentRect();
  const QRectF imageRect =
      canvas.isEmpty() ? QRectF(0, 0, vpSize.width(), vpSize.height()) : QRectF(canvas);

  HudDialogueCardSnapshot card;
  card.active = true;
  card.eventId = std::uint32_t(index + 1);
  card.style = std::uint32_t(std::clamp(dlg.speechBoxNum, 1, 33));
  card.canvas = QSize(800, 600);
  const QRect defaultPanel = realmTutorialCard_->speechBoxDefaultPanel(int(card.style));
  QRect panel = defaultPanel.isEmpty() ? QRect(145, 210, 510, 180) : defaultPanel;
  // SpeechBox default X offsets account for the in-battle left HUD sidebar; center cleanly
  // on the 800x600 Realm Map canvas so the card never clips the right edge.
  if (panel.width() > 760)
    panel.setWidth(760);
  const int centeredX = std::clamp((800 - panel.width()) / 2, 20, std::max(20, 800 - panel.width() - 20));
  const int clampedY = std::clamp(panel.top(), 80, std::max(80, 536 - panel.height()));
  panel.moveTopLeft(QPoint(centeredX, clampedY));
  card.panel = panel;
  card.heading = dlg.name;
  card.portrait = dlg.face;
  card.body = dlg.speech;
  realmTutorialCard_->applyCard(card, imageRect, QSize(800, 600));
  realmTutorialCard_->raise();
  realmTutorialCard_->setFocus(Qt::OtherFocusReason);
}

void PureNativeCampaignWindow::dismissRealmTutorial(bool markSeen) {
  realmTutorialIndex_ = -1;
  if (markSeen)
    state_.realmTutorialSeen = true;
  if (realmTutorialCard_)
    realmTutorialCard_->clearCard();
  if (screen_ == Screen::RealmViewer && realmViewer_)
    realmViewer_->focusFirstControl();
}

bool PureNativeCampaignWindow::openRegionEntry(const QString &regionId, QString *error) {
  const auto *rec = findRegion(regionId);
  if (!rec || rec->isShipNode) {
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
      playUiSfx(UiSfx::Click);
      const auto current = regionEntry_->region();
      state_.regionDifficulties[current.id] = int(current.difficulty);
      QString err;
      openRealmViewer(&err);
    });
    connect(regionEntry_, &RegionEntryWidget::difficultyChanged, this,
            [this](RegionEntryWidget::Difficulty diff) {
              playUiSfx(UiSfx::Click);
              state_.regionDifficulties[regionEntry_->region().id] = int(diff);
            });
    connect(regionEntry_, &RegionEntryWidget::enterRequested, this,
            [this](const RegionEntryWidget::Request &req) {
              playUiSfx(UiSfx::RegionSelect);
              QString err;
              if (!launchRegionBattle(req.regionId, int(req.difficulty), &err)) {
                playUiSfx(UiSfx::Blocked);
                statusBar()->showMessage(QStringLiteral("Battle launch failed: %1").arg(err));
              }
            });
    connect(regionEntry_, &RegionEntryWidget::auxiliaryRequested, this,
            [this](RegionEntryWidget::AuxiliaryAction action) {
              auxiliaryReturnScreen_ = Screen::RegionEntry;
              QString err;
              bool ok = false;
              switch (action) {
              case RegionEntryWidget::AuxiliaryAction::Grimoire:
                playUiSfx(UiSfx::PageTurn);
                ok = openGrimoire(&err);
                break;
              case RegionEntryWidget::AuxiliaryAction::Spellbox:
                playUiSfx(UiSfx::Click);
                ok = openSpellbox(&err);
                break;
              case RegionEntryWidget::AuxiliaryAction::Character:
                playUiSfx(UiSfx::Click);
                ok = openCharacterScreen(&err);
                break;
              }
              if (!ok) {
                playUiSfx(UiSfx::Blocked);
                statusBar()->showMessage(QStringLiteral("Screen failed: %1").arg(err));
              }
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
  if (const auto progIt = state_.regionProgress.find(rec->id);
      progIt != state_.regionProgress.end() && progIt->second.victories > 0u) {
    statusBar()->showMessage(
        QStringLiteral("%1 — Cleared (best %2 XP on %3). Pick difficulty or open Spell Box/Character/Grimoire, then press Enter.")
            .arg(rec->name)
            .arg(progIt->second.bestExperience)
            .arg(difficultyDisplayName(progIt->second.highestDifficulty)));
  } else {
    statusBar()->showMessage(
        QStringLiteral("%1 — Pick difficulty or prepare in Spell Box/Character/Grimoire, then press Enter to start battle.")
            .arg(rec->name));
  }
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
  spec.onAudioMuteToggled = [this](bool muted) { setCampaignMusicMuted(muted); };

  try {
    battle_ = createEmbeddedPureNativeBattle(std::move(spec), stack_);
  } catch (const std::exception &e) {
    tutorialActive_ = false;
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }

  stack_->addWidget(battle_);
  playUiSfx(UiSfx::InterfaceEnter);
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
  if (!rec || rec->isShipNode) {
    if (error)
      *error = QStringLiteral("Unknown campaign region: %1").arg(regionId);
    return false;
  }

  teardownActiveBattle();
  activeBattleRegion_ = *rec;
  state_.activeRealm = std::clamp(rec->realmIndex, 0, 2);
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
    spec.mission.completedRegions = state_.progression.completedGlobalRegions();
    spec.mission.deadCampaignCharacters = state_.deadCampaignCharacters;
    spec.mission.initialCampaignFlags = state_.campaignScriptFlags;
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
  spec.onAudioMuteToggled = [this](bool muted) { setCampaignMusicMuted(muted); };

  try {
    battle_ = createEmbeddedPureNativeBattle(std::move(spec), stack_);
  } catch (const std::exception &e) {
    activeBattleRegion_.reset();
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }

  stack_->addWidget(battle_);
  playUiSfx(UiSfx::InterfaceEnter);
  if (music_)
    music_->enterBattleForLabel(rec->scenarioId, 150);

  setActiveScreen(Screen::Battle, battle_,
                  QStringLiteral("Magic & Mayhem • %1 (%2)")
                      .arg(rec->name, difficultyDisplayName(activeBattleDifficulty_)));
  return true;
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
      missionLoot.maxScriptedExperience =
          carryover.maxScriptedExperience > 0
              ? std::uint32_t(std::min<std::int64_t>(carryover.maxScriptedExperience, 5000))
              : 0u;
      missionLoot.awardedIngredients = carryover.awardedIngredients;
      missionLoot.gainedItems = carryover.gainedItems;
      missionLoot.permanentlyDeadCharacters = carryover.permanentlyDeadCharacters;
      missionLoot.activeScriptFlags = carryover.activeScriptFlags;
      missionLoot.observedSpecies = carryover.observedSpecies;
      missionLoot.observedSpells = carryover.observedSpells;
      missionLoot.observedArtifacts = carryover.observedArtifacts;
    }
  }

  const auto region = *activeBattleRegion_;
  if (missionLoot.maxScriptedExperience == 0u && region.scriptMaxExperienceKnown)
    missionLoot.maxScriptedExperience = region.scriptMaxExperience;
  const int difficulty = activeBattleDifficulty_;
  lastBattleRegionId_ = region.id;
  lastBattleDifficulty_ = difficulty;
  const std::array<int, 3> counts{
      int(mnm::game::kCelticPlayableRegions),
      int(mnm::game::kGreekPlayableRegions),
      int(mnm::game::kMedievalPlayableRegions),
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

  const auto battleStats =
      battle_ ? inspectEmbeddedPureNativeBattleMatchStats(battle_) : PureNativeBattleMatchStats{};
  std::optional<std::filesystem::path> replayForResult = battleStats.replayPath;
  if (replayForResult && !std::filesystem::is_regular_file(*replayForResult))
    replayForResult.reset();
  lastResultReplayPath_ = replayForResult;

  teardownActiveBattle();

  if (!battleResult_) {
    battleResult_ = new BattleResultWidget(stack_);
    stack_->addWidget(battleResult_);
    connect(battleResult_, &BattleResultWidget::continueRequested, this, [this] {
      playUiSfx(UiSfx::Click);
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
    connect(battleResult_, &BattleResultWidget::watchReplayRequested, this, [this] {
      playUiSfx(UiSfx::Click);
      if (!lastResultReplayPath_ || !std::filesystem::is_regular_file(*lastResultReplayPath_)) {
        statusBar()->showMessage(QStringLiteral("Recorded replay file is no longer available."));
        return;
      }
      QString replayErr;
      if (!watchReplay(*lastResultReplayPath_, &replayErr)) {
        statusBar()->showMessage(QStringLiteral("Failed to open replay: %1").arg(replayErr));
      }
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
  if (victory && !summary.firstClear) {
    display.rewards[std::size_t(row++)] = {
        QStringLiteral("Replay score (%1)").arg(difficultyDisplayName(summary.difficulty)),
        QString::number(summary.runExperience),
    };
    display.rewards[std::size_t(row++)] = {
        QStringLiteral("Previous best"),
        QString::number(summary.previousBestExperience),
    };
    if (summary.scriptedExperience > 0 && row < 7) {
      display.rewards[std::size_t(row++)] = {
          QStringLiteral("Mission quest bonus"),
          QString::number(summary.scriptedExperience),
      };
    }
    if (row < 7) {
      display.rewards[std::size_t(row++)] = {
          summary.totalAwarded > 0 ? QStringLiteral("XP improvement awarded")
                                   : QStringLiteral("XP improvement (best already matched)"),
          QStringLiteral("+%1").arg(summary.totalAwarded),
      };
    }
  } else {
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
  }
  for (std::uint32_t ingId : summary.newlyGainedIngredients) {
    if (row >= 7)
      break;
    display.rewards[std::size_t(row++)] = {
        QStringLiteral("Ingredient: %1").arg(grimoireAdapter_.ingredientName(ingId)),
        QStringLiteral("NEW"),
    };
  }
  for (std::uint32_t artId : summary.newlyGainedArtifacts) {
    if (row >= 7)
      break;
    display.rewards[std::size_t(row++)] = {
        QStringLiteral("Artifact: %1").arg(grimoireAdapter_.artifactName(artId)),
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
    // Leave display.rating empty on Victory so the bottom-right totals pill box renders XP gained.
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
            : QStringLiteral("%1%2 withdrew from %3 without earning XP. "
                             "Return to Realm Viewer to regroup or retry.")
                  .arg(defeatReason, state_.wizardName, region.name);
    // Victory artwork has the dedicated bottom-right totals pill box (and summary already includes
    // wizardRating); Defeat artwork has no pill box and displays Rating at bottom-left.
    if (!victory)
      display.rating = state_.wizardRating();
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
    statParts.push_back(QStringLiteral("Foes Defeated %1").arg(battleStats.enemiesDefeated));
    statParts.push_back(QStringLiteral("Allies Lost %1").arg(battleStats.friendlyUnitsLost));
    display.matchStats = statParts.join(QStringLiteral("  •  "));
  }
  display.canWatchReplay =
      lastResultReplayPath_.has_value() && std::filesystem::is_regular_file(*lastResultReplayPath_);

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
  if (victory) {
    statusBar()->showMessage(
        QStringLiteral("Awarded +%1 XP (%2 total available). Press Continue to return to the Realm Viewer.")
            .arg(summary.totalAwarded)
            .arg(state_.experiencePoints));
  } else {
    statusBar()->showMessage(
        QStringLiteral("Defeat on %1 (%2 XP available). Press Continue to return to the Realm Viewer.")
            .arg(region.name)
            .arg(state_.experiencePoints));
  }
}

bool PureNativeCampaignWindow::retryLastBattle(QString *error) {
  if (!lastBattleRegionId_.has_value()) {
    if (error)
      *error = QStringLiteral("No previous campaign battle to retry");
    return false;
  }
  return launchRegionBattle(*lastBattleRegionId_, lastBattleDifficulty_, error);
}
