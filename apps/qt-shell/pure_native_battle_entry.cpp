#include "pure_native_battle.hpp"
#include "pure_native_battle_entry.hpp"
#include <QApplication>
#include <QTimer>
#include <cstdio>
#include <utility>

using namespace mnm;
using namespace mnm::scene;

QWidget *createEmbeddedPureNativeBattle(PureNativeEmbeddedBattleSpec spec, QWidget *parent) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = std::move(spec.assetsRoot);
  opts.mode = encounter::BattleMode::roster;
  opts.commander = spec.commander;
  opts.realmScenario = std::move(spec.realmScenario);
  opts.multiplayerRegionId = spec.multiplayerRegionId;
  opts.wizards = std::move(spec.wizards);
  opts.wizardDisplayNames = std::move(spec.wizardDisplayNames);
  opts.wizardPortraitIndices = std::move(spec.wizardPortraitIndices);
  opts.wizardColourIndices = std::move(spec.wizardColourIndices);
  opts.summonRoster = std::move(spec.summonRoster);
  opts.spellbox = std::move(spec.spellbox);
  opts.mission = std::move(spec.mission);
  opts.startingManaOverride = spec.startingManaOverride;
  opts.poolCapacityOverride = spec.poolCapacityOverride;
  opts.fullSpellbookOverride = spec.fullSpellbookOverride;
  opts.strategicAiOverride = spec.strategicAiOverride;
  opts.powerPointsOnlyOverride = spec.powerPointsOnlyOverride;
  opts.quickBattlePlacesOfPower = spec.quickBattlePlacesOfPower;
  opts.quickBattleManaSprites = spec.quickBattleManaSprites;
  opts.quickBattleArtefacts = spec.quickBattleArtefacts;
  opts.quickBattleHealth = spec.quickBattleHealth;
  opts.quickBattleControlLimit = spec.quickBattleControlLimit;
  opts.quickBattleLives = spec.quickBattleLives;
  opts.quickBattleGameTime = spec.quickBattleGameTime;
  opts.quickBattleHandicaps = spec.quickBattleHandicaps;
  opts.quickBattleNoInitialGuards = spec.quickBattleNoInitialGuards;
  opts.pe32DualOwnerBrain = spec.pe32DualOwnerBrain;
  opts.localOwner = spec.localOwner;
  opts.lockstepClient = spec.lockstepClient;
  opts.awaitingReconnectSnapshot = spec.awaitingReconnectSnapshot;
  opts.spectatorMode = spec.spectatorMode;
  opts.exitButtonText = std::move(spec.exitButtonText);
  opts.seed = spec.seed;
  opts.enableAudio = spec.enableAudio;
  opts.silentAudio = spec.silentAudio;
  opts.scaling = spec.scaling;
  opts.campaignEmbedded = true;
  opts.openingDialogue = std::move(spec.openingDialogue);
  opts.initialPreferences = spec.initialPreferences;
  opts.initialNativeOptions = spec.initialNativeOptions;
  opts.creatureTitlesVisible = spec.creatureTitlesVisible;
  opts.checkpoint = std::move(spec.checkpoint);
  opts.checkpointDir = std::move(spec.checkpointDir);
  opts.replayPath = std::move(spec.replayPath);
  opts.autoSaveReplayDir = std::move(spec.autoSaveReplayDir);

  auto *window = new PureNativeBattleWindow(std::move(opts), parent);
  if (spec.onOutcomeContinued) {
    QObject::connect(window, &PureNativeBattleWindow::battleOutcomeContinued, window,
                     [cb = std::move(spec.onOutcomeContinued)](bool victory,
                                                               std::uint32_t ticksElapsed) {
                       cb(victory, ticksElapsed);
                     });
  }
  if (spec.onExitRequested) {
    QObject::connect(window, &PureNativeBattleWindow::exitBattleRequested, window,
                     [cb = std::move(spec.onExitRequested)] { cb(); });
  }
  if (spec.onMenuRequested) {
    QObject::connect(window, &PureNativeBattleWindow::menuRequested, window,
                     [cb = std::move(spec.onMenuRequested)] { cb(); });
  }
  if (spec.onDialogueActiveChanged) {
    QObject::connect(window, &PureNativeBattleWindow::dialogueActiveChanged, window,
                     [cb = std::move(spec.onDialogueActiveChanged)](bool active) { cb(active); });
  }
  if (spec.onReplaySaved) {
    QObject::connect(window, &PureNativeBattleWindow::replaySaved, window,
                     [cb = std::move(spec.onReplaySaved)](const QString &p) {
                       cb(std::filesystem::path(p.toStdString()));
                     });
  }
  if (spec.onCheckpointSaved) {
    QObject::connect(window, &PureNativeBattleWindow::checkpointSaved, window,
                     [cb = std::move(spec.onCheckpointSaved)](const QString &p) {
                       cb(std::filesystem::path(p.toStdString()));
                     });
  }
  if (spec.onFullscreenToggled) {
    QObject::connect(window, &PureNativeBattleWindow::fullscreenToggled, window,
                     [cb = std::move(spec.onFullscreenToggled)](bool fs) { cb(fs); });
  }
  if (spec.onPerformanceHudToggled) {
    QObject::connect(window, &PureNativeBattleWindow::performanceHudToggled, window,
                     [cb = std::move(spec.onPerformanceHudToggled)](bool vis) { cb(vis); });
  }
  if (spec.onAudioMuteToggled) {
    QObject::connect(window, &PureNativeBattleWindow::audioQuickMuteToggled, window,
                     [cb = std::move(spec.onAudioMuteToggled)](bool muted) { cb(muted); });
  }
  return window;
}

