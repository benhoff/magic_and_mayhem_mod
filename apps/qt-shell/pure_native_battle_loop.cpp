#include "pure_native_battle_internal.hpp"
#include "../lockstep-net/lockstep_transport.hpp"
#pragma push_macro("slots")
#undef slots
#include "../../game/simulation/difficulty_artifacts.hpp"
#pragma pop_macro("slots")
#include <QApplication>
#include <QComboBox>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <utility>

using namespace mnm;
using namespace mnm::scene;
using namespace mnm::shell::battle_detail;

void PureNativeBattleWindow::startRenderLoop() {
  if (!timer_)
    return;
  dialogueAnimTimer_->stop();
  frameClock_.setSpeedMultiplier(speedMultiplier_);
  frameClock_.reset();
  frameWallClock_.restart();
  timer_->start(renderTimerIntervalMs(frameClock_.targetRenderHz()));
  refreshPausedOverlay();
}

void PureNativeBattleWindow::setTargetRenderHz(double hz) {
  frameClock_.setTargetRenderHz(resolveTargetRenderHz(this, hz));
  if (timer_ && timer_->isActive())
    timer_->start(renderTimerIntervalMs(frameClock_.targetRenderHz()));
  refreshPerformanceHud();
}

QString PureNativeBattleWindow::peerDisplayNameForSlot(std::uint8_t slot) const {
  if (slot >= 1u) {
    const std::size_t idx = std::size_t(slot - 1u);
    if (idx < options_.wizardDisplayNames.size() && !options_.wizardDisplayNames[idx].empty())
      return QString::fromStdString(options_.wizardDisplayNames[idx]);
  }
  return QStringLiteral("Player %1").arg(slot);
}

bool PureNativeBattleWindow::localWizardWonTimeLimit() const {
  const auto scores = quickBattleWizardScores();
  if (scores.size() < 2u || !session_)
    return true;
  const int lo = session_->localOwner();
  const std::size_t myIdx =
      (lo >= 0 && std::size_t(lo) < scores.size()) ? std::size_t(lo) : 0u;
  const auto &mine = scores[myIdx];
  for (std::size_t i = 0u; i < scores.size(); ++i) {
    if (i == myIdx)
      continue;
    if (scores[i].score > mine.score ||
        (scores[i].score == mine.score && scores[i].alive && !mine.alive)) {
      return false;
    }
  }
  return true;
}

void PureNativeBattleWindow::applyLockstepEvent(const mnm::game::Pe32LockstepEvent &ev) {
  applyLockstepFrameEvents({ev});
}

void PureNativeBattleWindow::applyLockstepFrameEvents(
    const std::vector<mnm::game::Pe32LockstepEvent> &events) {
  if (!session_ || events.empty())
    return;

  auto unpackFormation = [](std::int32_t flags) -> encounter::Formation {
    switch (flags & 0x7) {
    case 1:
      return encounter::Formation::column;
    case 2:
      return encounter::Formation::spiral;
    case 0:
    default:
      return encounter::Formation::line;
    }
  };
  auto unpackDirective = [](std::int32_t flags) -> encounter::Directive {
    switch ((flags >> 3) & 0x7) {
    case 1:
      return encounter::Directive::guard;
    case 2:
      return encounter::Directive::patrol;
    case 0:
    default:
      return encounter::Directive::automatic;
    }
  };

  const std::uint32_t cmdTick = session_->tick();
  const auto recordMpReplayCmd = [&](const mnm::shell::BattleReplayCommand &cmd,
                                     unsigned ownerIndex) {
    if (!replay_.isRecording())
      return;
    const auto &cur = session_->committed();
    const auto wizCount = cur.native.wizards ? cur.native.wizards->controllers.size() : 1u;
    const std::uint8_t safeSlot = static_cast<std::uint8_t>(
        std::min<std::size_t>(ownerIndex, wizCount > 0 ? wizCount - 1u : 0u));
    replay_.recordCommand(cmdTick, cmd, safeSlot);
  };

  for (std::size_t i = 0u; i < events.size();) {
    const auto &ev = events[i];
    const auto op = static_cast<mnm::game::Pe32LockstepOpcode>(ev.opcode);
    const auto &c = session_->committed();

    if (op == mnm::game::Pe32LockstepOpcode::PlayerDrop) {
      const auto slot = static_cast<std::uint8_t>(ev.arg0);
      const bool isRejoin = (ev.arg1 == 1);
      if (isRejoin) {
        bool reclaimed = false;
        if (slot >= 1u) {
          reclaimed = session_->setWizardAiControlled(unsigned(slot - 1u), false);
          if (reclaimed && replay_.isRecording()) {
            mnm::shell::BattleReplayCommand rc;
            rc.kind = mnm::shell::BattleReplayCommandKind::setWizardAiControl;
            rc.aiOwner = static_cast<std::uint8_t>(slot - 1u);
            rc.aiControlled = false;
            recordMpReplayCmd(rc, unsigned(slot - 1u));
          }
          if (!lockstepSpectatorMode_ && int(slot - 1u) == options_.localOwner &&
              session_->localOwner() != options_.localOwner) {
            (void)session_->setLocalOwner(options_.localOwner);
          }
        }
        const QString msg =
            reclaimed
                ? QStringLiteral("%1 reconnected and reclaimed control from AI")
                      .arg(peerDisplayNameForSlot(slot))
                : QStringLiteral("%1 reconnected to multiplayer session")
                      .arg(peerDisplayNameForSlot(slot));
        feedback_ = msg;
        appendMultiplayerChatLine(QStringLiteral("[System]: %1").arg(msg));
        showViewportToast(msg, 4000);
      } else {
        bool tookOver = false;
        if (slot >= 1u) {
          tookOver = session_->setWizardAiControlled(unsigned(slot - 1u), true);
          if (tookOver && replay_.isRecording()) {
            mnm::shell::BattleReplayCommand rc;
            rc.kind = mnm::shell::BattleReplayCommandKind::setWizardAiControl;
            rc.aiOwner = static_cast<std::uint8_t>(slot - 1u);
            rc.aiControlled = true;
            recordMpReplayCmd(rc, unsigned(slot - 1u));
          }
        }
        const QString msg =
            tookOver
                ? QStringLiteral("%1 disconnected — AI has taken control")
                      .arg(peerDisplayNameForSlot(slot))
                : QStringLiteral("%1 disconnected from multiplayer session")
                      .arg(peerDisplayNameForSlot(slot));
        feedback_ = msg;
        appendMultiplayerChatLine(QStringLiteral("[System]: %1").arg(msg));
        showViewportToast(msg, 4000);
      }
      ++i;
      continue;
    }
    if (op == mnm::game::Pe32LockstepOpcode::LockstepPause) {
      lockstepPausedBySlot_ = ev.peerSlot;
      feedback_ = QStringLiteral("Paused by %1").arg(peerDisplayNameForSlot(ev.peerSlot));
      refreshPausedOverlay();
      ++i;
      continue;
    }
    if (op == mnm::game::Pe32LockstepOpcode::LockstepResume) {
      lockstepPausedBySlot_.reset();
      feedback_ = QStringLiteral("Resumed by %1").arg(peerDisplayNameForSlot(ev.peerSlot));
      refreshPausedOverlay();
      ++i;
      continue;
    }
    if (ev.peerSlot == 0u || !c.native.wizards) {
      ++i;
      continue;
    }
    const unsigned ownerIdx = unsigned(ev.peerSlot - 1u);
    if (ownerIdx >= c.native.wizards->controllers.size()) {
      ++i;
      continue;
    }
    if (op == mnm::game::Pe32LockstepOpcode::BattleOrderSpecial && ev.arg0 == 1u) {
      ++i;
      const int localOwner = session_->localOwner();
      const bool allied =
          (int(ownerIdx) == localOwner) ||
          (ownerIdx < 8u && localOwner >= 0 && localOwner < 8 &&
           c.world.relation[ownerIdx][unsigned(localOwner)] != 0);
      if (allied || lockstepSpectatorMode_) {
        if (hud_ && hud_->minimap()) {
          hud_->minimap()->addPing({ev.arg1, ev.arg2, ev.arg3},
                                   hud::MinimapPingKind::allyAlert, 3500u);
        }
        if (audio_) {
          audio_->play(mnm::shell::BattleAudioCue::orderClick, -650);
        }
        const QString sender = peerDisplayNameForSlot(ev.peerSlot);
        const QString line =
            lockstepSpectatorMode_
                ? QStringLiteral("[Team Ping] %1 signaled (%2, %3)")
                      .arg(sender)
                      .arg(ev.arg1)
                      .arg(ev.arg2)
                : QStringLiteral("[Allies] %1 signaled (%2, %3)")
                      .arg(sender)
                      .arg(ev.arg1)
                      .arg(ev.arg2);
        appendMultiplayerChatLine(line);
      }
      continue;
    }
    const unsigned wizSlot = c.native.wizards->controllers[ownerIdx].actor;
    if (wizSlot >= c.world.creatures.size() || wizSlot >= c.generations.size()) {
      ++i;
      continue;
    }
    const SceneIdentity wizId{game::Family::creature, wizSlot, c.generations[wizSlot]};

    auto collectOwnedUnits = [&](std::size_t &nextIdx, bool fallbackToWizard) {
      std::vector<SceneIdentity> units;
      while (nextIdx < events.size() &&
             events[nextIdx].opcode == ev.opcode &&
             events[nextIdx].peerSlot == ev.peerSlot &&
             events[nextIdx].arg1 == ev.arg1 &&
             events[nextIdx].arg2 == ev.arg2 &&
             events[nextIdx].arg3 == ev.arg3) {
        const std::uint32_t slot = events[nextIdx].arg0;
        if (slot < c.world.creatures.size() && slot < c.generations.size()) {
          const SceneIdentity cand{game::Family::creature, slot, c.generations[slot]};
          if (session_->selectable(cand) &&
              c.world.creatures[slot].ai.owner == int(ownerIdx) &&
              std::find(units.begin(), units.end(), cand) == units.end()) {
            units.push_back(cand);
          }
        }
        ++nextIdx;
      }
      if (units.empty() && fallbackToWizard && session_->selectable(wizId))
        units.push_back(wizId);
      return units;
    };

    if (op == mnm::game::Pe32LockstepOpcode::BattleOrderMove) {
      std::size_t j = i;
      const auto units = collectOwnedUnits(j, /*fallbackToWizard=*/true);
      i = j;
      const auto stand = session_->resolveStandAtColumn(ev.arg1, ev.arg2);
      if (stand && !units.empty()) {
        const auto formation = unpackFormation(ev.arg3);
        const auto directive = unpackDirective(ev.arg3);
        const bool queued = ((ev.arg3 >> 6) & 1) != 0;
        const auto ordered =
            session_->requestGroupAtCell(units, *stand, formation, directive, queued);
        if (ordered && replay_.isRecording()) {
          mnm::shell::BattleReplayCommand rc;
          rc.kind = mnm::shell::BattleReplayCommandKind::moveGroup;
          rc.members = units;
          rc.cell = *ordered;
          rc.formation = formation;
          rc.queued = queued;
          rc.patrol = (directive == encounter::Directive::patrol);
          recordMpReplayCmd(rc, ownerIdx);
        }
      }
    } else if (op == mnm::game::Pe32LockstepOpcode::BattleOrderAttack) {
      std::size_t j = i;
      const auto units = collectOwnedUnits(j, /*fallbackToWizard=*/false);
      i = j;
      if (!units.empty() && ev.arg1 >= 0 &&
          static_cast<std::size_t>(ev.arg1) < c.world.creatures.size() &&
          static_cast<std::size_t>(ev.arg1) < c.generations.size()) {
        const unsigned tgtSlot = static_cast<unsigned>(ev.arg1);
        const std::uint32_t tgtGen =
            ev.arg2 > 0 ? static_cast<std::uint32_t>(ev.arg2) : c.generations[tgtSlot];
        const SceneIdentity target{game::Family::creature, tgtSlot, tgtGen};
        if (session_->selectable(target)) {
          const bool queued = (ev.arg3 & 1) != 0;
          const bool guard = (ev.arg3 & 2) != 0;
          if (session_->requestGroupTarget(units, target, queued, guard) &&
              replay_.isRecording()) {
            mnm::shell::BattleReplayCommand rc;
            rc.kind = mnm::shell::BattleReplayCommandKind::targetGroup;
            rc.members = units;
            rc.target = target;
            rc.queued = queued;
            rc.guard = guard;
            recordMpReplayCmd(rc, ownerIdx);
          }
        }
      }
    } else if (op == mnm::game::Pe32LockstepOpcode::BattleOrderStance) {
      std::size_t j = i;
      const auto units = collectOwnedUnits(j, /*fallbackToWizard=*/false);
      i = j;
      if (ev.arg1 == 1 && !units.empty()) {
        if (session_->stopGroupForOwner(units, int(ownerIdx)) && replay_.isRecording()) {
          mnm::shell::BattleReplayCommand rc;
          rc.kind = mnm::shell::BattleReplayCommandKind::stopGroup;
          rc.members = units;
          recordMpReplayCmd(rc, ownerIdx);
        }
      }
    } else if (op == mnm::game::Pe32LockstepOpcode::BattleOrderItem) {
      if (ev.arg2 == 3) {
        if (session_->selectable(wizId) &&
            session_->activateInventoryArtifactForWizard(wizId, ev.arg0) &&
            replay_.isRecording()) {
          mnm::shell::BattleReplayCommand rc;
          rc.kind = mnm::shell::BattleReplayCommandKind::activateArtifact;
          rc.wizard = wizId;
          rc.spellId = ev.arg0;
          recordMpReplayCmd(rc, ownerIdx);
        }
        ++i;
      } else {
        std::size_t j = i;
        const auto units = collectOwnedUnits(j, /*fallbackToWizard=*/false);
        i = j;
        if (!units.empty() && ev.arg1 >= 0) {
          const auto formation = unpackFormation(ev.arg3);
          const bool queued = ((ev.arg3 >> 6) & 1) != 0;
          if (ev.arg2 == 1) {
            if (session_->requestGroupInteractDoor(units, static_cast<std::uint32_t>(ev.arg1),
                                                   formation, queued) &&
                replay_.isRecording()) {
              mnm::shell::BattleReplayCommand rc;
              rc.kind = mnm::shell::BattleReplayCommandKind::interactDoor;
              rc.members = units;
              rc.doorId = static_cast<std::uint32_t>(ev.arg1);
              rc.formation = formation;
              rc.queued = queued;
              recordMpReplayCmd(rc, ownerIdx);
            }
          } else if (ev.arg2 == 2) {
            if (session_->requestGroupAttackWorldObject(units, static_cast<unsigned>(ev.arg1),
                                                        formation, queued) &&
                replay_.isRecording()) {
              mnm::shell::BattleReplayCommand rc;
              rc.kind = mnm::shell::BattleReplayCommandKind::attackWorldObject;
              rc.members = units;
              rc.worldObjectId = static_cast<std::uint32_t>(ev.arg1);
              rc.formation = formation;
              rc.queued = queued;
              recordMpReplayCmd(rc, ownerIdx);
            }
          }
        }
      }
    } else if (op == mnm::game::Pe32LockstepOpcode::SpellCast) {
      ++i;
      if (!session_->selectable(wizId))
        continue;
      try {
        if (ev.arg3 == 1) {
          if (ev.arg1 >= 0 &&
              static_cast<std::size_t>(ev.arg1) < c.world.creatures.size() &&
              static_cast<std::size_t>(ev.arg1) < c.generations.size()) {
            const unsigned tgtSlot = static_cast<unsigned>(ev.arg1);
            const std::uint32_t tgtGen =
                ev.arg2 > 0 ? static_cast<std::uint32_t>(ev.arg2) : c.generations[tgtSlot];
            const SceneIdentity target{game::Family::creature, tgtSlot, tgtGen};
            if (session_->selectable(target)) {
              session_->castForWizard(wizId, ev.arg0, target);
              if (replay_.isRecording()) {
                mnm::shell::BattleReplayCommand rc;
                rc.kind = mnm::shell::BattleReplayCommandKind::castSpell;
                rc.wizard = wizId;
                rc.spellId = ev.arg0;
                rc.target = target;
                recordMpReplayCmd(rc, ownerIdx);
              }
            }
          }
        } else {
          const auto stand = session_->resolveStandAtColumn(ev.arg1, ev.arg2);
          if (stand) {
            session_->castAtCellForWizard(wizId, ev.arg0, *stand);
            if (replay_.isRecording()) {
              mnm::shell::BattleReplayCommand rc;
              rc.kind = mnm::shell::BattleReplayCommandKind::castAtCell;
              rc.wizard = wizId;
              rc.spellId = ev.arg0;
              rc.cell = *stand;
              recordMpReplayCmd(rc, ownerIdx);
            }
          }
        }
      } catch (const std::exception &) {
        // Ignore stale/insufficient-mana casts queued before an intervening state change.
      }
    } else {
      ++i;
    }
  }
}

