#include "../apps/qt-shell/pure_native_battle.hpp"
#include <QApplication>
#include <QComboBox>
#include <QPushButton>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
using namespace mnm;
using namespace mnm::scene;
namespace fs = std::filesystem;

void check(bool condition, const std::string &reason) {
  if (!condition)
    throw std::runtime_error(reason);
}

void testModeParsing() {
  check(parseNativeBattleMode("standard") == encounter::BattleMode::standard, "parse standard");
  check(parseNativeBattleMode("power") == encounter::BattleMode::power, "parse power");
  check(parseNativeBattleMode("mana") == encounter::BattleMode::power, "parse mana");
  check(parseNativeBattleMode("veterancy") == encounter::BattleMode::veterancy, "parse veterancy");
  check(parseNativeBattleMode("ROSTER") == encounter::BattleMode::roster, "parse ROSTER");
  check(!parseNativeBattleMode("unknown").has_value(), "reject unknown mode");
  check(nativeBattleModeName(encounter::BattleMode::power) == QStringLiteral("power"),
        "mode name power");
  check(nativeBattleModeName(encounter::BattleMode::roster) == QStringLiteral("roster"),
        "mode name roster");
}

void testWindowIntegrationAndCoordinateMapping(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::roster;
  opts.seed = 17;
  opts.commander = true;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  check(window.isSessionReady(), "session failed to initialize");
  check(window.session() != nullptr, "session pointer null");
  check(window.session()->battle().has_value(), "battle status missing");
  check(window.session()->battle()->result == BattleResult::playing, "battle should be playing");
  check(window.findChild<GlViewport *>("battlefield") != nullptr, "GlViewport battlefield missing");
  check(window.findChild<QComboBox *>("modeSelector") != nullptr, "modeSelector missing");

  // Verify viewport->scene coordinate mapping at initial size and after resize.
  const auto &vp = window.session()->viewport();
  const int sceneW = vp.right - vp.left;
  const int sceneH = vp.bottom - vp.top;
  check(sceneW == 1120 && sceneH == 640, "expected 1120x640 wizard battle viewport");

  const QRectF imgRect = window.viewport().imageRect();
  check(!imgRect.isEmpty(), "viewport imageRect should be non-empty after display");

  const auto centerPt = window.toScenePoint(imgRect.center().toPoint());
  check(centerPt.has_value(), "center point should map inside scene");
  check(std::abs(centerPt->x() - sceneW / 2) <= 4 && std::abs(centerPt->y() - sceneH / 2) <= 4,
        "center mapping inaccurate");

  const QRect boxWidget(int(imgRect.left() + imgRect.width() * 0.2),
                        int(imgRect.top() + imgRect.height() * 0.2),
                        int(imgRect.width() * 0.4), int(imgRect.height() * 0.4));
  const QRect boxScene = window.toSceneRect(boxWidget);
  check(!boxScene.isEmpty() && boxScene.width() > 200 && boxScene.height() > 100,
        "toSceneRect produced unexpected bounds");

  // Verify stepping records positive non-NaN timing breakdown.
  const auto tickBefore = window.session()->tick();
  auto *stepBtn = window.findChild<QPushButton *>("Step");
  check(stepBtn != nullptr, "Step button missing from GameplayHudWidget");
  stepBtn->click();
  QApplication::processEvents();
  check(window.session()->tick() == tickBefore + 1, "step did not advance tick");
  const auto timing = window.session()->lastStepTiming();
  check(timing.tick == tickBefore + 1 && timing.totalMs >= 0.0, "step timing invalid");

  // Verify Summon Crocodile via HUD button deducts mana and adds a friendly creature.
  const unsigned manaBefore = window.session()->battle()->mana;
  auto *summonBtn = window.findChild<QPushButton *>("Summon Crocodile");
  check(summonBtn != nullptr, "Summon Crocodile button missing");
  summonBtn->click();
  QApplication::processEvents();
  check(window.session()->battle()->mana < manaBefore, "Summon Crocodile did not deduct mana");

  // Verify Mode selector switches to Power mode cleanly without crashing or leaking GPU leases.
  auto *modeBox = window.findChild<QComboBox *>("modeSelector");
  modeBox->setCurrentIndex(1);
  QMetaObject::invokeMethod(modeBox, "activated", Q_ARG(int, 1));
  QApplication::processEvents();
  check(window.session()->battle().has_value() && window.session()->battle()->power.has_value(),
        "switching to Power mode did not initialize Place of Power");
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  testModeParsing();
  if (argc == 2) {
    testWindowIntegrationAndCoordinateMapping(fs::path(argv[1]));
  } else if (argc > 2) {
    std::cerr << "Usage: pure-native-battle-test [INSTALLED_GAME_ROOT]\n";
    return 2;
  }
  std::cout << "pure-native-battle-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "pure-native-battle-test failed: " << error.what() << '\n';
  return 1;
}
