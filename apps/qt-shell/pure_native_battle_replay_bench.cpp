#include "pure_native_battle_internal.hpp"
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QSlider>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace {
using namespace mnm;
using namespace mnm::scene;
using namespace mnm::shell::battle_detail;

QString formatReplayDuration(std::uint32_t tick, std::uint16_t hz) {
  const std::uint32_t safeHz = hz > 0 ? hz : 20u;
  const std::uint32_t totalSec = tick / safeHz;
  const std::uint32_t mins = totalSec / 60u;
  const std::uint32_t secs = totalSec % 60u;
  return QStringLiteral("%1:%2").arg(mins).arg(secs, 2, 10, QLatin1Char('0'));
}

game::ReplayOutcome toReplayOutcome(BattleResult result) {
  switch (result) {
  case BattleResult::victory:
    return game::ReplayOutcome::victory;
  case BattleResult::defeat:
    return game::ReplayOutcome::defeat;
  case BattleResult::playing:
    break;
  }
  return game::ReplayOutcome::inProgress;
}

QString sanitizeReplayStem(const std::string &raw) {
  QString out;
  for (char c : raw) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
        c == '_') {
      out.append(QLatin1Char(c));
    } else if (c == '/' || c == ':' || c == ' ') {
      out.append(QLatin1Char('_'));
    }
  }
  return out.isEmpty() ? QStringLiteral("battle") : out;
}


QJsonObject summarizeSeries(std::vector<double> values) {
  QJsonObject obj;
  obj["count"] = qint64(values.size());
  if (values.empty())
    return obj;
  std::sort(values.begin(), values.end());
  const auto percentile = [&](double p) {
    const double idx = p * double(values.size() - 1);
    const std::size_t lo = std::size_t(std::floor(idx));
    const std::size_t hi = std::min(values.size() - 1, lo + 1);
    const double frac = idx - double(lo);
    return values[lo] * (1.0 - frac) + values[hi] * frac;
  };
  const double sum = std::accumulate(values.begin(), values.end(), 0.0);
  obj["min"] = values.front();
  obj["median"] = percentile(0.5);
  obj["p95"] = percentile(0.95);
  obj["max"] = values.back();
  obj["mean"] = sum / double(values.size());
  return obj;
}
} // namespace

void PureNativeBattleWindow::beginReplayRecording() {
  if (!session_ || lockstepAwaitingSnapshot_)
    return;
  const auto status = session_->battle();
  std::string scenarioId;
  std::string modeName;
  std::map<std::string, std::string> meta;
  std::uint8_t playerCount = 1u;
  if (const auto m = session_->missionStatus()) {
    scenarioId = m->realm + "/Region" + std::to_string(m->regionId);
    modeName = "mission";
    meta["mission_realm"] = m->realm;
    meta["mission_region_id"] = std::to_string(m->regionId);
    meta["mission_difficulty"] = std::to_string(m->difficulty);
    meta["region_name"] = m->regionName;
  } else if (status && !status->realmLabel.empty()) {
    scenarioId = status->realmLabel;
    modeName = lockstepClient_ ? "multiplayer" : (status->spellbookEnabled ? "spellbook" : "realm");
  } else {
    scenarioId = "Celtic/Plains";
    modeName = lockstepClient_ ? "multiplayer" : nativeBattleModeName(mode_).toStdString();
  }
  if (lockstepClient_ && status && !status->wizards.empty()) {
    playerCount = static_cast<std::uint8_t>(std::clamp<std::size_t>(status->wizards.size(), 1u, 8u));
    std::string roster;
    for (std::size_t i = 0; i < status->wizards.size(); ++i) {
      if (i > 0)
        roster += ", ";
      const auto &w = status->wizards[i];
      roster += w.name.empty() ? ("Wizard " + std::to_string(i + 1u)) : w.name;
      if (!w.human)
        roster += " (AI)";
    }
    meta["players"] = std::move(roster);
  }
  const std::uint32_t seed = session_->committed().seed;
  replay_.beginRecording(*session_, std::move(scenarioId), std::move(modeName), seed, playerCount,
                         std::move(meta));
}

