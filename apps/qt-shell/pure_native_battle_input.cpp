#include "pure_native_battle.hpp"
#include "../lockstep-net/lockstep_transport.hpp"
#include <QCursor>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <utility>

namespace {
using namespace mnm;
using namespace mnm::scene;

QString describeOrder(const EncounterOrderTarget &order) {
  if (std::holds_alternative<SceneIdentity>(order))
    return QStringLiteral("Attack");
  const auto p = std::get<game::Point>(order);
  return QStringLiteral("Move (%1, %2)").arg(p.x).arg(p.y);
}
} // namespace

void PureNativeBattleWindow::action(const std::function<void()> &run) {
  if (!session_)
    return;
  const bool wasRunning = timer_ && timer_->isActive();
  const auto *sessionBefore = session_.get();
  const auto tickBefore = session_->tick();
  try {
    runtimeError_.reset();
    run();
    if (wasRunning && timer_ && timer_->isActive() && session_.get() == sessionBefore &&
        session_->tick() == tickBefore) {
      // Live 60 Hz loop is already ticking: update lastHudSnapshot_ and cursor
      // immediately, but defer QWidget HUD repaints and GPU presentation to the
      // next scheduled 60 Hz tickPresentationFrame() so out-of-band QBackingStore
      // flushes never steal a VSync slot between frames.
      members_.erase(std::remove_if(members_.begin(), members_.end(),
                                    [this](auto id) {
                                      return !session_->selectable(id) ||
                                             !session_->actorVisibleToLocal(id.slot);
                                    }),
                     members_.end());
      if (hovered_ && (!session_->selectable(*hovered_) ||
                       !session_->actorVisibleToLocal(hovered_->slot)))
        hovered_.reset();
      refreshHudOnly(false);
      if (router_ && aiming_.has_value())
        router_->syncCursor();
      if (router_)
        router_->refreshCursor();
    } else {
      display();
    }
  } catch (const std::exception &error) {
    pause();
    runtimeError_ = QStringLiteral("Action error (paused): %1")
                        .arg(QString::fromUtf8(error.what()));
    feedback_ = *runtimeError_;
    std::fprintf(stderr, "PureNativeBattleWindow action error: %s\n", error.what());
    refreshHudOnly();
  }
}

