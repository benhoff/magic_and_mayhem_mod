#include "encounter_scene.hpp"
#include "greenhenge_viewer.hpp"
#include <QApplication>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>
#include <iostream>
#include <string_view>

namespace {
using mnm::scene::EncounterScene;
using mnm::scene::SceneIdentity;

class Canvas final : public QLabel {
  using Click = std::function<void(Qt::MouseButton, Qt::KeyboardModifiers, int, int)>;
  Click click_;
  void mousePressEvent(QMouseEvent *event) override {
    click_(event->button(), event->modifiers(),
           int(event->position().x()), int(event->position().y()));
  }

public:
  explicit Canvas(Click click) : click_(std::move(click)) {}
};

class Viewer final : public QWidget {
  EncounterScene encounter_;
  std::optional<SceneIdentity> selection_;
  QTimer timer_;
  Canvas *canvas_;
  QLabel *status_;
  QPushButton *step_, *play_;

  void pause() {
    timer_.stop();
    play_->setText("Play");
    step_->setEnabled(true);
  }

  void showFrame() {
    const auto image = encounter_.present();
    canvas_->setFixedSize(image.size());
    canvas_->setPixmap(QPixmap::fromImage(image));
    if (selection_ && !encounter_.selectable(*selection_))
      selection_.reset();
    auto text = QString("Tick %1").arg(encounter_.tick());
    if (selection_)
      text += QString("   Crocodile %1 (generation %2)")
                  .arg(selection_->slot).arg(selection_->generation);
    status_->setText(text);
  }

  template<class Action> void perform(Action action) {
    try {
      action();
    } catch (const std::exception &error) {
      pause();
      status_->setText(QString::fromUtf8(error.what()));
    }
  }

public:
  Viewer(const char *install, const char *checkpoint)
      : encounter_(EncounterScene::open(install, checkpoint)) {
    setWindowTitle("Native Crocodile Encounter");
    auto *layout = new QVBoxLayout(this);
    auto *controls = new QHBoxLayout;
    layout->addLayout(controls);
    step_ = new QPushButton("Step");
    play_ = new QPushButton("Play");
    auto *save = new QPushButton("Save");
    status_ = new QLabel;
    controls->addWidget(step_);
    controls->addWidget(play_);
    controls->addWidget(save);
    controls->addWidget(status_, 1);
    canvas_ = new Canvas([this](Qt::MouseButton button, Qt::KeyboardModifiers modifiers,
                               int x, int y) {
      perform([&] {
        if (button == Qt::LeftButton) {
          selection_ = encounter_.pickActor(x, y);
          showFrame();
        } else if (button == Qt::RightButton) {
          if (timer_.isActive()) {
            status_->setText("Pause playback to issue an order");
          } else if (!selection_) {
            status_->setText("Select a Crocodile first");
          } else if (modifiers.testFlag(Qt::ShiftModifier)) {
            if (const auto target = encounter_.queueAttack(*selection_, x, y))
              status_->setText(QString("Attack Crocodile %1 queued").arg(target->slot));
            else
              status_->setText("Queued Attack unavailable here");
          } else if (const auto order = encounter_.requestOrder(*selection_, x, y)) {
            if (const auto *target = std::get_if<SceneIdentity>(&*order)) {
              status_->setText(QString("Attack Crocodile %1 requested").arg(target->slot));
            } else {
              const auto point = std::get<mnm::game::Point>(*order);
              status_->setText(QString("Move to (%1, %2, %3) requested")
                                   .arg(point.x).arg(point.y).arg(point.z));
            }
          } else {
            status_->setText("Order unavailable here");
          }
        }
      });
    });
    layout->addWidget(canvas_, 0, Qt::AlignLeft);
    layout->addWidget(new QLabel(
        "Arrow keys pan. Left-click selects. While paused, right-click ground to Move or an opponent to Attack.\n"
        "Shift-right-click an opponent to queue one Attack behind the active Move."));
    const auto advance = [this] {
      perform([&] {
        encounter_.step();
        showFrame();
      });
    };
    connect(step_, &QPushButton::clicked, this, advance);
    connect(&timer_, &QTimer::timeout, this, advance);
    connect(play_, &QPushButton::clicked, this, [this] {
      if (timer_.isActive()) {
        pause();
      } else {
        play_->setText("Pause");
        step_->setEnabled(false);
        timer_.start(50);
      }
    });
    connect(save, &QPushButton::clicked, this, [this] {
      pause();
      const auto path = QFileDialog::getSaveFileName(
          this, "Save encounter", {}, "Native snapshot (*.mnw)");
      if (!path.isEmpty())
        perform([&] {
          const auto result = encounter_.save(path.toStdString());
          status_->setText(result.durable
              ? QString("Saved tick %1").arg(encounter_.world().state().tick)
              : QString::fromStdString(result.detail));
        });
    });
    const auto pan = [this](Qt::Key key, int x, int y) {
      auto *shortcut = new QShortcut(QKeySequence(key), this);
      connect(shortcut, &QShortcut::activated, this, [this, x, y] {
        perform([&] {
          encounter_.pan(x, y);
          showFrame();
        });
      });
    };
    pan(Qt::Key_Left, -8, 0);
    pan(Qt::Key_Right, 8, 0);
    pan(Qt::Key_Up, 0, -8);
    pan(Qt::Key_Down, 0, 8);
    showFrame();
  }
};
} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  if (argc == 4 && std::string_view(argv[1]) == "--greenhenge") {
    auto viewer = mnm::scene::openGreenhengeViewer(argv[2], argv[3]);
    viewer->show();
    return app.exec();
  }
  if (argc != 3) {
    std::cerr << "Usage: native-encounter-viewer ASSET_ROOT ENCOUNTER_CHECKPOINT\n"
                 "       native-encounter-viewer --greenhenge ASSET_ROOT FROZEN_TERRAIN\n";
    return 2;
  }
  Viewer viewer(argv[1], argv[2]);
  viewer.show();
  return app.exec();
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return 1;
}