void PureNativeBattleWindow::maybeAutoSaveReplay(BattleResult result) {
  if (!session_ || !replay_.isRecording() || replay_.recordingAutoSaved() ||
      !options_.autoSaveReplayDir || options_.autoSaveReplayDir->empty()) {
    return;
  }
  std::error_code ec;
  std::filesystem::create_directories(*options_.autoSaveReplayDir, ec);
  if (ec)
    return;
  const auto status = session_->battle();
  const std::string label = (status && !status->realmLabel.empty())
                                ? status->realmLabel
                                : nativeBattleModeName(mode_).toStdString();
  const QString stem = sanitizeReplayStem(label);
  const auto now = std::chrono::system_clock::now();
  const auto epoch =
      std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
  const QString fname = QStringLiteral("%1-%2-s%3.mnr")
                            .arg(stem)
                            .arg(qint64(epoch))
                            .arg(session_->committed().seed);
  const auto outPath = *options_.autoSaveReplayDir / fname.toStdString();
  try {
    const auto commit = replay_.saveRecordingTo(outPath, *session_, toReplayOutcome(result), true);
    if (commit.durable) {
      replay_.markRecordingAutoSaved();
      lastAutoSavedReplayPath_ = outPath;
      Q_EMIT replaySaved(QString::fromStdString(outPath.string()));
    }
  } catch (const std::exception &) {
    // Non-fatal: keep gameplay outcome flow intact if replay disk write fails.
  }
}

std::unique_ptr<EncounterScene> PureNativeBattleWindow::restoreSceneFromReplayBytes(
    const game::Bytes &snapshotBytes) {
  const bool rasterMode = mnm::render::GlBlitter::isolatedRecoveryEnabled();
  const bool useSharedGl = !rasterMode && viewport_->ready() && viewport_->context() != nullptr;
  QOpenGLContext *shareContext = useSharedGl ? viewport_->context() : nullptr;

  if (replay_.player() && mnm::shell::isMissionReplay(replay_.player()->replay())) {
    encounter::InstalledMissionLoadOptions mopts;
    const auto &hdr = replay_.player()->header();
    mopts.realm = hdr.metadata.count("mission_realm") ? hdr.metadata.at("mission_realm")
                                                      : std::string("Celtic");
    mopts.regionId = hdr.metadata.count("mission_region_id")
                         ? std::stoi(hdr.metadata.at("mission_region_id"))
                         : 1;
    mopts.difficulty = hdr.metadata.count("mission_difficulty")
                           ? std::stoi(hdr.metadata.at("mission_difficulty"))
                           : 1;
    mopts.seed = hdr.seed;
    mopts.autoCompleteDialogue = false;
    mopts.startEnemyWizardDormant = true;
    mopts.poolCapacity = 32u;
    return EncounterScene::openMissionFromBytes(install_, mopts, snapshotBytes, shareContext);
  }
  game::State decoded = game::decodeSnapshot(snapshotBytes);
  return std::make_unique<EncounterScene>(install_, std::move(decoded), shareContext);
}

bool PureNativeBattleWindow::saveReplayTo(const std::filesystem::path &path, QString *error) {
  if (!session_ || !replay_.isRecording()) {
    if (error)
      *error = QStringLiteral("No active battle recording to save");
    return false;
  }
  try {
    const auto status = session_->battle();
    const BattleResult res = status ? status->result : BattleResult::playing;
    const auto commit = replay_.saveRecordingTo(path, *session_, toReplayOutcome(res), true);
    if (!commit.durable) {
      if (error)
        *error = QString::fromStdString(commit.detail);
      return false;
    }
    feedback_ = QStringLiteral("Saved replay (%1 ticks, %2 cmds)")
                    .arg(session_->tick())
                    .arg(replay_.recordedInputCount());
    matchStats_.replayPath = path;
    Q_EMIT replaySaved(QString::fromStdString(path.string()));
    refreshHudOnly();
    return true;
  } catch (const std::exception &e) {
    if (error)
      *error = QString::fromUtf8(e.what());
    feedback_ = QStringLiteral("Replay save failed: %1").arg(QString::fromUtf8(e.what()));
    refreshHudOnly();
    return false;
  }
}