void initializeEmbeddedPureNativeBattleForTests(QWidget *battleWidget) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->initializeForTests();
}

bool isEmbeddedPureNativeBattleReady(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w && w->isSessionReady();
}

void applyEmbeddedPureNativeBattlePreferences(QWidget *battleWidget,
                                              const PreferencesWidget::Settings &settings,
                                              bool creatureTitles) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->applyPreferences(settings, creatureTitles);
}

void applyEmbeddedPureNativeBattleNativeOptions(QWidget *battleWidget,
                                                const PreferencesWidget::NativeOptions &options) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->applyNativeOptions(options);
}

void previewEmbeddedPureNativeBattleAudio(QWidget *battleWidget, int channel, int value) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->previewAudioLevel(channel, value);
}

void previewEmbeddedPureNativeBattleChannelAudio(QWidget *battleWidget, int channel, int value) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->previewChannelAudioLevel(channel, value);
}

EmbeddedPureNativeBattleSummary inspectEmbeddedPureNativeBattleForTests(const QWidget *battleWidget) {
  EmbeddedPureNativeBattleSummary out;
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  if (!w || !w->isSessionReady() || !w->session())
    return out;
  out.ready = true;
  out.seed = w->session()->committed().seed;
  if (const auto status = w->session()->battle()) {
    out.realmLabel = status->realmLabel;
    out.mana = status->mana;
    out.maxMana = status->maximumMana;
    out.spellbookEnabled = status->spellbookEnabled;
    out.powerBattle = status->power.has_value();
    out.summonSpells.reserve(status->summonSpells.size());
    for (const auto &entry : status->summonSpells)
      out.summonSpells.push_back(entry.spellId);
    out.wizardCount = unsigned(status->wizards.size());
    out.survivingFactions = status->survivingFactions;
    out.wizardTeams.reserve(status->wizards.size());
    out.wizardNames.reserve(status->wizards.size());
    for (const auto &ws : status->wizards) {
      out.wizardTeams.push_back(ws.team);
      out.wizardNames.push_back(ws.name);
    }
  }
  if (const auto *ms = w->session()->missionSession()) {
    out.isMission = true;
    out.missionDifficulty = ms->runner().config().difficulty;
    out.scenarioTick = ms->runner().elapsedTicks();
    out.completedEvents = ms->runner().completedEventCount();
    for (const auto &p : ms->portals()) {
      if (p.open)
        ++out.openPortals;
    }
    const auto &cont = ms->continuation();
    out.creaturePoolSize = cont.world.creatures.size();
    if (!cont.world.creatures.empty())
      out.playerMaxHealth = cont.world.creatures[0].ai.maximumHealth;
    if (cont.native.wizards && !cont.native.wizards->controllers.empty()) {
      const auto &ctrl0 = cont.native.wizards->controllers[0];
      out.playerControlLimit = ctrl0.spellbook.controlLimit;
      out.playerTalismans = ctrl0.spellbook.talismanCounts;
      for (unsigned id = 0u; id < 21u; ++id) {
        if (ctrl0.spellbook.ingredients[id] > 0u)
          out.playerOwnedIngredients.push_back(id);
      }
    }
    out.completedRegions = ms->buildWorldView().completedRegions;
    for (const auto &obj : cont.native.worldObjects) {
      if (obj.active)
        ++out.activeWorldObjects;
    }
    for (const auto &cr : cont.world.creatures) {
      if (cr.ai.active)
        out.totalInventoryItems += cr.inventoryCount;
    }
  }
  return out;
}

