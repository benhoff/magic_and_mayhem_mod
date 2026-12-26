#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter_combat_api.hpp"
#include "../apps/qt-shell/pure_native_battle_audio.hpp"
#include "../apps/qt-shell/pure_native_battle_entry.hpp"
#include "../apps/qt-shell/pure_native_music_host.hpp"
#include <QApplication>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;

void check(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

bool hasSoundId(const std::vector<mnm::shell::PureNativeBattleAudio::PlayedSoundEvent> &events,
                std::int32_t id) {
  return std::any_of(events.begin(), events.end(), [&](const auto &ev) {
    return ev.soundId == id || ev.concreteSoundId == id;
  });
}

std::size_t countSoundId(
    const std::vector<mnm::shell::PureNativeBattleAudio::PlayedSoundEvent> &events,
    std::int32_t id) {
  return std::size_t(std::count_if(events.begin(), events.end(), [&](const auto &ev) {
    return ev.soundId == id || ev.concreteSoundId == id;
  }));
}

void testVictoryDefeatVoiceParity(const fs::path &assetsRoot) {
  mnm::shell::PureNativeBattleAudio audio;
  check(audio.start(assetsRoot, true), "start silent PureNativeBattleAudio");
  audio.setListener({10.0f, 10.0f, 0u, true, true});
  const mnm::shell::BattleAudioSnapshot::ActiveEventAnchor anchor{
      10.0f, 10.0f, false, true, std::int8_t(0)};

  // 1. Portal-exit victory (no wizard died on this tick): must NOT play Ewiz die (1102)
  //    or non-retail Campaniform Bell (745).
  {
    audio.clearPlayedHistory();
    audio.advanceClockForTests(300u);
    mnm::shell::BattleAudioSnapshot before, after;
    before.result = mnm::scene::BattleResult::playing;
    after.result = mnm::scene::BattleResult::victory;
    before.enemyWizardAlive = false;
    after.enemyWizardAlive = false;
    audio.observeTransition(before, after);
    const auto &evs = audio.recentPlayedEvents();
    check(!hasSoundId(evs, 1102),
          "Portal-exit victory must not play spurious Ewiz die (1102)");
    check(!hasSoundId(evs, 745),
          "Victory transition must not play non-retail Campaniform Bell (745)");
  }

  // 2. Victory on Female enemy wizard death (species 26, voice 4): must play 1202 (Fwiz die),
  //    not hardcoded 1102 (Ewiz die).
  {
    audio.clearPlayedHistory();
    audio.advanceClockForTests(300u);
    mnm::shell::BattleAudioSnapshot before, after;
    before.result = mnm::scene::BattleResult::playing;
    after.result = mnm::scene::BattleResult::victory;
    before.enemyWizardAlive = true;
    before.enemyWizardSpecies = 26u;
    before.enemyWizardVoice = 4u;
    before.enemyWizardPos = anchor;
    after.enemyWizardAlive = false;
    after.deaths = 1u;
    audio.observeTransition(before, after);
    const auto &evs = audio.recentPlayedEvents();
    check(hasSoundId(evs, 1202), "Female enemy wizard death victory must play 1202 (Fwiz die)");
    check(!hasSoundId(evs, 1102), "Female enemy wizard death must not fall back to 1102");
  }

  // 3. Defeat on Middle Cornelius death (species 24, voice 1): must play 496 (Mwiz die) once,
  //    never hardcoded 495 (Ywiz die) twice.
  {
    audio.clearPlayedHistory();
    audio.advanceClockForTests(300u);
    mnm::shell::BattleAudioSnapshot before, after;
    before.result = mnm::scene::BattleResult::playing;
    after.result = mnm::scene::BattleResult::defeat;
    before.playerWizardAlive = true;
    before.playerWizardSpecies = 24u;
    before.playerWizardVoice = 1u;
    before.playerWizardPos = anchor;
    after.playerWizardAlive = false;
    after.deaths = 1u;
    audio.observeTransition(before, after);
    const auto &evs = audio.recentPlayedEvents();
    check(countSoundId(evs, 496) == 1u,
          "Middle Cornelius death defeat must play 496 (Mwiz die) exactly once");
    check(!hasSoundId(evs, 495),
          "Middle Cornelius death defeat must not play Young Cornelius 495");
  }

  // 4. Defeat on Old Cornelius death (species 25, voice 2): must play 497 (Owiz die) once.
  {
    audio.clearPlayedHistory();
    audio.advanceClockForTests(300u);
    mnm::shell::BattleAudioSnapshot before, after;
    before.result = mnm::scene::BattleResult::playing;
    after.result = mnm::scene::BattleResult::defeat;
    before.playerWizardAlive = true;
    before.playerWizardSpecies = 25u;
    before.playerWizardVoice = 2u;
    before.playerWizardPos = anchor;
    after.playerWizardAlive = false;
    after.deaths = 1u;
    audio.observeTransition(before, after);
    const auto &evs = audio.recentPlayedEvents();
    check(countSoundId(evs, 497) == 1u,
          "Old Cornelius death defeat must play 497 (Owiz die) exactly once");
  }

  // 5. KeyCharacter ally death defeat (Hero species 5 dies while player wizard stays alive):
  //    must play Hero die (273), NOT Cornelius Ywiz die (495).
  {
    audio.clearPlayedHistory();
    audio.advanceClockForTests(300u);
    mnm::shell::BattleAudioSnapshot before, after;
    before.result = mnm::scene::BattleResult::playing;
    after.result = mnm::scene::BattleResult::defeat;
    before.playerWizardAlive = true;
    after.playerWizardAlive = true;
    before.aliveBySpecies[5] = 1u;
    before.lastSpeciesPos[5] = anchor;
    after.aliveBySpecies[5] = 0u;
    after.deaths = 1u;
    audio.observeTransition(before, after);
    const auto &evs = audio.recentPlayedEvents();
    check(hasSoundId(evs, 273), "KeyCharacter Hero death defeat must play 273 (Hero die)");
    check(!hasSoundId(evs, 495),
          "KeyCharacter ally death defeat must not play Cornelius Ywiz die (495)");
  }
}

void testFireballNoDoubleExplosionAndStoneNoSpuriousImpact(const fs::path &assetsRoot) {
  mnm::shell::PureNativeBattleAudio audio;
  check(audio.start(assetsRoot, true), "start silent PureNativeBattleAudio");
  audio.setListener({10.0f, 10.0f, 0u, true, true});
  const mnm::shell::BattleAudioSnapshot::ActiveEventAnchor anchor{
      10.0f, 10.0f, false, true, std::int8_t(0)};

  // 1. Fireball (71) detonation when simulation emits effectCue 1013 + areaProjectile vanishes:
  //    must play ONLY 1013 (not a second duplicate 1026 Explode).
  {
    audio.clearPlayedHistory();
    audio.advanceClockForTests(300u);
    mnm::shell::BattleAudioSnapshot before, after;
    before.simulationCueCursor = 0u;
    before.activeExtendedEffects.push_back(
        {0u, 1u, 71u, mnm::command_session::NativeExtendedEffectKind::areaProjectile, anchor});
    after.simulationCueCursor = 1u;
    after.simulationCues.push_back(
        {1u, mnm::encounter::SimulationCueKind::effectCue, 1013u, 0u, 71u, anchor});
    audio.observeTransition(before, after);
    const auto &evs = audio.recentPlayedEvents();
    check(hasSoundId(evs, 1013), "Fireball effectCue 1013 must play");
    check(!hasSoundId(evs, 1026),
          "Fireball vanish must not emit duplicate 1026 Explode when 1013 already played");
  }

  // 2. Brownie Stone (94) projectile vanish: must NOT emit spurious 1002 (Rock hit grass).
  {
    audio.clearPlayedHistory();
    audio.advanceClockForTests(300u);
    mnm::shell::BattleAudioSnapshot before, after;
    before.creatureProjectilesActive = 1u;
    before.activeCreatureProjectiles.push_back({0u, 1u, 94u, anchor, 1u, 0, true});
    after.creatureProjectilesActive = 0u;
    audio.observeTransition(before, after);
    check(!hasSoundId(audio.recentPlayedEvents(), 1002),
          "Brownie Stone (94) projectile vanish must not emit spurious 1002 Rock hit grass");
  }

  // 3. 3D PlaySound3D distance reach: sound at 55 tiles (< MaxSoundDistance = 60) must be audible
  //    (no -450..-600 base attenuation penalty truncating distance below 60 tiles).
  {
    audio.clearPlayedHistory();
    audio.advanceClockForTests(300u);
    const mnm::shell::BattleAudioSnapshot::ActiveEventAnchor far55{
        65.0f, 10.0f, false, true, std::int8_t(0)};
    mnm::shell::BattleAudioSnapshot before, after;
    before.simulationCueCursor = 10u;
    after.simulationCueCursor = 11u;
    after.simulationCues.push_back(
        {11u, mnm::encounter::SimulationCueKind::effectCue, 1046u, 0u, 0u, far55});
    audio.observeTransition(before, after);
    check(hasSoundId(audio.recentPlayedEvents(), 1046),
          "3D sound at 55 tiles (< MaxSoundDistance=60) must remain audible under PE32 spatial math");
  }
}

void testMusicVolumeLogarithmicCurveAndUiInterfaceEnter(const fs::path &assetsRoot) {
  // 1. Music volume logarithmic millibel curve parity with mixer.cpp / MenuMusicController.
  mnm::shell::PureNativeMusicHost music;
  check(music.start(assetsRoot, {}, true), "start silent PureNativeMusicHost");
  music.setMasterVolumeAttenuation(0);
  check(music.state().masterVolume == 65535u, "0 mB attenuation must map to 65535");
  music.setMasterVolumeAttenuation(-5000);
  check(music.state().masterVolume == 0u, "-5000 mB attenuation must mute to 0");
  music.setMasterVolumeAttenuation(-1500);
  const std::uint16_t expectedLog =
      static_cast<std::uint16_t>(std::lround(std::pow(10.0, -1500.0 / 2000.0) * 65535.0));
  const int diff = std::abs(int(music.state().masterVolume) - int(expectedLog));
  check(diff <= 4,
        "Music volume at -1500 mB must use logarithmic dB curve (~" +
            std::to_string(expectedLog) + "), got " +
            std::to_string(music.state().masterVolume));
  music.stop();

  // 2. PureNativeUiAudio::playInterfaceEnter() plays 804 ('Interface start-enter').
  PureNativeUiAudio ui;
  check(ui.start(assetsRoot, true), "start silent PureNativeUiAudio");
  ui.clearPlayedHistory();
  check(ui.playInterfaceEnter(), "playInterfaceEnter must succeed");
  const auto ids = ui.recentPlayedSoundIds();
  check(std::find(ids.begin(), ids.end(), 804) != ids.end(),
        "playInterfaceEnter must play sound ID 804 (Interface start-enter)");
  ui.stop();
}

void testScriptTrapSoundsAndPortalCloseCue(const fs::path &assetsRoot) {
  // Load Celtic Region 5 (which has Sound=1045 Switch, Sound=1046 Door open 1, Sound=1030 Collapse)
  // via loadInstalledCampaignMission, and verify:
  //   1. Portal countdown expiry emits spatial SimulationCueKind::actionAudio 1042 (Portal 3).
  //   2. CampaignMissionSession::applyTrap emits spatial SimulationCueKind::effectCue for TRAP Sound=.
  mnm::encounter::InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 5;
  opts.difficulty = 0;
  opts.seed = 18u;
  opts.regionSeed = 18u;
  opts.autoCompleteDialogue = true;
  auto loaded = mnm::encounter::loadInstalledCampaignMission(assetsRoot, opts);

  // Verify Celtic Region 5 script has TRAP Sound=1045/1046/1030.
  bool sawTrapSoundInScript = false;
  for (const auto &ev : loaded.script.events) {
    if (ev.type == mnm::assets::ScenarioEventType::trap && ev.trap.sound &&
        (*ev.trap.sound == "1045" || *ev.trap.sound == "1046" || *ev.trap.sound == "1030")) {
      sawTrapSoundInScript = true;
      break;
    }
  }
  check(sawTrapSoundInScript, "Celtic Region 5 script must contain TRAP Sound=1045/1046/1030");

  auto mission = loaded.start(18u);
  // Add a timed portal (countdown = 2) and step -> must emit 1042 (Portal 3).
  mnm::encounter::MissionPortal timedPortal;
  timedPortal.open = true;
  timedPortal.countdown = 2;
  timedPortal.arenaPosition = {12, 12, 3};
  mission.addPortal(timedPortal);

  bool sawPortalClose1042 = false;
  for (int i = 0; i < 4; ++i) {
    (void)mission.step();
    for (const auto &cue : mnm::encounter::drainSimulationCues(mission.continuation())) {
      if (cue.kind == mnm::encounter::SimulationCueKind::actionAudio &&
          cue.spellOrCueId == 1042u) {
        sawPortalClose1042 = true;
      }
    }
  }
  check(sawPortalClose1042,
        "Timed portal countdown expiry must emit spatial actionAudio cue 1042 (Portal 3)");

  // Run an end-to-end CampaignMissionSession with an immediate TRAP Sound=1045 & Sound=1046
  // script override and verify applyTrap emits spatial SimulationCueKind::effectCue 1045 & 1046!
  mnm::encounter::InstalledMissionLoadOptions trapOpts;
  trapOpts.realm = "Celtic";
  trapOpts.regionId = 1;
  trapOpts.difficulty = 0;
  trapOpts.seed = 18u;
  trapOpts.regionSeed = 18u;
  trapOpts.autoCompleteDialogue = true;
  trapOpts.scriptOverrideText =
      "[EVENT_1]\n"
      "Valid = True\n"
      "EventType = TRAP\n"
      "NumberOfActions = 1\n"
      "Sound = 1045\n"
      "TrapTarget = LOCATION\n"
      "TerrainEvent = DESTRUCTION\n"
      "[EVENT_2]\n"
      "Valid = True\n"
      "EventType = TRAP\n"
      "NumberOfActions = 1\n"
      "Sound = 1046\n"
      "TrapTarget = LOCATION\n"
      "TerrainEvent = DESTRUCTION\n";
  auto trapLoaded = mnm::encounter::loadInstalledCampaignMission(assetsRoot, trapOpts);
  auto trapMission = trapLoaded.start(18u);
  bool saw1045 = false;
  bool saw1046 = false;
  for (int i = 0; i < 4; ++i) {
    (void)trapMission.step();
    for (const auto &cue : mnm::encounter::drainSimulationCues(trapMission.continuation())) {
      if (cue.kind == mnm::encounter::SimulationCueKind::effectCue) {
        if (cue.spellOrCueId == 1045u)
          saw1045 = true;
        if (cue.spellOrCueId == 1046u)
          saw1046 = true;
      }
    }
  }
  check(saw1045 && saw1046,
        "CampaignMissionSession::applyTrap must emit spatial SimulationCueKind::effectCue "
        "for scripted TRAP Sound=1045 and Sound=1046");
}

void testHeadlessOfflineAudioTraceAndPcmHealth(const fs::path &assetsRoot) {
  mnm::shell::PureNativeBattleAudio audio;
  check(audio.startHeadlessOffline(assetsRoot, 48000u),
        "startHeadlessOffline must succeed on installed assets");
  check(audio.player() != nullptr, "startHeadlessOffline must initialize SoundCatalogPlayer");

  std::vector<mnm::audio::SoundCatalogPlayer::PlayTraceRecord> traced;
  audio.player()->setPlayTraceCallback(
      [&](const mnm::audio::SoundCatalogPlayer::PlayTraceRecord &rec) {
        traced.push_back(rec);
      });

  // Fire concurrent distinct gameplay cues + ambient bed to verify trace capture + headroom.
  for (std::int32_t sid : {701, 726, 418}) {
    (void)audio.player()->playSoundId(sid, 0u, 0, 0, 0u,
                                      mnm::audio::AudioChannel::spells);
  }
  (void)audio.player()->startLoopSoundId(1015, std::nullopt,
                                         mnm::audio::AudioChannel::ambient, -1200, 0);
  check(!traced.empty(), "setPlayTraceCallback must record actual AudioMixer plays");

  std::vector<std::int16_t> pcm;
  double peakAbs = 0.0;
  std::size_t nonZero = 0u;
  for (int tick = 0; tick < 8; ++tick) {
    pcm.clear();
    (void)audio.player()->device().mixStereo(2400u, pcm);
    for (std::int16_t s : pcm) {
      const double a = std::fabs(static_cast<double>(s)) / 32768.0;
      if (a > peakAbs)
        peakAbs = a;
      if (s != 0)
        ++nonZero;
    }
  }
  check(nonZero > 0u, "offline PCM mix must produce audible non-zero samples");
  check(peakAbs <= 0.99,
        "default PureNativeBattleAudio master headroom must prevent hard clipping (> 0.99)");
  audio.stop();
  check(audio.activeLoopCount() == 0u,
        "teardown stop() must leave zero lingering loop voices");
}

void testPe32CastRoutingAndToroidalSpatialAudio(const fs::path &assetsRoot) {
  mnm::shell::PureNativeBattleAudio audio;
  check(audio.start(assetsRoot, true), "start silent PureNativeBattleAudio");
  const mnm::shell::BattleAudioSnapshot::ActiveEventAnchor nearAnchor{
      12.0f, 10.0f, false, true, std::int8_t(0)};

  // 1. Targeted buffs/debuffs (74 Iron Skin -> 749 Particle, 82 Haste -> 701, 83 Excalibur -> 749)
  //    must route through Chaos.exe 0x00571180 PlaySpellCastSound, not UI SpellBoxSound (714/718/748).
  audio.setListener({10.0f, 10.0f, 0u, true, true, 80.0f, 80.0f});
  {
    audio.clearPlayedHistory();
    audio.advanceClockForTests(300u);
    mnm::shell::BattleAudioSnapshot before, after;
    after.activeExtendedEffects.push_back(
        {0u, 1u, 83u, mnm::command_session::NativeExtendedEffectKind::targetedBuff, nearAnchor});
    audio.observeTransition(before, after);
    const auto &evs = audio.recentPlayedEvents();
    check(hasSoundId(evs, 749),
          "Excalibur (83) targetedBuff cast must play 749 (Particle), not UI SpellBoxSound 748");
    check(!hasSoundId(evs, 748),
          "Excalibur (83) targetedBuff cast must not play UI SpellBoxSound 748 on cast");
  }
  {
    audio.clearPlayedHistory();
    audio.advanceClockForTests(300u);
    mnm::shell::BattleAudioSnapshot before, after;
    after.activeExtendedEffects.push_back(
        {1u, 1u, 82u, mnm::command_session::NativeExtendedEffectKind::targetedBuff, nearAnchor});
    audio.observeTransition(before, after);
    const auto &evs = audio.recentPlayedEvents();
    check(hasSoundId(evs, 701),
          "Haste (82) targetedBuff cast must play 701 (Generic spell cast), not 718");
  }

  // 2. Summon SimulationCueKind::cast (1 Brownie -> 701) must NOT be suppressed when summons increments.
  {
    audio.clearPlayedHistory();
    audio.advanceClockForTests(300u);
    mnm::shell::BattleAudioSnapshot before, after;
    before.summons = 0u;
    after.summons = 1u;
    before.simulationCueCursor = 10u;
    after.simulationCueCursor = 11u;
    after.simulationCues.push_back(
        {11u, mnm::encounter::SimulationCueKind::cast, 1u, 0u, 0u, nearAnchor});
    audio.observeTransition(before, after);
    check(hasSoundId(audio.recentPlayedEvents(), 701),
          "Summon SimulationCueKind::cast (1 Brownie) must play 701 even when after.summons > before.summons");
  }

  // 3. Toroidal 3D spatial distance wrapping (Chaos.exe 0x00571310):
  //    listener=(30,5), emitter=(3,66) on an 80x80 map is 33.0 tiles across the Y seam (< 60),
  //    whereas non-toroidal distance is 66.7 (> 60 -> culled).
  {
    mnm::audio::SoundTuning tuning;
    tuning.maxSoundDistance = 60u;
    mnm::audio::SpatialEmitter2D seamEmitter;
    seamEmitter.x = 3.0f;
    seamEmitter.y = 66.0f;
    seamEmitter.baseAttenuation = 0;

    mnm::audio::SpatialListener2D flatListener{30.0f, 5.0f, 0u, true, true, 0.0f, 0.0f};
    const auto flatRes = mnm::audio::computePe32SpatialMix(tuning, flatListener, seamEmitter);
    check(!flatRes.audible, "non-toroidal 66.7-tile emitter must cull beyond MaxSoundDistance=60");

    mnm::audio::SpatialListener2D torusListener{30.0f, 5.0f, 0u, true, true, 80.0f, 80.0f};
    const auto torusRes = mnm::audio::computePe32SpatialMix(tuning, torusListener, seamEmitter);
    check(torusRes.audible && torusRes.distance < 34.0f,
          "toroidal 80x80 cross-seam emitter (dist ~33.0) must remain audible under PE32 spatial math");
  }
  audio.stop();
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  const fs::path assetsRoot =
      argc > 1 ? fs::path(argv[1]) : fs::path("working/game-clean");
  if (!fs::is_directory(assetsRoot)) {
    std::cerr << "Assets root not found: " << assetsRoot << "\n";
    return 2;
  }
  testVictoryDefeatVoiceParity(assetsRoot);
  testFireballNoDoubleExplosionAndStoneNoSpuriousImpact(assetsRoot);
  testMusicVolumeLogarithmicCurveAndUiInterfaceEnter(assetsRoot);
  testScriptTrapSoundsAndPortalCloseCue(assetsRoot);
  testHeadlessOfflineAudioTraceAndPcmHealth(assetsRoot);
  testPe32CastRoutingAndToroidalSpatialAudio(assetsRoot);
  std::cout << "pure-native-audio-parity-test PASSED (victory/defeat voices, fireball/stone SFX, "
               "3D distance reach, toroidal spatial audio, PE32 cast routing, music dB curve, "
               "UI 804, portal close 1042, script trap sounds, offline PCM trace/headroom)\n";
  return 0;
}
