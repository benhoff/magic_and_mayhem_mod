#include "pure_native_battle_internal.hpp"
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <utility>

using namespace mnm;
using namespace mnm::scene;
using namespace mnm::shell::battle_detail;

void PureNativeBattleWindow::setupInputRouter() {
  // Direct native Qt cursor & input router mapped through GlViewport::imagePoint.
  router_ = new hud::NativeInputRouter(viewport_, this, this);
  router_->loadCursorsFromDirectory(install_ / "Cursors");
  if (hudAssets_.animatedCursorCount() > 0) {
    auto cset = router_->cursorSet();
    static constexpr std::pair<hud::CursorKind, std::uint32_t> kCatalogCursors[] = {
        {hud::CursorKind::attack, 0u},        {hud::CursorKind::move, 1u},
        {hud::CursorKind::noFire, 3u},        {hud::CursorKind::select, 4u},
        {hud::CursorKind::cast, 5u},          {hud::CursorKind::scrollUp, 6u},
        {hud::CursorKind::scrollRight, 7u},   {hud::CursorKind::scrollDown, 8u},
        {hud::CursorKind::scrollLeft, 9u},    {hud::CursorKind::scrollUpLeft, 10u},
        {hud::CursorKind::scrollUpRight, 11u},{hud::CursorKind::scrollDownLeft, 12u},
        {hud::CursorKind::scrollDownRight, 13u}, {hud::CursorKind::dragBox, 14u},
        {hud::CursorKind::invalidTarget, 15u},{hud::CursorKind::normal, 16u},
        {hud::CursorKind::pickupObject, 17u}, {hud::CursorKind::openChest, 18u},
        {hud::CursorKind::noMana, 19u},       {hud::CursorKind::guard, 21u},
        {hud::CursorKind::patrol, 1u},
    };
    for (const auto &[kind, id] : kCatalogCursors) {
      auto frames = hudAssets_.cursorFrames(id);
      if (!frames.empty())
        cset.setAnimatedCursor(kind, std::move(frames), hudAssets_.cursorDelayTicks(id));
    }
    router_->setCursorSet(std::move(cset));
  }

  hud::ViewportPickAdapter pickAdapter;
  pickAdapter.pickActor = [this](QPoint widgetPos) -> std::optional<hud::UnitId> {
    if (!session_)
      return std::nullopt;
    const auto scenePos = toScenePoint(widgetPos);
    if (!scenePos)
      return std::nullopt;
    auto hit = session_->pickActor(scenePos->x(), scenePos->y());
    if (!hit && !session_->pickPortal(scenePos->x(), scenePos->y()) &&
        !session_->pickDoor(scenePos->x(), scenePos->y()) &&
        !session_->pickWorldObject(scenePos->x(), scenePos->y())) {
      hit = session_->pickActorPe32(scenePos->x(), scenePos->y());
    }
    return hit ? std::optional{toHudUnitId(*hit)} : std::nullopt;
  };
  pickAdapter.pickGround = [this](QPoint widgetPos) -> std::optional<hud::CellCoord> {
    if (!session_)
      return std::nullopt;
    const auto scenePos = toScenePoint(widgetPos);
    if (!scenePos)
      return std::nullopt;
    const auto ground = session_->pickGround(scenePos->x(), scenePos->y());
    return ground ? std::optional{hud::CellCoord{ground->x, ground->y, ground->z}} : std::nullopt;
  };
  pickAdapter.pickBoxActors = [this](QRect widgetBounds) -> std::vector<hud::UnitId> {
    return pickBoxFriendly(widgetBounds);
  };
  pickAdapter.isFriendly = [this](hud::UnitId id) -> bool {
    if (!session_)
      return false;
    const auto sid = fromHudUnitId(id);
    if (!session_->selectable(sid))
      return false;
    return session_->committed().world.creatures.at(sid.slot).ai.owner == session_->localOwner();
  };
  pickAdapter.isEnemy = [this](hud::UnitId id) -> bool {
    if (!session_)
      return false;
    const auto sid = fromHudUnitId(id);
    if (!session_->selectable(sid))
      return false;
    return session_->committed().world.creatures.at(sid.slot).ai.owner != session_->localOwner();
  };
  pickAdapter.hasOrderableSelection = [this]() -> bool {
    const auto sel = selection();
    return session_ && sel && session_->selectable(*sel) &&
           session_->committed().world.creatures.at(sel->slot).ai.owner == session_->localOwner();
  };
  pickAdapter.isPlaying = [this]() -> bool {
    return session_ && session_->battle() && session_->battle()->result == BattleResult::playing;
  };
  pickAdapter.isCommanderEnabled = [this]() -> bool { return commanderEnabled_; };
  pickAdapter.aimingSpellId = [this]() -> std::optional<unsigned> { return aiming_; };
  pickAdapter.hasManaForSpell = [this](unsigned spell) -> bool {
    if (!session_)
      return false;
    const auto status = session_->battle();
    if (!status || status->result != BattleResult::playing)
      return false;
    for (const auto &sp : status->learnedSpells) {
      if (sp.spellId == spell)
        return status->mana >= sp.cost;
    }
    for (const auto &sp : status->summonSpells) {
      if (sp.spellId == spell)
        return status->mana >= sp.cost;
    }
    const auto &committed = session_->committed();
    if (committed.native.wizards && spell < committed.native.wizards->admission.spells.size())
      return status->mana >= committed.native.wizards->admission.spells[spell].cost;
    return true;
  };
  pickAdapter.isAimValid = [this](unsigned spell, QPoint widgetPos) -> bool {
    if (!session_)
      return false;
    const auto status = session_->battle();
    if (!status || status->result != BattleResult::playing) {
      updateHoveredGroundTarget(std::nullopt);
      return false;
    }
    const auto scenePos = toScenePoint(widgetPos);
    if (!scenePos) {
      updateHoveredGroundTarget(std::nullopt);
      return false;
    }
    const bool groundOrSummon =
        command_session::spellTargetsGround(spell) || command_session::isSummonSpell(spell);
    if (!groundOrSummon) {
      updateHoveredGroundTarget(std::nullopt);
      return true;
    }
    const auto cell = session_->pickGround(scenePos->x(), scenePos->y());
    if (!cell) {
      updateHoveredGroundTarget(std::nullopt);
      return false;
    }
    const auto &committed = session_->committed();
    if (status->wizard.slot >= committed.world.creatures.size()) {
      updateHoveredGroundTarget(std::nullopt);
      return false;
    }
    const auto wizPos = committed.world.creatures[status->wizard.slot].ai.position;
    const unsigned range = [&]() {
      if (committed.native.wizards && spell < committed.native.wizards->spells.size() &&
          committed.native.wizards->spells[spell].range > 0) {
        return unsigned(committed.native.wizards->spells[spell].range);
      }
      return command_session::isSummonSpell(spell) ? 7u : 15u;
    }();
    bool valid = false;
    if (command_session::isSummonSpell(spell)) {
      const auto dims = committed.world.dimensions;
      int dx = std::abs(wizPos.x - cell->x);
      int dy = std::abs(wizPos.y - cell->y);
      const int dz = std::abs(wizPos.z - cell->z);
      if (dims.x > 0 && dx > dims.x / 2)
        dx = dims.x - dx;
      if (dims.y > 0 && dy > dims.y / 2)
        dy = dims.y - dy;
      const std::int64_t fdx = std::int64_t(dx) * 32;
      const std::int64_t fdy = std::int64_t(dy) * 32;
      const std::int64_t fdz = std::int64_t(dz) * 16;
      const std::int64_t fr = std::int64_t(range) * 32;
      valid = (fdx * fdx + fdy * fdy + fdz * fdz <= fr * fr);
    } else {
      const unsigned dist = unsigned(mnm::reconstruction::combat::creatureDistance(
          wizPos, {cell->x, cell->y, cell->z}, committed.world.dimensions));
      // creatureDistance returns 2x octagonal tiles (1 tile = 2 units).
      valid = (dist <= range * 2u);
    }
    updateHoveredGroundTarget(valid ? std::optional<mnm::game::Point>(*cell) : std::nullopt);
    return valid;
  };
  pickAdapter.activeDirective = [this]() -> hud::CommanderDirective { return directive_; };
  pickAdapter.resolveContextCursor = [this](QPoint widgetPos) -> std::optional<hud::CursorKind> {
    if (!session_) {
      lastHoverHint_ = {};
      return std::nullopt;
    }
    const auto scenePos = toScenePoint(widgetPos);
    if (!scenePos) {
      lastHoverHint_ = {};
      return std::nullopt;
    }
    const auto sel = selection();
    const bool hasFriendly = sel && friendlySelectable(*sel);
    lastHoverHint_ = resolveEncounterHoverHint(*session_, scenePos->x(), scenePos->y(), hasFriendly);
    if (lastHoverHint_.cursor != hud::CursorKind::normal)
      return lastHoverHint_.cursor;
    return std::nullopt;
  };
  pickAdapter.activeViewportRect = [this]() -> QRect {
    if (!viewport_)
      return {};
    const QRect img = viewport_->imageRect().toRect();
    return img.isEmpty() ? viewport_->rect() : img;
  };
  pickAdapter.sceneFrameSize = [this]() -> QSize {
    return viewport_ ? viewport_->frameSize() : QSize{};
  };
  // Chaos.exe scrollTerrainCamera shifts 2 scene pixels per horizontal scroll unit and
  // 1 scene pixel per vertical scroll unit across all 4 isometric camera orientations.
  pickAdapter.panUnitsPerScenePixelX = 0.5;
  pickAdapter.panUnitsPerScenePixelY = 1.0;
  router_->setPickAdapter(std::move(pickAdapter));

  // Connect NativeInputRouter semantic signals.
  connect(router_, &hud::NativeInputRouter::actorClickRequested, this,
          [this](QPoint pos, bool shift) { action([&] { handleActorClick(pos, shift); }); });
  connect(router_, &hud::NativeInputRouter::actorDoubleClickRequested, this,
          [this](QPoint pos) { action([&] { handleActorDoubleClick(pos); }); });
  connect(router_, &hud::NativeInputRouter::boxSelectionRequested, this,
          [this](std::vector<hud::UnitId> picked) {
            action([&] {
              cancel();
              members_.clear();
              for (const auto &uid : picked)
                members_.push_back(fromHudUnitId(uid));
              syncMissionSelectionToTutorial();
              if (!members_.empty()) {
                recordMissionTutorialAction("DRAG_SELECTION");
                recordMissionTutorialAction("CREATURE_SELECTED");
              }
            });
          });
  connect(router_, &hud::NativeInputRouter::orderClickRequested, this,
          [this](QPoint pos, bool queued) { action([&] { handleOrderClick(pos, queued); }); });
  connect(router_, &hud::NativeInputRouter::aimClickRequested, this,
          [this](unsigned spell, QPoint pos) { action([&] { handleAimClick(spell, pos); }); });
  connect(router_, &hud::NativeInputRouter::directiveClickRequested, this,
          [this](hud::CommanderDirective directive, QPoint pos) {
            action([&] { handleDirectiveClick(directive, pos); });
          });
  connect(router_, &hud::NativeInputRouter::hoverChanged, this,
          [this](std::optional<hud::UnitId> unit, QPoint pos) {
            hovered_ = unit ? std::optional{fromHudUnitId(*unit)} : std::nullopt;
            hoverPos_ = pos;
            refreshHudOnly(!(timer_ && timer_->isActive()));
          });
  connect(router_, &hud::NativeInputRouter::cameraPanRequested, this,
          [this](int dx, int dy) {
            if (!session_)
              return;
            if (isReplayMode() && replayFollowCamera_ && (dx != 0 || dy != 0)) {
              replayFollowCamera_ = false;
              refreshReplayBar();
            }
            if (timer_ && timer_->isActive()) {
              session_->pan(dx, dy, false);
              return;
            }
            action([&] { session_->pan(dx, dy); });
          });
  connect(router_, &hud::NativeInputRouter::cameraRotateRequested, this,
          [this](bool clockwise) { rotateCamera(clockwise); });
  connect(router_, &hud::NativeInputRouter::spellHotkeyRequested, this,
          [this](const QString &hotkey) { hud_->triggerSpellHotkey(hotkey); });
  connect(router_, &hud::NativeInputRouter::directiveHotkeyRequested, this,
          [this](hud::CommanderDirective directive) {
            action([&] {
              if (directive == hud::CommanderDirective::stop) {
                if (lockstepClient_) {
                  queueLockstepStopOrder(members_);
                  return;
                }
                const std::uint32_t cmdTick = session_->tick();
                if (session_->stopGroup(members_)) {
                  if (replay_.isRecording()) {
                    mnm::shell::BattleReplayCommand cmd;
                    cmd.kind = mnm::shell::BattleReplayCommandKind::stopGroup;
                    cmd.members = members_;
                    replay_.recordCommand(cmdTick, cmd);
                  }
                  feedback_ = QStringLiteral("Stopped selected units");
                } else {
                  feedback_ = QStringLiteral("Select one of your blue units first");
                }
              } else {
                cancel();
                directive_ = directive;
                feedback_ = directive == hud::CommanderDirective::guard
                                ? QStringLiteral("Guard • Click another blue unit to protect")
                                : QStringLiteral("Patrol • Click ground for the turnaround point");
              }
            });
          });
  connect(router_, &hud::NativeInputRouter::toggleCommanderRequested, this,
          [this] { setCommander(!commanderEnabled_); });
  connect(router_, &hud::NativeInputRouter::controlGroupAssignRequested, this,
          &PureNativeBattleWindow::assignControlGroup);
  connect(router_, &hud::NativeInputRouter::controlGroupRecallRequested, this,
          &PureNativeBattleWindow::recallControlGroup);
  connect(router_, &hud::NativeInputRouter::cycleIdleCreatureRequested, this,
          &PureNativeBattleWindow::cycleIdleCreature);
  connect(router_, &hud::NativeInputRouter::spaceActionRequested, this, [this] {
    if (scrollViewer_ && scrollViewer_->modalActive()) {
      closeScrollModal();
      return;
    }
    if (nativeDialogue_ && nativeDialogue_->active) {
      clearDialogueCard();
      return;
    }
    if (activeMissionNativeDialogue().has_value()) {
      (void)acknowledgeActiveMissionDialogue();
      return;
    }
    if (hud_->triggerDialogueSkip())
      return;
    action([this] { togglePlayPause(); });
  });
  connect(router_, &hud::NativeInputRouter::cancelRequested, this, [this] {
    if (scrollViewer_ && scrollViewer_->modalActive()) {
      closeScrollModal();
      return;
    }
    if (nativeDialogue_ && nativeDialogue_->active) {
      clearDialogueCard();
      return;
    }
    if (aiming_.has_value() || directive_ != hud::CommanderDirective::none) {
      cancel();
      refreshHudOnly();
      return;
    }
    if (!options_.smokeTest && !options_.benchmarkReport) {
      openInBattleMenu();
      return;
    }
    cancel();
    refreshHudOnly();
  });
}

