#include "battle_viewer.hpp"
#include "encounter_scene.hpp"
#include "greenhenge_viewer.hpp"
#include <QApplication>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QShortcut>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <charconv>
#include <iostream>
#include <string_view>

namespace {
using mnm::scene::EncounterOrderTarget;
using mnm::scene::EncounterScene;
using mnm::scene::SceneIdentity;

QString describeOrder(const EncounterOrderTarget &order) {
  if (const auto *target = std::get_if<SceneIdentity>(&order)) {
    return QString("Attack Crocodile %1 (generation %2)")
        .arg(target->slot).arg(target->generation);
  }
  const auto cell = std::get<mnm::game::Point>(order);
  return QString("Move to (%1, %2, %3)").arg(cell.x).arg(cell.y).arg(cell.z);
}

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
  QLabel *status_, *orders_;
  QPushButton *step_, *play_;

  void pause() {
    timer_.stop();
    play_->setText("Play");
    step_->setEnabled(true);
  }

  void showOrders() {
    const auto orders = selection_ ? encounter_.ordersFor(*selection_) : std::nullopt;
    if (!orders) {
      selection_.reset();
      orders_->setText(QStringLiteral("Active  —\nQueued  —"));
      return;
    }
    QStringList queued;
    for (const auto &order : orders->queued)
      queued.append(describeOrder(order));
    orders_->setText(QString("%1  %2\nQueued  %3")
                         .arg(orders->pending ? "Pending" : "Active")
                         .arg(orders->active ? describeOrder(*orders->active) : "None")
                         .arg(queued.isEmpty() ? "None" : queued.join(" / ")));
  }

