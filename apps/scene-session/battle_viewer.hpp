#pragma once
#include "encounter_scene.hpp"
#include "../native-encounter/encounter.hpp"
#include <QWidget>
#include <functional>

class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;
class QRubberBand;
namespace mnm::scene {
// The widget owns presentation and control state only. Every action is
// admitted by the same EncounterScene used for checkpoint rendering.
class BattleViewer final : public QWidget {
  std::filesystem::path install_;
  std::unique_ptr<EncounterScene> session_;
  std::vector<SceneIdentity> members_;
  QWidget *commands_;
  QRubberBand *band_;
  std::optional<QPoint> drag_;
  encounter::Formation formation_ = encounter::Formation::line;
  encounter::Directive directive_ = encounter::Directive::automatic;
  bool friendlyCreature(SceneIdentity) const;
  void selectGroup(std::optional<QRect> bounds);
  void cancel();
  encounter::BattleMode mode_;
  unsigned aiming_ = 0;
  QLabel *canvas_, *summary_, *details_, *message_, *power_, *commandHint_;
  QPushButton *play_, *step_, *summon_, *faun_, *bloodLust_, *cure_, *sphere_;
  QTimer *timer_;
  QLineEdit *seed_;

  void start(std::optional<std::filesystem::path>, std::uint32_t seed);
  void pause();
  void display();
  void action(const std::function<void()> &);
  void click(int x, int y, bool right, bool queued);
  void choose(unsigned spell);
  void file(bool save);
  bool eventFilter(QObject *, QEvent *) override;

public:
  explicit BattleViewer(std::filesystem::path install,
                        std::optional<std::filesystem::path> checkpoint = {},
                        encounter::BattleMode = encounter::BattleMode::standard,
                        std::uint32_t seed = 17);
  const EncounterScene &session() const { return *session_; }
  void setCommander(bool);
  const auto &members() const { return members_; }
  std::optional<SceneIdentity> selection() const {
    return members_.empty() ? std::nullopt : std::optional{members_.front()};
  }
};
} // namespace mnm::scene