void PureNativeBattleWindow::setupHudConnections() {
  // Connect GameplayHudWidget semantic signals.
  connect(hud_, &hud::GameplayHudWidget::playPauseToggled, this,
          [this] { action([this] { togglePlayPause(); }); });
  connect(hud_, &hud::GameplayHudWidget::stepRequested, this,
          [this] { action([this] { stepSession(); }); });
  connect(hud_, &hud::GameplayHudWidget::speedChanged, this,
          [this](double mult) { action([&] { setSpeed(mult); }); });
  connect(hud_, &hud::GameplayHudWidget::restartRequested, this, [this] {
    if (!session_)
      return;
    if (lockstepClient_) {
      feedback_ = QStringLiteral("Restart is disabled in multiplayer");
      showViewportToast(feedback_, 2000);
      refreshHudOnly();
      return;
    }
    if (isReplayMode()) {
      pause();
      seekReplayTo(0u);
      return;
    }
    const auto status = session_->battle();
    const bool inProgress = status && status->result == BattleResult::playing &&
                            session_->tick() > 0 && !options_.smokeTest &&
                            !options_.benchmarkReport;
    if (inProgress) {
      const QString yesLbl = confirmModal_ ? confirmModal_->defaultYesLabel() : QStringLiteral("Yes");
      const QString noLbl = confirmModal_ ? confirmModal_->defaultNoLabel() : QStringLiteral("No");
      requestConfirm(QStringLiteral("Restart this battle from tick 0?"), yesLbl,
                     noLbl, [this] {
                       action([this] { start({}, session_->committed().seed); });
                     });
      return;
    }
    action([this] { start({}, session_->committed().seed); });
  });
  connect(hud_, &hud::GameplayHudWidget::saveRequested, this, [this] {
    if (lockstepClient_) {
      feedback_ = QStringLiteral("Saving is disabled in multiplayer");
      showViewportToast(feedback_, 2000);
      refreshHudOnly();
      return;
    }
    if (isReplayMode()) {
      feedback_ = QStringLiteral("Replay Viewer is read-only");
      refreshHudOnly();
      return;
    }
    action([this] { file(true); });
  });
  connect(hud_, &hud::GameplayHudWidget::loadRequested, this, [this] {
    if (lockstepClient_) {
      feedback_ = QStringLiteral("Loading is disabled in multiplayer");
      showViewportToast(feedback_, 2000);
      refreshHudOnly();
      return;
    }
    if (isReplayMode()) {
      promptLoadReplay();
      return;
    }
    action([this] { file(false); });
  });
  connect(hud_, &hud::GameplayHudWidget::outcomeContinueRequested, this, [this] {
    if (options_.campaignEmbedded && session_) {
      pause();
      const auto status = session_->battle();
      const bool won = status && status->result == BattleResult::victory;
      const std::uint32_t ticks = std::uint32_t(session_->tick());
      Q_EMIT battleOutcomeContinued(won, ticks);
      return;
    }
    feedback_ = QStringLiteral("Battle complete • Use Restart or Load to play again");
    refreshHudOnly();
  });
  connect(hud_, &hud::GameplayHudWidget::dialogueSkipRequested, this,
          [this](std::uint32_t, std::uint32_t, std::uint32_t) {
            if (isReplayMode())
              return;
            if (session_ && session_->isCampaignMission()) {
              (void)acknowledgeActiveMissionDialogue(true);
              return;
            }
            dialogue_.reset();
            refreshHudOnly();
          });
  connect(hud_, &hud::GameplayHudWidget::cameraMoveToCellRequested, this,
          [this](hud::CellCoord cell) {
            if (!session_)
              return;
            if (isReplayMode() && replayFollowCamera_) {
              replayFollowCamera_ = false;
              refreshReplayBar();
            }
            if (timer_ && timer_->isActive()) {
              session_->centerCameraOnCell({cell.x, cell.y, cell.z}, false);
              return;
            }
            action([&] { session_->centerCameraOnCell({cell.x, cell.y, cell.z}); });
          });
  connect(hud_, &hud::GameplayHudWidget::minimapOrderRequested, this,
          [this](hud::CellCoord cell, bool queued) {
            action([&] { handleMinimapOrder(cell, queued); });
          });
  connect(hud_, &hud::GameplayHudWidget::minimapPingRequested, this,
          [this](hud::CellCoord cell) {
            action([&] { (void)sendMultiplayerAlliedPing(cell); });
          });
  connect(hud_, &hud::GameplayHudWidget::spellCastRequested, this,
          [this](unsigned spellId) { action([&] { choose(spellId); }); });
  connect(hud_, &hud::GameplayHudWidget::spellInspectRequested, this,
          [this](unsigned spellId) { openGrimoireForSpell(spellId); });
  connect(hud_, &hud::GameplayHudWidget::focusWizardRequested, this, [this] {
    action([this] {
      const auto status = session_->battle();
      if (!status || !session_->selectable(status->wizard))
        return;
      cancel();
      members_ = {status->wizard};
      const auto pos = session_->committed().world.creatures.at(status->wizard.slot).ai.position;
      session_->centerCameraOnCell({pos.x, pos.y, pos.z});
    });
  });
  connect(hud_, &hud::GameplayHudWidget::selectAllRequested, this,
          [this] { action([this] { selectGroup({}); }); });
  connect(hud_, &hud::GameplayHudWidget::controlGroupSelected, this,
          &PureNativeBattleWindow::recallControlGroup);
  connect(hud_, &hud::GameplayHudWidget::cycleIdleCreatureRequested, this,
          &PureNativeBattleWindow::cycleIdleCreature);
  connect(hud_, &hud::GameplayHudWidget::rosterUnitClicked, this,
          [this](hud::UnitId uid, bool toggle) {
            action([&] {
              const auto sid = fromHudUnitId(uid);
              if (!session_->selectable(sid))
                return;
              cancel();
              if (toggle) {
                const auto it = std::find(members_.begin(), members_.end(), sid);
                if (it != members_.end())
                  members_.erase(it);
                else if (friendlyCreature(sid))
                  members_.push_back(sid);
              } else {
                members_ = {sid};
              }
            });
          });
  connect(hud_, &hud::GameplayHudWidget::formationSelected, this,
          [this](hud::Formation f) { action([&] { formation_ = f; }); });
  connect(hud_, &hud::GameplayHudWidget::stanceSelected, this,
          [this](hud::Stance s) { action([&] { stance_ = s; }); });
  connect(hud_, &hud::GameplayHudWidget::directiveSelected, this,
          [this](hud::CommanderDirective directive) {
            if (isReplayMode()) {
              feedback_ = QStringLiteral("Replay Viewer is read-only");
              refreshHudOnly();
              return;
            }
            action([&] {
              if (directive == hud::CommanderDirective::stop) {
                if (lockstepClient_) {
                  queueLockstepStopOrder(members_);
                  return;
                }
                const std::uint32_t cmdTick = session_->tick();
                if (session_->stopGroup(members_)) {
                  if (replay_.isRecording()) {
                    mnm::shell::BattleReplayCommand cmd;
                    cmd.kind = mnm::shell::BattleReplayCommandKind::stopGroup;
                    cmd.members = members_;
                    replay_.recordCommand(cmdTick, cmd);
                  }
                  feedback_ = QStringLiteral("Stopped selected units");
                } else {
                  feedback_ = QStringLiteral("Select one of your blue units first");
                }
              } else {
                cancel();
                directive_ = directive;
                feedback_ = directive == hud::CommanderDirective::guard
                                ? QStringLiteral("Guard • Click another blue unit to protect")
                                : QStringLiteral("Patrol • Click ground for the turnaround point");
              }
            });
          });
}