void PureNativeBattleWindow::choose(unsigned spell) {
  if (!session_)
    return;
  if (isReplayMode()) {
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    return;
  }
  if (lockstepSpectatorMode_) {
    feedback_ = QStringLiteral("Spectator mode is read-only");
    return;
  }
  const auto status = *session_->battle();
  const auto wizard = status.wizard;
  if (spell >= hud::kHudInventorySlotBase) {
    const unsigned invIndex = spell - hud::kHudInventorySlotBase;
    cancel();
    QString itemName = QStringLiteral("Artifact");
    unsigned objectId = 0u;
    bool isFood = false;
    const auto &creatures = session_->committed().world.creatures;
    if (wizard.slot < creatures.size() && invIndex < creatures[wizard.slot].inventory.size()) {
      const auto &slot = creatures[wizard.slot].inventory[invIndex];
      if (slot.available && slot.count > 0u) {
        objectId = slot.kind;
        isFood = (objectId <= 6u && objectId != 5u);
        const auto resolved = session_->worldObjectDisplayName(objectId);
        if (!resolved.empty())
          itemName = QString::fromStdString(resolved);
      }
    }
    if (lockstepClient_) {
      if (lockstepSpectatorMode_) {
        feedback_ = QStringLiteral("Spectator mode is read-only");
        refreshHudOnly();
        return;
      }
      if (lockstepAwaitingSnapshot_ || lockstepCatchUpTargetFrame_.has_value()) {
        feedback_ = QStringLiteral("Catching up to multiplayer match...");
        refreshHudOnly();
        return;
      }
      mnm::game::Pe32LockstepEvent ev;
      ev.opcode = static_cast<std::uint8_t>(mnm::game::Pe32LockstepOpcode::BattleOrderItem);
      ev.peerSlot = lockstepClient_->peerSlot();
      ev.arg0 = invIndex;
      ev.arg1 = 0;
      ev.arg2 = 3; // activateInventoryArtifact
      ev.arg3 = 0;
      (void)lockstepClient_->queueLocalEvent(ev);
      feedback_ = isFood ? QStringLiteral("Eating %1...").arg(itemName)
                         : QStringLiteral("Activating %1...").arg(itemName);
      refreshHudOnly();
      return;
    }
    const std::uint32_t cmdTick = session_->tick();
    const auto beforeActSnap = lastAudioSnapshot_;
    const bool activated = session_->activateInventoryArtifact(wizard, invIndex);
    const auto vis = session_->minimapVisibility();
    const auto prof = session_->encounterProfile();
    lastAudioSnapshot_ = mnm::shell::captureBattleAudioSnapshot(
        session_->committed(), session_->battle(), &vis,
        prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
    if (activated) {
      if (replay_.isRecording()) {
        mnm::shell::BattleReplayCommand cmd;
        cmd.kind = mnm::shell::BattleReplayCommandKind::activateArtifact;
        cmd.wizard = wizard;
        cmd.spellId = invIndex;
        replay_.recordCommand(cmdTick, cmd);
      }
      if (audio_) {
        const auto playedBefore = audio_->playedCount();
        audio_->observeTransition(beforeActSnap, lastAudioSnapshot_);
        if (audio_->playedCount() == playedBefore) {
          if (isFood)
            audio_->play(mnm::shell::BattleAudioCue::spellClick, -700);
          else
            audio_->playObject(objectId, mnm::audio::ObjectSoundAction::activate, -450, 60u);
        }
      }
      feedback_ = isFood ? QStringLiteral("Eating %1...").arg(itemName)
                         : QStringLiteral("Activated %1").arg(itemName);
    } else {
      if (audio_) {
        const auto playedBefore = audio_->playedCount();
        audio_->observeTransition(beforeActSnap, lastAudioSnapshot_);
        if (audio_->playedCount() == playedBefore)
          audio_->playPe32SoundId(1011, -450, 60u);
      }
      feedback_ = QStringLiteral("Cannot activate %1 right now").arg(itemName);
    }
    refreshHudOnly();
    return;
  }
  members_ = {wizard};
  if (aiming_ && *aiming_ == spell) {
    if (audio_)
      audio_->play(mnm::shell::BattleAudioCue::spellClick, -700);
    cancel();
    return;
  }
  cancel();
  aiming_ = spell;
  if (audio_)
    audio_->play(mnm::shell::BattleAudioCue::spellClick, -700);
  if (auto *ms = session_->missionSession()) {
    if (command_session::isSummonSpell(spell)) {
      ms->setSelectedCreatureType(static_cast<std::int32_t>(spell));
      if (replay_.isRecording()) {
        mnm::shell::BattleReplayCommand cmd;
        cmd.kind = mnm::shell::BattleReplayCommandKind::missionInterface;
        cmd.selectedCreatureType = static_cast<std::int32_t>(spell);
        replay_.recordCommand(session_->tick(), cmd);
      }
    }
  }
  recordMissionTutorialAction("SPELL_SELECTED", static_cast<std::int32_t>(spell));
  if (router_)
    router_->syncCursor();
  if (command_session::isSummonSpell(spell)) {
    feedback_ = QStringLiteral("Summon %1 • Right-click ground to place (Left-click or Esc to cancel)")
                    .arg(QString::fromLatin1(encounter::creatureName(spell)));
  } else {
    const QString sname = QString::fromLatin1(spellName(spell));
    if (spell == 52u) {
      feedback_ = QStringLiteral(
          "Raise Dead • Right-click a corpse or ground to raise Undead (Left-click or Esc to cancel)");
    } else if (spell == 55u) {
      feedback_ = QStringLiteral(
          "Teleport • Right-click destination ground to blink your wizard (Left-click or Esc to cancel)");
    } else if (spell == 38u) {
      feedback_ = QStringLiteral(
          "Bury • Right-click ground to bury nearby foes (Left-click or Esc to cancel)");
    } else if (spell == 43u) {
      feedback_ = QStringLiteral(
          "Disenchant • Right-click a unit or area to dispel magic (Left-click or Esc to cancel)");
    } else if (spell == 60u) {
      feedback_ = QStringLiteral(
          "Unsummon • Right-click a summoned creature to banish (Left-click or Esc to cancel)");
    } else if (spell == 79u || spell == 90u) {
      feedback_ = QStringLiteral(
                      "%1 • Right-click a friendly creature to detonate (Left-click or Esc to cancel)")
                      .arg(sname);
    } else if (spell == 86u) {
      feedback_ = QStringLiteral(
          "Illusion • Right-click a creature to conjure a phantom copy (Left-click or Esc to cancel)");
    } else if (spell == 62u || spell == 71u || spell == 73u || spell == 89u) {
      feedback_ = QStringLiteral(
                      "%1 • Right-click an enemy or ground to fire (Left-click or Esc to cancel)")
                      .arg(sname);
    } else if (command_session::spellTargetsGround(spell)) {
      feedback_ = QStringLiteral("%1 • Right-click ground target (Left-click or Esc to cancel)")
                      .arg(sname);
    } else if (spell == 41u) {
      feedback_ = QStringLiteral("Cure • Right-click an injured ally (Left-click or Esc to cancel)");
    } else if (spell == 42u) {
      feedback_ =
          QStringLiteral("Blood Lust • Right-click a friendly creature (Left-click or Esc to cancel)");
    } else {
      bool hostile = true;
      for (const auto &entry : status.learnedSpells) {
        if (entry.spellId == spell) {
          hostile = entry.hostile;
          break;
        }
      }
      feedback_ = hostile
                      ? QStringLiteral("%1 • Right-click an enemy (Left-click or Esc to cancel)")
                            .arg(sname)
                      : QStringLiteral("%1 • Right-click a friendly unit (Left-click or Esc to cancel)")
                            .arg(sname);
    }
  }
}

void PureNativeBattleWindow::updateHoveredGroundTarget(std::optional<mnm::game::Point> cell,
                                                       bool presentWhenPaused) {
  if (session_)
    session_->setHoveredGroundTarget(cell);
  const bool changed = (lastHoveredGroundTarget_ != cell);
  lastHoveredGroundTarget_ = cell;
  if (changed && presentWhenPaused && session_ && viewport_ &&
      (!timer_ || !timer_->isActive())) {
    session_->renderInterpolated(session_->lastInterpolationAlpha());
    presentFrameOnly();
  }
}

void PureNativeBattleWindow::cancel(bool presentWhenPaused) {
  aiming_.reset();
  directive_ = hud::CommanderDirective::none;
  updateHoveredGroundTarget(std::nullopt, presentWhenPaused);
  if (router_) {
    router_->resetTransientState();
    router_->syncCursor();
  }
  feedback_.clear();
}

void PureNativeBattleWindow::setCommander(bool enabled) {
  cancel();
  commanderEnabled_ = enabled;
  if (!enabled && members_.size() > 1)
    members_.resize(1);
  if (session_)
    display();
}

bool PureNativeBattleWindow::friendlySelectable(SceneIdentity id) const {
  if (!session_ || !session_->selectable(id))
    return false;
  return session_->committed().world.creatures.at(id.slot).ai.owner == session_->localOwner();
}

bool PureNativeBattleWindow::friendlyCreature(SceneIdentity id) const {
  if (!friendlySelectable(id))
    return false;
  const auto &a = session_->committed().world.creatures.at(id.slot).ai;
  return encounter::isCombatCreature(a.type);
}

void PureNativeBattleWindow::assignControlGroup(int group, bool append) {
  action([&] { handleControlGroupAssign(group, append); });
}

void PureNativeBattleWindow::recallControlGroup(int group, bool focusCamera) {
  action([&] { handleControlGroupRecall(group, focusCamera); });
}

void PureNativeBattleWindow::cycleIdleCreature() {
  action([this] { handleCycleIdleCreature(); });
}

void PureNativeBattleWindow::handleControlGroupAssign(int group, bool append) {
  if (!session_ || group < 1 || group > hud::ControlGroupManager::kGroupCount)
    return;
  const auto status = session_->battle();
  if (!status || status->result != BattleResult::playing)
    return;

  std::vector<hud::UnitId> eligible;
  eligible.reserve(members_.size());
  for (const auto &sid : members_) {
    if (friendlySelectable(sid))
      eligible.push_back(toHudUnitId(sid));
  }
  if (eligible.empty()) {
    feedback_ = QStringLiteral("Select friendly units to assign to group %1").arg(group);
    return;
  }

  if (append)
    controlGroups_.append(group, eligible);
  else
    controlGroups_.assign(group, eligible);

  std::size_t liveCount = 0;
  for (const auto &uid : controlGroups_.recall(group, nullptr)) {
    if (friendlySelectable(fromHudUnitId(uid)))
      ++liveCount;
  }
  activeControlGroup_ = group;
  if (audio_)
    audio_->play(mnm::shell::BattleAudioCue::orderClick, -900);
  feedback_ = liveCount == 1
                  ? QStringLiteral("Group %1: 1 unit").arg(group)
                  : QStringLiteral("Group %1: %2 units").arg(group).arg(liveCount);
}

void PureNativeBattleWindow::handleControlGroupRecall(int group, bool focusCamera) {
  if (!session_ || group < 1 || group > hud::ControlGroupManager::kGroupCount)
    return;
  const auto status = session_->battle();
  if (!status || status->result != BattleResult::playing)
    return;

  std::vector<SceneIdentity> recalled;
  std::vector<hud::UnitId> recalledIds;
  for (const auto &uid : controlGroups_.recall(group, nullptr)) {
    const auto sid = fromHudUnitId(uid);
    if (friendlySelectable(sid)) {
      recalled.push_back(sid);
      recalledIds.push_back(uid);
    }
  }
  if (recalled.empty()) {
    feedback_ = QStringLiteral("Group %1 is empty").arg(group);
    return;
  }

  cancel();
  if (!commanderEnabled_ && recalled.size() > 1) {
    recalled.resize(1);
    recalledIds.resize(1);
  }
  members_ = std::move(recalled);
  activeControlGroup_ = group;
  syncMissionSelectionToTutorial();
  if (!members_.empty())
    recordMissionTutorialAction("CREATURE_SELECTED");

  if (focusCamera) {
    std::optional<hud::CellCoord> target =
        hud::ControlGroupManager::centroidOf(recalledIds, lastHudSnapshot_);
    if (!target) {
      const auto pos = session_->committed().world.creatures.at(members_.front().slot).ai.position;
      target = hud::CellCoord{pos.x, pos.y, pos.z};
    }
    session_->centerCameraOnCell({target->x, target->y, target->z});
    feedback_ = QStringLiteral("Centered on group %1 (%2)").arg(group).arg(members_.size());
  } else {
    feedback_ = members_.size() == 1
                    ? QStringLiteral("Group %1 selected (1 unit)").arg(group)
                    : QStringLiteral("Group %1 selected (%2 units)").arg(group).arg(members_.size());
  }
}

void PureNativeBattleWindow::handleCycleIdleCreature() {
  if (!session_)
    return;
  const auto status = session_->battle();
  if (!status || status->result != BattleResult::playing)
    return;

  if (lastHudSnapshot_.units.empty())
    refreshHudOnly();

  hud::HudSnapshot localSnap = lastHudSnapshot_;
  for (auto &u : localSnap.units) {
    if (!friendlyCreature(fromHudUnitId(u.id)))
      u.selectable = false;
  }

  std::vector<hud::UnitId> currentSelection;
  currentSelection.reserve(members_.size());
  for (const auto &sid : members_)
    currentSelection.push_back(toHudUnitId(sid));

  const auto nextIdle = controlGroups_.cycleIdleCreature(localSnap, currentSelection);
  if (!nextIdle) {
    feedback_ = QStringLiteral("No idle creatures");
    showIdleCreatureFeedback(QStringLiteral("No idle creatures"));
    return;
  }

  const auto sid = fromHudUnitId(*nextIdle);
  if (!friendlyCreature(sid)) {
    feedback_ = QStringLiteral("No idle creatures");
    showIdleCreatureFeedback(QStringLiteral("No idle creatures"));
    return;
  }

  cancel();
  members_ = {sid};
  activeControlGroup_.reset();
  syncMissionSelectionToTutorial();
  recordMissionTutorialAction("CREATURE_SELECTED");
  const auto pos = session_->committed().world.creatures.at(sid.slot).ai.position;
  session_->centerCameraOnCell({pos.x, pos.y, pos.z});

  QString unitName = QStringLiteral("Creature");
  for (const auto &u : lastHudSnapshot_.units) {
    if (u.id == *nextIdle && !u.name.isEmpty()) {
      unitName = u.name;
      break;
    }
  }
  feedback_ = QStringLiteral("Idle %1").arg(unitName);
  showIdleCreatureFeedback(QStringLiteral("%1 selected").arg(unitName));
}

std::optional<int>
PureNativeBattleWindow::resolveActiveControlGroup(const hud::HudSnapshot &snapshot) {
  if (members_.empty()) {
    activeControlGroup_.reset();
    return std::nullopt;
  }

  std::vector<hud::UnitId> selectedIds;
  selectedIds.reserve(members_.size());
  for (const auto &sid : members_)
    selectedIds.push_back(toHudUnitId(sid));

  auto matchesGroup = [&](int g) {
    const auto groupUnits = controlGroups_.recall(g, &snapshot);
    if (groupUnits.empty() || groupUnits.size() != selectedIds.size())
      return false;
    for (const auto &uid : selectedIds) {
      if (std::find(groupUnits.begin(), groupUnits.end(), uid) == groupUnits.end())
        return false;
    }
    return true;
  };

  if (activeControlGroup_ && matchesGroup(*activeControlGroup_))
    return activeControlGroup_;

  for (int g = 1; g <= hud::ControlGroupManager::kGroupCount; ++g) {
    if (matchesGroup(g)) {
      activeControlGroup_ = g;
      return activeControlGroup_;
    }
  }
  activeControlGroup_.reset();
  return std::nullopt;
}

std::vector<hud::UnitId> PureNativeBattleWindow::pickBoxFriendly(const QRect &widgetBounds) const {
  std::vector<hud::UnitId> result;
  if (!session_)
    return result;
  const QRect area = toSceneRect(widgetBounds);
  if (area.isEmpty())
    return result;
  for (const auto &entry : session_->frame().queue) {
    const auto &id = entry.actor;
    if (!id || !entry.draw.visible || !friendlyCreature(*id))
      continue;
    const auto uid = toHudUnitId(*id);
    if (std::find(result.begin(), result.end(), uid) != result.end())
      continue;
    const auto &art = session_->scene().resources().resident(entry.draw.resource);
    const auto &f = std::get<assets::Sprite>(art.image).frames.at(entry.draw.frame);
    const int left = entry.draw.anchorX - f.originX;
    const auto exposed = [&](const auto &run) {
      const int y = entry.draw.anchorY - f.originY + int(run.row);
      if (y < area.top() || y > area.bottom())
        return false;
      for (int x = std::max(left + int(run.left), area.left());
           x < left + int(run.right) && x <= area.right(); ++x)
        if (session_->pickActor(x, y) == id)
          return true;
      return false;
    };
    if (std::any_of(f.opaqueRuns.begin(), f.opaqueRuns.end(), exposed))
      result.push_back(uid);
  }
  return result;
}

void PureNativeBattleWindow::selectGroup(std::optional<QRect> widgetBounds) {
  if (!session_)
    return;
  cancel();
  members_.clear();
  if (!widgetBounds) {
    const auto &state = session_->committed();
    for (unsigned slot = 0; slot < state.world.creatures.size(); ++slot) {
      const SceneIdentity id{game::Family::creature, slot, state.generations.at(slot)};
      if (friendlyCreature(id))
        members_.push_back(id);
    }
    syncMissionSelectionToTutorial();
    if (!members_.empty())
      recordMissionTutorialAction("CREATURE_SELECTED");
    return;
  }
  for (const auto &uid : pickBoxFriendly(*widgetBounds))
    members_.push_back(fromHudUnitId(uid));
  syncMissionSelectionToTutorial();
  if (!members_.empty()) {
    recordMissionTutorialAction("DRAG_SELECTION");
    recordMissionTutorialAction("CREATURE_SELECTED");
  }
}

void PureNativeBattleWindow::handleActorClick(const QPoint &widgetPos, bool shiftToggle) {
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  const auto scenePos = toScenePoint(widgetPos);
  if (!scenePos)
    return;
  auto hit = session_->pickActor(scenePos->x(), scenePos->y());
  if (!hit && !session_->pickPortal(scenePos->x(), scenePos->y()) &&
      !session_->pickDoor(scenePos->x(), scenePos->y()) &&
      !session_->pickWorldObject(scenePos->x(), scenePos->y())) {
    hit = session_->pickActorPe32(scenePos->x(), scenePos->y());
  }
  const auto selected = selection();
  if (shiftToggle && commanderEnabled_) {
    if (!hit || !friendlyCreature(*hit))
      return;
    if (selected && !friendlyCreature(*selected))
      members_.clear();
    const auto it = std::find(members_.begin(), members_.end(), *hit);
    if (it == members_.end())
      members_.push_back(*hit);
    else
      members_.erase(it);
  } else {
    members_.clear();
    if (hit)
      members_.push_back(*hit);
  }
  syncMissionSelectionToTutorial();
  if (!members_.empty())
    recordMissionTutorialAction("CREATURE_SELECTED");
  feedback_.clear();
}

void PureNativeBattleWindow::handleActorDoubleClick(const QPoint &widgetPos) {
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  const auto scenePos = toScenePoint(widgetPos);
  if (!scenePos)
    return;
  auto hit = session_->pickActor(scenePos->x(), scenePos->y());
  if (!hit && !session_->pickPortal(scenePos->x(), scenePos->y()) &&
      !session_->pickDoor(scenePos->x(), scenePos->y()) &&
      !session_->pickWorldObject(scenePos->x(), scenePos->y())) {
    hit = session_->pickActorPe32(scenePos->x(), scenePos->y());
  }
  if (!hit) {
    members_.clear();
    activeControlGroup_.reset();
    syncMissionSelectionToTutorial();
    feedback_.clear();
    return;
  }
  if (!friendlySelectable(*hit)) {
    members_ = {*hit};
    activeControlGroup_.reset();
    syncMissionSelectionToTutorial();
    feedback_.clear();
    return;
  }
  auto matched = session_->visibleSameTypeFriendlyActors(*hit);
  if (matched.empty())
    matched.push_back(*hit);
  members_ = std::move(matched);
  activeControlGroup_.reset();
  syncMissionSelectionToTutorial();
  if (!members_.empty())
    recordMissionTutorialAction("CREATURE_SELECTED");
  feedback_.clear();
}

void PureNativeBattleWindow::queueLockstepGroupOrder(
    const std::vector<SceneIdentity> &units, hud::CommanderDirective directive,
    std::optional<SceneIdentity> targetActor, std::optional<game::Point> groundCell,
    std::optional<std::uint32_t> doorId, std::optional<unsigned> worldObjectId, bool queued) {
  if (!lockstepClient_ || !session_ || lockstepSpectatorMode_ || lockstepAwaitingSnapshot_ ||
      lockstepCatchUpTargetFrame_.has_value())
    return;
  std::vector<SceneIdentity> friendly;
  friendly.reserve(units.size());
  for (const auto &sid : units) {
    if (friendlySelectable(sid) && friendly.size() < 40u)
      friendly.push_back(sid);
  }
  if (friendly.empty())
    return;

  const auto packMoveFlags = [&]() -> std::int32_t {
    const std::int32_t formBits = static_cast<std::int32_t>(toEncounterFormation(formation_)) & 0x7;
    const std::int32_t dirBits =
        (static_cast<std::int32_t>(toEncounterDirective(directive)) & 0x7) << 3;
    const std::int32_t queuedBit = queued ? (1 << 6) : 0;
    return formBits | dirBits | queuedBit;
  };

  if (targetActor) {
    const std::int32_t flags =
        (queued ? 1 : 0) | (directive == hud::CommanderDirective::guard ? 2 : 0);
    for (const auto &sid : friendly) {
      mnm::game::Pe32LockstepEvent ev;
      ev.opcode = static_cast<std::uint8_t>(mnm::game::Pe32LockstepOpcode::BattleOrderAttack);
      ev.peerSlot = lockstepClient_->peerSlot();
      ev.arg0 = sid.slot;
      ev.arg1 = static_cast<std::int32_t>(targetActor->slot);
      ev.arg2 = static_cast<std::int32_t>(targetActor->generation);
      ev.arg3 = flags;
      (void)lockstepClient_->queueLocalEvent(ev);
    }
    feedback_ = (directive == hud::CommanderDirective::guard)
                    ? QStringLiteral("Guarding")
                    : (queued ? QStringLiteral("Queued Attack") : QStringLiteral("Ordered Attack"));
    return;
  }

  if (doorId) {
    const std::int32_t flags = packMoveFlags();
    for (const auto &sid : friendly) {
      mnm::game::Pe32LockstepEvent ev;
      ev.opcode = static_cast<std::uint8_t>(mnm::game::Pe32LockstepOpcode::BattleOrderItem);
      ev.peerSlot = lockstepClient_->peerSlot();
      ev.arg0 = sid.slot;
      ev.arg1 = static_cast<std::int32_t>(*doorId);
      ev.arg2 = 1; // interactDoor
      ev.arg3 = flags;
      (void)lockstepClient_->queueLocalEvent(ev);
    }
    feedback_ = QStringLiteral("Interacting with door");
    return;
  }

  if (worldObjectId) {
    const std::int32_t flags = packMoveFlags();
    for (const auto &sid : friendly) {
      mnm::game::Pe32LockstepEvent ev;
      ev.opcode = static_cast<std::uint8_t>(mnm::game::Pe32LockstepOpcode::BattleOrderItem);
      ev.peerSlot = lockstepClient_->peerSlot();
      ev.arg0 = sid.slot;
      ev.arg1 = static_cast<std::int32_t>(*worldObjectId);
      ev.arg2 = 2; // attackWorldObject
      ev.arg3 = flags;
      (void)lockstepClient_->queueLocalEvent(ev);
    }
    feedback_ = QStringLiteral("Attacking object");
    return;
  }

  if (groundCell) {
    const std::int32_t flags = packMoveFlags();
    for (const auto &sid : friendly) {
      mnm::game::Pe32LockstepEvent ev;
      ev.opcode = static_cast<std::uint8_t>(mnm::game::Pe32LockstepOpcode::BattleOrderMove);
      ev.peerSlot = lockstepClient_->peerSlot();
      ev.arg0 = sid.slot;
      ev.arg1 = groundCell->x;
      ev.arg2 = groundCell->y;
      ev.arg3 = flags;
      (void)lockstepClient_->queueLocalEvent(ev);
    }
    if (directive == hud::CommanderDirective::patrol) {
      feedback_ = QStringLiteral("Patrol (%1, %2)").arg(groundCell->x).arg(groundCell->y);
    } else {
      feedback_ = QStringLiteral("%1 (%2, %3)")
                      .arg(queued ? QStringLiteral("Queued Move") : QStringLiteral("Move"))
                      .arg(groundCell->x)
                      .arg(groundCell->y);
    }
  } else {
    feedback_ = QStringLiteral("Order unavailable here");
  }
}

void PureNativeBattleWindow::queueLockstepStopOrder(const std::vector<SceneIdentity> &units) {
  if (!lockstepClient_ || !session_ || lockstepSpectatorMode_ || lockstepAwaitingSnapshot_ ||
      lockstepCatchUpTargetFrame_.has_value())
    return;
  std::size_t count = 0u;
  for (const auto &sid : units) {
    if (!friendlySelectable(sid) || count >= 40u)
      continue;
    mnm::game::Pe32LockstepEvent ev;
    ev.opcode = static_cast<std::uint8_t>(mnm::game::Pe32LockstepOpcode::BattleOrderStance);
    ev.peerSlot = lockstepClient_->peerSlot();
    ev.arg0 = sid.slot;
    ev.arg1 = 1; // stopGroup
    ev.arg2 = 0;
    ev.arg3 = 0;
    (void)lockstepClient_->queueLocalEvent(ev);
    ++count;
  }
  feedback_ = count > 0u ? QStringLiteral("Stopping selected units")
                         : QStringLiteral("Select one of your blue units first");
}

void PureNativeBattleWindow::handleOrderClick(const QPoint &widgetPos, bool queued) {
  if (isReplayMode()) {
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    return;
  }
  if (lockstepSpectatorMode_) {
    feedback_ = QStringLiteral("Spectator mode is read-only");
    return;
  }
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  const auto scenePos = toScenePoint(widgetPos);
  if (!scenePos)
    return;
  const auto selected = selection();
  const auto directive = std::exchange(directive_, hud::CommanderDirective::none);
  aiming_.reset();
  if (!selected || !session_->selectable(*selected) ||
      session_->committed().world.creatures.at(selected->slot).ai.owner != session_->localOwner()) {
    feedback_ = QStringLiteral("Select one of your blue units first");
    return;
  }
  if (lockstepClient_) {
    std::optional<SceneIdentity> actorTarget = session_->pickActor(scenePos->x(), scenePos->y());
    if (!actorTarget)
      actorTarget = session_->pickActorPe32(scenePos->x(), scenePos->y());
    if (actorTarget && session_->selectable(*actorTarget)) {
      const int targetOwner = session_->committed().world.creatures.at(actorTarget->slot).ai.owner;
      const bool isOwn = (targetOwner == session_->localOwner());
      const bool validActorTarget =
          (directive == hud::CommanderDirective::guard) ? isOwn : !isOwn;
      if (validActorTarget) {
        queueLockstepGroupOrder(members_, directive, actorTarget, std::nullopt, std::nullopt,
                                std::nullopt, queued);
        return;
      }
    }
    if (directive == hud::CommanderDirective::none) {
      if (const auto door = session_->pickDoor(scenePos->x(), scenePos->y());
          door && door->state != game::DoorState::destroyed) {
        queueLockstepGroupOrder(members_, directive, std::nullopt, std::nullopt, door->id,
                                std::nullopt, queued);
        return;
      }
      if (const auto obj = session_->pickWorldObject(scenePos->x(), scenePos->y());
          obj && obj->destructible &&
          obj->source == scene::EncounterWorldObjectSource::worldObject) {
        queueLockstepGroupOrder(members_, directive, std::nullopt, std::nullopt, std::nullopt,
                                obj->id, queued);
        return;
      }
    }
    const auto groundCell = session_->pickGround(scenePos->x(), scenePos->y());
    queueLockstepGroupOrder(members_, directive, std::nullopt, groundCell, std::nullopt,
                            std::nullopt, queued);
    return;
  }
  const std::uint32_t cmdTick = session_->tick();
  const auto rawPortalTarget =
      directive == hud::CommanderDirective::none ? session_->pickPortal(scenePos->x(), scenePos->y())
                                                 : std::nullopt;
  const auto rawObjectTarget =
      directive == hud::CommanderDirective::none
          ? session_->pickWorldObject(scenePos->x(), scenePos->y())
          : std::nullopt;
  const bool preferObjOverPortal =
      rawObjectTarget.has_value() &&
      (!rawPortalTarget.has_value() ||
       session_->prefersWorldObjectOverPortal(scenePos->x(), scenePos->y(),
                                              *rawObjectTarget, *rawPortalTarget));
  const auto portalTarget = preferObjOverPortal ? std::nullopt : rawPortalTarget;
  const auto doorTarget =
      (!portalTarget && !preferObjOverPortal && directive == hud::CommanderDirective::none)
          ? session_->pickDoor(scenePos->x(), scenePos->y())
          : std::nullopt;
  const auto objectTarget =
      (!portalTarget && !doorTarget) ? rawObjectTarget : std::nullopt;
  const std::size_t doorEventsBefore =
      (session_->missionSession() != nullptr)
          ? session_->missionSession()->doorEventHistory().size()
          : 0u;
  const auto order = session_->requestGroup(members_, scenePos->x(), scenePos->y(),
                                            toEncounterFormation(formation_),
                                            toEncounterDirective(directive), queued);
  if (!order) {
    feedback_ = QStringLiteral("Order unavailable here");
  } else {
    syncMissionSelectionToTutorial();
    if (std::holds_alternative<SceneIdentity>(*order)) {
      if (directive != hud::CommanderDirective::guard)
        recordMissionTutorialAction("ATTACK_ORDER");
    } else {
      recordMissionTutorialAction("MOVEMENT_ORDER");
      const auto &creatures = session_->committed().world.creatures;
      for (const auto &sid : members_) {
        if (sid.slot < creatures.size() && creatures[sid.slot].ai.flying != 0) {
          recordMissionTutorialAction("FLYING_ORDER");
          break;
        }
      }
    }
    if (replay_.isRecording()) {
      mnm::shell::BattleReplayCommand cmd;
      cmd.members = members_;
      cmd.queued = queued;
      if (const auto *tgt = std::get_if<SceneIdentity>(&*order)) {
        cmd.kind = mnm::shell::BattleReplayCommandKind::targetGroup;
        cmd.target = *tgt;
        cmd.guard = (directive == hud::CommanderDirective::guard);
      } else if (doorTarget && doorTarget->state != game::DoorState::destroyed) {
        cmd.kind = mnm::shell::BattleReplayCommandKind::interactDoor;
        cmd.doorId = doorTarget->id;
        cmd.formation = toEncounterFormation(formation_);
      } else if (objectTarget && objectTarget->destructible &&
                 objectTarget->source == scene::EncounterWorldObjectSource::worldObject) {
        cmd.kind = mnm::shell::BattleReplayCommandKind::attackWorldObject;
        cmd.worldObjectId = objectTarget->id;
        cmd.formation = toEncounterFormation(formation_);
      } else {
        cmd.kind = mnm::shell::BattleReplayCommandKind::moveGroup;
        cmd.cell = std::get<game::Point>(*order);
        cmd.formation = toEncounterFormation(formation_);
        cmd.patrol = (directive == hud::CommanderDirective::patrol);
      }
      replay_.recordCommand(cmdTick, cmd);
    }
    const bool immediateDoorEvent =
        (session_->missionSession() != nullptr) &&
        session_->missionSession()->doorEventHistory().size() > doorEventsBefore;
    if (immediateDoorEvent) {
      syncMissionDoorEvents();
    } else {
      if (audio_) {
        audio_->play(mnm::shell::BattleAudioCue::orderClick, -800);
        // Exact Chaos.exe 0x004fe2b2 -> 0x00570e10: immediate (non-queued) player
        // target/attack orders trigger Hero (5 -> 284) and Faun (19 -> 263) ack voices.
        if (!queued && std::holds_alternative<SceneIdentity>(*order)) {
          const auto &creatures = session_->committed().world.creatures;
          for (const auto &sid : members_) {
            if (sid.slot >= creatures.size())
              continue;
            const auto &a = creatures[sid.slot].ai;
            if (!a.active || !a.health)
              continue;
            const mnm::audio::SpatialEmitter2D emitter{
                static_cast<float>(a.position.x), static_cast<float>(a.position.y),
                false, -450, std::nullopt};
            audio_->playSpecialOrderAt(a.type, a.owner, 0, emitter, 80);
          }
        }
      }
      if (directive == hud::CommanderDirective::guard) {
        feedback_ = QStringLiteral("Guarding");
      } else if (directive == hud::CommanderDirective::patrol) {
        feedback_ = QStringLiteral("Patrol ordered");
      } else if (portalTarget) {
        feedback_ = portalTarget->locationName.empty()
                        ? QStringLiteral("Entering open mission portal")
                        : QStringLiteral("Entering portal (%1)")
                              .arg(QString::fromStdString(portalTarget->locationName));
      } else if (doorTarget) {
        const QString doorLabel = doorTarget->name.empty()
                                      ? QStringLiteral("Gate")
                                      : QString::fromStdString(doorTarget->name);
        if (doorTarget->state == mnm::game::DoorState::open ||
            doorTarget->state == mnm::game::DoorState::opening) {
          feedback_ = QStringLiteral("Closing %1").arg(doorLabel);
        } else if (doorTarget->lockMode == mnm::game::DoorLockMode::scriptSealed) {
          feedback_ = QStringLiteral("%1 is sealed by magic").arg(doorLabel);
        } else if (doorTarget->lockMode == mnm::game::DoorLockMode::keyObject) {
          feedback_ = QStringLiteral("Unlocking %1").arg(doorLabel);
        } else {
          feedback_ = QStringLiteral("Opening %1").arg(doorLabel);
        }
      } else if (objectTarget) {
        const QString objLabel = QString::fromStdString(objectTarget->label);
        if (objectTarget->destructible)
          feedback_ = QStringLiteral("Attacking %1").arg(objLabel);
        else if (objectTarget->category == command_session::NativeWorldObjectKind::chest)
          feedback_ = QStringLiteral("Opening %1").arg(objLabel);
        else
          feedback_ = QStringLiteral("Collecting %1").arg(objLabel);
      } else {
        feedback_ = (queued ? QStringLiteral("Queued ") : QStringLiteral("Ordered ")) +
                    describeOrder(*order);
      }
    }
  }
}

void PureNativeBattleWindow::syncMissionDoorEvents() {
  if (!session_ || !session_->missionSession())
    return;
  const auto *ms = session_->missionSession();
  const auto &history = ms->doorEventHistory();
  if (history.size() <= lastMissionDoorEventCount_)
    return;
  const bool pausedDlg = ms->pausedForDialogue();
  // Check whether the mission script already emitted an authentic 3D door/gate/collapse
  // Sound=<id> cue on this tick (e.g. 1046 Door open 1, 1019 Gate 1, 1030 Building fall)
  // so we never double-play on top of the scripted sound.
  bool scriptDoorSfxEmitted = false;
  if (session_) {
    const auto curTick = session_->committed().native.tick;
    for (const auto &cue : encounter::simulationCues(session_->committed())) {
      if (cue.tick == curTick && cue.kind == encounter::SimulationCueKind::effectCue &&
          (cue.spellOrCueId == 1019u || cue.spellOrCueId == 1020u ||
           cue.spellOrCueId == 1030u || cue.spellOrCueId == 1045u ||
           cue.spellOrCueId == 1046u)) {
        scriptDoorSfxEmitted = true;
        break;
      }
    }
  }
  auto playDoorSpatialSfx = [&](const mnm::game::DoorInstance *doorPtr, std::int32_t soundId) {
    if (!audio_ || scriptDoorSfxEmitted || soundId <= 0)
      return;
    if (doorPtr) {
      mnm::audio::SpatialEmitter2D em;
      em.x = 0.5f * float(doorPtr->minCorner.x + doorPtr->maxCorner.x);
      em.y = 0.5f * float(doorPtr->minCorner.y + doorPtr->maxCorner.y);
      em.baseAttenuation = 0;
      if (audio_->playSoundIdAt(soundId, em, mnm::audio::AudioChannel::spells, 50u))
        return;
    }
    audio_->playPe32SoundId(soundId, 0, 50u, mnm::audio::AudioChannel::spells);
  };
  bool playedOpenThisStep = false;
  for (std::size_t i = lastMissionDoorEventCount_; i < history.size(); ++i) {
    const auto &ev = history[i];
    const auto *door = ms->doors().findDoor(ev.doorId);
    const QString label = (door && !door->name.empty())
                              ? QString::fromStdString(door->name)
                              : QStringLiteral("Gate");
    const std::int32_t openSoundId =
        label.contains(QStringLiteral("gate"), Qt::CaseInsensitive) ? 1019 : 1046;
    switch (ev.kind) {
    case mnm::game::DoorEventKind::unlocked:
      if (!pausedDlg) {
        const QString msg = hudAssets_.messageText(0u);
        feedback_ = msg.isEmpty() ? QStringLiteral("Unlocked %1").arg(label)
                                  : QStringLiteral("Unlocked %1 • %2").arg(label, msg);
      }
      if (!playedOpenThisStep) {
        playDoorSpatialSfx(door, openSoundId);
        playedOpenThisStep = true;
      }
      break;
    case mnm::game::DoorEventKind::opening:
    case mnm::game::DoorEventKind::opened:
      if (!pausedDlg)
        feedback_ = QStringLiteral("Opened %1").arg(label);
      if (ev.kind == mnm::game::DoorEventKind::opening && !playedOpenThisStep) {
        playDoorSpatialSfx(door, openSoundId);
        playedOpenThisStep = true;
      }
      break;
    case mnm::game::DoorEventKind::closing:
    case mnm::game::DoorEventKind::closed:
      if (!pausedDlg)
        feedback_ = QStringLiteral("Closed %1").arg(label);
      if (ev.kind == mnm::game::DoorEventKind::closing)
        playDoorSpatialSfx(door, 1020);
      break;
    case mnm::game::DoorEventKind::destroyed:
      if (!pausedDlg)
        feedback_ = QStringLiteral("%1 opened").arg(label);
      playDoorSpatialSfx(door, 1030);
      break;
    case mnm::game::DoorEventKind::sealed:
      if (!pausedDlg)
        feedback_ = QStringLiteral("%1 sealed").arg(label);
      playDoorSpatialSfx(door, 1020);
      break;
    case mnm::game::DoorEventKind::blockedMissingKey:
      if (!pausedDlg) {
        const QString lockedMsg = hudAssets_.messageText(1u);
        const QString lockedPrefix =
            lockedMsg.isEmpty() ? QStringLiteral("locked") : lockedMsg;
        feedback_ = ev.objectId
                        ? QStringLiteral("%1: %2 (requires key #%3)")
                              .arg(label, lockedPrefix)
                              .arg(*ev.objectId)
                        : QStringLiteral("%1: %2 — key required").arg(label, lockedPrefix);
      }
      if (audio_)
        audio_->play(mnm::shell::BattleAudioCue::castFail, -450);
      break;
    case mnm::game::DoorEventKind::blockedScriptSealed:
      if (!pausedDlg)
        feedback_ = QStringLiteral("%1 is sealed by magic").arg(label);
      if (audio_)
        audio_->play(mnm::shell::BattleAudioCue::castFail, -450);
      break;
    case mnm::game::DoorEventKind::closeDeferredOccupant:
      if (!pausedDlg)
        feedback_ = QStringLiteral("%1 blocked by unit").arg(label);
      break;
    case mnm::game::DoorEventKind::keyConsumed:
      break;
    }
  }
  lastMissionDoorEventCount_ = history.size();
}

bool PureNativeBattleWindow::handleAimClick(unsigned spell, const QPoint &widgetPos) {
  if (isReplayMode()) {
    aiming_.reset();
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    return false;
  }
  if (lockstepSpectatorMode_) {
    aiming_.reset();
    feedback_ = QStringLiteral("Spectator mode is read-only");
    return false;
  }
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing) {
    aiming_.reset();
    updateHoveredGroundTarget(std::nullopt, false);
    return false;
  }
  const bool summoning = command_session::isSummonSpell(spell);
  const auto spellCat = command_session::classifyWizardSpell(spell);
  const bool groundSpell = command_session::spellTargetsGround(spell) || summoning;
  // Ground AoE throw-arc spells (Fire, Gooey Blob, Tangle Vine, Bury, Disenchant,
  // Pestilence, Sloth, Tornado, Terror, Magic Mist, Judgement) accept a clicked
  // creature target in Chaos.exe (0x0057b9b9) so CastSpell aims at target+aim and
  // skips the target's torso in 0x004e26a8 instead of failing "Cast blocked".
  // Summons, Teleport (55), and Totems (69/70/91/92) strictly require empty terrain.
  const bool groundAllowsActorTarget =
      groundSpell && !summoning && spell != 55u &&
      spellCat != command_session::NativeSpellCategory::totem;
  const bool allowsGroundFallback =
      !groundSpell && (spell == 71u || spell == 62u || spell == 89u);
  if (!groundSpell)
    updateHoveredGroundTarget(std::nullopt, false);
  const auto scenePos = toScenePoint(widgetPos);
  if (!scenePos)
    return false;
  if (lockstepClient_) {
    std::optional<SceneIdentity> hitActor;
    std::optional<game::Point> groundCell;
    if (groundSpell) {
      if (groundAllowsActorTarget) {
        hitActor = session_->pickActor(scenePos->x(), scenePos->y());
        if (!hitActor)
          hitActor = session_->pickActorPe32(scenePos->x(), scenePos->y());
        if (hitActor && hitActor->family == game::Family::creature &&
            hitActor->slot == status.wizard.slot) {
          hitActor.reset();
        }
      }
      if (!hitActor)
        groundCell = session_->pickGround(scenePos->x(), scenePos->y());
    } else {
      hitActor = session_->pickActor(scenePos->x(), scenePos->y());
      if (!hitActor)
        hitActor = session_->pickActorPe32(scenePos->x(), scenePos->y());
      if (hitActor && hitActor->family == game::Family::creature) {
        const auto &creatures = session_->committed().world.creatures;
        if (allowsGroundFallback && hitActor->slot < creatures.size() &&
            creatures[hitActor->slot].ai.owner == session_->localOwner()) {
          hitActor.reset();
        }
      }
      if (!hitActor && allowsGroundFallback)
        groundCell = session_->pickGround(scenePos->x(), scenePos->y());
    }

    if (hitActor && session_->selectable(*hitActor)) {
      mnm::game::Pe32LockstepEvent ev;
      ev.opcode = static_cast<std::uint8_t>(mnm::game::Pe32LockstepOpcode::SpellCast);
      ev.peerSlot = lockstepClient_->peerSlot();
      ev.arg0 = spell;
      ev.arg1 = static_cast<std::int32_t>(hitActor->slot);
      ev.arg2 = static_cast<std::int32_t>(hitActor->generation);
      ev.arg3 = 1; // actor target
      (void)lockstepClient_->queueLocalEvent(ev);
      aiming_ = spell;
      feedback_ = QStringLiteral("Lockstep Cast %1 on target")
                      .arg(QString::fromUtf8(spellName(spell)));
      return true;
    }
    if (groundCell) {
      mnm::game::Pe32LockstepEvent ev;
      ev.opcode = static_cast<std::uint8_t>(mnm::game::Pe32LockstepOpcode::SpellCast);
      ev.peerSlot = lockstepClient_->peerSlot();
      ev.arg0 = spell;
      ev.arg1 = groundCell->x;
      ev.arg2 = groundCell->y;
      ev.arg3 = 0; // ground cell target
      (void)lockstepClient_->queueLocalEvent(ev);
      aiming_ = spell;
      feedback_ = QStringLiteral("Lockstep Cast %1 (%2, %3)")
                      .arg(QString::fromUtf8(spellName(spell)))
                      .arg(groundCell->x)
                      .arg(groundCell->y);
      return true;
    }
    feedback_ = groundSpell
                    ? QStringLiteral("Right-click valid terrain to cast in multiplayer")
                    : QStringLiteral("Right-click a valid target to cast in multiplayer");
    return false;
  }
  const std::uint32_t cmdTick = session_->tick();
  std::optional<game::Point> groundCell;
  std::optional<SceneIdentity> hitActor;
  bool castWasGroundCell = false;
  try {
    if (groundSpell) {
      if (groundAllowsActorTarget) {
        hitActor = session_->pickActor(scenePos->x(), scenePos->y());
        if (!hitActor)
          hitActor = session_->pickActorPe32(scenePos->x(), scenePos->y());
        if (hitActor && hitActor->family == game::Family::creature &&
            hitActor->slot == status.wizard.slot) {
          hitActor.reset();
        }
      }
      if (hitActor) {
        session_->cast(status.wizard, spell, hitActor);
      } else {
        groundCell = session_->pickGround(scenePos->x(), scenePos->y());
        if (!groundCell) {
          throw std::invalid_argument(
              summoning ? "Right-click valid terrain within range to summon"
                        : "Right-click valid terrain to cast this spell");
        }
        session_->castAtCell(status.wizard, spell, *groundCell);
        castWasGroundCell = true;
      }
    } else {
      hitActor = session_->pickActor(scenePos->x(), scenePos->y());
      if (!hitActor)
        hitActor = session_->pickActorPe32(scenePos->x(), scenePos->y());
      if (hitActor && hitActor->family == game::Family::creature) {
        const auto &creatures = session_->committed().world.creatures;
        if (allowsGroundFallback && hitActor->slot < creatures.size() &&
            creatures[hitActor->slot].ai.owner == session_->localOwner()) {
          // Don't lock onto Cornelius/allies when free-aiming a straight Fireball past them.
          hitActor.reset();
        }
      }
      if (hitActor) {
        session_->cast(status.wizard, spell, hitActor);
      } else if (allowsGroundFallback) {
        groundCell = session_->pickGround(scenePos->x(), scenePos->y());
        if (!groundCell)
          throw std::invalid_argument("Right-click a target or terrain within range to cast");
        session_->castAtCell(status.wizard, spell, *groundCell);
        castWasGroundCell = true;
      } else {
        session_->cast(status.wizard, spell, hitActor);
      }
    }
  } catch (const std::invalid_argument &error) {
    const QString msg = QString::fromUtf8(error.what());
    feedback_ = msg;
    const bool liveWizard =
        session_ && session_->battle() && session_->battle()->result == BattleResult::playing &&
        !msg.contains(QStringLiteral("Select your living wizard"));
    if (liveWizard)
      aiming_ = spell;
    else
      aiming_.reset();
    if (audio_)
      audio_->play(mnm::shell::BattleAudioCue::castFail, -500);
    return false;
  }
  // Classic Magic & Mayhem controls (Chaos.exe 0x004fdad0, mode 2):
  // keep the armed spell active after casting for consecutive casts until cancelled.
  aiming_ = spell;
  if (groundSpell && groundCell)
    updateHoveredGroundTarget(groundCell, false);
  else if (!groundSpell)
    updateHoveredGroundTarget(std::nullopt, false);
  recordMissionTutorialAction("SPELL_CAST", static_cast<std::int32_t>(spell));
  ++matchStats_.spellsCast;
  if (summoning)
    ++matchStats_.creaturesSummoned;
  if (replay_.isRecording()) {
    mnm::shell::BattleReplayCommand cmd;
    cmd.wizard = status.wizard;
    cmd.spellId = spell;
    if (castWasGroundCell && groundCell) {
      cmd.kind = mnm::shell::BattleReplayCommandKind::castAtCell;
      cmd.cell = *groundCell;
    } else {
      cmd.kind = mnm::shell::BattleReplayCommandKind::castSpell;
      cmd.target = hitActor;
    }
    replay_.recordCommand(cmdTick, cmd);
  }
  const auto after = session_->battle();
  const auto vis = session_->minimapVisibility();
  const auto beforeCastSnap = lastAudioSnapshot_;
  const auto prof = session_->encounterProfile();
  lastAudioSnapshot_ = mnm::shell::captureBattleAudioSnapshot(
      session_->committed(), after, &vis,
      prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
  if (audio_) {
    const auto playedBefore = audio_->playedCount();
    const bool channeling = after && after->pendingCast && after->pendingCast->spellId == spell;
    if (!channeling)
      audio_->observeTransition(beforeCastSnap, lastAudioSnapshot_);
    if (audio_->playedCount() == playedBefore) {
      mnm::audio::SpatialEmitter2D em;
      em.baseAttenuation = -400;
      bool hasPos = false;
      if (const auto ground = session_->pickGround(scenePos->x(), scenePos->y())) {
        em.x = float(ground->x);
        em.y = float(ground->y);
        hasPos = true;
      } else if (status.wizard.slot < session_->committed().world.creatures.size()) {
        const auto wp = session_->committed().world.creatures[status.wizard.slot].ai.position;
        em.x = float(wp.x);
        em.y = float(wp.y);
        hasPos = true;
      }
      bool played = false;
      if (channeling) {
        played = audio_->playPe32SpellCast(
            spell, hasPos ? std::optional<mnm::audio::SpatialEmitter2D>(em) : std::nullopt,
            !hasPos);
      }
      if (!played) {
        played = hasPos ? audio_->playSpellAt(spell, mnm::audio::SpellSoundPhase::cast, em)
                        : audio_->playSpell(spell, mnm::audio::SpellSoundPhase::cast, -400);
      }
      if (!played) {
        played = audio_->playPe32SpellCast(
            spell, hasPos ? std::optional<mnm::audio::SpatialEmitter2D>(em) : std::nullopt,
            !hasPos);
      }
      if (!played)
        audio_->play(mnm::shell::audioCueForSpell(spell), -400);
      audio_->syncLoops(lastAudioSnapshot_.activeLoopEmitters);
    }
  }
  const QString sname = summoning
                            ? QStringLiteral("Summon %1")
                                  .arg(QString::fromLatin1(encounter::creatureName(spell)))
                            : QString::fromLatin1(spellName(spell));
  if (after && after->pendingCast && after->pendingCast->spellId == spell) {
    feedback_ = QStringLiteral("Channeling %1 (%2t)...")
                    .arg(sname)
                    .arg(after->pendingCast->remainingTicks);
  } else if (summoning) {
    feedback_ = QStringLiteral("%1 summoned")
                    .arg(QString::fromLatin1(encounter::creatureName(spell)));
  } else {
    feedback_ = QStringLiteral("%1 cast").arg(sname);
  }
  return true;
}

void PureNativeBattleWindow::handleDirectiveClick(hud::CommanderDirective directive,
                                                  const QPoint &widgetPos) {
  if (isReplayMode()) {
    directive_ = hud::CommanderDirective::none;
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    return;
  }
  if (lockstepSpectatorMode_) {
    directive_ = hud::CommanderDirective::none;
    feedback_ = QStringLiteral("Spectator mode is read-only");
    return;
  }
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  directive_ = hud::CommanderDirective::none;
  aiming_.reset();
  updateHoveredGroundTarget(std::nullopt, false);
  const auto scenePos = toScenePoint(widgetPos);
  if (!scenePos)
    return;
  const auto selected = selection();
  if (!selected || !session_->selectable(*selected) ||
      session_->committed().world.creatures.at(selected->slot).ai.owner != session_->localOwner()) {
    feedback_ = QStringLiteral("Select one of your blue units first");
    return;
  }
  if (lockstepClient_) {
    if (directive == hud::CommanderDirective::guard) {
      std::optional<SceneIdentity> target = session_->pickActor(scenePos->x(), scenePos->y());
      if (!target)
        target = session_->pickActorPe32(scenePos->x(), scenePos->y());
      if (target && friendlySelectable(*target)) {
        queueLockstepGroupOrder(members_, directive, target, std::nullopt, std::nullopt,
                                std::nullopt, false);
      } else {
        feedback_ = QStringLiteral("Guard requires clicking a friendly unit");
      }
      return;
    }
    const auto groundCell = session_->pickGround(scenePos->x(), scenePos->y());
    queueLockstepGroupOrder(members_, directive, std::nullopt, groundCell, std::nullopt,
                            std::nullopt, false);
    return;
  }
  const std::uint32_t cmdTick = session_->tick();
  const auto rawPortalTarget =
      directive == hud::CommanderDirective::none ? session_->pickPortal(scenePos->x(), scenePos->y())
                                                 : std::nullopt;
  const auto rawObjectTarget =
      directive == hud::CommanderDirective::none
          ? session_->pickWorldObject(scenePos->x(), scenePos->y())
          : std::nullopt;
  const bool preferObjOverPortal =
      rawObjectTarget.has_value() &&
      (!rawPortalTarget.has_value() ||
       session_->prefersWorldObjectOverPortal(scenePos->x(), scenePos->y(),
                                              *rawObjectTarget, *rawPortalTarget));
  const auto portalTarget = preferObjOverPortal ? std::nullopt : rawPortalTarget;
  const auto doorTarget =
      (!portalTarget && !preferObjOverPortal && directive == hud::CommanderDirective::none)
          ? session_->pickDoor(scenePos->x(), scenePos->y())
          : std::nullopt;
  const auto objectTarget =
      (!portalTarget && !doorTarget) ? rawObjectTarget : std::nullopt;
  const auto order = session_->requestGroup(members_, scenePos->x(), scenePos->y(),
                                            toEncounterFormation(formation_),
                                            toEncounterDirective(directive), false);
  if (!order) {
    feedback_ = QStringLiteral("Order unavailable here");
  } else {
    syncMissionSelectionToTutorial();
    if (std::holds_alternative<SceneIdentity>(*order)) {
      if (directive != hud::CommanderDirective::guard)
        recordMissionTutorialAction("ATTACK_ORDER");
    } else {
      recordMissionTutorialAction("MOVEMENT_ORDER");
      const auto &creatures = session_->committed().world.creatures;
      for (const auto &sid : members_) {
        if (sid.slot < creatures.size() && creatures[sid.slot].ai.flying != 0) {
          recordMissionTutorialAction("FLYING_ORDER");
          break;
        }
      }
    }
    if (replay_.isRecording()) {
      mnm::shell::BattleReplayCommand cmd;
      cmd.members = members_;
      cmd.queued = false;
      if (const auto *tgt = std::get_if<SceneIdentity>(&*order)) {
        cmd.kind = mnm::shell::BattleReplayCommandKind::targetGroup;
        cmd.target = *tgt;
        cmd.guard = (directive == hud::CommanderDirective::guard);
      } else if (doorTarget && doorTarget->state != game::DoorState::destroyed) {
        cmd.kind = mnm::shell::BattleReplayCommandKind::interactDoor;
        cmd.doorId = doorTarget->id;
        cmd.formation = toEncounterFormation(formation_);
      } else if (objectTarget && objectTarget->destructible &&
                 objectTarget->source == scene::EncounterWorldObjectSource::worldObject) {
        cmd.kind = mnm::shell::BattleReplayCommandKind::attackWorldObject;
        cmd.worldObjectId = objectTarget->id;
        cmd.formation = toEncounterFormation(formation_);
      } else {
        cmd.kind = mnm::shell::BattleReplayCommandKind::moveGroup;
        cmd.cell = std::get<game::Point>(*order);
        cmd.formation = toEncounterFormation(formation_);
        cmd.patrol = (directive == hud::CommanderDirective::patrol);
      }
      replay_.recordCommand(cmdTick, cmd);
    }
    if (directive == hud::CommanderDirective::guard)
      feedback_ = QStringLiteral("Guarding");
    else if (directive == hud::CommanderDirective::patrol)
      feedback_ = QStringLiteral("Patrol ordered");
    else
      feedback_ = QStringLiteral("Ordered ") + describeOrder(*order);
  }
}

void PureNativeBattleWindow::handleMinimapOrder(hud::CellCoord cell, bool queued) {
  if (isReplayMode()) {
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    return;
  }
  if (lockstepSpectatorMode_) {
    feedback_ = QStringLiteral("Spectator mode is read-only");
    return;
  }
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  const auto selected = selection();
  const auto directive = std::exchange(directive_, hud::CommanderDirective::none);
  aiming_.reset();
  if (!selected || !session_->selectable(*selected) ||
      session_->committed().world.creatures.at(selected->slot).ai.owner != session_->localOwner()) {
    feedback_ = QStringLiteral("Select one of your blue units first");
    return;
  }
  if (lockstepClient_) {
    queueLockstepGroupOrder(members_, directive, std::nullopt,
                            game::Point{cell.x, cell.y, cell.z}, std::nullopt, std::nullopt,
                            queued);
    return;
  }
  const std::uint32_t cmdTick = session_->tick();
  const auto ordered = session_->requestGroupAtCell(
      members_, {cell.x, cell.y, cell.z}, toEncounterFormation(formation_),
      toEncounterDirective(directive), queued);
  if (!ordered) {
    feedback_ = QStringLiteral("Order unavailable here");
  } else {
    if (hud_ && hud_->minimap()) {
      hud_->minimap()->addPing({ordered->x, ordered->y, ordered->z},
                               hud::MinimapPingKind::order, 1600u);
    }
    syncMissionSelectionToTutorial();
    recordMissionTutorialAction("MOVEMENT_ORDER");
    const auto &creatures = session_->committed().world.creatures;
    for (const auto &sid : members_) {
      if (sid.slot < creatures.size() && creatures[sid.slot].ai.flying != 0) {
        recordMissionTutorialAction("FLYING_ORDER");
        break;
      }
    }
    if (replay_.isRecording()) {
      mnm::shell::BattleReplayCommand cmd;
      cmd.kind = mnm::shell::BattleReplayCommandKind::moveGroup;
      cmd.members = members_;
      cmd.cell = *ordered;
      cmd.formation = toEncounterFormation(formation_);
      cmd.queued = queued;
      cmd.patrol = (directive == hud::CommanderDirective::patrol);
      replay_.recordCommand(cmdTick, cmd);
    }
    if (directive == hud::CommanderDirective::patrol) {
      feedback_ = QStringLiteral("Patrol ordered");
    } else {
      feedback_ = QStringLiteral("%1 Move (%2, %3)")
                      .arg(queued ? QStringLiteral("Queued") : QStringLiteral("Ordered"))
                      .arg(ordered->x)
                      .arg(ordered->y);
    }
  }
}
