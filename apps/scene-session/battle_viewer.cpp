#include "battle_viewer.hpp"
#include "../native-encounter/encounter_profile.hpp"
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <utility>

namespace mnm::scene {
namespace {

QString describeOrder(const EncounterOrderTarget &order) {
  if (std::holds_alternative<SceneIdentity>(order))
    return QStringLiteral("Attack");
  const auto p = std::get<game::Point>(order);
  return QStringLiteral("Move (%1, %2)").arg(p.x).arg(p.y);
}

int timerIntervalMs(double speedMultiplier) {
  const double clamped = std::clamp(speedMultiplier, 0.25, 4.0);
  return std::max(10, int(std::round(50.0 / clamped)));
}

} // namespace

BattleViewer::BattleViewer(std::filesystem::path install,
                           std::optional<std::filesystem::path> checkpoint,
                           encounter::BattleMode mode,
                           std::uint32_t seed,
                           std::optional<encounter::RealmBattleRequest> realmRequest)
    : install_(std::move(install)), mode_(mode), realmRequest_(std::move(realmRequest)),
      timer_(new QTimer(this)) {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  canvas_ = new QLabel;
  canvas_->setObjectName(QStringLiteral("battlefield"));
  canvas_->setMouseTracking(true);

  hud_ = new hud::GameplayHudWidget(canvas_, this);
  layout->addWidget(hud_);

  // Embed Seed and New battle controls in the leading section of the mission bar.
  auto *leading = hud_->missionOverlay()->leadingControlsLayout();
  auto *seedLabel = new QLabel(QStringLiteral("Seed"));
  seedLabel->setStyleSheet(QStringLiteral("color:#cfc6b0; font-weight:600;"));
  leading->addWidget(seedLabel);

  seed_ = new QLineEdit;
  seed_->setObjectName(QStringLiteral("seed"));
  seed_->setFocusPolicy(Qt::ClickFocus);
  seed_->setAccessibleName(QStringLiteral("New battle seed"));
  seed_->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{1,10}"), seed_));
  seed_->setFixedWidth(seed_->fontMetrics().horizontalAdvance(QStringLiteral("0000000000")) + 20);
  seed_->setToolTip(QStringLiteral("New battle uses this seed. Restart repeats the current battle."));
  leading->addWidget(seed_);

  auto *newBattle = new QPushButton(QStringLiteral("New battle"));
  newBattle->setObjectName(QStringLiteral("New battle"));
  newBattle->setFocusPolicy(Qt::NoFocus);
  connect(newBattle, &QPushButton::clicked, this, [this] {
    action([this] {
      bool ok = false;
      const auto value = seed_->text().toUInt(&ok);
      if (!ok)
        throw std::invalid_argument("Enter a seed from 0 to 4294967295");
      start({}, value);
    });
  });
  leading->addWidget(newBattle);

  // Native Qt cursor & input router replacing X11 forwarding.
  router_ = new hud::NativeInputRouter(canvas_, this, this);
  router_->loadCursorsFromDirectory(install_ / "Cursors");

  hud::ViewportPickAdapter pickAdapter;
  pickAdapter.pickActor = [this](QPoint pos) -> std::optional<hud::UnitId> {
    if (!session_)
      return std::nullopt;
    auto hit = session_->pickActor(pos.x(), pos.y());
    if (!hit && !session_->pickPortal(pos.x(), pos.y()) &&
        !session_->pickDoor(pos.x(), pos.y()) &&
        !session_->pickWorldObject(pos.x(), pos.y())) {
      hit = session_->pickActorPe32(pos.x(), pos.y());
    }
    return hit ? std::optional{toHudUnitId(*hit)} : std::nullopt;
  };
  pickAdapter.pickGround = [this](QPoint pos) -> std::optional<hud::CellCoord> {
    if (!session_)
      return std::nullopt;
    const auto ground = session_->pickGround(pos.x(), pos.y());
    return ground ? std::optional{hud::CellCoord{ground->x, ground->y, ground->z}} : std::nullopt;
  };
  pickAdapter.pickBoxActors = [this](QRect bounds) -> std::vector<hud::UnitId> {
    return pickBoxFriendly(bounds);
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
  pickAdapter.activeDirective = [this]() -> hud::CommanderDirective { return directive_; };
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
            refreshHudOnly();
          });
  connect(router_, &hud::NativeInputRouter::cameraPanRequested, this,
          [this](int dx, int dy) { action([&] { session_->pan(dx, dy); }); });
  connect(router_, &hud::NativeInputRouter::cameraRotateRequested, this,
          [this](bool clockwise) { action([&] { session_->rotateCamera(clockwise); }); });
  connect(router_, &hud::NativeInputRouter::spellHotkeyRequested, this,
          [this](const QString &hotkey) { hud_->triggerSpellHotkey(hotkey); });
  connect(router_, &hud::NativeInputRouter::directiveHotkeyRequested, this,
          [this](hud::CommanderDirective directive) {
            action([&] {
              if (directive == hud::CommanderDirective::stop) {
                if (session_->stopGroup(members_))
                  feedback_ = QStringLiteral("Stopped selected units");
                else
                  feedback_ = QStringLiteral("Select one of your blue units first");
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
  connect(router_, &hud::NativeInputRouter::spaceActionRequested, this, [this] {
    if (hud_->triggerDialogueSkip())
      return;
    action([this] { togglePlayPause(); });
  });
  connect(router_, &hud::NativeInputRouter::cancelRequested, this, [this] {
    cancel();
    refreshHudOnly();
  });

  // Connect GameplayHudWidget semantic signals.
  connect(hud_, &hud::GameplayHudWidget::playPauseToggled, this,
          [this] { action([this] { togglePlayPause(); }); });
  connect(hud_, &hud::GameplayHudWidget::stepRequested, this,
          [this] { action([this] { session_->step(); }); });
  connect(hud_, &hud::GameplayHudWidget::speedChanged, this,
          [this](double mult) { action([&] { setSpeed(mult); }); });
  connect(hud_, &hud::GameplayHudWidget::restartRequested, this,
          [this] { action([this] { start({}, session_->committed().seed); }); });
  connect(hud_, &hud::GameplayHudWidget::saveRequested, this,
          [this] { action([this] { file(true); }); });
  connect(hud_, &hud::GameplayHudWidget::loadRequested, this,
          [this] { action([this] { file(false); }); });
  connect(hud_, &hud::GameplayHudWidget::outcomeContinueRequested, this, [this] {
    feedback_ = QStringLiteral("Battle complete • Use Restart or Load to play again");
    refreshHudOnly();
  });
  connect(hud_, &hud::GameplayHudWidget::dialogueSkipRequested, this,
          [this](std::uint32_t, std::uint32_t, std::uint32_t) {
            dialogue_.reset();
            refreshHudOnly();
          });
  connect(hud_, &hud::GameplayHudWidget::cameraMoveToCellRequested, this,
          [this](hud::CellCoord cell) {
            action([&] { session_->centerCameraOnCell({cell.x, cell.y, cell.z}); });
          });
  connect(hud_, &hud::GameplayHudWidget::minimapOrderRequested, this,
          [this](hud::CellCoord cell, bool queued) {
            action([&] { handleMinimapOrder(cell, queued); });
          });
  connect(hud_, &hud::GameplayHudWidget::spellCastRequested, this,
          [this](unsigned spellId) { action([&] { choose(spellId); }); });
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
  connect(hud_, &hud::GameplayHudWidget::rosterUnitClicked, this,
          [this](hud::UnitId uid, bool toggle) {
            action([&] {
              const auto sid = fromHudUnitId(uid);
              if (!session_->selectable(sid))
                return;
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
            action([&] {
              if (directive == hud::CommanderDirective::stop) {
                if (session_->stopGroup(members_))
                  feedback_ = QStringLiteral("Stopped selected units");
                else
                  feedback_ = QStringLiteral("Select one of your blue units first");
              } else {
                cancel();
                directive_ = directive;
                feedback_ = directive == hud::CommanderDirective::guard
                                ? QStringLiteral("Guard • Click another blue unit to protect")
                                : QStringLiteral("Patrol • Click ground for the turnaround point");
              }
            });
          });

  connect(timer_, &QTimer::timeout, this, [this] { action([this] { session_->step(); }); });

  start(checkpoint, seed);
  display();
}

void BattleViewer::pause() { timer_->stop(); }

void BattleViewer::togglePlayPause() {
  if (timer_->isActive()) {
    pause();
  } else if (session_ && session_->battle() && session_->battle()->result == BattleResult::playing) {
    timer_->start(timerIntervalMs(speedMultiplier_));
  }
}

void BattleViewer::setSpeed(double multiplier) {
  speedMultiplier_ = std::clamp(multiplier, 0.25, 4.0);
  if (timer_->isActive())
    timer_->start(timerIntervalMs(speedMultiplier_));
}

void BattleViewer::setDialogue(std::optional<hud::HudDialogueCard> card) {
  dialogue_ = std::move(card);
}

void BattleViewer::start(std::optional<std::filesystem::path> checkpoint, std::uint32_t seed) {
  pause();
  auto next = std::make_unique<EncounterScene>(
      install_, checkpoint      ? game::readSnapshot(*checkpoint)
                : realmRequest_ ? encounter::newRealmBattle(install_, *realmRequest_, seed)
                                : encounter::newBattle(install_, mode_, seed));
  const auto status = next->battle();
  if (!status)
    throw std::invalid_argument("Load a human versus AI battle save");
  mode_ = encounter::battleMode(next->world().state().campaign);
  if (!status->realmLabel.empty()) {
    setWindowTitle(QStringLiteral("%1 • Realm battle")
                       .arg(QString::fromStdString(status->realmLabel)));
  } else {
    setWindowTitle(mode_ == encounter::BattleMode::roster
                       ? QStringLiteral("Celtic Plains • Multi-species roster")
                       : mode_ == encounter::BattleMode::veterancy
                             ? QStringLiteral("Celtic Plains • Creature veterancy")
                             : QStringLiteral("Celtic Plains • Wizard battle"));
  }
  session_ = std::move(next);
  seed_->setText(QString::number(session_->committed().seed));
  seed_->clearFocus();
  members_ = {status->wizard};
  hovered_.reset();
  dialogue_.reset();
  cancel();
  feedback_ = checkpoint ? QStringLiteral("Battle loaded")
                         : QStringLiteral("Defeat the red wizard. Protect your blue wizard.");
}

void BattleViewer::action(const std::function<void()> &run) {
  try {
    run();
    display();
  } catch (const std::exception &error) {
    pause();
    feedback_ = QString::fromUtf8(error.what());
    refreshHudOnly();
  }
}

void BattleViewer::file(bool save) {
  pause();
  router_->setSuspended(true);
  QFileDialog dialog(this, save ? QStringLiteral("Save battle") : QStringLiteral("Load battle"));
  dialog.setOption(QFileDialog::DontUseNativeDialog);
  dialog.setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
  dialog.setFileMode(save ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
  dialog.setNameFilter(QStringLiteral("Native battle (*.mnw)"));
  dialog.setDefaultSuffix(QStringLiteral("mnw"));
  const int accepted = dialog.exec();
  router_->setSuspended(false);
  if (!accepted)
    return;
  const auto path = dialog.selectedFiles().first().toStdString();
  if (!save) {
    start(path, 0);
    return;
  }
  const auto result = game::writeSnapshot(path, session_->world().state(), true);
  feedback_ = result.durable ? QStringLiteral("Saved tick %1").arg(session_->tick())
                             : QString::fromStdString(result.detail);
}

void BattleViewer::choose(unsigned spell) {
  const auto status = *session_->battle();
  const auto wizard = status.wizard;
  if (spell >= hud::kHudInventorySlotBase) {
    const unsigned invIndex = spell - hud::kHudInventorySlotBase;
    cancel();
    if (session_->activateInventoryArtifact(wizard, invIndex))
      feedback_ = QStringLiteral("Activated inventory artifact");
    else
      feedback_ = QStringLiteral("Cannot activate artifact right now");
    return;
  }
  members_ = {wizard};
  cancel();
  if (command_session::isSummonSpell(spell)) {
    try {
      session_->cast(wizard, spell);
    } catch (const std::invalid_argument &error) {
      feedback_ = QString::fromUtf8(error.what());
      return;
    }
    const auto after = session_->battle();
    if (after && after->pendingCast && after->pendingCast->spellId == spell) {
      feedback_ = QStringLiteral("Channeling Summon %1 (%2t)...")
                      .arg(QString::fromLatin1(encounter::creatureName(spell)))
                      .arg(after->pendingCast->remainingTicks);
    } else {
      feedback_ = QStringLiteral("%1 summoned beside your wizard")
                      .arg(QString::fromLatin1(encounter::creatureName(spell)));
    }
  } else {
    aiming_ = spell;
    const QString sname = QString::fromLatin1(spellName(spell));
    if (command_session::spellTargetsGround(spell)) {
      feedback_ = QStringLiteral("%1 • Right-click ground target (Left-click or Esc to cancel)")
                      .arg(sname);
    } else if (spell == 41) {
      feedback_ = QStringLiteral("Cure • Right-click an injured ally (Left-click or Esc to cancel)");
    } else if (spell == 42) {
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

void BattleViewer::cancel() {
  aiming_.reset();
  directive_ = hud::CommanderDirective::none;
  if (router_) {
    router_->resetTransientState();
    router_->syncCursor();
  }
  feedback_.clear();
}

void BattleViewer::setCommander(bool enabled) {
  cancel();
  commanderEnabled_ = enabled;
  if (!enabled && members_.size() > 1)
    members_.resize(1);
  display();
}

bool BattleViewer::friendlyCreature(SceneIdentity id) const {
  if (!session_->selectable(id))
    return false;
  const auto &a = session_->committed().world.creatures.at(id.slot).ai;
  return !a.owner && encounter::isCombatCreature(a.type);
}

std::vector<hud::UnitId> BattleViewer::pickBoxFriendly(const QRect &bounds) const {
  std::vector<hud::UnitId> result;
  if (!session_)
    return result;
  // Require an exposed pixel in the rectangle. A buried sprite or transparent
  // part of the frame must not pick an extra actor.
  const auto area = bounds.intersected(canvas_->rect());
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

void BattleViewer::selectGroup(std::optional<QRect> bounds) {
  cancel();
  members_.clear();
  if (!bounds) {
    const auto &state = session_->committed();
    for (unsigned slot = 0; slot < state.world.creatures.size(); ++slot) {
      const SceneIdentity id{game::Family::creature, slot, state.generations.at(slot)};
      if (friendlyCreature(id))
        members_.push_back(id);
    }
    return;
  }
  for (const auto &uid : pickBoxFriendly(*bounds))
    members_.push_back(fromHudUnitId(uid));
}

void BattleViewer::handleActorClick(const QPoint &pos, bool shiftToggle) {
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  const auto hit = session_->pickActor(pos.x(), pos.y());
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
  feedback_.clear();
}

void BattleViewer::handleActorDoubleClick(const QPoint &pos) {
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  auto hit = session_->pickActor(pos.x(), pos.y());
  if (!hit && !session_->pickPortal(pos.x(), pos.y()) &&
      !session_->pickDoor(pos.x(), pos.y()) &&
      !session_->pickWorldObject(pos.x(), pos.y())) {
    hit = session_->pickActorPe32(pos.x(), pos.y());
  }
  if (!hit) {
    members_.clear();
    feedback_.clear();
    return;
  }
  if (session_->committed().world.creatures.at(hit->slot).ai.owner != session_->localOwner()) {
    members_ = {*hit};
    feedback_.clear();
    return;
  }
  auto matched = session_->visibleSameTypeFriendlyActors(*hit);
  if (matched.empty())
    matched.push_back(*hit);
  members_ = std::move(matched);
  feedback_.clear();
}

void BattleViewer::handleOrderClick(const QPoint &pos, bool queued) {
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
  const auto order = session_->requestGroup(members_, pos.x(), pos.y(),
                                            toEncounterFormation(formation_),
                                            toEncounterDirective(directive), queued);
  if (!order)
    feedback_ = QStringLiteral("Order unavailable here");
  else if (directive == hud::CommanderDirective::guard)
    feedback_ = QStringLiteral("Guarding");
  else if (directive == hud::CommanderDirective::patrol)
    feedback_ = QStringLiteral("Patrol ordered");
  else
    feedback_ = (queued ? QStringLiteral("Queued ") : QStringLiteral("Ordered ")) +
                describeOrder(*order);
}

void BattleViewer::handleAimClick(unsigned spell, const QPoint &pos) {
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing) {
    aiming_.reset();
    return;
  }
  try {
    if (command_session::spellTargetsGround(spell)) {
      session_->castAtGround(status.wizard, spell, pos.x(), pos.y());
    } else {
      const auto hit = session_->pickActor(pos.x(), pos.y());
      session_->cast(status.wizard, spell, hit);
    }
  } catch (const std::invalid_argument &error) {
    feedback_ = QString::fromUtf8(error.what());
    return;
  }
  aiming_ = spell;
  const auto after = session_->battle();
  const QString sname = QString::fromLatin1(spellName(spell));
  if (after && after->pendingCast && after->pendingCast->spellId == spell) {
    feedback_ = QStringLiteral("Channeling %1 (%2t)...")
                    .arg(sname)
                    .arg(after->pendingCast->remainingTicks);
  } else {
    feedback_ = QStringLiteral("%1 cast").arg(sname);
  }
}

void BattleViewer::handleDirectiveClick(hud::CommanderDirective directive, const QPoint &pos) {
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  directive_ = hud::CommanderDirective::none;
  aiming_.reset();
  const auto selected = selection();
  if (!selected || !session_->selectable(*selected) ||
      session_->committed().world.creatures.at(selected->slot).ai.owner != session_->localOwner()) {
    feedback_ = QStringLiteral("Select one of your blue units first");
    return;
  }
  const auto order = session_->requestGroup(members_, pos.x(), pos.y(),
                                            toEncounterFormation(formation_),
                                            toEncounterDirective(directive), false);
  if (!order)
    feedback_ = QStringLiteral("Order unavailable here");
  else if (directive == hud::CommanderDirective::guard)
    feedback_ = QStringLiteral("Guarding");
  else if (directive == hud::CommanderDirective::patrol)
    feedback_ = QStringLiteral("Patrol ordered");
  else
    feedback_ = QStringLiteral("Ordered ") + describeOrder(*order);
}

void BattleViewer::handleMinimapOrder(hud::CellCoord cell, bool queued) {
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
  const auto ordered = session_->requestGroupAtCell(
      members_, {cell.x, cell.y, cell.z}, toEncounterFormation(formation_),
      toEncounterDirective(directive), queued);
  if (!ordered) {
    feedback_ = QStringLiteral("Order unavailable here");
  } else if (directive == hud::CommanderDirective::patrol) {
    feedback_ = QStringLiteral("Patrol ordered");
  } else {
    feedback_ = QStringLiteral("%1 Move (%2, %3)")
                    .arg(queued ? QStringLiteral("Queued") : QStringLiteral("Ordered"))
                    .arg(ordered->x)
                    .arg(ordered->y);
  }
}

void BattleViewer::refreshHudOnly() {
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
  state.dialogue = dialogue_;
  hud_->applySnapshot(buildEncounterHudSnapshot(*session_, state));
}

void BattleViewer::display() {
  const auto status = *session_->battle();
  const bool playing = status.result == BattleResult::playing;
  if (!playing) {
    pause();
    cancel();
    feedback_ = status.result == BattleResult::victory
                    ? QStringLiteral("Victory • The enemy wizard has fallen")
                    : QStringLiteral("Defeat • Your wizard has fallen");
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

  auto image = session_->present();
  {
    QPainter painter(&image);
    paintEncounterOverlays(painter, *session_, members_, mode_);
  }
  canvas_->setFixedSize(image.size());
  canvas_->setPixmap(QPixmap::fromImage(image));

  refreshHudOnly();
  if (router_)
    router_->refreshCursor();
}

} // namespace mnm::scene