bool PureNativeBattleWindow::loadReplayFrom(const std::filesystem::path &path, QString *error) {
  pause();
  try {
    mnm::shell::BattleReplayController nextReplay;
    nextReplay.loadPlaybackFile(path);
    const auto &hdr = nextReplay.player()->header();

    const bool rasterMode = mnm::render::GlBlitter::isolatedRecoveryEnabled();
    const bool useSharedGl = !rasterMode && viewport_->ready() && viewport_->context() != nullptr;
    QOpenGLContext *shareContext = useSharedGl ? viewport_->context() : nullptr;

    std::unique_ptr<EncounterScene> nextScene;
    if (mnm::shell::isMissionReplay(nextReplay.player()->replay())) {
      encounter::InstalledMissionLoadOptions mopts;
      mopts.realm = hdr.metadata.count("mission_realm") ? hdr.metadata.at("mission_realm")
                                                        : std::string("Celtic");
      mopts.regionId = hdr.metadata.count("mission_region_id")
                           ? std::stoi(hdr.metadata.at("mission_region_id"))
                           : 1;
      mopts.difficulty = hdr.metadata.count("mission_difficulty")
                             ? std::stoi(hdr.metadata.at("mission_difficulty"))
                             : 1;
      mopts.seed = hdr.seed;
      mopts.autoCompleteDialogue = false;
      mopts.startEnemyWizardDormant = true;
      mopts.poolCapacity = 32u;
      nextScene =
          EncounterScene::openMissionFromBytes(install_, mopts, hdr.initialSnapshot, shareContext);
    } else {
      game::State decoded = game::decodeSnapshot(hdr.initialSnapshot);
      nextScene = std::make_unique<EncounterScene>(install_, std::move(decoded), shareContext);
    }

    const auto status = nextScene->battle();
    if (!status)
      throw std::invalid_argument("Replay does not contain a valid battle state");

    viewport_->setGpuFrame({});
    if (audio_)
      audio_->clearLoops();
    session_ = std::move(nextScene);
    gpuDirect_ = useSharedGl;
    replay_ = std::move(nextReplay);
    replay_.completeAndVerifyPlaybackTick(*session_);

    mode_ = encounter::battleMode(session_->world().state().campaign);
    if (modeCombo_)
      modeCombo_->setCurrentIndex(modeComboIndex(mode_));
    if (seed_)
      seed_->setText(QString::number(hdr.seed));
    members_ = {status->wizard};
    hovered_.reset();
    dialogue_.reset();
    nativeDialogue_.reset();
    if (dialogueCard_)
      dialogueCard_->clearCard();
    cancel();
    syncAudioListener();
    syncTerrainAmbient();
    const auto vis = session_->minimapVisibility();
    const auto prof = session_->encounterProfile();
    lastAudioSnapshot_ = mnm::shell::captureBattleAudioSnapshot(
        session_->committed(), status, &vis,
        prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
    if (music_) {
      const std::string musicLabel =
          !status->realmLabel.empty() ? status->realmLabel : std::string("Celtic/Plains");
      music_->enterBattleForLabel(musicLabel, 150);
    }
    syncDialogueMusicDucking();

    setWindowTitle(QStringLiteral("Magic & Mayhem (Pure Native Replay) — %1")
                       .arg(QString::fromStdString(hdr.scenarioId)));
    replayObserverOwner_ = 0;
    replayRevealAllFow_ = false;
    replayFollowCamera_ = false;
    populateReplayPerspectiveCombo();
    applyReplayObserverSettings(false);
    feedback_ = QStringLiteral(
                    "Replay loaded • %1 ticks (%2 cmds) • V: perspective • F: reveal map • C: follow")
                    .arg(replay_.finalTick())
                    .arg(replay_.player()->replay().inputs.size());
    refreshReplayBar();
    display();
    return true;
  } catch (const std::exception &e) {
    if (error)
      *error = QString::fromUtf8(e.what());
    feedback_ = QStringLiteral("Replay load failed: %1").arg(QString::fromUtf8(e.what()));
    refreshHudOnly();
    return false;
  }
}

bool PureNativeBattleWindow::seekReplayTo(std::uint32_t targetTick) {
  if (!session_ || !replay_.isPlayback())
    return false;
  pause();
  try {
    const auto savedCamera = session_->scene().camera();
    const bool hadGpuFrame = gpuDirect_;
    auto restored = replay_.seekToTick(
        targetTick, session_.get(), [this, hadGpuFrame](const game::Bytes &snap) {
          if (hadGpuFrame)
            viewport_->setGpuFrame({});
          return restoreSceneFromReplayBytes(snap);
        });
    if (restored) {
      if (audio_)
        audio_->clearLoops();
      session_ = std::move(restored);
      session_->setCamera(savedCamera);
      applyReplayObserverSettings(false);
    }
    if (replayFollowCamera_)
      followObservedWizardIfEnabled(true);
    syncAudioListener();
    syncTerrainAmbient();
    const auto status = session_->battle();
    const auto vis = session_->minimapVisibility();
    const auto prof = session_->encounterProfile();
    lastAudioSnapshot_ = mnm::shell::captureBattleAudioSnapshot(
        session_->committed(), status, &vis,
        prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
    if (audio_)
      audio_->syncLoops(lastAudioSnapshot_.activeLoopEmitters);
    feedback_ = QStringLiteral("Seeked to tick %1 / %2")
                    .arg(session_->tick())
                    .arg(replay_.finalTick());
    refreshReplayBar();
    display();
    return true;
  } catch (const std::exception &e) {
    feedback_ = QStringLiteral("Replay seek failed: %1").arg(QString::fromUtf8(e.what()));
    refreshHudOnly();
    return false;
  }
}

void PureNativeBattleWindow::promptSaveReplay() {
  if (!session_ || !replay_.isRecording())
    return;
  const bool wasRunning = isBattleRunning();
  pause();
  router_->setSuspended(true);
  QFileDialog dialog(this, QStringLiteral("Save Battle Replay"));
  dialog.setOption(QFileDialog::DontUseNativeDialog);
  dialog.setAcceptMode(QFileDialog::AcceptSave);
  dialog.setFileMode(QFileDialog::AnyFile);
  dialog.setNameFilter(QStringLiteral("Native battle replay (*.mnr)"));
  dialog.setDefaultSuffix(QStringLiteral("mnr"));
  if (options_.autoSaveReplayDir && !options_.autoSaveReplayDir->empty()) {
    std::error_code ec;
    std::filesystem::create_directories(*options_.autoSaveReplayDir, ec);
    if (std::filesystem::is_directory(*options_.autoSaveReplayDir, ec))
      dialog.setDirectory(QString::fromStdString(options_.autoSaveReplayDir->string()));
  }
  const auto status = session_->battle();
  const std::string label = (status && !status->realmLabel.empty())
                                ? status->realmLabel
                                : nativeBattleModeName(mode_).toStdString();
  dialog.selectFile(QStringLiteral("%1-t%2.mnr")
                        .arg(sanitizeReplayStem(label))
                        .arg(session_->tick()));
  const int accepted = dialog.exec();
  router_->setSuspended(false);
  if (accepted && !dialog.selectedFiles().isEmpty())
    saveReplayTo(dialog.selectedFiles().first().toStdString());
  if (wasRunning && canAutoResumeBattle()) {
    startRenderLoop();
    if (viewport_)
      viewport_->setFocus();
    refreshHudOnly();
  }
}

void PureNativeBattleWindow::promptLoadReplay() {
  const bool wasRunning = isBattleRunning();
  pause();
  router_->setSuspended(true);
  QFileDialog dialog(this, QStringLiteral("Open Battle Replay"));
  dialog.setOption(QFileDialog::DontUseNativeDialog);
  dialog.setAcceptMode(QFileDialog::AcceptOpen);
  dialog.setFileMode(QFileDialog::ExistingFile);
  dialog.setNameFilter(QStringLiteral("Native battle replay (*.mnr)"));
  if (options_.autoSaveReplayDir && !options_.autoSaveReplayDir->empty()) {
    std::error_code ec;
    if (std::filesystem::is_directory(*options_.autoSaveReplayDir, ec))
      dialog.setDirectory(QString::fromStdString(options_.autoSaveReplayDir->string()));
  }
  const int accepted = dialog.exec();
  router_->setSuspended(false);
  if (!accepted || dialog.selectedFiles().isEmpty()) {
    if (wasRunning && canAutoResumeBattle()) {
      startRenderLoop();
      if (viewport_)
        viewport_->setFocus();
      refreshHudOnly();
    }
    return;
  }
  loadReplayFrom(dialog.selectedFiles().first().toStdString());
}

void PureNativeBattleWindow::populateReplayPerspectiveCombo() {
  if (!replayPerspectiveCombo_)
    return;
  updatingReplayObserverUi_ = true;
  replayPerspectiveCombo_->clear();
  replayPerspectiveCombo_->addItem(QStringLiteral("Observer (All)"), -1);
  if (session_) {
    if (const auto status = session_->battle()) {
      for (std::size_t i = 0; i < status->wizards.size(); ++i) {
        const auto &w = status->wizards[i];
        const QString wName =
            w.name.empty() ? QStringLiteral("Wizard %1").arg(i + 1u)
                           : QString::fromStdString(w.name);
        replayPerspectiveCombo_->addItem(
            QStringLiteral("P%1: %2").arg(i + 1u).arg(wName), int(i));
      }
    }
  }
  const int targetData = replayObserverOwner_.value_or(-1);
  const int idx = replayPerspectiveCombo_->findData(targetData);
  replayPerspectiveCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
  updatingReplayObserverUi_ = false;
}

void PureNativeBattleWindow::applyReplayObserverSettings(bool centerCamera) {
  if (!session_)
    return;
  session_->setObserverOwner(replayObserverOwner_, centerCamera);
  session_->setInWorldFogOfWar(!replayRevealAllFow_);
  if (const auto status = session_->battle())
    members_ = {status->wizard};
}

void PureNativeBattleWindow::followObservedWizardIfEnabled(bool immediateRedraw) {
  if (!session_ || !isObserverControlsActive() || !replayFollowCamera_)
    return;
  const auto status = session_->battle();
  if (!status)
    return;
  const auto &creatures = session_->committed().world.creatures;
  if (status->wizard.slot >= creatures.size())
    return;
  const auto &ai = creatures[status->wizard.slot].ai;
  if (!ai.active)
    return;
  session_->centerCameraOnCell({ai.position.x, ai.position.y, ai.position.z}, immediateRedraw);
}

void PureNativeBattleWindow::setReplayPerspective(std::optional<int> owner, bool revealAllFow,
                                                  bool centerCamera) {
  if (!session_ || !isObserverControlsActive())
    return;
  replayObserverOwner_ = owner;
  replayRevealAllFow_ = revealAllFow;
  applyReplayObserverSettings(centerCamera);
  if (!owner.has_value() && revealAllFow) {
    feedback_ = QStringLiteral("Observer (All) • Full map revealed");
  } else {
    const int effOwner = session_->localOwner();
    QString name = QStringLiteral("Wizard %1").arg(effOwner + 1);
    if (const auto st = session_->battle();
        st && effOwner >= 0 && std::size_t(effOwner) < st->wizards.size() &&
        !st->wizards[std::size_t(effOwner)].name.empty()) {
      name = QString::fromStdString(st->wizards[std::size_t(effOwner)].name);
    }
    feedback_ = QStringLiteral("Perspective: P%1 %2%3")
                    .arg(effOwner + 1)
                    .arg(name)
                    .arg(revealAllFow ? QStringLiteral(" (Map Revealed)") : QString());
  }
  refreshReplayBar();
  display();
}

void PureNativeBattleWindow::setReplayRevealAllFow(bool revealAll) {
  if (!session_ || !isObserverControlsActive())
    return;
  replayRevealAllFow_ = revealAll;
  session_->setInWorldFogOfWar(!replayRevealAllFow_);
  feedback_ = replayRevealAllFow_ ? QStringLiteral("Observer Fog of War: Revealed (All Map)")
                                  : QStringLiteral("Observer Fog of War: Authentic Vision");
  refreshReplayBar();
  display();
}

void PureNativeBattleWindow::setReplayFollowCamera(bool follow) {
  if (!session_ || !isObserverControlsActive())
    return;
  replayFollowCamera_ = follow;
  if (replayFollowCamera_)
    followObservedWizardIfEnabled(true);
  feedback_ = replayFollowCamera_ ? QStringLiteral("Camera: Following observed wizard")
                                  : QStringLiteral("Camera: Free observer pan");
  refreshReplayBar();
  display();
}

void PureNativeBattleWindow::cycleReplayPerspective() {
  if (!session_ || !isObserverControlsActive() || !replayPerspectiveCombo_ ||
      replayPerspectiveCombo_->count() <= 1) {
    return;
  }
  const int nextIdx =
      (replayPerspectiveCombo_->currentIndex() + 1) % replayPerspectiveCombo_->count();
  const int owner = replayPerspectiveCombo_->itemData(nextIdx).toInt();
  if (owner < 0)
    setReplayPerspective(std::nullopt, true, false);
  else
    setReplayPerspective(owner, false, true);
}

void PureNativeBattleWindow::refreshReplayBar() {
  const bool inReplay = replay_.isPlayback();
  const bool inSpectator = !inReplay && lockstepSpectatorMode_;
  if (router_) {
    if (inReplay)
      router_->setReservedPanChords({Qt::Key_Comma, Qt::Key_Period});
    else
      router_->setReservedPanChords({});
  }
  if (replayBar_)
    replayBar_->setVisible(inReplay || inSpectator);
  if (saveReplayButton_) {
    saveReplayButton_->setVisible(!inReplay && !inSpectator && !options_.smokeTest &&
                                  !options_.benchmarkReport);
  }
  auto setPlaybackControlsVisible = [&](bool visible) {
    if (replayPlayPause_) replayPlayPause_->setVisible(visible);
    if (replayStepBackButton_) replayStepBackButton_->setVisible(visible);
    if (replayStepButton_) replayStepButton_->setVisible(visible);
    if (replayStepForwardButton_) replayStepForwardButton_->setVisible(visible);
    if (replayRestartButton_) replayRestartButton_->setVisible(visible);
    if (replayScrubber_) replayScrubber_->setVisible(visible);
    if (replaySpeedCombo_) replaySpeedCombo_->setVisible(visible);
    if (replayLoadButton_) replayLoadButton_->setVisible(visible);
  };
  setPlaybackControlsVisible(inReplay);
  if (inSpectator) {
    if (replayTickLabel_) {
      replayTickLabel_->setVisible(true);
      replayTickLabel_->setText(QStringLiteral("Live Tick %1").arg(lockstepFrame_));
    }
    updatingReplayObserverUi_ = true;
    if (replayPerspectiveCombo_) {
      const int desired = replayObserverOwner_.value_or(-1);
      const int idx = replayPerspectiveCombo_->findData(desired);
      if (idx >= 0 && replayPerspectiveCombo_->currentIndex() != idx)
        replayPerspectiveCombo_->setCurrentIndex(idx);
    }
    if (replayFowToggle_)
      replayFowToggle_->setChecked(replayRevealAllFow_);
    if (replayFollowToggle_)
      replayFollowToggle_->setChecked(replayFollowCamera_);
    if (replayScoreboardToggle_)
      replayScoreboardToggle_->setChecked(observerScoreboardVisible_);
    updatingReplayObserverUi_ = false;
    if (replayVerifyLabel_) {
      replayVerifyLabel_->setText(QStringLiteral("LIVE SPECTATOR"));
      replayVerifyLabel_->setStyleSheet(QStringLiteral("color:#79c0ff; font-weight:700;"));
    }
    refreshObserverScoreboard();
    return;
  }
  if (!inReplay || !replay_.player()) {
    refreshObserverScoreboard();
    return;
  }
  const std::uint32_t cur = session_ ? session_->tick() : replay_.currentTick();
  const std::uint32_t fin = replay_.finalTick();
  const std::uint16_t hz = replay_.player()->header().tickRateHz;
  if (replayPlayPause_)
    replayPlayPause_->setText(timer_->isActive() ? QStringLiteral("Pause") : QStringLiteral("Play"));
  if (replayStepBackButton_)
    replayStepBackButton_->setEnabled(cur > 0u);
  if (replayStepButton_)
    replayStepButton_->setEnabled(cur < fin);
  if (replayStepForwardButton_)
    replayStepForwardButton_->setEnabled(cur < fin);
  if (replayScrubber_) {
    updatingReplayScrubber_ = true;
    replayScrubber_->setRange(0, int(fin));
    if (!replayScrubber_->isSliderDown())
      replayScrubber_->setValue(int(std::min(cur, fin)));
    updatingReplayScrubber_ = false;
  }
  if (replayTickLabel_) {
    replayTickLabel_->setText(QStringLiteral("Tick %1 / %2 (%3 / %4)")
                                  .arg(cur)
                                  .arg(fin)
                                  .arg(formatReplayDuration(cur, hz))
                                  .arg(formatReplayDuration(fin, hz)));
  }
  updatingReplayObserverUi_ = true;
  if (replaySpeedCombo_) {
    int bestIdx = 1;
    double bestDiff = 1e9;
    for (int i = 0; i < replaySpeedCombo_->count(); ++i) {
      const double diff = std::abs(replaySpeedCombo_->itemData(i).toDouble() - speedMultiplier_);
      if (diff < bestDiff) {
        bestDiff = diff;
        bestIdx = i;
      }
    }
    if (replaySpeedCombo_->currentIndex() != bestIdx)
      replaySpeedCombo_->setCurrentIndex(bestIdx);
  }
  if (replayPerspectiveCombo_) {
    const int desired = replayObserverOwner_.value_or(-1);
    const int idx = replayPerspectiveCombo_->findData(desired);
    if (idx >= 0 && replayPerspectiveCombo_->currentIndex() != idx)
      replayPerspectiveCombo_->setCurrentIndex(idx);
  }
  if (replayFowToggle_)
    replayFowToggle_->setChecked(replayRevealAllFow_);
  if (replayFollowToggle_)
    replayFollowToggle_->setChecked(replayFollowCamera_);
  if (replayScoreboardToggle_)
    replayScoreboardToggle_->setChecked(observerScoreboardVisible_);
  updatingReplayObserverUi_ = false;
  refreshObserverScoreboard();
  if (replayVerifyLabel_) {
    if (const auto &d = replay_.lastDesync()) {
      replayVerifyLabel_->setText(QStringLiteral("Desync @ t%1").arg(d->tick));
      replayVerifyLabel_->setStyleSheet(QStringLiteral("color:#ff7b72; font-weight:700;"));
    } else if (replay_.finalHashVerified()) {
      replayVerifyLabel_->setText(
          QStringLiteral("Verified (%1 ck)").arg(replay_.verifiedCheckpointCount()));
      replayVerifyLabel_->setStyleSheet(QStringLiteral("color:#7ee787; font-weight:700;"));
    } else if (replay_.verifiedCheckpointCount() > 0) {
      replayVerifyLabel_->setText(
          QStringLiteral("Synced (%1 ck)").arg(replay_.verifiedCheckpointCount()));
      replayVerifyLabel_->setStyleSheet(QStringLiteral("color:#a5d6ff; font-weight:600;"));
    } else {
      replayVerifyLabel_->setText(QStringLiteral("Replay"));
      replayVerifyLabel_->setStyleSheet(QStringLiteral("color:#e8dec8; font-weight:600;"));
    }
  }
}

void PureNativeBattleWindow::beginBenchmarkIfConfigured() {
  if (!options_.benchmarkReport || benchmarkStarted_ || !session_)
    return;
  benchmarkStarted_ = true;
  benchmarkSamples_.clear();
  benchmarkSamples_.reserve(options_.benchmarkTicks);
  benchmarkSwaps_ = 0;

  // Verify live interactive controls (spell cast, camera rotate, group order)
  // before entering the steady-state tick + GPU present benchmark loop.
  try {
    const auto statusBefore = session_->battle();
    if (!statusBefore || statusBefore->result != BattleResult::playing)
      throw std::runtime_error("Initial battle state is not playing");
    const unsigned manaBefore = statusBefore->mana;
    unsigned benchSpell = 17u; // Prefer Summon Crocodile when learned
    bool hasBenchSpell = false;
    for (const auto &sp : statusBefore->summonSpells) {
      if (sp.spellId == 17u && sp.cost <= manaBefore) {
        benchSpell = 17u;
        hasBenchSpell = true;
        break;
      }
    }
    if (!hasBenchSpell) {
      for (const auto &sp : statusBefore->summonSpells) {
        if (sp.cost <= manaBefore) {
          benchSpell = sp.spellId;
          hasBenchSpell = true;
          break;
        }
      }
    }
    if (!hasBenchSpell)
      throw std::runtime_error("No affordable summon spell available for benchmark control check");
    session_->cast(statusBefore->wizard, benchSpell);
    auto statusAfterCast = session_->battle();
    if (statusAfterCast && statusAfterCast->pendingCast) {
      const unsigned windupTicks = statusAfterCast->pendingCast->remainingTicks + 1u;
      for (unsigned wt = 0u; wt < windupTicks; ++wt)
        session_->stepSimulationOnly();
      statusAfterCast = session_->battle();
    }
    if (!statusAfterCast || statusAfterCast->mana >= manaBefore)
      throw std::runtime_error("Benchmark summon spell did not deduct mana");

    const unsigned viewBefore = session_->scene().camera().view & 3u;
    session_->rotateCamera(true);
    if ((session_->scene().camera().view & 3u) != ((viewBefore + 1u) & 3u))
      throw std::runtime_error("Camera clockwise rotation failed");
    session_->rotateCamera(false);
    if ((session_->scene().camera().view & 3u) != viewBefore)
      throw std::runtime_error("Camera counter-clockwise rotation failed");

    selectGroup(std::nullopt);
    if (members_.empty())
      throw std::runtime_error("Select-all returned no friendly creatures");
    const auto &cBench = session_->committed();
    bool ordered = false;
    if (!cBench.world.creatures.empty()) {
      const auto wp = cBench.world.creatures[0].ai.position;
      const auto dims = cBench.world.dimensions;
      for (int r = 1; r <= 4 && !ordered; ++r) {
        for (int dy = -r; dy <= r && !ordered; ++dy) {
          for (int dx = -r; dx <= r && !ordered; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != r)
              continue;
            const int tx = wp.x + dx;
            const int ty = wp.y + dy;
            if (tx < 1 || tx >= dims.x - 1 || ty < 1 || ty >= dims.y - 1)
              continue;
            for (int dz : {0, 1, -1}) {
              const int tz = wp.z + dz;
              if (tz < 0 || tz >= dims.z)
                continue;
              if (session_->requestGroupAtCell(members_, {tx, ty, tz}, encounter::Formation::line,
                                               encounter::Directive::automatic, false)) {
                ordered = true;
                break;
              }
            }
          }
        }
      }
    }
    if (!ordered)
      ordered = static_cast<bool>(session_->requestGroupAtCell(
          members_, {5, 2, 3}, encounter::Formation::line, encounter::Directive::automatic, false));
    if (!ordered)
      throw std::runtime_error("Group move order failed");

    display();
    benchmarkControlsOk_ = true;
  } catch (const std::exception &error) {
    benchmarkControlsOk_ = false;
    benchmarkControlError_ = QString::fromUtf8(error.what());
    finishBenchmark(false, benchmarkControlError_);
    return;
  }

  benchmarkWallClock_.start();
  benchmarkTimer_->start(0);
}

void PureNativeBattleWindow::stepBenchmarkTick() {
  if (benchmarkDone_ || !session_)
    return;
  if (benchmarkSamples_.size() >= options_.benchmarkTicks ||
      (session_->battle() && session_->battle()->result != BattleResult::playing)) {
    benchmarkTimer_->stop();
    // Allow final frame paint/swap to settle before writing report.
    QTimer::singleShot(100, this, [this] { finishBenchmark(true); });
    return;
  }

  const auto tickStart = std::chrono::steady_clock::now();
  session_->step();
  const auto timing = session_->lastStepTiming();

  const auto presentStart = std::chrono::steady_clock::now();
  if (gpuDirect_) {
    auto gpu = session_->presentGpu();
    viewport_->setGpuFrame(std::move(gpu), ++frameSerial_, ++frameGeneration_, frameNonce_);
  } else {
    viewport_->setFrame(session_->present(), ++frameGeneration_, frameNonce_);
  }
  ++presentedRenderFrames_;
  const double presentMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - presentStart)
          .count();

  const auto hudStart = std::chrono::steady_clock::now();
  syncAudioListener();
  refreshHudOnly();
  if (router_)
    router_->refreshCursor();
  const double hudMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - hudStart)
          .count();

  const double totalTickMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tickStart)
          .count();

  benchmarkSamples_.push_back({timing.tick, timing.simulationMs, timing.prepareMs, timing.renderMs,
                               timing.totalMs, presentMs, hudMs, totalTickMs});
}