  void showFrame() {
    const auto image = encounter_.present();
    canvas_->setFixedSize(image.size());
    canvas_->setPixmap(QPixmap::fromImage(image));
    showOrders();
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
    orders_ = new QLabel;
    orders_->setObjectName("encounterOrders");
    orders_->setAccessibleName("Crocodile orders");
    orders_->setTextFormat(Qt::PlainText);
    controls->addWidget(step_);
    controls->addWidget(play_);
    controls->addWidget(save);
    controls->addWidget(status_, 1);
    controls->addWidget(orders_);
    canvas_ = new Canvas([this](Qt::MouseButton button, Qt::KeyboardModifiers modifiers,
                               int x, int y) {
      perform([&] {
        if (button == Qt::LeftButton) {
          selection_ = encounter_.pickActor(x, y);
          showFrame();
        } else if (button == Qt::RightButton) {
          const bool queued = modifiers.testFlag(Qt::ShiftModifier);
          if (timer_.isActive()) {
            status_->setText("Pause playback to issue an order");
          } else if (!selection_) {
            status_->setText("Select a Crocodile first");
          } else if (const auto order = encounter_.requestOrder(*selection_, x, y, queued)) {
            showOrders();
            const auto status = queued ? "queued" : "requested";
            if (const auto *target = std::get_if<SceneIdentity>(&*order)) {
              status_->setText(QString("Attack Crocodile %1 %2").arg(target->slot).arg(status));
            } else {
              const auto point = std::get<mnm::game::Point>(*order);
              status_->setText(QString("Move to (%1, %2, %3) %4")
                                   .arg(point.x).arg(point.y).arg(point.z).arg(status));
            }
          } else {
            status_->setText(queued ? "Queued order unavailable here" : "Order unavailable here");
          }
        }
      });
    });
    layout->addWidget(canvas_, 0, Qt::AlignLeft);
    layout->addWidget(new QLabel(
        "Arrow keys pan. Left-click selects. While paused, right-click ground to Move or an opponent to Attack.\n"
        "Shift-right-click to queue a Move or Attack behind the active Move."));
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
  if ((argc == 3 || argc == 4) && std::string_view(argv[1]) == "--greenhenge") {
    const auto terrain = argc == 4 ? std::optional{std::filesystem::path(argv[3])} : std::nullopt;
    auto viewer = mnm::scene::openGreenhengeViewer(argv[2], terrain);
    viewer->show();
    return app.exec();
  }
  if (argc >= 5 && std::string_view(argv[1]) == "--realm-battle") {
    mnm::encounter::RealmBattleRequest req;
    req.realm = argv[3];
    req.section = argv[4];
    req.humanPlayer = true;
    std::uint32_t seed = 17;
    for (int i = 5; i < argc; ++i) {
      const std::string_view arg(argv[i]);
      if (arg == "--seed") {
        if (i + 1 >= argc)
          throw std::invalid_argument("Expected integer after --seed");
        const std::string_view input(argv[++i]);
        const auto parsed = std::from_chars(input.begin(), input.end(), seed);
        if (parsed.ec != std::errc{} || parsed.ptr != input.end())
          throw std::invalid_argument("Expected --seed and an integer from 0 to 4294967295");
      } else if (arg != "all") {
        std::string spec(arg);
        std::size_t pos = 0;
        while (pos <= spec.size()) {
          const auto comma = spec.find(',', pos);
          const auto token =
              spec.substr(pos, comma == std::string::npos ? comma : comma - pos);
          unsigned sp = 0;
          const auto parsed =
              std::from_chars(token.data(), token.data() + token.size(), sp);
          if (token.empty() || parsed.ec != std::errc{} ||
              parsed.ptr != token.data() + token.size())
            throw std::invalid_argument("Invalid species id in --realm-battle roster");
          req.summonRoster.push_back(sp);
          if (comma == std::string::npos)
            break;
          pos = comma + 1;
        }
      }
    }
    mnm::scene::BattleViewer viewer(
        argv[2], {}, mnm::encounter::BattleMode::roster, seed, std::move(req));
    viewer.setCommander(true);
    viewer.show();
    return app.exec();
  }
  if ((argc == 3 || argc == 4 || argc == 5) && (std::string_view(argv[1]) == "--battle" ||
                                  std::string_view(argv[1]) == "--mana-battle" ||
                                  std::string_view(argv[1]) == "--commander-battle" ||
                                  std::string_view(argv[1]) == "--veterancy-battle" ||
                                  std::string_view(argv[1]) == "--roster-battle")) {
    std::uint32_t seed = 17;
    if (argc == 5) {
      const std::string_view input = argv[4];
      const auto parsed = std::from_chars(input.begin(), input.end(), seed);
      if (std::string_view(argv[3]) != "--seed" || parsed.ec != std::errc{} || parsed.ptr != input.end())
        throw std::invalid_argument("Expected --seed and an integer from 0 to 4294967295");
    }
    const auto save = argc == 4 ? std::optional{std::filesystem::path(argv[3])} : std::nullopt;
    using mnm::encounter::BattleMode;
    const bool roster = std::string_view(argv[1]) == "--roster-battle";
    const bool commander = roster || std::string_view(argv[1]) == "--commander-battle";
    const auto mode = roster ? BattleMode::roster :
                      commander || std::string_view(argv[1]) == "--veterancy-battle" ? BattleMode::veterancy :
                      std::string_view(argv[1]) == "--mana-battle" ? BattleMode::power : BattleMode::standard;
    mnm::scene::BattleViewer viewer(argv[2], save, mode, seed);
    if (commander)
      viewer.setCommander(true);
    viewer.show();
    return app.exec();
  }
  if (argc != 3) {
    std::cerr << "Usage: native-encounter-viewer ASSET_ROOT ENCOUNTER_CHECKPOINT\n"
                 "       native-encounter-viewer --realm-battle ASSET_ROOT REALM SECTION [SPECIES_CSV|all] [--seed N]\n"
                 "       native-encounter-viewer --battle|--mana-battle|--veterancy-battle|--commander-battle|--roster-battle ASSET_ROOT [BATTLE_SAVE | --seed N]\n"
                 "       native-encounter-viewer --greenhenge ASSET_ROOT [PREPARED_TERRAIN]\n";
    return 2;
  }
  Viewer viewer(argv[1], argv[2]);
  viewer.show();
  return app.exec();
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return 1;
}
