#include "pure_native_battle.hpp"
#include "pure_native_battle_replay.hpp"
#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QSurfaceFormat>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace mnm;

namespace {

void check(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

template <typename Fn>
void checkThrows(Fn &&fn, const char *message) {
  bool threw = false;
  try {
    fn();
  } catch (const std::exception &) {
    threw = true;
  }
  if (!threw)
    throw std::runtime_error(std::string("Expected throw: ") + message);
}

void testCommandCodecAndNegativeControls() {
  using namespace mnm::shell;

  // 1. castSpell (self & targeted)
  BattleReplayCommand c1;
  c1.kind = BattleReplayCommandKind::castSpell;
  c1.wizard = {game::Family::creature, 0u, 1u};
  c1.spellId = 71u;
  c1.target = scene::SceneIdentity{game::Family::creature, 3u, 2u};
  const auto b1 = encodeReplayCommand(c1);
  const auto d1 = decodeReplayCommand(b1);
  check(d1.kind == c1.kind && d1.wizard == c1.wizard && d1.spellId == 71u &&
            d1.target.has_value() && *d1.target == *c1.target,
        "castSpell targeted round-trip");

  // 2. castAtCell
  BattleReplayCommand c2;
  c2.kind = BattleReplayCommandKind::castAtCell;
  c2.wizard = {game::Family::creature, 0u, 1u};
  c2.spellId = 58u;
  c2.cell = {12, 15, 1};
  const auto d2 = decodeReplayCommand(encodeReplayCommand(c2));
  check(d2.kind == c2.kind && d2.spellId == 58u && d2.cell == c2.cell, "castAtCell round-trip");

  // 3. moveGroup
  BattleReplayCommand c3;
  c3.kind = BattleReplayCommandKind::moveGroup;
  c3.members = {{game::Family::creature, 0u, 1u}, {game::Family::creature, 4u, 2u}};
  c3.cell = {9, 11, 0};
  c3.formation = encounter::Formation::column;
  c3.queued = true;
  c3.patrol = true;
  const auto d3 = decodeReplayCommand(encodeReplayCommand(c3));
  check(d3.kind == c3.kind && d3.members == c3.members && d3.cell == c3.cell &&
            d3.formation == encounter::Formation::column && d3.queued && d3.patrol,
        "moveGroup round-trip");

  // 4. targetGroup
  BattleReplayCommand c4;
  c4.kind = BattleReplayCommandKind::targetGroup;
  c4.members = {{game::Family::creature, 4u, 2u}};
  c4.target = scene::SceneIdentity{game::Family::creature, 3u, 1u};
  c4.queued = false;
  c4.guard = true;
  const auto d4 = decodeReplayCommand(encodeReplayCommand(c4));
  check(d4.kind == c4.kind && d4.members == c4.members && d4.target == c4.target && !d4.queued &&
            d4.guard,
        "targetGroup round-trip");

  // 5. stopGroup & ackDialogue
  BattleReplayCommand c5;
  c5.kind = BattleReplayCommandKind::stopGroup;
  c5.members = {{game::Family::creature, 0u, 1u}};
  const auto d5 = decodeReplayCommand(encodeReplayCommand(c5));
  check(d5.kind == c5.kind && d5.members == c5.members, "stopGroup round-trip");

  BattleReplayCommand c6;
  c6.kind = BattleReplayCommandKind::ackDialogue;
  c6.dialogueEventId = 42u;
  const auto d6 = decodeReplayCommand(encodeReplayCommand(c6));
  check(d6.kind == c6.kind && d6.dialogueEventId == 42u && !d6.skipDialogueChain,
        "ackDialogue round-trip");

  BattleReplayCommand c6Skip;
  c6Skip.kind = BattleReplayCommandKind::ackDialogue;
  c6Skip.dialogueEventId = 43u;
  c6Skip.skipDialogueChain = true;
  const auto d6Skip = decodeReplayCommand(encodeReplayCommand(c6Skip));
  check(d6Skip.kind == c6Skip.kind && d6Skip.dialogueEventId == 43u && d6Skip.skipDialogueChain,
        "ackDialogue skipDialogueChain round-trip");

  BattleReplayCommand c7;
  c7.kind = BattleReplayCommandKind::missionInterface;
  c7.updateSelection = true;
  c7.selectedActorName = "Cornelius";
  c7.selectedCreatureType = 1;
  c7.tutorialSpellId = 1;
  c7.interfaceCommand = "SPELL_SELECTED";
  const auto d7 = decodeReplayCommand(encodeReplayCommand(c7));
  check(d7.kind == c7.kind && d7.updateSelection && d7.selectedActorName == "Cornelius" &&
            d7.selectedCreatureType == 1 && d7.tutorialSpellId == 1 &&
            d7.interfaceCommand == "SPELL_SELECTED",
        "missionInterface round-trip");

  BattleReplayCommand c8;
  c8.kind = BattleReplayCommandKind::activateArtifact;
  c8.wizard = {game::Family::creature, 0u, 1u};
  c8.spellId = 2u;
  const auto d8 = decodeReplayCommand(encodeReplayCommand(c8));
  check(d8.kind == c8.kind && d8.wizard == c8.wizard && d8.spellId == 2u,
        "activateArtifact round-trip");

  // Negative controls: bad magic, bad version, truncation, trailing bytes.
  auto badMagic = b1;
  badMagic[0] = 'X';
  checkThrows([&] { (void)decodeReplayCommand(badMagic); }, "bad magic");

  auto badVer = b1;
  badVer[4] = 99u;
  checkThrows([&] { (void)decodeReplayCommand(badVer); }, "unsupported version");

  auto truncated = b1;
  truncated.pop_back();
  checkThrows([&] { (void)decodeReplayCommand(truncated); }, "truncated payload");

  auto trailing = b1;
  trailing.push_back(0x00u);
  checkThrows([&] { (void)decodeReplayCommand(trailing); }, "trailing garbage");
}

void testLiveRecordSavePlaybackAndKeyframeSeek(const fs::path &install, const fs::path &tmpDir) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::roster;
  opts.realmScenario = "Celtic/Forest/CFsec01";
  opts.seed = 31415u;
  opts.commander = true;
  opts.enableAudio = true;
  opts.silentAudio = true;

  PureNativeBattleWindow window(opts);
  window.resize(1100, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  check(window.isSessionReady(), "battle window failed to initialize");
  check(!window.isReplayMode(), "fresh battle should not be in replay mode");
  check(window.replayController().isRecording(), "live battle must start recording automatically");
  auto *replayBar = window.findChild<QWidget *>("replayBar");
  auto *saveReplayBtn = window.findChild<QPushButton *>("saveReplayButton");
  check(replayBar != nullptr && replayBar->isHidden(), "replayBar hidden during live play");
  check(saveReplayBtn != nullptr && !saveReplayBtn->isHidden(), "saveReplayButton visible in live play");

  // Tighten keyframe interval to 15 ticks so a 45-tick battle writes multiple real keyframes.
  window.replayController().setKeyframeIntervalTicks(15u);

  auto *stepBtn = window.findChild<QPushButton *>("Step");
  check(stepBtn != nullptr, "Step button missing");

  // Step 5 ticks, issue a real summon spell cast via HUD spell signal (spell 18 = Brownie/Troop),
  // then step to tick 20, issue a minimap move order, and step to tick 45!
  for (int i = 0; i < 5; ++i)
    stepBtn->click();
  QApplication::processEvents();
  check(window.session()->tick() == 5u, "expected tick 5");

  const auto statusBeforeCast = window.session()->battle();
  check(statusBeforeCast && !statusBeforeCast->summonSpells.empty(), "expected summon spells");
  const unsigned summonId = statusBeforeCast->summonSpells.front().spellId;
  Q_EMIT const_cast<mnm::hud::GameplayHudWidget &>(window.hud()).spellCastRequested(summonId);
  QApplication::processEvents();
  check(window.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(summonId),
        "summon spell button must enter targeting mode before placement");
  {
    const auto wizPos0 =
        window.session()->committed().world.creatures.at(statusBeforeCast->wizard.slot).ai.position;
    for (int r = 1; r <= 6 && window.replayController().recordedInputCount() < 1u; ++r) {
      for (int dy = -r; dy <= r && window.replayController().recordedInputCount() < 1u; ++dy) {
        for (int dx = -r; dx <= r && window.replayController().recordedInputCount() < 1u; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != r)
            continue;
          const auto sp =
              window.session()->projectCellToScreen({wizPos0.x + dx, wizPos0.y + dy, wizPos0.z});
          if (!sp)
            continue;
          const auto wp = window.toWidgetPoint(*sp);
          if (!wp)
            continue;
          Q_EMIT const_cast<mnm::hud::NativeInputRouter &>(window.inputRouter())
              .aimClickRequested(summonId, *wp);
          QApplication::processEvents();
        }
      }
    }
  }
  check(window.replayController().recordedInputCount() == 1u,
        "targeted summon spell placement must be recorded as semantic input");

  for (int i = 0; i < 15; ++i)
    stepBtn->click();
  QApplication::processEvents();
  check(window.session()->tick() == 20u, "expected tick 20");
  check(window.replayController().recordedCheckpointCount() >= 1u,
        "keyframe checkpoint must be recorded at tick 15");

  // Issue a minimap move order for the wizard (or summoned creature) at tick 20 to an open nearby cell.
  const auto wizPos =
      window.session()->committed().world.creatures.at(statusBeforeCast->wizard.slot).ai.position;
  for (int r = 1; r <= 6 && window.replayController().recordedInputCount() < 2u; ++r) {
    for (int dy = -r; dy <= r && window.replayController().recordedInputCount() < 2u; ++dy) {
      for (int dx = -r; dx <= r && window.replayController().recordedInputCount() < 2u; ++dx) {
        if (std::abs(dx) != r && std::abs(dy) != r)
          continue;
        Q_EMIT const_cast<mnm::hud::GameplayHudWidget &>(window.hud())
            .minimapOrderRequested({wizPos.x + dx, wizPos.y + dy, wizPos.z}, false);
        QApplication::processEvents();
      }
    }
  }
  if (window.replayController().recordedInputCount() < 2u) {
    std::cerr << "DEBUG wizPos=(" << wizPos.x << "," << wizPos.y << "," << wizPos.z
              << ") members=" << window.members().size()
              << " result=" << int(window.session()->battle()->result)
              << " tick=" << window.session()->tick() << "\n";
  }
  check(window.replayController().recordedInputCount() == 2u,
        "minimap move order must be recorded as semantic input");

  for (int i = 0; i < 25; ++i)
    stepBtn->click();
  QApplication::processEvents();
  check(window.session()->tick() == 45u, "expected tick 45");
  check(window.replayController().recordedCheckpointCount() == 3u,
        "expected 3 keyframe checkpoints at ticks 15, 30, 45");

  const auto [recordedFinalSnap, recordedFinalHash] =
      mnm::shell::captureReplaySnapshotAndHash(*window.session());
  (void)recordedFinalSnap;

  const fs::path replayFile = tmpDir / "cfsec01-recorded.mnr";
  QString saveErr;
  check(window.saveReplayTo(replayFile, &saveErr), "saveReplayTo failed");
  check(fs::exists(replayFile), "saved .mnr file missing");

  // Reload into Replay Viewer mode on the SAME window!
  QString loadErr;
  check(window.loadReplayFrom(replayFile, &loadErr), "loadReplayFrom failed");
  QApplication::processEvents();
  check(window.isReplayMode(), "window must enter replay mode");
  check(!replayBar->isHidden(), "replayBar must be visible in replay mode");
  check(saveReplayBtn->isHidden(), "saveReplayButton must hide in replay mode");
  check(window.session()->tick() == 0u, "replay must start at tick 0");
  check(window.replayController().finalTick() == 45u, "replay finalTick must be 45");

  // Negative control: player spell cast must be blocked (read-only) during replay playback!
  const auto manaBeforeBlocked = window.session()->battle()->mana;
  Q_EMIT const_cast<mnm::hud::GameplayHudWidget &>(window.hud()).spellCastRequested(summonId);
  QApplication::processEvents();
  check(window.session()->battle()->mana == manaBeforeBlocked,
        "spell cast must be blocked in read-only Replay Viewer");

  // Pan camera freely before stepping & seeking; verify camera survives keyframe seek!
  const auto camBeforePan = window.session()->scene().camera();
  window.session()->scene(); // read-only check
  const_cast<mnm::scene::EncounterScene *>(window.session())->pan(3, 2);
  const auto camAfterPan = window.session()->scene().camera();
  check(camAfterPan.column != camBeforePan.column || camAfterPan.row != camBeforePan.row,
        "free camera pan must work in Replay Viewer");

  // Step forward 45 ticks via replayStepButton and verify bit-exact final state hash!
  auto *replayStepBtn = window.findChild<QPushButton *>("replayStepButton");
  auto *replayVerifyLbl = window.findChild<QLabel *>("replayVerifyLabel");
  auto *replayScrubber = window.findChild<QSlider *>("replayScrubber");
  check(replayStepBtn != nullptr && replayVerifyLbl != nullptr && replayScrubber != nullptr,
        "replay bar controls missing");
  for (int i = 0; i < 45; ++i)
    replayStepBtn->click();
  QApplication::processEvents();

  check(window.session()->tick() == 45u, "replay playback must reach tick 45");
  check(window.replayController().atEnd(), "replay must report atEnd() at tick 45");
  check(!window.replayController().lastDesync().has_value(),
        "replay playback must have zero desyncs");
  check(window.replayController().verifiedCheckpointCount() >= 3u,
        "all 3 keyframe checkpoints must verify cleanly");
  check(window.replayController().finalHashVerified(),
        "final state hash must verify identically");
  check(replayVerifyLbl->text().contains(QStringLiteral("Verified")),
        "replayVerifyLabel must display Verified");
  check(replayScrubber->value() == 45, "scrubber must track tick 45");

  const auto [replayedFinalSnap, replayedFinalHash] =
      mnm::shell::captureReplaySnapshotAndHash(*window.session());
  (void)replayedFinalSnap;
  check(replayedFinalHash == recordedFinalHash,
        "replayed tick-45 state hash must match recorded tick-45 hash bit-for-bit");

  // Scrub backward across keyframes (45 -> 22 -> 0 -> 38 -> 45) and confirm camera preservation + hash match!
  check(window.seekReplayTo(22u), "seek back to tick 22 failed");
  QApplication::processEvents();
  check(window.session()->tick() == 22u, "seekReplayTo(22) tick mismatch");
  check(!window.replayController().lastDesync().has_value(), "no desync after seek to 22");
  const auto camAfterSeek = window.session()->scene().camera();
  check(camAfterSeek.column == camAfterPan.column && camAfterSeek.row == camAfterPan.row &&
            camAfterSeek.view == camAfterPan.view,
        "free camera position must be preserved across keyframe seek");

  check(window.seekReplayTo(38u), "seek forward across tick-30 keyframe to 38 failed");
  QApplication::processEvents();
  check(window.session()->tick() == 38u && !window.replayController().lastDesync().has_value(),
        "seek to 38 must land cleanly without desync");

  check(window.seekReplayTo(45u), "seek to final tick 45 failed");
  QApplication::processEvents();
  check(window.replayController().finalHashVerified() &&
            !window.replayController().lastDesync().has_value(),
        "seek to final tick 45 must verify final hash");

  // Verify directory scanner picks up valid .mnr replays and ignores corrupt/symlink files.
  const fs::path scanDir = tmpDir / "scan-replays";
  fs::create_directories(scanDir);
  fs::copy_file(replayFile, scanDir / "valid.mnr", fs::copy_options::overwrite_existing);
  fs::create_symlink(scanDir / "valid.mnr", scanDir / "symlink.mnr");
  const auto scanned = scanSavedBattleReplays(scanDir);
  check(scanned.size() == 1u && scanned[0].filename == "valid.mnr" && scanned[0].finalTick == 45u &&
            scanned[0].inputCount == 2u && scanned[0].checkpointCount == 3u,
        "scanSavedBattleReplays must list valid .mnr and skip symlinks");

  // Regression: commands recorded while paused AT finalTick (e.g. spell cast right before
  // clicking Save Replay) must be applied before verifying finalStateHash on playback & seek.
  PureNativeBattleOptions pausedOpts;
  pausedOpts.assetsRoot = install;
  pausedOpts.realmScenario = std::string("spellbook:CFsec01");
  pausedOpts.seed = 4321u;
  pausedOpts.enableAudio = false;
  pausedOpts.silentAudio = true;
  PureNativeBattleWindow pausedWin(pausedOpts);
  pausedWin.resize(960, 700);
  pausedWin.show();
  pausedWin.initializeForTests();
  QApplication::processEvents();
  pausedWin.replayController().setKeyframeIntervalTicks(10u);
  auto *pausedStepBtn = pausedWin.findChild<QPushButton *>("Step");
  check(pausedStepBtn != nullptr && pausedWin.session() != nullptr, "paused replay session missing");
  for (int i = 0; i < 10; ++i)
    pausedStepBtn->click();
  QApplication::processEvents();
  check(pausedWin.session()->tick() == 10u, "expected paused tick 10");

  // Issue a command AT finalTick (10) right before saving without stepping further.
  const auto pStatus = *pausedWin.session()->battle();
  const auto pWizPos =
      pausedWin.session()->committed().world.creatures.at(pStatus.wizard.slot).ai.position;
  for (int r = 1; r <= 6 && pausedWin.replayController().recordedInputCount() < 1u; ++r) {
    for (int dy = -r; dy <= r && pausedWin.replayController().recordedInputCount() < 1u; ++dy) {
      for (int dx = -r; dx <= r && pausedWin.replayController().recordedInputCount() < 1u; ++dx) {
        if (std::abs(dx) != r && std::abs(dy) != r)
          continue;
        Q_EMIT const_cast<mnm::hud::GameplayHudWidget &>(pausedWin.hud())
            .minimapOrderRequested({pWizPos.x + dx, pWizPos.y + dy, pWizPos.z}, false);
        QApplication::processEvents();
      }
    }
  }
  check(pausedWin.replayController().recordedInputCount() == 1u,
        "paused finalTick command must be recorded at tick 10");

  const auto [finalTickSnap, finalTickHash] =
      mnm::shell::captureReplaySnapshotAndHash(*pausedWin.session());
  (void)finalTickSnap;
  const fs::path finalTickReplay = tmpDir / "final-tick-cmd.mnr";
  QString finalTickErr;
  check(pausedWin.saveReplayTo(finalTickReplay, &finalTickErr),
        "saveReplayTo with finalTick command failed");
  check(pausedWin.loadReplayFrom(finalTickReplay, &finalTickErr),
        "loadReplayFrom with finalTick command failed");
  auto *pausedReplayStep = pausedWin.findChild<QPushButton *>("replayStepButton");
  check(pausedReplayStep != nullptr, "replayStepButton missing");
  for (int i = 0; i < 10; ++i)
    pausedReplayStep->click();
  QApplication::processEvents();
  check(pausedWin.replayController().atEnd() && pausedWin.replayController().finalHashVerified() &&
            !pausedWin.replayController().lastDesync().has_value(),
        "replay with command recorded at finalTick must verify cleanly without desync");
  const auto [replayedFinalTickSnap, replayedFinalTickHash] =
      mnm::shell::captureReplaySnapshotAndHash(*pausedWin.session());
  (void)replayedFinalTickSnap;
  check(replayedFinalTickHash == finalTickHash,
        "replayed finalTick hash must match recorded hash bit-for-bit");
  check(pausedWin.seekReplayTo(0u) && pausedWin.seekReplayTo(10u) &&
            pausedWin.replayController().finalHashVerified() &&
            !pausedWin.replayController().lastDesync().has_value(),
        "seeking to finalTick with paused-at-finalTick command must verify without desync");
}

} // namespace

int main(int argc, char **argv) {
  QSurfaceFormat fmt;
  fmt.setVersion(3, 3);
  fmt.setProfile(QSurfaceFormat::CoreProfile);
  QSurfaceFormat::setDefaultFormat(fmt);

  QApplication app(argc, argv);
  const fs::path install = (argc > 1) ? fs::path(argv[1]) : fs::path("working/game-nocd");
  const fs::path tmpDir =
      fs::temp_directory_path() / ("mnm-pure-native-battle-replay-test-" + std::to_string(::getpid()));
  fs::remove_all(tmpDir);
  fs::create_directories(tmpDir);

  try {
    testCommandCodecAndNegativeControls();
    testLiveRecordSavePlaybackAndKeyframeSeek(install, tmpDir);
    fs::remove_all(tmpDir);
    std::cout << "pure-native-battle-replay-test: all checks passed\n";
    return 0;
  } catch (const std::exception &ex) {
    fs::remove_all(tmpDir);
    std::cerr << "pure-native-battle-replay-test FAILED: " << ex.what() << '\n';
    return 1;
  }
}