EmbeddedPureNativeTutorialSnapshot inspectEmbeddedPureNativeBattleTutorialForTests(
    const QWidget *battleWidget) {
  EmbeddedPureNativeTutorialSnapshot out;
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  if (!w || !w->isSessionReady() || !w->session())
    return out;
  out.roofRemovalActive = w->isRoofRemovalActive();
  const auto *ms = w->session()->missionSession();
  if (!ms)
    return out;
  out.isMission = true;
  out.pausedForDialogue = ms->pausedForDialogue();
  if (const auto dlg = ms->pendingDialogue()) {
    out.pendingDialogueEventId = dlg->eventId;
    out.pendingDialogueSpeaker = QString::fromStdString(
        !dlg->action.speakerName.empty() ? dlg->action.speakerName : dlg->action.speakingCharacter);
    out.pendingDialogueText = QString::fromStdString(dlg->action.speech);
  }
  const auto view = ms->buildWorldView();
  out.observedInterfaceCommands.assign(view.observedInterfaceCommands.begin(),
                                       view.observedInterfaceCommands.end());
  out.observedTutorialCommands.assign(view.observedTutorialCommands.begin(),
                                      view.observedTutorialCommands.end());
  out.selectedTutorialSpell = view.selectedTutorialSpell;
  out.selectedCreatureType = view.selectedCreatureType;
  return out;
}

void stepEmbeddedPureNativeBattleForTests(QWidget *battleWidget, int ticks) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->stepSimulationTicksForTests(ticks);
}

bool stepEmbeddedPureNativeBattleLockstepTickForTests(QWidget *battleWidget) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->stepLockstepTickForTests();
}

bool isEmbeddedPureNativeBattleSpectatorMode(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w && w->isSpectatorMode();
}

std::uint32_t embeddedPureNativeBattleTick(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return (w && w->session()) ? w->session()->tick() : 0u;
}

QString embeddedPureNativeBattleNetworkHudText(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->networkHudText() : QString{};
}

QString embeddedPureNativeBattleChatLogText(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->multiplayerChatLogText() : QString{};
}

void cycleEmbeddedPureNativeBattlePerspectiveForTests(QWidget *battleWidget) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->cycleReplayPerspective();
}

void setEmbeddedPureNativeBattlePerspectiveForTests(QWidget *battleWidget,
                                                    std::optional<int> owner,
                                                    bool revealAllFow) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->setReplayPerspective(owner, revealAllFow, true);
}

std::optional<int> embeddedPureNativeBattleObserverOwner(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->replayObserverOwner() : std::nullopt;
}

bool embeddedPureNativeBattleRevealAllFow(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w && w->replayRevealAllFow();
}

QString embeddedPureNativeBattleObserverScoreboardText(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->observerScoreboardText() : QString{};
}

void setEmbeddedPureNativeBattleObserverScoreboardVisibleForTests(QWidget *battleWidget,
                                                                  bool visible) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->setObserverScoreboardVisible(visible);
}

std::size_t embeddedPureNativeBattleMinimapPingCount(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return (w && w->hud().minimap()) ? w->hud().minimap()->activePingCount() : 0u;
}