void PureNativeBattleWindow::finishBenchmark(bool ok, const QString &errorMessage) {
  if (benchmarkDone_)
    return;
  benchmarkDone_ = true;
  benchmarkTimer_->stop();

  std::vector<double> simMs, prepMs, renMs, sceneMs, presMs, hudMs, totMs;
  simMs.reserve(benchmarkSamples_.size());
  prepMs.reserve(benchmarkSamples_.size());
  renMs.reserve(benchmarkSamples_.size());
  sceneMs.reserve(benchmarkSamples_.size());
  presMs.reserve(benchmarkSamples_.size());
  hudMs.reserve(benchmarkSamples_.size());
  totMs.reserve(benchmarkSamples_.size());
  for (const auto &s : benchmarkSamples_) {
    simMs.push_back(s.simulationMs);
    prepMs.push_back(s.prepareMs);
    renMs.push_back(s.renderMs);
    sceneMs.push_back(s.sceneTotalMs);
    presMs.push_back(s.presentMs);
    hudMs.push_back(s.hudMs);
    totMs.push_back(s.totalTickMs);
  }

  QJsonObject report;
  report["schema"] = 1;
  report["mode"] = nativeBattleModeName(mode_);
  report["seed"] = qint64(options_.seed);
  report["ok"] = ok;
  if (!errorMessage.isEmpty())
    report["error"] = errorMessage;
  report["controls_verified"] = benchmarkControlsOk_;
  report["wine_processes_spawned"] = 0;
  report["gpu_direct"] = gpuDirect_;
  report["viewport_width"] = viewport_ ? viewport_->width() : 0;
  report["viewport_height"] = viewport_ ? viewport_->height() : 0;
  report["benchmark_swaps"] = qint64(benchmarkSwaps_);
  report["wall_ms"] = benchmarkWallClock_.isValid() ? qint64(benchmarkWallClock_.elapsed()) : 0;

  if (session_) {
    const auto &vp = session_->viewport();
    const auto stats = session_->renderStats();
    const auto drv = session_->driver();
    report["scene_width"] = vp.right - vp.left;
    report["scene_height"] = vp.bottom - vp.top;
    report["final_tick"] = qint64(session_->tick());
    report["driver"] = QJsonObject{
        {"vendor", QString::fromStdString(drv.vendor)},
        {"renderer", QString::fromStdString(drv.renderer)},
        {"version", QString::fromStdString(drv.version)},
    };
    report["render_stats"] = QJsonObject{
        {"gpu_presentations", qint64(stats.gpuPresentations)},
        {"rgba_readbacks", qint64(stats.rgbaReadbacks)},
        {"native_readbacks", qint64(stats.nativeReadbacks)},
        {"draw_calls", qint64(stats.drawCalls)},
        {"draw_instances", qint64(stats.drawInstances)},
        {"uploads", qint64(stats.uploads)},
        {"palette_updates", qint64(stats.paletteUpdates)},
    };
    if (gpuDirect_ && stats.rgbaReadbacks != 0) {
      report["ok"] = false;
      report["error"] = QStringLiteral("Unexpected CPU rgbaReadbacks in GPU-direct mode");
      ok = false;
    }
  }

  report["timings_ms"] = QJsonObject{
      {"simulation", summarizeSeries(std::move(simMs))},
      {"prepare", summarizeSeries(std::move(prepMs))},
      {"render", summarizeSeries(std::move(renMs))},
      {"scene_total", summarizeSeries(std::move(sceneMs))},
      {"present", summarizeSeries(std::move(presMs))},
      {"hud", summarizeSeries(std::move(hudMs))},
      {"total_tick", summarizeSeries(std::move(totMs))},
  };

  if (options_.benchmarkReport) {
    QSaveFile out(QString::fromStdString(options_.benchmarkReport->string()));
    if (out.open(QIODevice::WriteOnly)) {
      out.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
      if (!out.commit()) {
        std::fprintf(stderr, "Failed to commit benchmark report\n");
        ok = false;
      }
    } else {
      std::fprintf(stderr, "Failed to open benchmark report for write\n");
      ok = false;
    }
  }
  QCoreApplication::exit(ok ? 0 : 1);
}
