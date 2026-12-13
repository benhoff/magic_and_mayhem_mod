#pragma once
#include "encounter_scene.hpp"
#include "../native-encounter/encounter.hpp"
#include <QWidget>
#include <functional>

class QLabel;
class QPushButton;
class QTimer;
namespace mnm::scene {
// The widget owns presentation and control state only. Every action is
// admitted by the same EncounterScene used for checkpoint rendering.
class BattleViewer final : public QWidget {
  std::filesystem::path install_;
  std::unique_ptr<EncounterScene> session_;
  std::optional<SceneIdentity> selected_;
  encounter::BattleMode mode_;
  unsigned aiming_ = 0;
  QLabel *canvas_, *summary_, *details_, *message_, *power_;
  QPushButton *play_, *step_, *summon_, *cure_, *sphere_;
  QTimer *timer_;

  void start(std::optional<std::filesystem::path>);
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
                        encounter::BattleMode = encounter::BattleMode::standard);
  const EncounterScene &session() const { return *session_; }
  std::optional<SceneIdentity> selection() const { return selected_; }
};
} // namespace mnm::scene
