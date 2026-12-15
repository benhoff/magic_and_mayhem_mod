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

  const auto allSpecies = mnm::shell::parseBattleSpeciesCsv("all");
  check(allSpecies.has_value() && allSpecies->empty(), "parse 'all' species");
  const auto subset = mnm::shell::parseBattleSpeciesCsv("1,5,19,21");
  check(subset.has_value() && subset->size() == 4, "parse 4 species");
  check(!mnm::shell::parseBattleSpeciesCsv("4").has_value(), "reject flyer species 4");
  check(!mnm::shell::parseBattleSpeciesCsv("11").has_value(), "reject undead species 11");
  check(!mnm::shell::parseBattleSpeciesCsv("bad").has_value(), "reject non-numeric species");
}

void testScenarioCatalogAndNativeAudio(const fs::path &install) {
  const auto scenarios = mnm::shell::discoverPureNativeScenarios(install);
  check(scenarios.size() >= 10, "expected featured + discovered realms + legacy modes");
  const auto cf = mnm::shell::findPureNativeScenario(scenarios, "CFsec01");
  check(cf.has_value() && cf->isRealmBattle && cf->realm == "Celtic/Forest" &&
            cf->section == "CFsec01",
        "find CFsec01 by short section name");
  const auto gp = mnm::shell::findPureNativeScenario(scenarios, "Greek/Plains/GPsec01");
  check(gp.has_value() && gp->isRealmBattle && gp->realm == "Greek/Plains",
        "find GPsec01 by full realm/section");
  const auto legacy = mnm::shell::findPureNativeScenario(scenarios, "power");
  check(legacy.has_value() && !legacy->isRealmBattle &&
            legacy->legacyMode == encounter::BattleMode::power,
        "find legacy power scenario");

  mnm::shell::PureNativeBattleAudio audio;
  check(audio.start(install, true), "native battle audio failed to start in silent mode");
  check(audio.running() && audio.silent(), "audio should run on silent clock");
  check(audio.loadedCueCount() >= 10, "expected >= 10 installed Sounds/*.wav cues loaded");
  check(audio.play(mnm::shell::BattleAudioCue::summon), "play summon cue");
  check(audio.playedCount() == 1 && audio.lastCue() == mnm::shell::BattleAudioCue::summon,
        "summon cue telemetry");
  audio.setMuted(true);
  check(audio.muted(), "mute toggle");
  audio.setMuted(false);
  check(!audio.muted(), "unmute toggle");

  mnm::shell::BattleAudioSnapshot before, after;
  after.hits = 1;
  after.deaths = 1;
  after.regeneration = 1;
  audio.observeTransition(before, after);
  check(audio.playedCount() >= 4, "transition observer should trigger hit/death/mana cues");
  audio.stop();
  check(!audio.running(), "audio stop");
}

void testRealmPickerWindowAndAudio(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::roster;
  opts.realmScenario = "Celtic/Forest/CFsec01";
  opts.seed = 17;
  opts.commander = true;
  opts.enableAudio = true;
  opts.silentAudio = true;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  check(window.isSessionReady(), "realm window session failed to initialize");
  check(window.activeScenario().has_value() &&
            window.activeScenario()->id == "Celtic/Forest/CFsec01",
        "active scenario should be CFsec01");
  check(window.session()->battle().has_value() &&
            window.session()->battle()->realmLabel == "Celtic/Forest/CFsec01" &&
            window.session()->battle()->summonSpells.size() == 9,
        "realm battle session should expose CFsec01 and all 9 ground summons");
  check(window.findChild<QComboBox *>("scenarioSelector") != nullptr, "scenarioSelector missing");
  auto *audioBtn = window.findChild<QPushButton *>("audioToggle");
  check(audioBtn != nullptr && audioBtn->isChecked(), "audioToggle missing or unchecked");
  check(window.battleAudio() != nullptr && window.battleAudio()->running() &&
            window.battleAudio()->loadedCueCount() >= 10,
        "PureNativeBattleWindow native audio not running");

  // Summon a Hero (spell 5) via HUD button and confirm audio cue fired.
  const auto playedBefore = window.battleAudio()->playedCount();
  auto *heroBtn = window.findChild<QPushButton *>("Summon Hero");
  check(heroBtn != nullptr, "Summon Hero button missing in realm battle HUD");
  heroBtn->click();
  QApplication::processEvents();
  check(window.battleAudio()->playedCount() > playedBefore,
        "Summon Hero should play native summon WAV cue");

  // Switch scenario live via the Realm picker to Greek Plains (GPsec01).
  check(window.selectScenarioById("Greek/Plains/GPsec01"), "switch to Greek/Plains/GPsec01");
  QApplication::processEvents();
  check(window.session()->battle().has_value() &&
            window.session()->battle()->realmLabel == "Greek/Plains/GPsec01",
        "scenario picker did not switch active session to GPsec01");

  // Toggle audio mute button.
  audioBtn->click();
  QApplication::processEvents();
  check(window.battleAudio()->muted() && audioBtn->text() == QStringLiteral("SFX Off"),
        "audioToggle did not mute battle audio");
}

void testWindowIntegrationAndCoordinateMapping(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::roster;
  opts.seed = 17;
  opts.commander = true;
  opts.silentAudio = true;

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
    testScenarioCatalogAndNativeAudio(fs::path(argv[1]));
    testWindowIntegrationAndCoordinateMapping(fs::path(argv[1]));
    testRealmPickerWindowAndAudio(fs::path(argv[1]));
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