bool triggerEmbeddedPureNativeBattleAllyPingForTests(QWidget *battleWidget, int x, int y, int z) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->sendMultiplayerAlliedPing({x, y, z});
}

bool sendEmbeddedPureNativeBattleChatForTests(QWidget *battleWidget, const QString &text,
                                              bool teamOnly) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->sendMultiplayerChatLine(text, teamOnly);
}

std::size_t embeddedPureNativeBattleRecordedReplayInputCount(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->recordedReplayInputCount() : 0u;
}

bool isEmbeddedPureNativeBattleReplayFinalHashVerified(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w && w->isReplayFinalHashVerified();
}

bool acknowledgeEmbeddedPureNativeBattleDialogueForTests(QWidget *battleWidget) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->acknowledgeActiveMissionDialogue();
}

void triggerEmbeddedPureNativeBattleSpellForTests(QWidget *battleWidget, unsigned spellId) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->triggerSpellForTests(spellId);
}

void toggleEmbeddedPureNativeBattleRoofRemovalForTests(QWidget *battleWidget) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->toggleRoofRemoval();
}

void rotateEmbeddedPureNativeBattleCameraForTests(QWidget *battleWidget, bool clockwise) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->rotateCamera(clockwise);
}

PureNativeMissionOutcomeCarryover inspectEmbeddedPureNativeBattleCarryover(
    const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->missionOutcomeCarryover() : PureNativeMissionOutcomeCarryover{};
}

std::vector<PureNativeQuickBattleWizardScore> inspectEmbeddedPureNativeBattleQuickBattleScores(
    const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->quickBattleWizardScores() : std::vector<PureNativeQuickBattleWizardScore>{};
}

PureNativeBattleMatchStats inspectEmbeddedPureNativeBattleMatchStats(
    const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->battleMatchStats() : PureNativeBattleMatchStats{};
}

void setEmbeddedPureNativeBattleScaling(QWidget *battleWidget, GlViewport::Scaling scaling) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->setViewportScaling(scaling);
}

GlViewport::Scaling embeddedPureNativeBattleScaling(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->viewport().scaling() : GlViewport::Scaling::Sharp;
}

void pauseEmbeddedPureNativeBattle(QWidget *battleWidget) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->pauseBattle();
}

void resumeEmbeddedPureNativeBattle(QWidget *battleWidget) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->resumeBattle();
}

bool isEmbeddedPureNativeBattleRunning(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w && w->isBattleRunning();
}

void setEmbeddedPureNativeBattleInputSuspended(QWidget *battleWidget, bool suspended) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->setInputSuspended(suspended);
}

bool saveEmbeddedPureNativeBattleReplay(QWidget *battleWidget, const std::filesystem::path &path) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->saveReplayTo(path);
}

bool isEmbeddedPureNativeBattleReplayMode(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w && w->isReplayMode();
}

bool seekEmbeddedPureNativeBattleReplay(QWidget *battleWidget, std::uint32_t targetTick) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->seekReplayTo(targetTick);
}

bool quickSaveEmbeddedPureNativeBattle(QWidget *battleWidget, QString *error) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->quickSaveCheckpoint(error);
}

bool quickLoadEmbeddedPureNativeBattle(QWidget *battleWidget, QString *error) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->quickLoadCheckpoint(error);
}

std::optional<std::filesystem::path> lastEmbeddedPureNativeBattleQuickSave(
    const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->lastQuickSavePath() : std::nullopt;
}

