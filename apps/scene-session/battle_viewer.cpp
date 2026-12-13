#include "battle_viewer.hpp"
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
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
                           std::optional<std::filesystem::path> checkpoint, encounter::BattleMode mode)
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
  button(top, "New battle", [this] { start({}); });
  button(top, "Restart", [this] { start({}); });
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
  layout->addLayout(spells);
  summon_ = button(spells, "Summon Crocodile", [this] { choose(17); });
  cure_ = button(spells, "Cure", [this] { choose(41); });
  sphere_ = button(spells, "Magic Sphere", [this] { choose(73); });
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
          [this] { aiming_ = 0; message_->clear(); });
  start(checkpoint);
  display();
}

void BattleViewer::pause() {
  timer_->stop();
  play_->setText("Play");
}

void BattleViewer::start(std::optional<std::filesystem::path> checkpoint) {
  pause();
  auto next = std::make_unique<EncounterScene>(
      install_, checkpoint ? game::readSnapshot(*checkpoint) : encounter::newBattle(install_, mode_));
  const auto status = next->battle();
  if (!status)
    throw std::invalid_argument("Load a human versus AI battle save");
  mode_ = encounter::battleMode(next->world().state().campaign);
  setWindowTitle(mode_ == encounter::BattleMode::veterancy
                     ? "Celtic Plains • Creature veterancy" : "Celtic Plains • Wizard battle");
  session_ = std::move(next);
  selected_ = status->wizard;
  aiming_ = 0;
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
    start(path);
    return;
  }
  const auto result = game::writeSnapshot(path, session_->world().state(), true);
  message_->setText(result.durable ? QString("Saved tick %1").arg(session_->tick())
                                   : QString::fromStdString(result.detail));
}

void BattleViewer::choose(unsigned spell) {
  const auto wizard = session_->battle()->wizard;
  selected_ = wizard;
  aiming_ = 0;
  if (spell == 17) {
    try {
      session_->cast(wizard, spell);
    } catch (const std::invalid_argument &error) {
      message_->setText(QString::fromUtf8(error.what()));
      return;
    }
    message_->setText("Crocodile summoned beside your wizard");
  } else {
    aiming_ = spell;
    message_->setText(spell == 41 ? "Cure • Click an injured ally" : "Magic Sphere • Click an enemy");
  }
}

bool BattleViewer::eventFilter(QObject *object, QEvent *event) {
  if (object == canvas_ && (event->type() == QEvent::MouseButtonPress ||
                            event->type() == QEvent::MouseButtonDblClick)) {
    const auto *mouse = static_cast<QMouseEvent *>(event);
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
  if (right) {
    aiming_ = 0;
    if (!selected_ || !session_->selectable(*selected_) ||
        session_->committed().world.creatures.at(selected_->slot).ai.owner != 0) {
      message_->setText("Select one of your blue units first");
      return;
    }
    auto order = session_->requestOrder(*selected_, x, y, queued);
    message_->setText(order ? (queued ? "Queued " : "Ordered ") + describe(*order)
                            : "Order unavailable here");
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
    message_->setText(spell == 41 ? "Cure cast" : "Magic Sphere cast");
  } else {
    selected_ = hit;
    message_->clear();
  }
}

void BattleViewer::display() {
  const auto status = *session_->battle();
  const auto &actors = session_->committed().world.creatures;
  const bool playing = status.result == BattleResult::playing;
  if (!playing) {
    pause();
    aiming_ = 0;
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
  price(cure_, status.cureCost);
  price(sphere_, status.sphereCost);
  if (selected_ && !session_->selectable(*selected_))
    selected_.reset();
  details_->clear();
  if (selected_) {
    const auto &a = actors.at(selected_->slot).ai;
    auto label = QString("%1 %2 #%3   %4 / %5 HP")
                     .arg(a.owner ? "Enemy" : "Your", a.type == 0 ? "wizard" : "Crocodile")
                     .arg(selected_->slot).arg(a.health).arg(a.maximumHealth);
    if (const auto progress = encounter::veterancy(
            session_->committed(), {selected_->slot, selected_->generation})) {
      static constexpr const char *ranks[] = {"Recruit", "Blooded", "Veteran", "Elite"};
      label += QString("   %1  ·  %2 XP").arg(ranks[progress->rank]).arg(progress->xp);
      if (progress->next)
        label += QString("  ·  %1 to %2").arg(progress->next - progress->xp)
                     .arg(ranks[progress->rank + 1]);
    }
    if (const auto orders = session_->ordersFor(*selected_)) {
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
    if (mode_ == encounter::BattleMode::veterancy) {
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
    if (id == selected_) {
      painter.setPen(QPen(QColor("#ffe086"), 2));
      painter.drawRect(bar.adjusted(-2, -2, 2, 2));
    }
  }
  painter.end();
  canvas_->setFixedSize(image.size());
  canvas_->setPixmap(QPixmap::fromImage(image));
}
} // namespace mnm::scene