void PureNativeBattleWindow::presentFrameOnly() {
  if (!session_ || !viewport_)
    return;
  if (gpuDirect_) {
    auto gpu = session_->presentGpu();
    viewport_->setGpuFrame(std::move(gpu), ++frameSerial_, ++frameGeneration_, frameNonce_);
  } else {
    viewport_->setFrame(session_->present(), ++frameGeneration_, frameNonce_);
  }
  ++presentedRenderFrames_;
}

bool PureNativeBattleWindow::advanceOneSimulationTick(bool &stopLoop) {
  if (!session_)
    return false;
  if (replay_.isPlayback()) {
    if (replay_.atEnd()) {
      pause();
      refreshReplayBar();
      stopLoop = true;
      return false;
    }
    if (lockstepSpectatorMode_) {
    followObservedWizardIfEnabled(false);
    refreshReplayBar();
  }
  const auto before = lastAudioSnapshot_;
    replay_.applyScheduledInputs(*session_, session_->tick());
    const bool advanced = session_->stepSimulationOnly();
    replay_.completeAndVerifyPlaybackTick(*session_);
    const auto status = session_->battle();
    const auto vis = session_->minimapVisibility();
    const auto prof = session_->encounterProfile();
    const auto after = mnm::shell::captureBattleAudioSnapshot(
        session_->committed(), status, &vis,
        prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
    lastAudioSnapshot_ = after;
    syncAudioListener();
    syncTerrainAmbient();
    syncDialogueMusicDucking();
    if (audio_)
      audio_->observeTransition(before, after);
    followObservedWizardIfEnabled(false);
    if (replay_.atEnd()) {
      pause();
      stopLoop = true;
      if (replay_.lastDesync()) {
        feedback_ = QStringLiteral("Replay complete • Desync detected at tick %1")
                        .arg(replay_.lastDesync()->tick);
      } else if (replay_.finalHashVerified()) {
        feedback_ = QStringLiteral("Replay complete • Final state hash verified");
      } else {
        feedback_ = QStringLiteral("Replay complete");
      }
    }
    refreshReplayBar();
    return advanced;
  }

  if (awaitingDeathFinale_) {
    if (session_->hasActiveDeathEffects() || session_->hasActivePortalExitEffects()) {
      session_->stepDeathEffectsOnly();
      return true;
    }
    awaitingDeathFinale_ = false;
    stopLoop = true;
    return true;
  }

  if (lockstepClient_) {
    if (lockstepAwaitingSnapshot_) {
      refreshNetworkOverlay();
      return false;
    }
    const std::uint32_t frame = lockstepFrame_;
    if (!lockstepLastSentFrame_ || *lockstepLastSentFrame_ != frame) {
      const auto &c = session_->committed();
      std::uint32_t h1 = 2166136261u;
      std::uint32_t h2 = 0x9e3779b9u;
      auto mix = [&](std::uint32_t v) {
        h1 ^= v;
        h1 *= 16777619u;
        h2 = ((h2 << 5u) | (h2 >> 27u)) ^ (v + 0x51a7beefu);
      };
      mix(frame);
      mix(session_->tick());
      if (c.native.wizards) {
        mix(c.native.wizards->tick);
        for (std::size_t wi = 0; wi < c.native.wizards->controllers.size(); ++wi) {
          const unsigned slot = c.native.wizards->controllers[wi].actor;
          if (slot < c.world.creatures.size()) {
            const auto &ai = c.world.creatures[slot].ai;
            mix(std::uint32_t(ai.health));
            mix(std::uint32_t(ai.position.x));
            mix(std::uint32_t(ai.position.y));
            mix(std::uint32_t(ai.position.z));
          }
          if (wi < c.native.wizards->admission.resource.size())
            mix(c.native.wizards->admission.resource[wi]);
        }
      }
      unsigned activeCount = 0u;
      for (const auto &cr : c.world.creatures) {
        if (cr.ai.active && cr.ai.health > 0)
          ++activeCount;
      }
      mix(activeCount);
      const std::uint32_t prngWord = mnm::game::pe32PrngValidationWord(h1, h2);
      (void)lockstepClient_->sendFramePacket(frame, prngWord);
      lockstepLastSentFrame_ = frame;
      lockstepStallTimer_.restart();
    }
    if (!lockstepClient_->canAdvanceFrame(frame)) {
      lockstepStalled_ = true;
      const auto stallMs =
          static_cast<std::uint32_t>(std::max<qint64>(0, lockstepStallTimer_.elapsed()));
      (void)lockstepClient_->pollAndSendResendIfStalled(frame, stallMs);
      refreshNetworkOverlay();
      return false;
    }
    lockstepStalled_ = false;
    std::vector<mnm::game::Pe32LockstepEvent> frameEvents;
    const auto report = lockstepClient_->executeFrame(
        frame, [&frameEvents](const mnm::game::Pe32LockstepEvent &ev) {
          frameEvents.push_back(ev);
        });
    applyLockstepFrameEvents(frameEvents);
    ++lockstepFrame_;
    if (lockstepCatchUpTargetFrame_.has_value() && lockstepFrame_ >= *lockstepCatchUpTargetFrame_) {
      lockstepCatchUpTargetFrame_.reset();
      showViewportToast(
          lockstepSpectatorMode_ ? QStringLiteral("Live spectator feed synced!")
                                 : QStringLiteral("Caught up — reclaimed live control!"),
          3000);
    }
    if (report.status == mnm::game::Pe32FrameExecuteStatus::PrngDesync ||
        report.status == mnm::game::Pe32FrameExecuteStatus::AlreadyAborted) {
      if (!lockstepDesyncReported_) {
        lockstepDesyncReported_ = true;
        const auto dumpPath = writeLockstepDesyncDiagnosticDump(frame, report.diagnostic);
        feedback_ = dumpPath
                        ? QStringLiteral("Multiplayer desync at tick %1 (diagnostic saved)")
                              .arg(frame)
                        : QStringLiteral("Multiplayer lockstep desync detected at tick %1")
                              .arg(frame);
        std::fprintf(stderr, "Multiplayer lockstep PRNG desync detected at tick %u: %s\n", frame,
                     report.diagnostic.c_str());
        showViewportToast(
            QStringLiteral("DESYNC DETECTED at tick %1 — simulation halted").arg(frame), 6000);
        appendMultiplayerChatLine(QStringLiteral("[System]: %1").arg(feedback_));
      }
      pause();
      stopLoop = true;
      refreshNetworkOverlay();
      return false;
    }
    refreshNetworkOverlay();
    if (lockstepClient_->client().paused()) {
      refreshPausedOverlay();
      return false;
    }
  }

  if (lockstepSpectatorMode_) {
    followObservedWizardIfEnabled(false);
    refreshReplayBar();
  }
  const auto before = lastAudioSnapshot_;
  const bool advanced = session_->stepSimulationOnly();
  if (advanced && battleTimeLimit_.enabled && !battleTimeLimit_.expired) {
    if (mnm::game::pe32StepBattleTimeLimit(battleTimeLimit_)) {
      pause();
      stopLoop = true;
      feedback_ = QStringLiteral("Battle time limit reached");
      // Exact Chaos.exe 0x0046a826 / 0x0046afc0: GameTime expiry ends Quick Battle
      // and transitions to QuickBattleResult ranked by PE32 score (tie-break: alive/HP).
      const bool playerWon = localWizardWonTimeLimit();
      if (music_) {
        if (playerWon)
          music_->enterVictory(120);
        else
          music_->enterDefeat(120);
      }
      Q_EMIT battleOutcomeContinued(playerWon, std::uint32_t(session_->tick()));
      return advanced;
    }
  }
  if (advanced && replay_.isRecording())
    replay_.onRecordedTickAdvanced(*session_);
  const auto status = session_->battle();
  const auto vis = session_->minimapVisibility();
  const auto prof = session_->encounterProfile();
  const auto after = mnm::shell::captureBattleAudioSnapshot(
      session_->committed(), status, &vis,
      prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
  lastAudioSnapshot_ = after;
  if (const auto m = session_->missionStatus()) {
    if (m->rewardHistory.size() > lastMissionRewardCount_) {
      const bool physicalPickupTriggered =
          after.itemsCollected > before.itemsCollected ||
          after.worldObjectsActive < before.worldObjectsActive;
      for (std::size_t i = lastMissionRewardCount_; i < m->rewardHistory.size(); ++i) {
        const auto &rew = m->rewardHistory[i];
        if (!m->pausedForDialogue && !rew.label.empty())
          feedback_ = QString::fromStdString(rew.label);
        if (audio_) {
          switch (rew.kind) {
          case encounter::MissionRewardKind::portalOpened:
            audio_->play(mnm::shell::BattleAudioCue::portalOpen, 0);
            break;
          case encounter::MissionRewardKind::portalExited:
            // Retail Chaos.exe plays spatial 1040/1041 during portal entry and transitions
            // CD music to Track 13 (battleEndTrack) on victory; no Campaniform Bell (745).
            break;
          case encounter::MissionRewardKind::ingredient:
          case encounter::MissionRewardKind::experience:
            if (!physicalPickupTriggered)
              audio_->play(mnm::shell::BattleAudioCue::itemPickup, -500);
            break;
          }
        }
      }
      lastMissionRewardCount_ = m->rewardHistory.size();
    }
    syncMissionDoorEvents();
    syncMissionPortalEvents();
    if (m->pausedForDialogue) {
      if (timer_->isActive()) {
        resumeAfterDialogue_ = true;
        pause();
      }
      stopLoop = true;
      if (m->pendingDialogue) {
        session_->applyDialogueFocus(*m->pendingDialogue);
      }
      syncDialogueAnimTimer();
      if (m->pendingDialogue && !m->pendingDialogue->action.speakerName.empty()) {
        feedback_ = QStringLiteral("%1 speaks • Enter/Space to continue • Skip/F12 to skip sequence")
                        .arg(QString::fromStdString(m->pendingDialogue->action.speakerName));
      } else {
        feedback_ = QStringLiteral("Mission dialogue active • Enter/Space to continue • Skip/F12 to skip sequence");
      }
    } else if (after.interruptions > before.interruptions) {
      feedback_ = QStringLiteral("Cast interrupted!");
    }
  } else if (after.interruptions > before.interruptions) {
    feedback_ = QStringLiteral("Cast interrupted!");
  }
  syncCollectedScrollEvents();
  if (scrollViewer_ && scrollViewer_->modalActive())
    stopLoop = true;
  syncAudioListener();
  syncTerrainAmbient();
  syncDialogueMusicDucking();
  if (audio_) {
    audio_->observeTransition(before, after);
    const auto pulses = session_->totalPowerSiteAmbientPulses();
    if (pulses > lastPowerSiteAmbientPulses_) {
      lastPowerSiteAmbientPulses_ = pulses;
      if (const auto cell = session_->lastPowerSiteAmbientCell()) {
        mnm::audio::SpatialEmitter2D em;
        em.x = float(cell->x);
        em.y = float(cell->y);
        em.baseAttenuation = -600;
        audio_->playSoundIdAt(1029, em, mnm::audio::AudioChannel::spells, 0u);
      }
    }
    const auto charges = session_->totalPowerSiteChargeActivations();
    if (charges > lastPowerSiteChargeActivations_) {
      lastPowerSiteChargeActivations_ = charges;
      if (const auto cell = session_->lastPowerSiteChargeCell()) {
        mnm::audio::SpatialEmitter2D em;
        em.x = float(cell->x);
        em.y = float(cell->y);
        em.baseAttenuation = -300;
        audio_->playSoundIdAt(1029, em, mnm::audio::AudioChannel::spells, 250u);
      }
    }
  }
  if (before.result == BattleResult::playing && after.result != BattleResult::playing) {
    maybeAutoSaveReplay(after.result);
    if (music_) {
      if (after.result == BattleResult::victory)
        music_->enterVictory(120);
      else
        music_->enterDefeat(120);
    }
    if (session_->hasActiveDeathEffects() || session_->hasActivePortalExitEffects()) {
      awaitingDeathFinale_ = true;
    } else {
      stopLoop = true;
    }
  }
  return advanced;
}

void PureNativeBattleWindow::tickPresentationFrame() {
  if (!session_)
    return;
  try {
    const double elapsedMs =
        frameWallClock_.isValid()
            ? double(frameWallClock_.nsecsElapsed()) / 1e6
            : frameClock_.renderIntervalMs();
    frameWallClock_.restart();

    const auto adv = frameClock_.advance(elapsedMs, false);
    recordPresentedFrame(elapsedMs);
    unsigned targetSteps = adv.simSteps;
    if (lockstepClient_ && !lockstepAwaitingSnapshot_ && lockstepCatchUpTargetFrame_.has_value() &&
        lockstepFrame_ < *lockstepCatchUpTargetFrame_) {
      targetSteps = std::max(targetSteps, 8u);
    }
    unsigned executedSimSteps = 0;
    bool stopLoop = false;
    for (unsigned s = 0; s < targetSteps && !stopLoop; ++s) {
      if (advanceOneSimulationTick(stopLoop))
        ++executedSimSteps;
      else if (lockstepCatchUpTargetFrame_.has_value())
        break;
    }
    if (executedSimSteps > 0u)
      runtimeError_.reset();

    if (stopLoop) {
      frameClock_.reset();
      session_->renderInterpolated(1.0);
      display();
      return;
    }

    session_->renderInterpolated(adv.interpolationAlpha);
    if (executedSimSteps > 0u) {
      display(false);
    } else {
      presentFrameOnly();
      if (pendingHudWidgetApply_)
        applyPendingHudWidgets();
    }
  } catch (const std::exception &error) {
    pause();
    runtimeError_ = QStringLiteral("Simulation error (paused): %1")
                        .arg(QString::fromUtf8(error.what()));
    feedback_ = *runtimeError_;
    std::fprintf(stderr, "PureNativeBattleWindow simulation error: %s\n", error.what());
    refreshHudOnly();
  }
}

void PureNativeBattleWindow::stepSession() {
  if (!session_)
    return;
  if (replay_.isPlayback()) {
    if (replay_.atEnd()) {
      pause();
      refreshReplayBar();
      return;
    }
    if (lockstepSpectatorMode_) {
    followObservedWizardIfEnabled(false);
    refreshReplayBar();
  }
  const auto before = lastAudioSnapshot_;
    replay_.applyScheduledInputs(*session_, session_->tick());
    session_->step();
    replay_.completeAndVerifyPlaybackTick(*session_);
    const auto status = session_->battle();
    const auto vis = session_->minimapVisibility();
    const auto prof = session_->encounterProfile();
    const auto after = mnm::shell::captureBattleAudioSnapshot(
        session_->committed(), status, &vis,
        prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
    lastAudioSnapshot_ = after;
    syncAudioListener();
    syncTerrainAmbient();
    syncDialogueMusicDucking();
    if (audio_)
      audio_->observeTransition(before, after);
    followObservedWizardIfEnabled(true);
    if (replay_.atEnd()) {
      pause();
      if (replay_.lastDesync()) {
        feedback_ = QStringLiteral("Replay complete • Desync detected at tick %1")
                        .arg(replay_.lastDesync()->tick);
      } else if (replay_.finalHashVerified()) {
        feedback_ = QStringLiteral("Replay complete • Final state hash verified");
      } else {
        feedback_ = QStringLiteral("Replay complete");
      }
    }
    refreshReplayBar();
    return;
  }

  if (awaitingDeathFinale_) {
    if (session_->hasActiveDeathEffects() || session_->hasActivePortalExitEffects()) {
      session_->stepDeathEffectsOnly();
      session_->renderInterpolated(1.0);
    } else {
      awaitingDeathFinale_ = false;
    }
    return;
  }

  if (lockstepSpectatorMode_) {
    followObservedWizardIfEnabled(false);
    refreshReplayBar();
  }
  const auto before = lastAudioSnapshot_;
  const auto beforeTick = session_->tick();
  session_->step();
  const bool advanced = session_->tick() > beforeTick;
  if (advanced && battleTimeLimit_.enabled && !battleTimeLimit_.expired) {
    if (mnm::game::pe32StepBattleTimeLimit(battleTimeLimit_)) {
      pause();
      feedback_ = QStringLiteral("Battle time limit reached");
      const bool playerWon = localWizardWonTimeLimit();
      if (music_) {
        if (playerWon)
          music_->enterVictory(120);
        else
          music_->enterDefeat(120);
      }
      Q_EMIT battleOutcomeContinued(playerWon, std::uint32_t(session_->tick()));
      return;
    }
  }
  if (replay_.isRecording())
    replay_.onRecordedTickAdvanced(*session_);
  const auto status = session_->battle();
  const auto vis = session_->minimapVisibility();
  const auto prof = session_->encounterProfile();
  const auto after = mnm::shell::captureBattleAudioSnapshot(
      session_->committed(), status, &vis,
      prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
  lastAudioSnapshot_ = after;
  if (const auto m = session_->missionStatus()) {
    if (m->rewardHistory.size() > lastMissionRewardCount_) {
      const bool physicalPickupTriggered =
          after.itemsCollected > before.itemsCollected ||
          after.worldObjectsActive < before.worldObjectsActive;
      for (std::size_t i = lastMissionRewardCount_; i < m->rewardHistory.size(); ++i) {
        const auto &rew = m->rewardHistory[i];
        if (!m->pausedForDialogue && !rew.label.empty())
          feedback_ = QString::fromStdString(rew.label);
        if (audio_) {
          switch (rew.kind) {
          case encounter::MissionRewardKind::portalOpened:
            audio_->play(mnm::shell::BattleAudioCue::portalOpen, 0);
            break;
          case encounter::MissionRewardKind::portalExited:
            // Retail Chaos.exe plays spatial 1040/1041 during portal entry and transitions
            // CD music to Track 13 (battleEndTrack) on victory; no Campaniform Bell (745).
            break;
          case encounter::MissionRewardKind::ingredient:
          case encounter::MissionRewardKind::experience:
            if (!physicalPickupTriggered)
              audio_->play(mnm::shell::BattleAudioCue::itemPickup, -500);
            break;
          }
        }
      }
      lastMissionRewardCount_ = m->rewardHistory.size();
    }
    syncMissionDoorEvents();
    syncMissionPortalEvents();
    if (m->pausedForDialogue) {
      if (timer_->isActive()) {
        resumeAfterDialogue_ = true;
        pause();
      }
      if (m->pendingDialogue) {
        session_->applyDialogueFocus(*m->pendingDialogue);
      }
      syncDialogueAnimTimer();
      if (m->pendingDialogue && !m->pendingDialogue->action.speakerName.empty()) {
        feedback_ = QStringLiteral("%1 speaks • Enter/Space to continue • Skip/F12 to skip sequence")
                        .arg(QString::fromStdString(m->pendingDialogue->action.speakerName));
      } else {
        feedback_ = QStringLiteral("Mission dialogue active • Enter/Space to continue • Skip/F12 to skip sequence");
      }
    } else if (after.interruptions > before.interruptions) {
      feedback_ = QStringLiteral("Cast interrupted!");
    }
  } else if (after.interruptions > before.interruptions) {
    feedback_ = QStringLiteral("Cast interrupted!");
  }
  syncCollectedScrollEvents();
  syncAudioListener();
  syncTerrainAmbient();
  syncDialogueMusicDucking();
  if (audio_) {
    audio_->observeTransition(before, after);
    const auto pulses = session_->totalPowerSiteAmbientPulses();
    if (pulses > lastPowerSiteAmbientPulses_) {
      lastPowerSiteAmbientPulses_ = pulses;
      if (const auto cell = session_->lastPowerSiteAmbientCell()) {
        mnm::audio::SpatialEmitter2D em;
        em.x = float(cell->x);
        em.y = float(cell->y);
        em.baseAttenuation = -600;
        audio_->playSoundIdAt(1029, em, mnm::audio::AudioChannel::spells, 0u);
      }
    }
    const auto charges = session_->totalPowerSiteChargeActivations();
    if (charges > lastPowerSiteChargeActivations_) {
      lastPowerSiteChargeActivations_ = charges;
      if (const auto cell = session_->lastPowerSiteChargeCell()) {
        mnm::audio::SpatialEmitter2D em;
        em.x = float(cell->x);
        em.y = float(cell->y);
        em.baseAttenuation = -300;
        audio_->playSoundIdAt(1029, em, mnm::audio::AudioChannel::spells, 250u);
      }
    }
  }
  if (before.result == BattleResult::playing && after.result != BattleResult::playing) {
    maybeAutoSaveReplay(after.result);
    if (music_) {
      if (after.result == BattleResult::victory)
        music_->enterVictory(120);
      else
        music_->enterDefeat(120);
    }
    if (session_->hasActiveDeathEffects() || session_->hasActivePortalExitEffects())
      awaitingDeathFinale_ = true;
  }
}

void PureNativeBattleWindow::syncMissionPortalEvents() {
  if (!session_ || !session_->missionSession())
    return;
  const auto &portals = session_->missionSession()->portals();
  if (trackedPortalAudio_.size() < portals.size()) {
    for (std::size_t i = trackedPortalAudio_.size(); i < portals.size(); ++i) {
      TrackedPortalAudioState st;
      st.open = portals[i].open;
      st.playedEnter = false;
      st.playedVanish = false;
      trackedPortalAudio_.push_back(st);
    }
  }
  const std::size_t count = std::min(portals.size(), trackedPortalAudio_.size());
  bool anyCountdownActive = false;
  for (std::size_t i = 0; i < count; ++i) {
    const auto &p = portals[i];
    auto &st = trackedPortalAudio_[i];
    if (p.open && !p.entryStarted && p.countdown && *p.countdown > 0)
      anyCountdownActive = true;
    // Spatial 1040 (Portal 1), 1041 (Portal 2), and 1042 (Portal 3) are emitted
    // directly by CampaignMissionSession via SimulationCueKind::actionAudio
    // (matching Chaos.exe 0x00493433 / 0x00493481 / 0x0049943b); track state here
    // without double-playing 2D copies.
    if (p.entryStarted && !st.playedEnter)
      st.playedEnter = true;
    if (p.entryStarted && p.entryElapsedTicks >= 15u && !st.playedVanish)
      st.playedVanish = true;
    if (st.open && !p.open)
      st.open = false;
  }
  if (audio_)
    audio_->setCountdownAlarmActive(anyCountdownActive);
}

void PureNativeBattleWindow::syncScenarioControls() {
  if (!scenarioCombo_)
    return;
  QString wantedId;
  if (activeScenario_) {
    wantedId = QString::fromStdString(activeScenario_->id);
  } else {
    wantedId = QStringLiteral("legacy:%1").arg(nativeBattleModeName(mode_));
  }
  const int found = scenarioCombo_->findData(wantedId);
  if (found >= 0)
    scenarioCombo_->setCurrentIndex(found);
}

bool PureNativeBattleWindow::selectScenarioById(const QString &scenarioId) {
  const auto matched =
      mnm::shell::findPureNativeScenario(scenarios_, scenarioId.toStdString());
  if (!matched)
    return false;
  options_.mission.enabled = false;
  activeScenario_ = *matched;
  if (!activeScenario_->isRealmBattle)
    mode_ = activeScenario_->legacyMode;
  if (session_) {
    action([this] {
      bool ok = false;
      const auto value = seed_->text().toUInt(&ok);
      start({}, ok ? value : options_.seed);
    });
  } else {
    syncScenarioControls();
  }
  return true;
}

bool PureNativeBattleWindow::saveMissionCheckpointTo(const std::filesystem::path &path) {
  if (!session_ || !session_->isCampaignMission())
    return false;
  const auto res = session_->saveMissionCheckpoint(path);
  return res.durable;
}

bool PureNativeBattleWindow::loadMissionCheckpointFrom(const std::filesystem::path &path) {
  if (!options_.mission.enabled)
    return false;
  const auto meta = game::inspectSaveFile(path);
  if (!meta.valid || meta.format != game::SaveFormatKind::missionCheckpoint) {
    feedback_ = QStringLiteral("Invalid mission checkpoint: %1")
                    .arg(QString::fromStdString(meta.errorDetail));
    refreshHudOnly();
    return false;
  }
  start(path, 0);
  display();
  return session_ && session_->isCampaignMission();
}

std::filesystem::path PureNativeBattleWindow::resolvedCheckpointDir() const {
  if (options_.checkpointDir && !options_.checkpointDir->empty())
    return *options_.checkpointDir;
  return std::filesystem::path("working/pure-native-saves/checkpoints");
}

std::vector<mnm::game::SaveEntryMetadata> PureNativeBattleWindow::availableCheckpoints() const {
  const auto dir = resolvedCheckpointDir();
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec))
    return {};
  game::SaveScanOptions scanOpts;
  scanOpts.formatFilter = {
      game::SaveFormatKind::missionCheckpoint,
      game::SaveFormatKind::realmBattleSnapshot,
      game::SaveFormatKind::skirmishSnapshot,
      game::SaveFormatKind::wizardEncounterSnapshot,
      game::SaveFormatKind::worldSnapshot,
  };
  scanOpts.validOnly = true;
  scanOpts.includeUnknownFiles = false;
  scanOpts.sortOrder = game::SaveSortOrder::modifiedDescending;
  try {
    return game::scanSaveDirectory(dir, scanOpts).entries;
  } catch (const std::exception &) {
    return {};
  }
}

bool PureNativeBattleWindow::quickSaveCheckpoint(QString *error) {
  if (error)
    error->clear();
  if (lockstepClient_) {
    feedback_ = QStringLiteral("Quick-save is disabled in multiplayer");
    if (error)
      *error = feedback_;
    showViewportToast(feedback_, 2000);
    refreshHudOnly();
    return false;
  }
  if (!session_) {
    if (error)
      *error = QStringLiteral("No active battle session");
    return false;
  }
  if (isReplayMode()) {
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    if (error)
      *error = feedback_;
    refreshHudOnly();
    return false;
  }
  const auto dir = resolvedCheckpointDir();
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (ec) {
    const QString msg = QStringLiteral("Cannot create checkpoint directory: %1")
                            .arg(QString::fromStdString(ec.message()));
    feedback_ = msg;
    if (error)
      *error = msg;
    refreshHudOnly();
    return false;
  }
  const bool isMission = session_->isCampaignMission();
  const auto path = dir / (isMission ? "quicksave.mis" : "quicksave.mnw");
  const auto res = isMission ? session_->saveMissionCheckpoint(path)
                             : game::writeSnapshot(path, session_->world().state(), true);
  if (!res.durable) {
    const QString msg = QStringLiteral("Quick-save failed: %1")
                            .arg(QString::fromStdString(res.detail));
    std::fprintf(stderr, "Pure-native quick-save failed: %s\n", res.detail.c_str());
    feedback_ = msg;
    if (error)
      *error = msg;
    refreshHudOnly();
    return false;
  }
  const auto verified = game::inspectSaveFile(path);
  if (!verified.valid) {
    const QString msg = QStringLiteral("Quick-save verification failed: %1")
                            .arg(QString::fromStdString(verified.errorDetail));
    std::fprintf(stderr, "Pure-native quick-save verification failed: %s\n",
                 verified.errorDetail.c_str());
    feedback_ = msg;
    if (error)
      *error = msg;
    refreshHudOnly();
    return false;
  }
  lastQuickSavePath_ = path;
  feedback_ = QStringLiteral("Quick-saved tick %1 (%2)")
                  .arg(session_->tick())
                  .arg(QString::fromUtf8(game::saveFormatName(verified.format).data(),
                                         int(game::saveFormatName(verified.format).size())));
  Q_EMIT checkpointSaved(QString::fromStdString(path.string()));
  refreshHudOnly();
  return true;
}

bool PureNativeBattleWindow::quickLoadCheckpoint(QString *error) {
  if (error)
    error->clear();
  if (lockstepClient_) {
    feedback_ = QStringLiteral("Quick-load is disabled in multiplayer");
    if (error)
      *error = feedback_;
    showViewportToast(feedback_, 2000);
    refreshHudOnly();
    return false;
  }
  if (!session_) {
    if (error)
      *error = QStringLiteral("No active battle session");
    return false;
  }
  if (isReplayMode()) {
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    if (error)
      *error = feedback_;
    refreshHudOnly();
    return false;
  }
  std::optional<std::filesystem::path> target;
  if (lastQuickSavePath_) {
    const auto meta = game::inspectSaveFile(*lastQuickSavePath_);
    if (meta.valid)
      target = *lastQuickSavePath_;
  }
  if (!target) {
    const auto checkpoints = availableCheckpoints();
    const bool wantMission = session_->isCampaignMission();
    for (const auto &entry : checkpoints) {
      if (wantMission && entry.format == game::SaveFormatKind::missionCheckpoint) {
        target = entry.path;
        break;
      }
      if (!wantMission && entry.format != game::SaveFormatKind::missionCheckpoint) {
        target = entry.path;
        break;
      }
    }
    if (!target && !checkpoints.empty())
      target = checkpoints.front().path;
  }
  if (!target) {
    feedback_ = QStringLiteral("No valid quick-save checkpoint found");
    if (error)
      *error = feedback_;
    refreshHudOnly();
    return false;
  }
  try {
    start(*target, 0);
    display();
    lastQuickSavePath_ = *target;
    return true;
  } catch (const std::exception &e) {
    const QString msg = QStringLiteral("Quick-load failed: %1").arg(QString::fromUtf8(e.what()));
    std::fprintf(stderr, "Pure-native quick-load failed: %s\n", e.what());
    feedback_ = msg;
    if (error)
      *error = msg;
    refreshHudOnly();
    return false;
  }
}

void PureNativeBattleWindow::ensureSessionInitialized(bool allowFallback) {
  if (session_ || startingSession_)
    return;
  const bool rasterMode = mnm::render::GlBlitter::isolatedRecoveryEnabled();
  const bool glReady = !rasterMode && viewport_->ready() && viewport_->context() != nullptr;
  if (!glReady && !rasterMode && !allowFallback)
    return;
  initTimer_->stop();
  try {
    if (options_.replayPath && !options_.replayPath->empty()) {
      QString err;
      if (!loadReplayFrom(*options_.replayPath, &err))
        throw std::runtime_error(err.toStdString());
    } else {
      start(options_.checkpoint, options_.seed);
      display();
    }
    if (options_.smokeTest && !options_.benchmarkReport) {
      QTimer::singleShot(150, qApp, &QCoreApplication::quit);
    } else if (options_.benchmarkReport) {
      QTimer::singleShot(50, this, [this] { beginBenchmarkIfConfigured(); });
    }
  } catch (const std::exception &error) {
    feedback_ = QString::fromUtf8(error.what());
    std::fprintf(stderr, "Pure-native battle initialization failed: %s\n", error.what());
    if (options_.benchmarkReport)
      finishBenchmark(false, feedback_);
    else if (options_.smokeTest)
      QCoreApplication::exit(9);
  }
}

std::optional<QPoint> PureNativeBattleWindow::toScenePoint(const QPoint &widgetPos) const {
  if (!viewport_ || !session_)
    return std::nullopt;
  QPoint scenePt;
  if (!viewport_->imagePoint(QPointF(widgetPos), scenePt, false))
    return std::nullopt;
  return scenePt;
}

std::optional<QPoint> PureNativeBattleWindow::toWidgetPoint(const QPointF &scenePos) const {
  if (!viewport_ || !session_)
    return std::nullopt;
  const QRectF imgRect = viewport_->imageRect();
  const auto &vp = session_->viewport();
  const double sceneW = double(vp.right - vp.left);
  const double sceneH = double(vp.bottom - vp.top);
  if (imgRect.isEmpty() || sceneW <= 0.0 || sceneH <= 0.0)
    return std::nullopt;
  const double nx = (scenePos.x() - double(vp.left)) / sceneW;
  const double ny = (scenePos.y() - double(vp.top)) / sceneH;
  if (nx < 0.0 || nx > 1.0 || ny < 0.0 || ny > 1.0)
    return std::nullopt;
  return QPoint(int(std::lround(imgRect.left() + nx * imgRect.width())),
                int(std::lround(imgRect.top() + ny * imgRect.height())));
}

PureNativeMissionOutcomeCarryover PureNativeBattleWindow::missionOutcomeCarryover() const {
  PureNativeMissionOutcomeCarryover out;
  if (!session_)
    return out;
  const auto m = session_->missionStatus();
  if (!m)
    return out;
  out.isMission = true;
  out.exitedViaPortal = m->exitedViaPortal;
  out.scriptedExperience = m->totalExperience;
  out.maxScriptedExperience = m->maxRegionExperience;
  out.awardedIngredients.assign(m->awardedIngredients.begin(), m->awardedIngredients.end());
  out.gainedItems.assign(m->gainedItems.begin(), m->gainedItems.end());
  if (const auto *ms = session_->missionSession()) {
    out.permanentlyDeadCharacters = ms->permanentlyDeadCharacters();
    out.activeScriptFlags = ms->activeScriptFlags();
    ms->collectBattleObservations(out.observedSpecies, out.observedSpells, out.observedArtifacts);
  }
  return out;
}

std::vector<PureNativeQuickBattleWizardScore> PureNativeBattleWindow::quickBattleWizardScores() const {
  std::vector<PureNativeQuickBattleWizardScore> out;
  if (!session_)
    return out;
  const auto &c = session_->committed();
  if (!c.native.wizards)
    return out;
  const auto &qb = c.native.wizards->quickBattleRuntimes;
  const auto &ctrls = c.native.wizards->controllers;
  const std::size_t n = std::max(qb.size(), ctrls.size());
  out.reserve(n);
  for (std::size_t i = 0u; i < n; ++i) {
    PureNativeQuickBattleWizardScore s;
    if (i < qb.size()) {
      s.kills = qb[i].kills;
      s.deaths = qb[i].deaths;
      s.remainingLives = qb[i].remainingLives;
      s.handicapPct = qb[i].handicapPct;
      s.score = qb[i].score;
    }
    if (i < ctrls.size() && ctrls[i].actor < c.world.creatures.size()) {
      const auto &a = c.world.creatures[ctrls[i].actor];
      s.alive = a.ai.active && a.ai.health > 0u;
    }
    out.push_back(s);
  }
  return out;
}

unsigned PureNativeBattleWindow::spawnWorldObject(command_session::NativeWorldObject object) {
  if (!session_)
    return 0u;
  const unsigned id = session_->spawnWorldObject(std::move(object));
  const auto vis = session_->minimapVisibility();
  const auto prof = session_->encounterProfile();
  lastAudioSnapshot_ = mnm::shell::captureBattleAudioSnapshot(
      session_->committed(), session_->battle(), &vis,
      prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
  display();
  return id;
}

std::uint32_t PureNativeBattleWindow::spawnDoor(mnm::game::DoorInstance spec) {
  if (!session_ || !session_->isCampaignMission())
    return 0u;
  const std::uint32_t id = session_->spawnDoor(std::move(spec));
  display();
  return id;
}

void PureNativeBattleWindow::grantMissionItem(std::int32_t objectId) {
  if (!session_ || !session_->missionSession())
    return;
  session_->missionSession()->grantItem(objectId);
  refreshHudOnly();
}

void PureNativeBattleWindow::centerCameraOnCell(mnm::game::Point cell) {
  if (!session_)
    return;
  if (timer_ && timer_->isActive()) {
    session_->centerCameraOnCell(cell, false);
    return;
  }
  session_->centerCameraOnCell(cell);
  display();
}

QRect PureNativeBattleWindow::toSceneRect(const QRect &widgetRect) const {
  if (!viewport_ || !session_)
    return {};
  const QRectF imgRect = viewport_->imageRect();
  if (imgRect.isEmpty())
    return {};
  const QRectF clipped = QRectF(widgetRect.normalized()).intersected(imgRect);
  if (clipped.isEmpty())
    return {};
  QPoint tl, br;
  if (!viewport_->imagePoint(clipped.topLeft(), tl, true) ||
      !viewport_->imagePoint(clipped.bottomRight(), br, true))
    return {};
  const auto &vp = session_->viewport();
  const QRect sceneBounds(vp.left, vp.top, vp.right - vp.left, vp.bottom - vp.top);
  return QRect(tl, br).normalized().intersected(sceneBounds);
}

void PureNativeBattleWindow::pause() {
  timer_->stop();
  syncDialogueAnimTimer();
  refreshReplayBar();
  refreshPausedOverlay();
}

void PureNativeBattleWindow::togglePlayPause() {
  if (!session_)
    return;
  if (lockstepClient_) {
    mnm::game::Pe32LockstepEvent ev;
    ev.opcode = static_cast<std::uint8_t>(
        lockstepClient_->client().paused() ? mnm::game::Pe32LockstepOpcode::LockstepResume
                                           : mnm::game::Pe32LockstepOpcode::LockstepPause);
    ev.peerSlot = lockstepClient_->peerSlot();
    (void)lockstepClient_->queueLocalEvent(ev);
    feedback_ = lockstepClient_->client().paused() ? QStringLiteral("Requesting resume...")
                                                   : QStringLiteral("Requesting pause...");
    refreshHudOnly();
    return;
  }
  if (isReplayMode()) {
    if (timer_->isActive()) {
      pause();
    } else {
      if (replay_.atEnd())
        seekReplayTo(0u);
      startRenderLoop();
      refreshReplayBar();
    }
    return;
  }
  if (const auto m = session_->missionStatus(); m && m->pausedForDialogue) {
    pause();
    feedback_ = QStringLiteral("Acknowledge mission dialogue first (Skip / Space)");
    return;
  }
  if (timer_->isActive()) {
    pause();
  } else if (session_->battle() && session_->battle()->result == BattleResult::playing) {
    startRenderLoop();
  }
}

void PureNativeBattleWindow::setSpeed(double multiplier) {
  if (lockstepClient_) {
    speedMultiplier_ = 1.0;
    frameClock_.setSpeedMultiplier(1.0);
    return;
  }
  speedMultiplier_ = std::clamp(multiplier, 0.25, 4.0);
  frameClock_.setSpeedMultiplier(speedMultiplier_);
  refreshReplayBar();
}

encounter::RealmBattleRequest PureNativeBattleWindow::buildStartRealmBattleRequest(
    std::uint32_t seed) const {
  auto req = mnm::shell::buildRealmBattleRequest(*activeScenario_, options_.summonRoster);
  if (options_.multiplayerRegionId) {
    req.realm = "Multiplayer";
    req.section.clear();
    req.regionId = *options_.multiplayerRegionId;
  }
  if (req.regionId.has_value())
    req.regionSeed = seed;
  if (options_.wizards.size() >= 2u && options_.wizards.size() <= 8u) {
    req.wizards.clear();
    req.wizards.reserve(options_.wizards.size());
    for (const auto &ws : options_.wizards) {
      encounter::WizardSlotSpec spec;
      spec.wizardPath = ws.wizardPath;
      spec.team = ws.team;
      spec.human = ws.human;
      spec.useAuthenticSpellbook = ws.useAuthenticSpellbook;
      req.wizards.push_back(std::move(spec));
    }
  }
  if (!options_.wizardDisplayNames.empty())
    req.wizardDisplayNames = options_.wizardDisplayNames;
  if (options_.spellbox.enabled) {
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.poolCapacity = std::max(req.poolCapacity, 20u);
    req.startingMana = std::max(1u, options_.spellbox.startingMana);
    req.defaultCastWindup = options_.spellbox.defaultCastWindup;
    req.talismans = options_.spellbox.talismans;
    req.grantIngredients = options_.spellbox.grantIngredients;
    req.extraSpells = options_.spellbox.extraSpells;
    req.playerTalismanAssignments = options_.spellbox.talismanAssignments;
    req.playerControlLimit = options_.spellbox.controlLimit;
    req.playerMaxHealth = options_.spellbox.maxHealth;
  }
  if (options_.fullSpellbookOverride)
    req.enableFullSpellbook = *options_.fullSpellbookOverride;
  if (options_.strategicAiOverride)
    req.enableStrategicAI = *options_.strategicAiOverride;
  if (options_.powerPointsOnlyOverride)
    req.powerPointsOnly = *options_.powerPointsOnlyOverride;
  else
    req.powerPointsOnly = true;
  if (options_.poolCapacityOverride)
    req.poolCapacity = std::max(4u, *options_.poolCapacityOverride);
  if (options_.startingManaOverride)
    req.startingMana = std::clamp(*options_.startingManaOverride, 50u, 10000u);
  if (options_.quickBattlePlacesOfPower)
    req.quickBattlePlacesOfPower = std::min(*options_.quickBattlePlacesOfPower, 15u);
  if (options_.quickBattleManaSprites)
    req.quickBattleManaSprites = std::min(*options_.quickBattleManaSprites, 50u);
  if (options_.quickBattleArtefacts)
    req.quickBattleArtefacts = std::min(*options_.quickBattleArtefacts, 50u);
  if (options_.quickBattleHealth)
    req.quickBattleHealth = std::clamp(*options_.quickBattleHealth, 100u, 800u);
  if (options_.quickBattleControlLimit)
    req.quickBattleControlLimit = std::min(*options_.quickBattleControlLimit, 40u);
  if (options_.quickBattleLives)
    req.quickBattleLives = std::clamp(*options_.quickBattleLives, 1u, 20u);
  if (options_.quickBattleGameTime)
    req.quickBattleGameTime = std::min(*options_.quickBattleGameTime, 240u);
  if (options_.quickBattleHandicaps)
    req.quickBattleHandicaps = *options_.quickBattleHandicaps;
  req.quickBattleNoInitialGuards = options_.quickBattleNoInitialGuards;
  req.sp1Balance = nativeOptions_.sp1Balance;
  req.enablePe32DualOwnerBrain = options_.pe32DualOwnerBrain;
  const unsigned wizardCount =
      !req.wizards.empty() ? unsigned(req.wizards.size()) : 2u;
  if (req.initialGuards.empty() && !req.quickBattleNoInitialGuards && !req.summonRoster.empty()) {
    std::vector<unsigned> guardable;
    guardable.reserve(req.summonRoster.size());
    for (unsigned sp : req.summonRoster)
      if (sp != 22u)
        guardable.push_back(sp);
    if (!guardable.empty()) {
      if (wizardCount <= 2u) {
        req.initialGuards = {{guardable.front(), 0u}, {guardable.back(), 1u}};
      } else {
        req.initialGuards.reserve(wizardCount);
        for (unsigned w = 0u; w < wizardCount; ++w)
          req.initialGuards.push_back({guardable[w % guardable.size()], w});
      }
    }
  }
  const unsigned minCap = wizardCount + unsigned(req.initialGuards.size()) + 1u;
  req.poolCapacity = std::clamp(std::max(req.poolCapacity, minCap), 4u, 32u);
  return req;
}

encounter::InstalledMissionLoadOptions PureNativeBattleWindow::buildStartMissionLoadOptions(
    std::uint32_t missionSeed) const {
  encounter::InstalledMissionLoadOptions mopts;
  mopts.realm = options_.mission.realm.empty() ? std::string("Celtic") : options_.mission.realm;
  mopts.regionId = options_.mission.regionId;
  mopts.difficulty = options_.mission.difficulty;
  mopts.seed = missionSeed;
  mopts.autoCompleteDialogue = false;
  mopts.startEnemyWizardDormant = true;
  mopts.poolCapacity = 96u;
  mopts.sp1Balance = nativeOptions_.sp1Balance;
  mopts.enablePe32DualOwnerBrain = options_.pe32DualOwnerBrain;
  mopts.completedRegions = options_.mission.completedRegions;
  mopts.deadCampaignCharacters = options_.mission.deadCampaignCharacters;
  mopts.initialCampaignFlags = options_.mission.initialCampaignFlags;
  if (options_.spellbox.enabled) {
    mopts.startingMana = std::max(1u, options_.spellbox.startingMana);
    mopts.defaultCastWindup = options_.spellbox.defaultCastWindup;
    mopts.talismans = options_.spellbox.talismans;
    mopts.grantIngredients = options_.spellbox.grantIngredients;
    mopts.extraSpells = options_.spellbox.extraSpells;
    mopts.playerTalismanAssignments = options_.spellbox.talismanAssignments;
    mopts.playerControlLimit = options_.spellbox.controlLimit;
    mopts.playerMaxHealth = options_.spellbox.maxHealth;
  }
  return mopts;
}

std::unique_ptr<EncounterScene> PureNativeBattleWindow::openOrCreateBattleScene(
    const std::optional<std::filesystem::path> &checkpoint,
    std::uint32_t seed, QOpenGLContext *shareContext,
    QString &missionFallbackNote) {
  std::unique_ptr<EncounterScene> next;
  if (options_.mission.enabled) {
    const auto mopts = buildStartMissionLoadOptions(seed);
    if (checkpoint && encounter::isMissionCheckpointFile(*checkpoint)) {
      next = EncounterScene::openMissionUnique(install_, mopts, *checkpoint, shareContext);
    } else if (!checkpoint) {
      try {
        next = EncounterScene::createMissionUnique(install_, mopts, shareContext);
      } catch (const std::exception &e) {
        missionFallbackNote =
            QStringLiteral("Mission script fallback (%1) • Playing realm skirmish")
                .arg(QString::fromUtf8(e.what()));
      }
    }
  }
  if (!next) {
    game::State initialState =
        checkpoint ? game::readSnapshot(*checkpoint)
                   : (activeScenario_ && activeScenario_->isRealmBattle)
                         ? encounter::newRealmBattle(install_, buildStartRealmBattleRequest(seed), seed)
                         : encounter::newBattle(install_, mode_, seed);
    next = std::make_unique<EncounterScene>(install_, std::move(initialState), shareContext);
  }
  return next;
}

void PureNativeBattleWindow::syncScenarioAndWindowChrome(
    const BattleStatus &status,
    const std::optional<EncounterMissionStatus> &missionInfo) {
  if (!status.realmLabel.empty()) {
    if (!activeScenario_ || !activeScenario_->isRealmBattle ||
        (activeScenario_->realm + "/" + activeScenario_->section) != status.realmLabel) {
      if (status.spellbookEnabled) {
        for (const auto &sc : scenarios_) {
          if (sc.isRealmBattle && sc.fullSpellbook &&
              (sc.realm + "/" + sc.section) == status.realmLabel) {
            activeScenario_ = sc;
            break;
          }
        }
      }
      if (!activeScenario_ ||
          (activeScenario_->realm + "/" + activeScenario_->section) != status.realmLabel) {
        if (auto matched = mnm::shell::findPureNativeScenario(scenarios_, status.realmLabel))
          activeScenario_ = *matched;
      }
    }
  } else {
    activeScenario_.reset();
  }
  if (modeCombo_)
    modeCombo_->setCurrentIndex(modeComboIndex(mode_));
  syncScenarioControls();

  // Exact Chaos.exe 0x00470b0c..0x00470b20 (World::LoadBattleLevel G05):
  // Enable countdown timer iff Quick-Battle/MP mode (not campaign) and gameTime > 0.
  const std::int32_t pe32Mode = missionInfo ? 0 : 1;
  const std::int32_t pe32GameTime =
      options_.quickBattleGameTime ? std::int32_t(*options_.quickBattleGameTime) : 0;
  battleTimeLimit_ = mnm::game::pe32InitBattleTimeLimit(pe32Mode, pe32GameTime);
  const QString titleSuffix =
      missionInfo
          ? QStringLiteral("%1 • Campaign Mission")
                .arg(QString::fromStdString(missionInfo->regionName))
          : !status.realmLabel.empty()
                ? QStringLiteral("%1 • Realm battle").arg(QString::fromStdString(status.realmLabel))
                : mode_ == encounter::BattleMode::roster
                      ? QStringLiteral("Celtic Plains • Multi-species roster")
                      : mode_ == encounter::BattleMode::veterancy
                            ? QStringLiteral("Celtic Plains • Creature veterancy")
                            : mode_ == encounter::BattleMode::power
                                  ? QStringLiteral("Celtic Plains • Place of Power")
                                  : QStringLiteral("Celtic Plains • Wizard battle");
  setWindowTitle(QStringLiteral("Magic & Mayhem (Pure Native) — %1").arg(titleSuffix));
}

void PureNativeBattleWindow::bindAudioAndResetSessionUi(
    const std::optional<std::filesystem::path> &checkpoint,
    const BattleStatus &status,
    const std::optional<EncounterMissionStatus> &missionInfo,
    const QString &missionFallbackNote) {
  syncAudioListener();
  syncTerrainAmbient();
  const auto vis = session_->minimapVisibility();
  const auto prof = session_->encounterProfile();
  lastAudioSnapshot_ = mnm::shell::captureBattleAudioSnapshot(
      session_->committed(), session_->battle(), &vis,
      prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
  if (audio_)
    audio_->syncLoops(lastAudioSnapshot_.activeLoopEmitters);
  if (battleTimeLimit_.enabled && checkpoint) {
    const std::uint32_t elapsed = session_->tick();
    if (elapsed >= battleTimeLimit_.totalTicks) {
      battleTimeLimit_.remainingTicks = 0u;
      battleTimeLimit_.expired = true;
    } else {
      battleTimeLimit_.remainingTicks = battleTimeLimit_.totalTicks - elapsed;
      battleTimeLimit_.expired = false;
    }
  }
  if (music_) {
    const std::string musicLabel =
        !status.realmLabel.empty() ? status.realmLabel : std::string("Celtic/Plains");
    music_->enterBattleForLabel(musicLabel, 150);
  }

  seed_->setText(QString::number(session_->committed().seed));
  seed_->clearFocus();
  members_ = {status.wizard};
  controlGroups_.clearAll();
  activeControlGroup_.reset();
  lastHudSnapshot_ = {};
  lastHoverHint_ = {};
  lastMissionRewardCount_ = missionInfo ? missionInfo->rewardHistory.size() : 0u;
  lastMissionDoorEventCount_ = missionInfo ? missionInfo->doorEventHistory.size() : 0u;
  lastPowerSiteAmbientPulses_ = session_->totalPowerSiteAmbientPulses();
  lastPowerSiteChargeActivations_ = session_->totalPowerSiteChargeActivations();
  trackedPortalAudio_.clear();
  if (missionInfo) {
    trackedPortalAudio_.reserve(missionInfo->portals.size());
    for (const auto &p : missionInfo->portals) {
      trackedPortalAudio_.push_back({p.open, p.entryStarted, p.entryElapsedTicks >= 15u});
    }
  }
  hovered_.reset();
  dialogue_.reset();
  nativeDialogue_.reset();
  if (dialogueCard_)
    dialogueCard_->clearCard();
  if (confirmModal_) {
    pendingConfirmYes_ = {};
    confirmModal_->clearModal();
  }
  if (scrollViewer_)
    scrollViewer_->clearScroll();
  if (grimoireOverlay_)
    grimoireOverlay_->hide();
  if (controlsOverlay_)
    controlsOverlay_->hide();
  if (pausedOverlay_)
    pausedOverlay_->hide();
  if (toastOverlay_)
    toastOverlay_->hide();
  resetMinimapAlertTracking();
  resetMatchStats();
  lastCollectedScrollCount_ = session_
                                  ? encounter::collectedScrollEvents(session_->committed()).size()
                                  : 0u;
  if (router_)
    router_->setSuspended(false);
  resumeAfterDialogue_ = false;
  resumeAfterMenu_ = false;
  resumeAfterConfirm_ = false;
  resumeAfterGrimoire_ = false;
  resumeAfterScroll_ = false;
  awaitingDeathFinale_ = false;
  lastHoveredGroundTarget_.reset();
  cancel(false);
  if (!checkpoint && options_.openingDialogue && options_.openingDialogue->active &&
      !options_.smokeTest && !options_.benchmarkReport) {
    nativeDialogue_ = *options_.openingDialogue;
    options_.openingDialogue.reset();
    if (nativeDialogue_->eventId == 0u)
      nativeDialogue_->eventId = 1u;
    resumeAfterDialogue_ = !isReplayMode();
    if (router_)
      router_->setSuspended(true);
  } else if (missionInfo && missionInfo->pausedForDialogue && missionInfo->pendingDialogue) {
    session_->applyDialogueFocus(*missionInfo->pendingDialogue);
    resumeAfterDialogue_ = !isReplayMode();
    syncDialogueAnimTimer();
  }
  syncDialogueMusicDucking();
  if (missionInfo) {
    QString cleanRegion = QString::fromStdString(missionInfo->regionName).trimmed();
    while (cleanRegion.endsWith(QLatin1Char('.')))
      cleanRegion.chop(1);
    feedback_ = checkpoint
                    ? QStringLiteral("Mission checkpoint resumed (%1, tick %2)")
                          .arg(cleanRegion)
                          .arg(session_->tick())
                    : QStringLiteral("%1 • Scripted campaign mission active").arg(cleanRegion);
  } else if (!missionFallbackNote.isEmpty()) {
    feedback_ = missionFallbackNote;
  } else if (checkpoint) {
    feedback_ = QStringLiteral("Battle loaded (pure native)");
  } else if (status.wizards.size() > 2u || options_.quickBattleNoInitialGuards) {
    const QString localName =
        (!status.wizards.empty() && !status.wizards[0].name.empty())
            ? QString::fromStdString(status.wizards[0].name)
            : QStringLiteral("Your wizard");
    QString msg;
    if (status.wizards.size() > 2u) {
      unsigned hostiles = 0u;
      unsigned allies = 0u;
      const unsigned localTeam = status.wizards[0].team;
      for (std::size_t i = 1u; i < status.wizards.size(); ++i) {
        if (status.wizards[i].team == localTeam)
          ++allies;
        else
          ++hostiles;
      }
      if (allies > 0u) {
        msg = QStringLiteral("Quick Battle • %1 & %2 %3 — Defeat %4 rival %5")
                  .arg(localName)
                  .arg(allies)
                  .arg(allies == 1u ? QStringLiteral("ally") : QStringLiteral("allies"))
                  .arg(hostiles)
                  .arg(hostiles == 1u ? QStringLiteral("wizard") : QStringLiteral("wizards"));
      } else {
        msg = QStringLiteral("Quick Battle • %1 — Defeat %2 rival %3")
                  .arg(localName)
                  .arg(hostiles)
                  .arg(hostiles == 1u ? QStringLiteral("wizard") : QStringLiteral("wizards"));
      }
    } else {
      const QString rivalName =
          (status.wizards.size() >= 2u && !status.wizards[1].name.empty())
              ? QString::fromStdString(status.wizards[1].name)
              : QStringLiteral("Enemy wizard");
      msg = QStringLiteral("Quick Battle • %1 vs %2").arg(localName, rivalName);
    }
    if (options_.quickBattleLives && *options_.quickBattleLives > 1u)
      msg += QStringLiteral(" • %1 lives").arg(*options_.quickBattleLives);
    if (options_.quickBattleGameTime && *options_.quickBattleGameTime > 0u)
      msg += QStringLiteral(" • %1m limit").arg(*options_.quickBattleGameTime);
    feedback_ = std::move(msg);
  } else {
    feedback_ = QStringLiteral("Pure native • Defeat the red wizard. Protect your blue wizard.");
  }
}

void PureNativeBattleWindow::startReplayAndLoopIfReady(
    const BattleStatus &status,
    const std::optional<EncounterMissionStatus> &missionInfo) {
  replay_.reset();
  replayObserverOwner_.reset();
  replayRevealAllFow_ = false;
  replayFollowCamera_ = false;
  lastAutoSavedReplayPath_.reset();
  if (!options_.smokeTest && !options_.benchmarkReport)
    beginReplayRecording();
  refreshReplayBar();

  // Live interactive battles should begin running immediately unless paused for an
  // active dialogue card, modal overlay, replay playback, or deterministic test harness.
  const bool hasDialoguePause =
      (nativeDialogue_ && nativeDialogue_->active) ||
      (missionInfo && missionInfo->pausedForDialogue);
  const bool overlayBlocking =
      (confirmModal_ && confirmModal_->modalActive()) ||
      (scrollViewer_ && scrollViewer_->modalActive()) ||
      (miniMenu_ && !miniMenu_->isHidden()) ||
      (preferencesOverlay_ && !preferencesOverlay_->isHidden());
  if (!testManualClock_ && !options_.smokeTest && !options_.benchmarkReport &&
      !isReplayMode() && !hasDialoguePause && !overlayBlocking &&
      status.result == BattleResult::playing) {
    startRenderLoop();
  }
  if (viewport_)
    viewport_->setFocus();
}

void PureNativeBattleWindow::applyLockstepReconnectSnapshot(std::uint32_t snapshotFrame,
                                                            const QByteArray &rawSnapshotBytes,
                                                            bool paused) {
  if (!session_ || !lockstepClient_ || rawSnapshotBytes.isEmpty())
    return;
  mnm::game::Bytes bytes(
      reinterpret_cast<const std::uint8_t *>(rawSnapshotBytes.constData()),
      reinterpret_cast<const std::uint8_t *>(rawSnapshotBytes.constData() + rawSnapshotBytes.size()));
  if (!session_->restoreReplaySnapshotInPlace(bytes)) {
    feedback_ = QStringLiteral("Failed to restore reconnect snapshot");
    showViewportToast(feedback_, 4500);
    return;
  }
  if (lockstepSpectatorMode_) {
    populateReplayPerspectiveCombo();
    applyReplayObserverSettings(false);
  } else if (options_.localOwner >= 0) {
    const auto &c = session_->committed();
    if (unsigned(options_.localOwner) < c.world.human.size() &&
        c.world.human[unsigned(options_.localOwner)]) {
      (void)session_->setLocalOwner(options_.localOwner);
    }
  }
  if (const auto st = session_->battle()) {
    members_ = {st->wizard};
  }
  lockstepFrame_ = snapshotFrame;
  lockstepLastSentFrame_.reset();
  lockstepStalled_ = false;
  lockstepDesyncReported_ = false;
  lockstepAwaitingSnapshot_ = false;
  lockstepStallTimer_.restart();
  if (lockstepSpectatorMode_) {
    (void)lockstepClient_->confirmSpectatorSnapshotApplied(snapshotFrame, paused);
    feedback_ = QStringLiteral("Spectator snapshot synced at tick %1 — catching up...")
                    .arg(snapshotFrame);
  } else {
    (void)lockstepClient_->confirmReconnectSnapshotApplied(snapshotFrame, paused);
    feedback_ = QStringLiteral("Snapshot restored at tick %1 — catching up...").arg(snapshotFrame);
  }
  showViewportToast(feedback_, 3000);
  refreshReplayBar();
  refreshNetworkOverlay();
  refreshHudOnly();
}

void PureNativeBattleWindow::start(std::optional<std::filesystem::path> checkpoint,
                                   std::uint32_t seed) {
  if (startingSession_)
    return;
  struct StartGuard {
    bool &flag;
    explicit StartGuard(bool &f) : flag(f) { flag = true; }
    ~StartGuard() { flag = false; }
  } guard(startingSession_);

  pause();
  runtimeError_.reset();
  statusOverlayState_.startedMs.clear();
  statusOverlayState_.anyPulsing = false;
  if (statusPulseTimer_)
    statusPulseTimer_->stop();
  showIdleCreatureFeedback({});

  const bool interactiveLoad =
      isVisible() && !testManualClock_ && !options_.smokeTest && !options_.benchmarkReport;
  if (interactiveLoad && loadingOverlay_ && viewport_) {
    loadingOverlay_->setText(checkpoint ? QStringLiteral("Loading checkpoint...")
                                        : QStringLiteral("Loading battlefield..."));
    loadingOverlay_->adjustSize();
    loadingOverlay_->move(
        std::max(0, (viewport_->width() - loadingOverlay_->width()) / 2),
        std::max(0, (viewport_->height() - loadingOverlay_->height()) / 2));
    loadingOverlay_->show();
    loadingOverlay_->raise();
    loadingOverlay_->repaint();
  }

  const bool rasterMode = mnm::render::GlBlitter::isolatedRecoveryEnabled();
  const bool useSharedGl = !rasterMode && viewport_->ready() && viewport_->context() != nullptr;
  QOpenGLContext *shareContext = useSharedGl ? viewport_->context() : nullptr;

  QString missionFallbackNote;
  std::unique_ptr<EncounterScene> next;
  try {
    next = openOrCreateBattleScene(checkpoint, seed, shareContext, missionFallbackNote);
  } catch (...) {
    if (loadingOverlay_ && session_)
      loadingOverlay_->hide();
    throw;
  }
  const auto status = next->battle();
  if (!status) {
    if (loadingOverlay_ && session_)
      loadingOverlay_->hide();
    throw std::invalid_argument("Load a human versus AI battle save");
  }
  mode_ = encounter::battleMode(next->world().state().campaign);
  const auto missionInfo = next->missionStatus();
  syncScenarioAndWindowChrome(*status, missionInfo);

  // Release any previous GPU frame lease before destroying the previous GlBlitter.
  viewport_->setGpuFrame({});
  if (audio_)
    audio_->clearLoops();
  session_ = std::move(next);
  gpuDirect_ = useSharedGl;
  for (unsigned wi = 0u; wi < options_.wizards.size(); ++wi) {
    if (options_.wizards[wi].talismanAssignments.has_value()) {
      (void)session_->applyWizardTalismanAssignments(
          wi, *options_.wizards[wi].talismanAssignments);
    }
  }
  if (options_.localOwner > 0) {
    (void)session_->setLocalOwner(options_.localOwner);
  }
  lockstepClient_ = options_.lockstepClient;
  lockstepFrame_ = 0u;
  lockstepLastSentFrame_.reset();
  lockstepStalled_ = false;
  lockstepDesyncReported_ = false;
  lockstepAwaitingSnapshot_ = options_.awaitingReconnectSnapshot || options_.spectatorMode;
  lockstepSpectatorMode_ = options_.spectatorMode;
  lockstepCatchUpTargetFrame_.reset();
  lockstepPausedBySlot_.reset();
  if (lockstepSpectatorMode_) {
    replayObserverOwner_.reset();
    replayRevealAllFow_ = true;
    replayFollowCamera_ = false;
    populateReplayPerspectiveCombo();
    applyReplayObserverSettings(false);
  }
  mpChatLines_.clear();
  if (mpChatLogOverlay_)
    mpChatLogOverlay_->hide();
  closeMultiplayerChatInput();
  if (lockstepClient_) {
    speedMultiplier_ = 1.0;
    frameClock_.setSpeedMultiplier(1.0);
    if (!lockstepAwaitingSnapshot_) {
      lockstepClient_->primeInitialLookahead();
    }
    lockstepStallTimer_.start();
    disconnect(lockstepClient_, &mnm::net::QtLockstepPeerClient::peerDropped, this, nullptr);
    connect(lockstepClient_, &mnm::net::QtLockstepPeerClient::peerDropped, this,
            [this](quint8 peerSlot) {
              const QString msg =
                  QStringLiteral("%1 disconnected").arg(peerDisplayNameForSlot(peerSlot));
              feedback_ = msg;
              appendMultiplayerChatLine(QStringLiteral("[System]: %1").arg(msg));
              showViewportToast(msg, 3500);
              refreshHudOnly();
            });
    disconnect(lockstepClient_, &mnm::net::QtLockstepPeerClient::snapshotRequestedForReconnect,
               this, nullptr);
    connect(lockstepClient_, &mnm::net::QtLockstepPeerClient::snapshotRequestedForReconnect, this,
            [this](quint8 targetSlot) {
              if (!session_ || !lockstepClient_ || lockstepAwaitingSnapshot_)
                return;
              const auto snap = session_->encodeReplaySnapshot();
              const QByteArray raw(reinterpret_cast<const char *>(snap.data()),
                                   static_cast<qsizetype>(snap.size()));
              if (lockstepClient_->sendReconnectSnapshot(targetSlot, lockstepFrame_, raw,
                                                         lockstepClient_->client().paused())) {
                const QString msg = QStringLiteral("%1 is reconnecting — syncing battlefield...")
                                        .arg(peerDisplayNameForSlot(targetSlot));
                appendMultiplayerChatLine(QStringLiteral("[System]: %1").arg(msg));
                showViewportToast(msg, 3000);
              }
            });
    disconnect(lockstepClient_, &mnm::net::QtLockstepPeerClient::reconnectSnapshotReceived, this,
               nullptr);
    connect(lockstepClient_, &mnm::net::QtLockstepPeerClient::reconnectSnapshotReceived, this,
            [this](quint32 snapshotFrame, const QByteArray &rawSnapshotBytes, bool paused) {
              applyLockstepReconnectSnapshot(snapshotFrame, rawSnapshotBytes, paused);
            });
    disconnect(lockstepClient_, &mnm::net::QtLockstepPeerClient::reconnectCompleted, this, nullptr);
    connect(lockstepClient_, &mnm::net::QtLockstepPeerClient::reconnectCompleted, this,
            [this](quint32 rejoinFrame) {
              lockstepCatchUpTargetFrame_ = rejoinFrame;
              lockstepAwaitingSnapshot_ = false;
              refreshNetworkOverlay();
            });
    disconnect(lockstepClient_, &mnm::net::QtLockstepPeerClient::spectateLive, this, nullptr);
    connect(lockstepClient_, &mnm::net::QtLockstepPeerClient::spectateLive, this,
            [this](quint32 latestFrame) {
              lockstepCatchUpTargetFrame_ = latestFrame;
              lockstepAwaitingSnapshot_ = false;
              refreshReplayBar();
              refreshNetworkOverlay();
            });
    disconnect(lockstepClient_, &mnm::net::QtLockstepPeerClient::chatReceived, this, nullptr);
    connect(lockstepClient_, &mnm::net::QtLockstepPeerClient::chatReceived, this,
            [this](const QString &line) {
              feedback_ = line;
              appendMultiplayerChatLine(line);
              refreshHudOnly();
            });
    disconnect(lockstepClient_, &mnm::net::QtLockstepPeerClient::rttUpdated, this, nullptr);
    connect(lockstepClient_, &mnm::net::QtLockstepPeerClient::rttUpdated, this,
            [this](quint32) { refreshNetworkOverlay(); });
    disconnect(lockstepClient_, &mnm::net::QtLockstepPeerClient::activeTransportChanged, this,
               nullptr);
    connect(lockstepClient_, &mnm::net::QtLockstepPeerClient::activeTransportChanged, this,
            [this](mnm::net::LockstepNetMode) { refreshNetworkOverlay(); });
    disconnect(lockstepClient_, &mnm::net::QtLockstepPeerClient::waitingOnPeersChanged, this,
               nullptr);
    connect(lockstepClient_, &mnm::net::QtLockstepPeerClient::waitingOnPeersChanged, this,
            [this](quint32) { refreshNetworkOverlay(); });
    if (lockstepAwaitingSnapshot_) {
      if (auto pending = lockstepClient_->takePendingReconnectSnapshot()) {
        applyLockstepReconnectSnapshot(pending->snapshotFrame, pending->rawSnapshotBytes,
                                       pending->paused);
      }
    }
  }
  refreshReplayBar();
  refreshNetworkOverlay();
  const auto refreshedStatus = session_->battle();
  const auto &effectiveStatus = refreshedStatus ? *refreshedStatus : *status;
  bindAudioAndResetSessionUi(checkpoint, effectiveStatus, missionInfo, missionFallbackNote);

  // Drain any stale key/mouse events queued during the synchronous scene load so a
  // Space/Escape tap on the loading screen never immediately pauses the fresh battle.
  if (interactiveLoad && qApp) {
    class LoadInputDrainer final : public QObject {
    public:
      bool eventFilter(QObject *, QEvent *ev) override {
        if (!ev)
          return false;
        switch (ev->type()) {
        case QEvent::KeyPress:
        case QEvent::KeyRelease:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::Shortcut:
        case QEvent::ShortcutOverride:
          return true;
        default:
          return false;
        }
      }
    } drainer;
    qApp->installEventFilter(&drainer);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    qApp->removeEventFilter(&drainer);
  }

  startReplayAndLoopIfReady(*status, missionInfo);
}

void PureNativeBattleWindow::file(bool save) {
  if (!session_)
    return;
  const bool wasRunning = isBattleRunning();
  pause();
  router_->setSuspended(true);
  QFileDialog dialog(this, save ? QStringLiteral("Save battle") : QStringLiteral("Load battle"));
  dialog.setOption(QFileDialog::DontUseNativeDialog);
  dialog.setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
  dialog.setFileMode(save ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
  const bool isMission = session_->isCampaignMission();
  dialog.setNameFilter(
      QStringLiteral("Native battle & mission checkpoints (*.mnw *.mis);;All files (*)"));
  dialog.setDefaultSuffix(isMission ? QStringLiteral("mis") : QStringLiteral("mnw"));
  std::error_code ec;
  const auto ckDir = resolvedCheckpointDir();
  if (std::filesystem::is_directory(ckDir, ec))
    dialog.setDirectory(QString::fromStdString(ckDir.string()));
  const int accepted = dialog.exec();
  router_->setSuspended(false);
  if (!accepted) {
    if (wasRunning && canAutoResumeBattle()) {
      startRenderLoop();
      if (viewport_)
        viewport_->setFocus();
      refreshHudOnly();
    }
    return;
  }
  const auto path = std::filesystem::path(dialog.selectedFiles().first().toStdString());
  if (!save) {
    const auto meta = game::inspectSaveFile(path);
    const bool loadable =
        meta.valid && (meta.format == game::SaveFormatKind::missionCheckpoint ||
                       meta.format == game::SaveFormatKind::realmBattleSnapshot ||
                       meta.format == game::SaveFormatKind::skirmishSnapshot ||
                       meta.format == game::SaveFormatKind::wizardEncounterSnapshot ||
                       meta.format == game::SaveFormatKind::worldSnapshot);
    if (!loadable) {
      feedback_ = QStringLiteral("Invalid battle checkpoint: %1")
                      .arg(QString::fromStdString(
                          meta.errorDetail.empty()
                              ? std::string("unsupported save format")
                              : meta.errorDetail));
      refreshHudOnly();
      return;
    }
    start(path, 0);
    display();
    lastQuickSavePath_ = path;
    return;
  }
  const auto result = isMission ? session_->saveMissionCheckpoint(path)
                                : game::writeSnapshot(path, session_->world().state(), true);
  if (result.durable) {
    lastQuickSavePath_ = path;
    Q_EMIT checkpointSaved(QString::fromStdString(path.string()));
  }
  feedback_ = result.durable ? QStringLiteral("Saved tick %1").arg(session_->tick())
                             : QString::fromStdString(result.detail);
}

void PureNativeBattleWindow::applyPendingHudWidgets() {
  pendingHudWidgetApply_ = false;
  if (!hud_)
    return;
  hud_->applySnapshot(lastHudSnapshot_);
  syncNativeDialogueOverlay();
  refreshIdleCreaturesOverlay();
}

void PureNativeBattleWindow::refreshHudOnly(bool applyWidgetsNow) {
  if (!session_)
    return;
  EncounterHudViewState state;
  state.revision = ++hudRevision_;
  state.mode = mode_;
  state.paused = !timer_->isActive();
  state.speedMultiplier = speedMultiplier_;
  state.commanderEnabled = commanderEnabled_;
  state.formation = formation_;
  state.stance = stance_;
  state.directive = directive_;
  state.aimingSpellId = aiming_;
  state.selection = members_;
  state.hoveredUnit = hovered_;
  state.hoverScreenPos = hoverPos_;
  state.feedbackMessage = feedback_;
  state.wizardPortraitIndices = options_.wizardPortraitIndices;
  state.wizardColourIndices = options_.wizardColourIndices;
  if (!(nativeDialogue_ && nativeDialogue_->active))
    state.dialogue = dialogue_;
  auto snap = buildEncounterHudSnapshot(*session_, state);
  if (battleTimeLimit_.enabled && !snap.missionTimerTicks.has_value()) {
    snap.missionTimerTicks = battleTimeLimit_.remainingTicks;
    snap.missionTimerLabel = QStringLiteral("Time Left");
  }
  controlGroups_.prune(snap);
  snap.controlGroupCounts = controlGroups_.groupCounts(&snap);
  snap.controlGroupHealthPct = controlGroups_.groupHealthPercents(snap);
  snap.controlGroupSummaries = controlGroups_.groupSummaries(snap);
  unsigned localIdle = 0;
  for (const auto &uid : hud::ControlGroupManager::idleFriendlyCreatures(snap)) {
    if (friendlyCreature(fromHudUnitId(uid)))
      ++localIdle;
  }
  snap.idleCreatureCount = localIdle;
  snap.activeControlGroup = resolveActiveControlGroup(snap);
  if (hudAssets_.loaded()) {
    const std::size_t localIdx =
        (snap.wizard.id && snap.wizard.id->slot < session_->committed().world.creatures.size())
            ? std::size_t(std::max(0, session_->localOwner()))
            : 0u;
    const bool hasExplicitQbPortrait =
        localIdx < options_.wizardPortraitIndices.size() &&
        options_.wizardPortraitIndices[localIdx] >= 0;
    if (!hasExplicitQbPortrait || snap.wizard.portrait.isNull()) {
      std::uint32_t realmAge = 0u;
      std::string realmTag = options_.mission.enabled ? options_.mission.realm : std::string{};
      if (realmTag.empty()) {
        if (const auto st = session_->battle())
          realmTag = st->realmLabel;
      }
      if (realmTag.rfind("Greek", 0) == 0 || realmTag.rfind("Classical", 0) == 0)
        realmAge = 1u;
      else if (realmTag.rfind("Medieval", 0) == 0)
        realmAge = 2u;
      const QImage wizPortrait = hudAssets_.wizardPortrait(realmAge);
      if (!wizPortrait.isNull())
        snap.wizard.portrait = wizPortrait;
    }
    if (snap.wizard.name.isEmpty()) {
      const QString wizTitle = hudAssets_.tooltipName(5u);
      if (!wizTitle.isEmpty())
        snap.wizard.name = wizTitle;
    }
    if (snap.outcome == hud::BattleOutcome::defeat) {
      const QString defeatMsg = hudAssets_.battleDefeatMessage(0u, snap.wizard.name);
      if (!defeatMsg.isEmpty()) {
        snap.outcomeDetail =
            QStringLiteral("%1 (tick %2)").arg(defeatMsg).arg(session_->tick());
      }
    }
    for (auto &u : snap.units) {
      if (u.portrait.isNull()) {
        const std::uint32_t ownerIdx = (u.faction == hud::Faction::friendly) ? 0u : 1u;
        u.portrait = hudAssets_.creaturePortrait(u.type, ownerIdx);
      }
    }
    if (snap.hoveredUnit && snap.hoveredUnit->portrait.isNull()) {
      const std::uint32_t ownerIdx =
          (snap.hoveredUnit->faction == hud::Faction::friendly) ? 0u : 1u;
      snap.hoveredUnit->portrait = hudAssets_.creaturePortrait(snap.hoveredUnit->type, ownerIdx);
    }
    for (auto &sp : snap.wizard.spells) {
      if (sp.isItem) {
        if (sp.icon.isNull())
          sp.icon = hudAssets_.icon(sp.objectId + 0x86u);
        if (sp.description.isEmpty()) {
          static const auto kArtifactCatalog = game::canonicalInstalledArtifactCatalog();
          if (const auto *art = kArtifactCatalog.find(sp.objectId)) {
            switch (art->dispatchKind) {
            case game::Pe32ObjectDispatchKind::food:
              sp.description = art->healthRestore > 0
                                   ? QStringLiteral("Click to eat (+%1 HP)").arg(art->healthRestore)
                                   : QStringLiteral("Click to eat and restore health");
              break;
            case game::Pe32ObjectDispatchKind::gauntletOfMight:
              sp.description = QStringLiteral("4× melee damage and 1/4 incoming damage");
              break;
            case game::Pe32ObjectDispatchKind::cloakOfInvisibility:
              sp.description = QStringLiteral("Grants temporary invisibility");
              break;
            case game::Pe32ObjectDispatchKind::shiftingSands:
              sp.description = QStringLiteral("Randomly teleports nearby enemies");
              break;
            case game::Pe32ObjectDispatchKind::thorsHammer:
              sp.description = QStringLiteral("Unleashes lightning against nearby foes");
              break;
            case game::Pe32ObjectDispatchKind::campaniformBell:
              sp.description = QStringLiteral("Stuns nearby enemy creatures");
              break;
            case game::Pe32ObjectDispatchKind::dragonsTeeth:
              sp.description = QStringLiteral("Summons an allied Skeleton");
              break;
            case game::Pe32ObjectDispatchKind::drumOfConvocation:
              sp.description = QStringLiteral("Recalls all living friendly creatures to you");
              break;
            case game::Pe32ObjectDispatchKind::glassesOfVision:
              sp.description = QStringLiteral("Temporarily expands wizard sight range");
              break;
            case game::Pe32ObjectDispatchKind::hexPendant:
              sp.description = QStringLiteral("Grants temporary magic immunity");
              break;
            case game::Pe32ObjectDispatchKind::holyWater:
              sp.description = QStringLiteral("Radiant burst cleansing nearby Undead");
              break;
            case game::Pe32ObjectDispatchKind::amuletOfProtection:
              sp.description = QStringLiteral("Grants temporary damage invulnerability");
              break;
            case game::Pe32ObjectDispatchKind::talismanOfSpite:
              sp.description = QStringLiteral("Launches Fireballs at nearby enemies");
              break;
            case game::Pe32ObjectDispatchKind::salamanderSkin:
              sp.description = QStringLiteral("Grants temporary fire immunity");
              break;
            case game::Pe32ObjectDispatchKind::sevenLeagueBoots:
              sp.description = QStringLiteral("Grants temporary movement Haste");
              break;
            case game::Pe32ObjectDispatchKind::syrinxPipes:
              sp.description = QStringLiteral("Charms nearby enemy creatures");
              break;
            case game::Pe32ObjectDispatchKind::tangleSeed:
              sp.description = QStringLiteral("Plants a Tangle Vine trap");
              break;
            case game::Pe32ObjectDispatchKind::summoningStatue:
              sp.description = QStringLiteral("Click to summon the statue's creature");
              break;
            case game::Pe32ObjectDispatchKind::keyUnlock:
              sp.description = QStringLiteral("Unlocks a nearby chest or locked gate");
              break;
            default:
              break;
            }
          }
        }
        continue;
      }
      if (sp.icon.isNull())
        sp.icon = hudAssets_.icon(sp.spellId + 2u);
      if (sp.castTicks == 0u) {
        if (const auto st = session_->battle()) {
          for (const auto &entry : st->learnedSpells) {
            if (entry.spellId == sp.spellId) {
              sp.castTicks = entry.castWindup;
              break;
            }
          }
        }
      }
      const QString summary = hudAssets_.spellSummary(sp.spellId);
      if (!summary.isEmpty())
        sp.description = summary;
    }
  }
  updateMinimapAlertPings(snap);
  updateMatchStats();
  if (awaitingDeathFinale_) {
    snap.outcome = hud::BattleOutcome::playing;
    snap.outcomeDetail.clear();
  }
  // When authentic parchment NativeDialogueCardWidget handles the active mission dialogue,
  // suppress the duplicate dark Qt DialogueCardWidget box underneath.
  if (activeMissionNativeDialogue().has_value()) {
    snap.dialogue.reset();
  }
  // Surface caught simulation/action errors over stale mission reward alerts so
  // an error-triggered pause is always visible in the HUD.
  if (runtimeError_ && !runtimeError_->isEmpty()) {
    snap.activeAlert = hud::HudAlert{
        state.revision,
        *runtimeError_,
        hud::AlertSeverity::critical};
  }
  lastHudSnapshot_ = snap;
  if (applyWidgetsNow) {
    applyPendingHudWidgets();
  } else {
    pendingHudWidgetApply_ = true;
  }
}

void PureNativeBattleWindow::display(bool refreshAudio) {
  if (!session_)
    return;
  if (loadingOverlay_)
    loadingOverlay_->hide();
  const auto status = *session_->battle();
  const bool playing = status.result == BattleResult::playing;
  if (!playing && awaitingDeathFinale_) {
    cancel(false);
  } else if (!playing) {
    pause();
    cancel(false);
    if (const auto m = session_->missionStatus();
        m && status.result == BattleResult::victory && m->exitedViaPortal) {
      feedback_ = QStringLiteral("Mission Complete • Exited through the portal");
    } else if (const auto m = session_->missionStatus();
               m && status.result == BattleResult::victory) {
      QString cleanRegion = QString::fromStdString(m->regionName).trimmed();
      while (cleanRegion.endsWith(QLatin1Char('.')))
        cleanRegion.chop(1);
      feedback_ = QStringLiteral("Mission Complete • %1").arg(cleanRegion);
    } else if (status.result == BattleResult::victory) {
      feedback_ = QStringLiteral("Victory • The enemy wizard has fallen");
    } else {
      const QString defeatMsg = hudAssets_.battleDefeatMessage(0u);
      const QString deathMsg = hudAssets_.messageText(5u);
      feedback_ = !defeatMsg.isEmpty()
                      ? QStringLiteral("Defeat • %1").arg(defeatMsg)
                      : (!deathMsg.isEmpty() ? QStringLiteral("Defeat • %1").arg(deathMsg)
                                             : QStringLiteral("Defeat • Your wizard has fallen"));
    }
  }

  members_.erase(std::remove_if(members_.begin(), members_.end(),
                                [this](auto id) {
                                  return !session_->selectable(id) ||
                                         !session_->actorVisibleToLocal(id.slot);
                                }),
                 members_.end());
  if (hovered_ && (!session_->selectable(*hovered_) ||
                   !session_->actorVisibleToLocal(hovered_->slot)))
    hovered_.reset();

  if (gpuDirect_) {
    auto gpu = session_->presentGpu();
    viewport_->setGpuFrame(std::move(gpu), ++frameSerial_, ++frameGeneration_, frameNonce_);
  } else {
    viewport_->setFrame(session_->present(), ++frameGeneration_, frameNonce_);
  }
  ++presentedRenderFrames_;

  if (refreshAudio) {
    syncAudioListener();
    syncTerrainAmbient();
  }
  refreshHudOnly();
  if (router_ && aiming_.has_value())
    router_->syncCursor();
  if (router_)
    router_->refreshCursor();
}

void PureNativeBattleWindow::pauseBattle() {
  pause();
  refreshHudOnly();
}

void PureNativeBattleWindow::resumeBattle() {
  if (!session_)
    return;
  if (canAutoResumeBattle()) {
    startRenderLoop();
    if (viewport_)
      viewport_->setFocus();
    refreshHudOnly();
  }
}

bool PureNativeBattleWindow::isBattleRunning() const { return timer_ && timer_->isActive(); }

void PureNativeBattleWindow::setInputSuspended(bool suspended) {
  if (router_)
    router_->setSuspended(suspended);
}

void PureNativeBattleWindow::setViewportScaling(GlViewport::Scaling scaling) {
  options_.scaling = scaling;
  if (viewport_)
    viewport_->setScaling(scaling);
  syncNativeDialogueOverlay();
  layoutPerformanceHud();
  layoutIdleCreaturesOverlay();
  layoutControlsOverlay();
}