int runPureNativeBattle(QApplication &app, const QString &modeName, const QString &assetsRoot,
                        std::uint32_t seed, const QString &checkpoint, bool commander,
                        bool fullscreen, GlViewport::Scaling scaling,
                        const QString &benchmarkReport, unsigned benchmarkTicks, bool smokeTest,
                        const QString &realmScenario, const QString &speciesCsv,
                        bool enableAudio) {
  PureNativeBattleOptions battleOpts;
  battleOpts.assetsRoot = assetsRoot.toStdString();
  battleOpts.seed = seed;
  battleOpts.commander = commander;
  battleOpts.enableAudio = enableAudio;
  battleOpts.fullscreen = fullscreen;
  battleOpts.scaling = scaling;
  battleOpts.benchmarkTicks = benchmarkTicks;
  battleOpts.smokeTest = smokeTest;
  if (!checkpoint.isEmpty())
    battleOpts.checkpoint = checkpoint.toStdString();
  if (!benchmarkReport.isEmpty())
    battleOpts.benchmarkReport = benchmarkReport.toStdString();

  const auto lowerMode = modeName.trimmed().toLower();
  if (lowerMode == QStringLiteral("mission")) {
    battleOpts.mode = encounter::BattleMode::roster;
    battleOpts.commander = true;
    battleOpts.mission.enabled = true;
    battleOpts.mission.realm = "Celtic";
    battleOpts.mission.regionId = 1;
    battleOpts.mission.difficulty = 1;
    if (!realmScenario.isEmpty()) {
      const auto parts = realmScenario.split(QLatin1Char(':'), Qt::SkipEmptyParts);
      int offset = (!parts.isEmpty() && parts[0].compare(QStringLiteral("mission"), Qt::CaseInsensitive) == 0) ? 1 : 0;
      if (offset < parts.size())
        battleOpts.mission.realm = parts[offset].toStdString();
      if (offset + 1 < parts.size()) {
        bool ok = false;
        const int rid = parts[offset + 1].toInt(&ok);
        if (ok && rid >= 1)
          battleOpts.mission.regionId = rid;
      }
      if (offset + 2 < parts.size()) {
        bool ok = false;
        const int diff = parts[offset + 2].toInt(&ok);
        if (ok && diff >= 0 && diff <= 3)
          battleOpts.mission.difficulty = diff;
      }
    }
  } else if (lowerMode == QStringLiteral("spellbook")) {
    battleOpts.mode = encounter::BattleMode::roster;
    battleOpts.commander = true;
    battleOpts.realmScenario =
        realmScenario.isEmpty() ? std::string("spellbook:CFsec01")
                                : realmScenario.toStdString();
  } else if (lowerMode == QStringLiteral("realm") || !realmScenario.isEmpty()) {
    battleOpts.mode = encounter::BattleMode::roster;
    battleOpts.commander = true;
    battleOpts.realmScenario =
        realmScenario.isEmpty() ? std::string("Celtic/Forest/CFsec01")
                                : realmScenario.toStdString();
  } else {
    const auto mode = parseNativeBattleMode(modeName);
    if (!mode) {
      std::fputs("--native-battle must be spellbook, realm, standard, power, veterancy, or roster\n", stderr);
      return 2;
    }
    battleOpts.mode = *mode;
  }
  if (!speciesCsv.isEmpty()) {
    const auto parsed = mnm::shell::parseBattleSpeciesCsv(speciesCsv.toStdString());
    if (!parsed) {
      std::fputs("--battle-species must be 'all', 'all23', or comma-separated species IDs (1..23)\n",
                 stderr);
      return 2;
    }
    battleOpts.summonRoster = *parsed;
  }

  try {
    PureNativeBattleWindow window(std::move(battleOpts));
    if (fullscreen)
      window.showFullScreen();
    else
      window.show();
    return app.exec();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "Pure-native battle error: %s\n", error.what());
    return 2;
  }
}

int runPureNativeReplay(QApplication &app, const QString &replayFile, const QString &assetsRoot,
                        bool fullscreen, GlViewport::Scaling scaling, bool smokeTest,
                        bool enableAudio) {
  if (replayFile.trimmed().isEmpty()) {
    std::fputs("--native-replay requires a .mnr replay file path\n", stderr);
    return 2;
  }
  PureNativeBattleOptions battleOpts;
  battleOpts.assetsRoot = assetsRoot.toStdString();
  battleOpts.mode = encounter::BattleMode::roster;
  battleOpts.commander = true;
  battleOpts.enableAudio = enableAudio;
  battleOpts.fullscreen = fullscreen;
  battleOpts.scaling = scaling;
  battleOpts.smokeTest = smokeTest;
  battleOpts.replayPath = replayFile.toStdString();
  try {
    PureNativeBattleWindow window(std::move(battleOpts));
    if (fullscreen)
      window.showFullScreen();
    else
      window.show();
    return app.exec();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "Pure-native replay error: %s\n", error.what());
    return 2;
  }
}

