#include "battle_viewer.hpp"
#include <algorithm>
#include <QApplication>
#include <QButtonGroup>
#include <QRubberBand>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpressionValidator>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>
#include <utility>

namespace mnm::scene {
namespace {
QString describe(const EncounterOrderTarget &order) {
  if (const auto *actor = std::get_if<SceneIdentity>(&order))
    return QString("Attack #%1").arg(actor->slot);
  const auto p = std::get<game::Point>(order);
  return QString("Move (%1, %2)").arg(p.x).arg(p.y);
}
} // namespace

BattleViewer::BattleViewer(std::filesystem::path install,
                           std::optional<std::filesystem::path> checkpoint, encounter::BattleMode mode,
                           std::uint32_t seed)
    : install_(std::move(install)), mode_(mode), timer_(new QTimer(this)) {
  auto *layout = new QVBoxLayout(this);
  auto *top = new QHBoxLayout;
  auto *spells = new QHBoxLayout;
  auto button = [this](QHBoxLayout *row, const char *name, auto run) {
    auto *control = new QPushButton(name);
    control->setObjectName(name);
    control->setFocusPolicy(Qt::NoFocus);
    row->addWidget(control);
    connect(control, &QPushButton::clicked, this, [this, run] { action(run); });
    return control;
  };
  layout->addLayout(top);
  top->addWidget(new QLabel("Seed"));
  seed_ = new QLineEdit;
  seed_->setObjectName("seed");
  seed_->setFocusPolicy(Qt::ClickFocus);
  seed_->setAccessibleName("New battle seed");
  seed_->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{1,10}"), seed_));
  seed_->setFixedWidth(seed_->fontMetrics().horizontalAdvance("0000000000") + 20);
  seed_->setToolTip("New battle uses this seed. Restart repeats the current battle.");
  top->addWidget(seed_);
  button(top, "New battle", [this] {
    bool ok;
    const auto value = seed_->text().toUInt(&ok);
    if (!ok)
      throw std::invalid_argument("Enter a seed from 0 to 4294967295");
    start({}, value);
  });
  button(top, "Restart", [this] { start({}, session_->committed().seed); });
  play_ = button(top, "Play", [this] {
    if (timer_->isActive())
      pause();
    else {
      play_->setText("Pause");
      step_->setEnabled(false);
      timer_->start(50);
    }
  });
  step_ = button(top, "Step", [this] { session_->step(); });
  button(top, "Save", [this] { file(true); });
  button(top, "Load", [this] { file(false); });
  top->addStretch();
  summary_ = new QLabel;
  summary_->setObjectName("summary");
  top->addWidget(summary_);
  canvas_ = new QLabel;
  canvas_->setObjectName("battlefield");
  canvas_->installEventFilter(this);
  layout->addWidget(canvas_, 0, Qt::AlignLeft);
  band_ = new QRubberBand(QRubberBand::Rectangle, canvas_);
  commands_ = new QWidget;
  auto *row = new QHBoxLayout(commands_);
  row->setContentsMargins(0, 0, 0, 0);
  button(row, "Select all", [this] { selectGroup({}); });
  auto *formations = new QButtonGroup(this);
  auto *line = button(row, "Line", [this] { formation_ = encounter::Formation::line; });
  auto *column = button(row, "Column", [this] { formation_ = encounter::Formation::column; });
  for (auto *choice : {line, column}) {
    choice->setCheckable(true);
    formations->addButton(choice);
  }
  line->setChecked(true);
  button(row, "Guard", [this] {
    cancel();
    directive_ = encounter::Directive::guard;
    message_->setText("Guard • Click another blue unit to protect");
  });
  button(row, "Patrol", [this] {
    cancel();
    directive_ = encounter::Directive::patrol;
    message_->setText("Patrol • Click ground for the turnaround point");
  });
  commandHint_ = new QLabel("Drag to select Crocodiles   •   Shift-click to toggle   •   C to hide");
  row->addWidget(commandHint_);
  row->addStretch();
  layout->addWidget(commands_);
  commands_->hide();
  layout->addLayout(spells);
  summon_ = button(spells, "Summon Crocodile", [this] { choose(17); });
  faun_ = button(spells, "Summon Faun", [this] { choose(19); });
  bloodLust_ = button(spells, "Blood Lust", [this] { choose(42); });
  cure_ = button(spells, "Cure", [this] { choose(41); });
  sphere_ = button(spells, "Magic Sphere", [this] { choose(73); });
  faun_->hide();
  bloodLust_->hide();
  spells->addStretch();
  details_ = new QLabel;
  details_->setObjectName("selection");
  spells->addWidget(details_);
  power_ = new QLabel;
  power_->setObjectName("manaSource");
  power_->setAlignment(Qt::AlignCenter);
  layout->addWidget(power_);
  message_ = new QLabel;
  message_->setTextFormat(Qt::PlainText);
  message_->setObjectName("feedback");
  layout->addWidget(message_);
  layout->addWidget(new QLabel(
      "Blue allies • Red enemies     Left-click to select or aim. Right-click to move or attack. "
      "Shift adds an order after a move. Arrows pan. Esc cancels."));
  connect(timer_, &QTimer::timeout, this, [this] { action([this] { session_->step(); }); });
  const auto pan = [this](Qt::Key key, int x, int y) {
    connect(new QShortcut(QKeySequence(key), this), &QShortcut::activated, this,
            [this, x, y] { action([&] { session_->pan(x, y); }); });
  };
  pan(Qt::Key_Left, -32, 0);
  pan(Qt::Key_Right, 32, 0);
  pan(Qt::Key_Up, 0, -32);
  pan(Qt::Key_Down, 0, 32);
  connect(new QShortcut(QKeySequence(Qt::Key_Escape), this), &QShortcut::activated, this,
          [this] { cancel(); });
  connect(new QShortcut(QKeySequence(Qt::Key_C), this), &QShortcut::activated, this,
          [this] { setCommander(commands_->isHidden()); });
  start(checkpoint, seed);
  display();
}

void BattleViewer::pause() {
  timer_->stop();
  play_->setText("Play");
}

void BattleViewer::start(std::optional<std::filesystem::path> checkpoint, std::uint32_t seed) {
  pause();
  auto next = std::make_unique<EncounterScene>(
      install_, checkpoint ? game::readSnapshot(*checkpoint) : encounter::newBattle(install_, mode_, seed));
  const auto status = next->battle();
  if (!status)
    throw std::invalid_argument("Load a human versus AI battle save");
  mode_ = encounter::battleMode(next->world().state().campaign);
  setWindowTitle(mode_ == encounter::BattleMode::roster
                     ? "Celtic Plains • Multi-species roster"
                     : mode_ == encounter::BattleMode::veterancy
                           ? "Celtic Plains • Creature veterancy"
                           : "Celtic Plains • Wizard battle");
  commandHint_->setText(
      mode_ == encounter::BattleMode::roster
          ? "Drag to select creatures   •   Shift-click to toggle   •   C to hide"
          : "Drag to select Crocodiles   •   Shift-click to toggle   •   C to hide");
  session_ = std::move(next);
  seed_->setText(QString::number(session_->committed().seed));
  seed_->clearFocus();
  members_ = {status->wizard};
  cancel();
  message_->setText(checkpoint ? "Battle loaded" : "Defeat the red wizard. Protect your blue wizard.");
}

void BattleViewer::action(const std::function<void()> &run) {
  try {
    run();
    display();
  } catch (const std::exception &error) {
    pause();
    message_->setText(QString::fromUtf8(error.what()));
    step_->setEnabled(session_->battle()->result == BattleResult::playing);
  }
}

void BattleViewer::file(bool save) {
  pause();
  QFileDialog dialog(this, save ? "Save battle" : "Load battle");
  dialog.setOption(QFileDialog::DontUseNativeDialog);
  dialog.setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
  dialog.setFileMode(save ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
  dialog.setNameFilter("Native battle (*.mnw)");
  dialog.setDefaultSuffix("mnw");
  if (!dialog.exec())
    return;
  const auto path = dialog.selectedFiles().first().toStdString();
  if (!save) {
    start(path, 0);
    return;
  }
  const auto result = game::writeSnapshot(path, session_->world().state(), true);
  message_->setText(result.durable ? QString("Saved tick %1").arg(session_->tick())
                                   : QString::fromStdString(result.detail));
}

void BattleViewer::choose(unsigned spell) {
  const auto wizard = session_->battle()->wizard;
  members_ = {wizard};
  cancel();
  if (spell == 17 || spell == 19) {
    try {
      session_->cast(wizard, spell);
    } catch (const std::invalid_argument &error) {
      message_->setText(QString::fromUtf8(error.what()));
      return;
    }
    message_->setText(spell == 19 ? "Faun summoned beside your wizard"
                                  : "Crocodile summoned beside your wizard");
  } else {
    aiming_ = spell;
    message_->setText(spell == 41 ? "Cure • Click an injured ally"
                                  : spell == 42 ? "Blood Lust • Click a friendly creature"
                                                : "Magic Sphere • Click an enemy");
  }
}

void BattleViewer::cancel() {
  aiming_ = 0;
  directive_ = encounter::Directive::automatic;
  drag_.reset();
  band_->hide();
  message_->clear();
}

void BattleViewer::setCommander(bool enabled) {
  cancel();
  commands_->setVisible(enabled);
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
  // Require an exposed pixel in the rectangle. A buried sprite or transparent
  // part of the frame must not pick an extra actor.
  const auto area = bounds->intersected(canvas_->rect());
  for (const auto &entry : session_->frame().queue) {
    const auto &id = entry.actor;
    if (!id || !entry.draw.visible || !friendlyCreature(*id) ||
        std::find(members_.begin(), members_.end(), *id) != members_.end())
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
      members_.push_back(*id);
  }
}

bool BattleViewer::eventFilter(QObject *object, QEvent *event) {
  if (object == canvas_ && drag_ && (event->type() == QEvent::MouseMove ||
                                     event->type() == QEvent::MouseButtonRelease)) {
    const auto *mouse = static_cast<QMouseEvent *>(event);
    const auto end = mouse->position().toPoint();
    const auto area = QRect(*drag_, end).normalized();
    const bool box = (end - *drag_).manhattanLength() >= QApplication::startDragDistance();
    if (event->type() == QEvent::MouseMove) {
      band_->setGeometry(area);
      band_->setVisible(box);
    } else if (mouse->button() == Qt::LeftButton) {
      drag_.reset();
      band_->hide();
      action([&] {
        if (box)
          selectGroup(area);
        else
          click(end.x(), end.y(), false, mouse->modifiers().testFlag(Qt::ShiftModifier));
      });
    }
    return true;
  }
  if (object == canvas_ && (event->type() == QEvent::MouseButtonPress ||
                            event->type() == QEvent::MouseButtonDblClick)) {
    const auto *mouse = static_cast<QMouseEvent *>(event);
    if (!commands_->isHidden() && mouse->button() == Qt::LeftButton && !aiming_ &&
        directive_ == encounter::Directive::automatic) {
      drag_ = mouse->position().toPoint();
      return true;
    }
    if (mouse->button() == Qt::LeftButton || mouse->button() == Qt::RightButton)
      action([&] {
        click(int(mouse->position().x()), int(mouse->position().y()),
              mouse->button() == Qt::RightButton, mouse->modifiers().testFlag(Qt::ShiftModifier));
      });
    return true;
  }
  return QWidget::eventFilter(object, event);
}

void BattleViewer::click(int x, int y, bool right, bool queued) {
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  const auto selected = selection();
  const auto directive = std::exchange(directive_, encounter::Directive::automatic);
  if (right || directive != encounter::Directive::automatic) {
    aiming_ = 0;
    if (!selected || !session_->selectable(*selected) ||
        session_->committed().world.creatures.at(selected->slot).ai.owner != 0) {
      message_->setText("Select one of your blue units first");
      return;
    }
    auto order = session_->requestGroup(members_, x, y, formation_, directive, queued);
    if (!order)
      message_->setText("Order unavailable here");
    else if (directive == encounter::Directive::guard)
      message_->setText(QString("Guarding #%1").arg(std::get<SceneIdentity>(*order).slot));
    else if (directive == encounter::Directive::patrol)
      message_->setText("Patrol ordered");
    else
      message_->setText((queued ? "Queued " : "Ordered ") + describe(*order));
    return;
  }
  const auto hit = session_->pickActor(x, y);
  if (aiming_) {
    const auto spell = std::exchange(aiming_, 0u);
    try {
      session_->cast(status.wizard, spell, hit);
    } catch (const std::invalid_argument &error) {
      message_->setText(QString::fromUtf8(error.what()));
      return;
    }
    message_->setText(spell == 41 ? "Cure cast" : spell == 42 ? "Blood Lust cast" : "Magic Sphere cast");
  } else {
    if (queued && !commands_->isHidden()) {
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
    message_->clear();
  }
}

void BattleViewer::display() {
  const auto status = *session_->battle();
  const auto &actors = session_->committed().world.creatures;
  const bool playing = status.result == BattleResult::playing;
  commands_->setEnabled(playing);
  if (!playing) {
    pause();
    cancel();
    message_->setText(status.result == BattleResult::victory
        ? "Victory • The enemy wizard has fallen" : "Defeat • Your wizard has fallen");
  }
  play_->setEnabled(playing);
  step_->setEnabled(playing && !timer_->isActive());
  summary_->setText(QString("Tick %1     Wizard %2 HP     Mana %3 / %4     Enemy %5 HP")
                        .arg(session_->tick()).arg(status.health).arg(status.mana)
                        .arg(status.maximumMana).arg(status.enemyHealth));
  const auto price = [&](QPushButton *button, unsigned cost) {
    button->setText(QString("%1  ·  %2").arg(button->objectName()).arg(cost));
    button->setEnabled(playing && status.mana >= cost);
  };
  price(summon_, status.summonCost);
  faun_->setVisible(status.roster);
  bloodLust_->setVisible(status.roster);
  if (status.roster) {
    price(faun_, status.faunCost);
    price(bloodLust_, status.bloodLustCost);
  }
  price(cure_, status.cureCost);
  price(sphere_, status.sphereCost);
  members_.erase(std::remove_if(members_.begin(), members_.end(),
               [this](auto id) { return !session_->selectable(id); }), members_.end());
  const auto selected = selection();
  details_->clear();
  if (members_.size() > 1) {
    QString label = QString("%1 selected").arg(members_.size());
    for (auto id : members_) {
      label += QString("   #%1").arg(id.slot);
      if (const auto orders = session_->ordersFor(id)) {
        if (orders->guard)
          label += QString(" Guard #%1").arg(orders->guard->slot);
        else if (orders->patrol)
          label += " Patrol";
        else if (orders->active)
          label += " " + describe(*orders->active);
        if (!orders->queued.empty())
          label += QString(" +%1").arg(orders->queued.size());
      }
    }
    details_->setText(label);
  } else if (selected) {
    const auto &a = actors.at(selected->slot).ai;
    auto label = QString("%1 %2 #%3   %4 / %5 HP")
                     .arg(a.owner ? "Enemy" : "Your", encounter::creatureName(a.type))
                     .arg(selected->slot).arg(a.health).arg(a.maximumHealth);
    if (const auto timer = session_->committed().maintenance.at(selected->slot).timer94;
        a.bloodLust && timer)
      label += QString("   Blood Lust · %1t").arg(timer);
    if (const auto progress = encounter::veterancy(
            session_->committed(), {selected->slot, selected->generation})) {
      static constexpr const char *ranks[] = {"Recruit", "Blooded", "Veteran", "Elite"};
      label += QString("   %1  ·  %2 XP").arg(ranks[progress->rank]).arg(progress->xp);
      if (progress->next)
        label += QString("  ·  %1 to %2").arg(progress->next - progress->xp)
                     .arg(ranks[progress->rank + 1]);
    }
    if (const auto orders = session_->ordersFor(*selected)) {
      if (orders->guard)
        label += QString("   Guard #%1").arg(orders->guard->slot);
      if (orders->patrol)
        label += "   Patrol";
      if (orders->active)
        label += "   " + describe(*orders->active);
      for (const auto &order : orders->queued)
        label += " → " + describe(order);
    }
    details_->setText(label);
  }
  auto image = session_->present();
  QPainter painter(&image);
  power_->setVisible(bool(status.power));
  if (status.power) {
    const auto &site = *status.power;
    const bool blue = site.player >= 0, red = site.enemy >= 0;
    const QColor tint(blue == red ? "#ffda82" : blue ? "#78dafa" : "#ff8e75");
    const QString holder = blue && red ? "Contested" : blue ? QString("Yours • #%1").arg(site.player)
                                   : red ? QString("Enemy • #%1").arg(site.enemy) : "Unclaimed";
    const QString income = !playing ? "Battle ended" : blue == red ?
        QString("Hold the diamond to earn %1 mana every %2 ticks").arg(site.rate).arg(site.period) :
        QString("+%1 mana every %2 ticks   •   Next pulse in %3").arg(site.rate).arg(site.period)
                                                                  .arg(site.nextPulse);
    const auto style = QString("background:#132433; color:%1; font-weight:600; padding:5px;")
                           .arg(tint.name());
    if (power_->styleSheet() != style)
      power_->setStyleSheet(style);
    power_->setText(QString("◆   Place of Power (%1, %2)     •     %3     •     %4")
                        .arg(site.stand.x).arg(site.stand.y).arg(holder, income));

    // Use the same submitted terrain anchor as ground picking. Fine creature
    // coordinates include a half-cell offset which belongs to the sprite only.
    const auto d = session_->committed().world.dimensions;
    const auto cell = std::size_t((site.stand.z * d.y + site.stand.y) * d.x + site.stand.x);
    for (const auto &row : session_->frame().queue) {
      if (!row.ordinaryTerrainBody || row.cell != cell || !row.draw.visible)
        continue;
      const int x = row.draw.anchorX, y = row.draw.anchorY;
      const QPolygon diamond{{x, y-15}, {x+30, y}, {x, y+15}, {x-30, y}};
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(QColor("#101724"), 5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.drawPolygon(diamond);
      painter.setPen(QPen(tint, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.drawPolygon(diamond);
      if (!blue && !red) {
        painter.setBrush(tint);
        painter.drawPolygon(QPolygon{{x, y-6}, {x+7, y}, {x, y+6}, {x-7, y}});
      }
      painter.restore();
    }
  }
  for (const auto &entry : session_->frame().queue) {
    const auto &id = entry.actor;
    if (!id || id->family != game::Family::creature || !entry.draw.visible ||
        !session_->selectable(*id))
      continue;
    const auto &a = actors.at(id->slot).ai;
    const auto &resource = session_->scene().resources().resident(entry.draw.resource);
    const auto &frame = std::get<assets::Sprite>(resource.image).frames.at(entry.draw.frame);
    const auto left = entry.draw.anchorX - frame.originX;
    const auto top = entry.draw.anchorY - frame.originY;
    const QRect bar(left + int(frame.width) / 2 - 19, top - 10, 38, 5);
    painter.fillRect(bar.adjusted(-1, -1, 1, 1), Qt::black);
    painter.fillRect(bar.left(), bar.top(), int(38 * a.health / a.maximumHealth), bar.height(),
                     a.owner ? QColor("#ff675a") : QColor("#4fcaff"));
    if (encounter::isVeterancyBattle(mode_)) {
      const auto progress = encounter::veterancy(session_->committed(), {id->slot, id->generation});
      if (progress) {
        painter.save();
        painter.setPen(QPen(Qt::black, 1));
        painter.setBrush(QColor("#ffda82"));
        for (unsigned i = 0; i < progress->rank; ++i) {
          const int x = bar.left() - 8 - int(i) * 8, y = bar.center().y();
          painter.drawPolygon(QPolygon{{x, y-4}, {x+4, y}, {x, y+4}, {x-4, y}});
        }
        painter.restore();
      }
    }
    if (a.bloodLust) {
      painter.save();
      painter.setPen(QPen(Qt::black, 1));
      painter.setBrush(QColor("#ff3b30"));
      const int x = bar.right() + 8, y = bar.center().y();
      painter.drawPolygon(QPolygon{{x, y-4}, {x+4, y}, {x, y+4}, {x-4, y}});
      painter.restore();
    }
    if (std::find(members_.begin(), members_.end(), *id) != members_.end()) {
      painter.setPen(QPen(QColor("#ffe086"), 2));
      painter.drawRect(bar.adjusted(-2, -2, 2, 2));
    }
  }
  painter.end();
  canvas_->setFixedSize(image.size());
  canvas_->setPixmap(QPixmap::fromImage(image));
}
} // namespace mnm::scene
