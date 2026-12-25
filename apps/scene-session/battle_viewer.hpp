#pragma once

#include "encounter_hud_adapter.hpp"
#include "encounter_scene.hpp"
#include "../gameplay-hud/gameplay_hud.hpp"
#include "../gameplay-hud/native_input_router.hpp"
#include "../native-encounter/encounter_types.hpp"
#include <QWidget>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QLabel;
class QLineEdit;
class QTimer;

namespace mnm::scene {
// The widget owns presentation and control state only. Every action is
// admitted by the same EncounterScene used for checkpoint rendering.
class BattleViewer final : public QWidget {
  std::filesystem::path install_;
  std::unique_ptr<EncounterScene> session_;
  std::vector<SceneIdentity> members_;
  encounter::BattleMode mode_;
  std::optional<encounter::RealmBattleRequest> realmRequest_;
  hud::Formation formation_ = hud::Formation::line;
  hud::Stance stance_ = hud::Stance::aggressive;
  hud::CommanderDirective directive_ = hud::CommanderDirective::none;
  std::optional<unsigned> aiming_;
  std::optional<SceneIdentity> hovered_;
  QPoint hoverPos_;
  QString feedback_;
  std::optional<hud::HudDialogueCard> dialogue_;
  bool commanderEnabled_ = false;
  double speedMultiplier_ = 1.0;
  std::uint64_t hudRevision_ = 0;

  QLabel *canvas_ = nullptr;
  hud::GameplayHudWidget *hud_ = nullptr;
  hud::NativeInputRouter *router_ = nullptr;
  QTimer *timer_ = nullptr;
  QLineEdit *seed_ = nullptr;

  bool friendlyCreature(SceneIdentity) const;
  std::vector<hud::UnitId> pickBoxFriendly(const QRect &bounds) const;
  void selectGroup(std::optional<QRect> bounds);
  void cancel();
  void start(std::optional<std::filesystem::path>, std::uint32_t seed);
  void pause();
  void togglePlayPause();
  void setSpeed(double multiplier);
  void display();
  void refreshHudOnly();
  void action(const std::function<void()> &);
  void handleActorClick(const QPoint &pos, bool shiftToggle);
  void handleActorDoubleClick(const QPoint &pos);
  void handleOrderClick(const QPoint &pos, bool queued);
  void handleAimClick(unsigned spell, const QPoint &pos);
  void handleDirectiveClick(hud::CommanderDirective directive, const QPoint &pos);
  void handleMinimapOrder(hud::CellCoord cell, bool queued);
  void choose(unsigned spell);
  void file(bool save);
  void setDialogue(std::optional<hud::HudDialogueCard> card);

public:
  explicit BattleViewer(std::filesystem::path install,
                        std::optional<std::filesystem::path> checkpoint = {},
                        encounter::BattleMode = encounter::BattleMode::standard,
                        std::uint32_t seed = 17,
                        std::optional<encounter::RealmBattleRequest> realmRequest = {});
  const EncounterScene &session() const { return *session_; }
  const hud::GameplayHudWidget &hud() const { return *hud_; }
  const hud::NativeInputRouter &inputRouter() const { return *router_; }
  void setCommander(bool);
  const auto &members() const { return members_; }
  std::optional<SceneIdentity> selection() const {
    return members_.empty() ? std::nullopt : std::optional{members_.front()};
  }
};
} // namespace mnm::scene