struct PureNativeUiAudio::Impl {
  std::unique_ptr<mnm::shell::PureNativeBattleAudio> audio;
};

PureNativeUiAudio::PureNativeUiAudio(QObject *parent)
    : impl_(std::make_unique<Impl>()) {
  impl_->audio = std::make_unique<mnm::shell::PureNativeBattleAudio>(parent);
}

PureNativeUiAudio::~PureNativeUiAudio() = default;

bool PureNativeUiAudio::start(const std::filesystem::path &assetsRoot, bool preferSilent) {
  return impl_ && impl_->audio && impl_->audio->start(assetsRoot, preferSilent);
}

void PureNativeUiAudio::stop() {
  if (impl_ && impl_->audio)
    impl_->audio->stop();
}

void PureNativeUiAudio::setMasterVolume(std::int32_t attenuation) {
  if (impl_ && impl_->audio)
    impl_->audio->setMasterVolume(attenuation);
}

void PureNativeUiAudio::setUiChannelVolume(std::int32_t attenuation) {
  if (impl_ && impl_->audio) {
    impl_->audio->setChannelVolume(mnm::audio::AudioChannel::ui, attenuation);
    impl_->audio->setChannelVolume(mnm::audio::AudioChannel::spells, attenuation);
  }
}

bool PureNativeUiAudio::playClick() {
  return impl_ && impl_->audio &&
         impl_->audio->playPe32SoundId(822, 0, 35, mnm::audio::AudioChannel::ui);
}

bool PureNativeUiAudio::playRegionSelect() {
  return impl_ && impl_->audio &&
         impl_->audio->playPe32SoundId(821, 0, 35, mnm::audio::AudioChannel::ui);
}

bool PureNativeUiAudio::playInterfaceEnter() {
  // Exact Chaos.exe 0x0046a7af: 804 ('Interface start-enter') on battle launch.
  return impl_ && impl_->audio &&
         impl_->audio->playPe32SoundId(804, 0, 35, mnm::audio::AudioChannel::ui);
}

bool PureNativeUiAudio::playPageTurn() {
  return impl_ && impl_->audio &&
         impl_->audio->playPe32SoundId(808, 0, 35, mnm::audio::AudioChannel::ui);
}

bool PureNativeUiAudio::playBlocked() {
  return impl_ && impl_->audio && impl_->audio->play(mnm::shell::BattleAudioCue::castFail, -200);
}

bool PureNativeUiAudio::playSpellBoxCue(unsigned spellId, std::int32_t spellBoxSound) {
  if (!impl_ || !impl_->audio)
    return false;
  if (spellBoxSound > 0 && spellBoxSound < 9999 &&
      impl_->audio->playPe32SoundId(spellBoxSound, 0, 50, mnm::audio::AudioChannel::ui)) {
    return true;
  }
  if (spellId >= 1u && spellId <= 23u &&
      impl_->audio->playSpecies(spellId, mnm::audio::SpeciesSoundAction::summonAck, false, -350)) {
    return true;
  }
  if (spellId > 23u && spellId <= 103u &&
      impl_->audio->playSpell(spellId, mnm::audio::SpellSoundPhase::cast, -350)) {
    return true;
  }
  return playClick();
}

bool PureNativeUiAudio::running() const {
  return impl_ && impl_->audio && impl_->audio->running();
}

std::uint64_t PureNativeUiAudio::playedCount() const {
  return (impl_ && impl_->audio) ? impl_->audio->playedCount() : 0u;
}

std::vector<std::int32_t> PureNativeUiAudio::recentPlayedSoundIds() const {
  return (impl_ && impl_->audio) ? impl_->audio->recentPlayedSoundIds()
                                 : std::vector<std::int32_t>{};
}

void PureNativeUiAudio::clearPlayedHistory() {
  if (impl_ && impl_->audio)
    impl_->audio->clearPlayedHistory();
}

void PureNativeUiAudio::advanceClockForTests(std::uint64_t deltaMs) {
  if (impl_ && impl_->audio)
    impl_->audio->advanceClockForTests(deltaMs);
}
