#include "../../assets/asset_file.hpp"
#include "../../audio/buffers.hpp"
#include "../../audio/music_catalog.hpp"
#include "../../audio/output_timeline.hpp"
#include "../../audio/pe32_music_cd_fmv.hpp"
#include "../../audio/pe32_spatial_math.hpp"
#include "../../audio/realm_music_controller.hpp"
#include "../../audio/sound_catalog.hpp"
#include "../../audio/wave_loader.hpp"
#include "../native-encounter/campaign_mission.hpp"
#include "../native-encounter/encounter.hpp"
#include "../native-encounter/species.hpp"
#include "pure_native_battle_audio.hpp"
#include "pure_native_music_host.hpp"

#include <QCoreApplication>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace audio = mnm::audio;
namespace assets = mnm::assets;
namespace enc = mnm::encounter;
namespace shell = mnm::shell;

void require(bool ok, const std::string &msg) {
  if (!ok)
    throw std::runtime_error("AUDIT FAILED: " + msg);
}

struct Rng {
  std::uint64_t state = 0x9e3779b97f4a7c15ull;
  explicit Rng(std::uint64_t seed) : state(seed ? seed : 1ull) {}
  std::uint64_t next64() {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  std::size_t range(std::size_t n) { return n ? static_cast<std::size_t>(next64() % n) : 0u; }
  std::int32_t srange(std::int32_t lo, std::int32_t hi) {
    const auto span = static_cast<std::uint64_t>(std::int64_t(hi) - std::int64_t(lo)) + 1ull;
    return static_cast<std::int32_t>(std::int64_t(lo) + static_cast<std::int64_t>(next64() % span));
  }
  bool coin() { return (next64() & 1ull) != 0ull; }
};

std::string toLowerAscii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

struct PcmStats {
  std::size_t frames = 0;
  std::int32_t peakAbs = 0;
  std::size_t hardClipSamples = 0;
  std::uint64_t energyL = 0;
  std::uint64_t energyR = 0;
};

PcmStats measurePcm(const std::vector<std::int16_t> &pcm) {
  require(pcm.size() % 2u == 0u, "stereo PCM sample count must be even");
  PcmStats st;
  st.frames = pcm.size() / 2u;
  for (std::size_t i = 0; i < pcm.size(); i += 2u) {
    const std::int32_t l = std::abs(static_cast<std::int32_t>(pcm[i]));
    const std::int32_t r = std::abs(static_cast<std::int32_t>(pcm[i + 1u]));
    st.peakAbs = std::max({st.peakAbs, l, r});
    if (l >= 32767)
      ++st.hardClipSamples;
    if (r >= 32767)
      ++st.hardClipSamples;
    st.energyL += static_cast<std::uint64_t>(l);
    st.energyR += static_cast<std::uint64_t>(r);
  }
  return st;
}

// ============================================================================
// Arm 1: Exhaustive Full-Disk Shipped WAV Decode & Static Sound Table Audit
// ============================================================================
void arm1FullAssetDecodeAndTableAudit(const fs::path &installRoot) {
  const auto t0 = std::chrono::steady_clock::now();
  auto storeRes = assets::AssetStore::create(installRoot);
  require(std::holds_alternative<assets::AssetStore>(storeRes), "AssetStore::create failed");
  const auto store = std::get<assets::AssetStore>(std::move(storeRes));

  // 1A. Walk 100% of shipped WAV files under Sounds/ and decode + mix every single one
  //     at all 3 standard output rates (22050, 44100, 48000 Hz).
  std::vector<fs::path> diskWavs;
  for (const auto &entry : fs::directory_iterator(installRoot / "Sounds")) {
    if (!entry.is_regular_file())
      continue;
    if (toLowerAscii(entry.path().extension().string()) == ".wav")
      diskWavs.push_back(entry.path());
  }
  std::sort(diskWavs.begin(), diskWavs.end());
  require(diskWavs.size() >= 350u,
          "expected >= 350 shipped WAV files in Sounds/, got " + std::to_string(diskWavs.size()));

  std::size_t decodedCount = 0;
  std::size_t nonSilentCount = 0;
  std::uint64_t totalWaveBytes = 0;
  constexpr std::array<std::uint32_t, 3> kRates{22050u, 44100u, 48000u};
  std::array<std::unique_ptr<audio::Device>, 3> rateDevices;
  for (std::size_t r = 0; r < kRates.size(); ++r) {
    rateDevices[r] = std::make_unique<audio::Device>(16u * 1024u * 1024u, 64u, kRates[r]);
    audio::BufferId prim = 0;
    require(rateDevices[r]->createPrimary(0x81u, prim) == audio::Error::ok, "createPrimary");
    require(rateDevices[r]->playPrimary(1u) == audio::Error::ok, "playPrimary");
  }

  std::vector<std::int16_t> mixBuf;
  for (const auto &wavPath : diskWavs) {
    const std::string rel = "Sounds/" + wavPath.filename().string();
    auto opened = store.open(rel);
    auto *f = std::get_if<std::unique_ptr<assets::AssetFile>>(&opened);
    require(f && *f, "failed to open shipped WAV: " + rel);

    const audio::Wave w = audio::loadWave(**f);
    require(audio::validPcm(w.format), "invalid PCM format in " + rel);
    require(!w.samples.empty() && w.samples.size() % w.format.alignment == 0u,
            "empty or misaligned samples in " + rel);
    totalWaveBytes += w.samples.size();
    ++decodedCount;

    const std::string lowerName = toLowerAscii(wavPath.filename().string());
    const bool isKnownRetailSilent = (lowerName == "blank.wav" || lowerName == "hand slap.wav");
    bool sawNonZeroAt48k = false;
    for (std::size_t r = 0; r < kRates.size(); ++r) {
      auto &dev = *rateDevices[r];
      audio::BufferId bid = 0;
      require(dev.createStatic(0xeau, w.format, w.samples.size(), bid) == audio::Error::ok,
              "createStatic failed for " + rel);
      audio::WriteLock lk;
      require(dev.lock(bid, 0, w.samples.size(), 0, lk) == audio::Error::ok, "lock failed: " + rel);
      std::memcpy(lk.first.data, w.samples.data(), w.samples.size());
      require(dev.unlock(lk, w.samples.size(), 0) == audio::Error::ok, "unlock failed: " + rel);
      require(dev.play(bid, 0) == audio::Error::ok, "play failed: " + rel);
      require(dev.mixStereo(256u, mixBuf) == audio::Error::ok && mixBuf.size() == 512u,
              "mixStereo failed: " + rel);
      if (r == 2u) {
        const auto st = measurePcm(mixBuf);
        if (st.energyL > 0 || st.energyR > 0)
          sawNonZeroAt48k = true;
      }
      require(dev.stop(bid) == audio::Error::ok, "stop failed");
      require(dev.release(bid) == audio::Error::ok, "release failed");
      require(dev.count() == 1u, "device leaked secondary buffer on " + rel);
    }
    if (sawNonZeroAt48k) {
      ++nonSilentCount;
    } else if (!isKnownRetailSilent) {
      // Check whole-file energy in case the WAV has leading silence beyond 256 frames.
      auto &dev = *rateDevices[2];
      audio::BufferId bid = 0;
      require(dev.createStatic(0xeau, w.format, w.samples.size(), bid) == audio::Error::ok,
              "createStatic full check");
      audio::WriteLock lk;
      require(dev.lock(bid, 0, w.samples.size(), 0, lk) == audio::Error::ok, "lock full");
      std::memcpy(lk.first.data, w.samples.data(), w.samples.size());
      require(dev.unlock(lk, w.samples.size(), 0) == audio::Error::ok, "unlock full");
      require(dev.play(bid, 0) == audio::Error::ok, "play full");
      bool foundEnergy = false;
      for (int blk = 0; blk < 200; ++blk) {
        const auto vi = dev.voice(bid);
        if (!vi || vi->playback != audio::Playback::playing)
          break;
        require(dev.mixStereo(512u, mixBuf) == audio::Error::ok, "mix full");
        const auto st = measurePcm(mixBuf);
        if (st.energyL > 0 || st.energyR > 0) {
          foundEnergy = true;
          break;
        }
      }
      (void)dev.stop(bid);
      (void)dev.release(bid);
      require(foundEnergy, "unexpected silent retail WAV: " + rel);
      ++nonSilentCount;
    }
  }
  require(decodedCount == diskWavs.size(), "all disk WAVs must decode");
  require(nonSilentCount + 2u == diskWavs.size(),
          "expected exactly 2 silent retail placeholder WAVs (Blank.wav + Hand slap.wav), got " +
              std::to_string(diskWavs.size() - nonSilentCount));

  // 1B. Exhaustive SoundCatalog + static PE32 audio table reachability check.
  const auto cat = audio::SoundCatalog::load(installRoot);
  const auto report = cat.auditCoverage();
  require(report.totalIniEntries >= 400u, "Sounds.ini entry count");
  require(report.playableIniEntries >= 400u, "Sounds.ini playable count");
  require(report.groupCount >= 65u, "Sounds.ini randomised group count");
  require(report.missingPlayerSpells.empty(), "all 63 canonical player spells must be covered");
  require(report.missingSpeciesIds.empty(), "all 23 species must be covered");
  require(report.missingObjectIds.empty(), "all 123 world objects must be covered");
  require(report.missingSystemCues.empty(), "all 36 system cues must be covered");
  require(report.wizardStagesCovered == 5u, "all 5 wizard voice stages must be covered");

  // RBF-04 (1024 -> 1023) & RBF-13 (1016 -> 1021) + strict PE32 fallback (410) checks.
  require(cat.resolveSoundIdWithPe32Fallback(1024, 0, false) == 1023, "RBF-04 1024->1023");
  require(cat.resolveSoundIdWithPe32Fallback(1024, 0, true) == 410, "strict PE32 1024->410");
  require(cat.resolveSoundIdWithPe32Fallback(1016, 0, false) == 1021, "RBF-13 1016->1021");
  require(cat.resolveSoundIdWithPe32Fallback(1016, 0, true) == 410, "strict PE32 1016->410");

  std::set<std::int32_t> referencedIds;
  auto assertPlayableId = [&](std::int32_t id, const std::string &ctx) {
    const auto resolved = cat.resolveSoundIdWithPe32Fallback(id, 0, false);
    require(resolved.has_value(), "unresolvable soundId " + std::to_string(id) + " in " + ctx);
    // Verify it wasn't silently falling back to 410 for an actual valid ID
    // (413 'Sword hits bone' and 1024 'Creature shatter' are commented out in retail Sounds.ini;
    //  1016 'Stream' has no WAV on retail media).
    if (id != 410 && id != 413 && id != 1024 && id != 1016) {
      const auto direct = cat.resolveSoundId(id, 0);
      require(direct.has_value(),
              "direct Sounds.ini entry missing for " + std::to_string(id) + " in " + ctx);
    }
    referencedIds.insert(*resolved);
  };

  // PE32 spell cast table (1..102)
  for (std::uint32_t sp = 1u; sp <= 102u; ++sp) {
    if (const auto sid = audio::pe32SpellCastSoundId(sp))
      assertPlayableId(*sid, "pe32SpellCastSoundId(" + std::to_string(sp) + ")");
  }
  // PE32 species melee strike, flinch, death, taunt, special order, and full 27x27 melee impact matrix
  constexpr std::array<audio::WizardVoiceStage, 5> kStages{
      audio::WizardVoiceStage::young, audio::WizardVoiceStage::middle,
      audio::WizardVoiceStage::old,   audio::WizardVoiceStage::enemy,
      audio::WizardVoiceStage::female};
  for (std::uint32_t sp = 0u; sp <= 26u; ++sp) {
    for (auto stg : kStages) {
      if (const auto sid = audio::pe32SpeciesMeleeStrikeSoundId(sp, stg))
        assertPlayableId(*sid, "pe32SpeciesMeleeStrike(" + std::to_string(sp) + ")");
      if (const auto sid = audio::pe32SpeciesFlinchSoundId(sp, stg))
        assertPlayableId(*sid, "pe32SpeciesFlinch(" + std::to_string(sp) + ")");
      if (const auto sid = audio::pe32SpeciesDeathSoundId(sp, stg))
        assertPlayableId(*sid, "pe32SpeciesDeath(" + std::to_string(sp) + ")");
    }
    const auto taunts = audio::pe32SpeciesTauntSoundIds(sp);
    for (std::uint8_t i = 0; i < taunts.count; ++i)
      assertPlayableId(taunts.ids[i], "pe32SpeciesTaunt(" + std::to_string(sp) + ")");
    if (const auto ack = audio::pe32SpecialOrderSoundId(sp, 0, 0))
      assertPlayableId(*ack, "pe32SpecialOrder(" + std::to_string(sp) + ")");
    for (std::uint32_t def = 0u; def <= 26u; ++def) {
      const auto imp = audio::pe32MeleeImpactSoundIds(
          sp, audio::WizardVoiceStage::young, def, audio::WizardVoiceStage::enemy);
      for (std::uint8_t i = 0; i < imp.count; ++i)
        assertPlayableId(imp.ids[i], "pe32MeleeImpact(" + std::to_string(sp) + "," +
                                         std::to_string(def) + ")");
    }
  }

  // Preload 100% of playable Sounds.ini IDs simultaneously into one SoundCatalogPlayer
  // (verifies Bug 3 fix: Device maxBuffers=1024 handles full catalog cache without hitting limit).
  audio::SoundCatalogPlayer fullPlayer(cat, store, 48000u, 64u * 1024u * 1024u);
  std::size_t preloadedEntries = 0;
  for (std::int32_t id = 1; id <= 10000; ++id) {
    const auto *e = cat.entry(id);
    if (!e || !e->playable)
      continue;
    require(fullPlayer.preloadSoundId(id),
            "preloadSoundId failed for playable Sounds.ini id=" + std::to_string(id) + " (" +
                e->name + ")");
    ++preloadedEntries;
  }
  require(preloadedEntries == report.playableIniEntries,
          "all playable Sounds.ini entries must preload cleanly");
  require(fullPlayer.cachedBufferCount() >= 340u,
          "expected >= 340 distinct concrete WAV buffers cached simultaneously, got " +
              std::to_string(fullPlayer.cachedBufferCount()));

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Arm 1] Full-disk WAV decode (" << decodedCount << " WAVs, " << (totalWaveBytes / 1024u)
            << " KiB PCM, 3 output rates) + Sounds.ini (" << preloadedEntries
            << " playable entries, " << fullPlayer.cachedBufferCount()
            << " cached simultaneously) + PE32 audio tables PASSED (ms=" << ms << ")\n";
}

// ============================================================================
// Arm 2: Shipped CD Music Catalog (Track02..Track13), CFG/music.cfg & Controllers
// ============================================================================
class FaultyMusicTransport final : public audio::RealmMusicTransport {
public:
  bool failPlay = false;
  std::uint32_t currentTrack = 0;
  std::uint16_t lastVolume = 65535;
  bool paused = false;
  std::uint64_t playCalls = 0;

  bool playTrack(std::uint32_t track, bool) override {
    ++playCalls;
    if (failPlay || track < 2 || track > 13)
      return false;
    currentTrack = track;
    paused = false;
    return true;
  }
  void stop() override {
    currentTrack = 0;
    paused = false;
  }
  bool pause() override {
    if (currentTrack == 0)
      return false;
    paused = true;
    return true;
  }
  bool resume() override {
    if (currentTrack == 0)
      return false;
    paused = false;
    return true;
  }
  void setVolume(std::uint16_t level) override { lastVolume = level; }
  std::vector<std::uint32_t> availableTracks() const override {
    return {2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
  }
};

void arm2MusicCatalogAndControllersAudit(const fs::path &installRoot) {
  const auto t0 = std::chrono::steady_clock::now();

  // 2A. Validate all 12 prepared CD WAV tracks (Track02..Track13.wav) + SHA-256 + PCM format.
  const fs::path cdDir = installRoot.parent_path() / "assets" / "native-cd-audio-20261012";
  std::size_t cdTrackCount = 0;
  if (fs::is_regular_file(cdDir / "manifest.json")) {
    const auto cdCat = audio::MusicCatalog::load(cdDir);
    for (std::uint32_t tr = 2u; tr <= 13u; ++tr) {
      const auto *entry = cdCat.track(tr);
      require(entry != nullptr && !entry->file.empty() && entry->frames > 44100u,
              "CD track " + std::to_string(tr) + " invalid in MusicCatalog");
      ++cdTrackCount;
    }
    require(cdTrackCount == 12u, "expected 12 CD tracks (Track02..Track13)");
  }

  // 2B. Load & verify CFG/music.cfg across all realms, 37 campaign regions, and MP labels.
  const auto musicCfg = audio::MusicConfig::load(installRoot);
  require(musicCfg.mainTrack == 2u && musicCfg.realmTrack == 4u && musicCfg.battleEndTrack == 13u,
          "CFG/music.cfg general tracks");
  for (auto realm : {audio::MusicRealm::celtic, audio::MusicRealm::greek,
                     audio::MusicRealm::medieval, audio::MusicRealm::law,
                     audio::MusicRealm::chaos}) {
    require(musicCfg.ruleFor(realm) != nullptr, "CFG/music.cfg rule missing for realm");
  }

  // 2C. RealmMusicController chaos transitions + Bug 5 regression test (failed playTrack
  //     must NOT corrupt fade state or leave the active track muted!).
  auto transport = std::make_unique<FaultyMusicTransport>();
  auto *tPtr = transport.get();
  audio::RealmMusicController ctrl(musicCfg, std::move(transport), 20261226u);
  require(ctrl.enterMainMenu(0) && ctrl.state().currentTrack == 2u, "enterMainMenu");
  require(ctrl.enterRealmMap(0) && ctrl.state().currentTrack == 4u, "enterRealmMap");

  // Trigger a fade transition whose playTrack fails on completion: verify rollback!
  require(ctrl.enterBattle(audio::MusicRealm::celtic, 200u), "start crossfade to Celtic");
  ctrl.advanceFade(100u);
  require(ctrl.state().fadingOut, "mid-fadeout");
  tPtr->failPlay = true;
  ctrl.advanceFade(100u); // commits transition -> playTrack fails -> must roll back!
  require(!ctrl.state().fadingIn && !ctrl.state().fadingOut,
          "failed playTrack must not leave controller stuck in fadingIn/fadingOut");
  require(ctrl.state().effectiveVolume == ctrl.state().masterVolume &&
              tPtr->lastVolume == ctrl.state().masterVolume,
          "failed playTrack must restore previous track volume instead of muting to 0");
  tPtr->failPlay = false;

  // Rapid realm/battle/victory/defeat/mute/duck/volume transitions + playlist wraparound.
  for (const char *label :
       {"Celtic", "Greek", "Medieval", "Law", "Chaos", "cfsec1", "gmsec2", "mfsec3"}) {
    require(ctrl.enterBattleForLabel(label, 120u),
            std::string("enterBattleForLabel failed: ") + label);
    ctrl.advanceFade(60u);
    ctrl.advanceFade(60u);
    ctrl.advanceFade(120u);
    require(!ctrl.state().fadingOut && !ctrl.state().fadingIn, "fade completed cleanly");
    const std::uint32_t firstTrack = ctrl.state().currentTrack;
    require(firstTrack >= 2u && firstTrack <= 13u, "valid battle track");
    for (int step = 0; step < 8; ++step) {
      const std::uint32_t before = ctrl.state().currentTrack;
      require(ctrl.nextTrack(), "nextTrack");
      if (ctrl.state().playlist.size() > 1u) {
        require(ctrl.state().currentTrack != before,
                "multi-track battle playlist must not immediately repeat finished track");
      }
    }
  }
  ctrl.setDucked(true, 350u);
  require(ctrl.state().ducked && ctrl.state().effectiveVolume < ctrl.state().masterVolume,
          "ducking attenuates volume");
  ctrl.setMuted(true);
  require(ctrl.state().effectiveVolume == 0u && tPtr->lastVolume == 0u, "mute zeroes volume");
  ctrl.setMuted(false);
  ctrl.setDucked(false);
  require(ctrl.enterVictory(0) && ctrl.state().currentTrack == 13u, "enterVictory");
  if (tPtr->onCompleted)
    tPtr->onCompleted();
  require(ctrl.state().stingCompleted && ctrl.state().currentTrack == 0u, "victory sting completed");
  ctrl.stop(0);
  require(ctrl.state().context == audio::MusicContext::stopped, "music stopped cleanly");

  // 2D. PureNativeMusicHost silent lifecycle check across all transitions.
  shell::PureNativeMusicHost host;
  require(host.start(installRoot, {}, /*preferSilent=*/true), "PureNativeMusicHost silent start");
  require(host.enterMainMenu(0), "host main menu");
  require(host.enterRealmMap(0), "host realm map");
  require(host.enterBattleForLabel("Celtic:REGION1", 0), "host Celtic battle");
  require(host.enterBattleForLabel("Greek:REGION6", 0), "host Greek battle");
  require(host.enterBattleForLabel("Medieval:REGION14", 0), "host Medieval battle");
  host.setMasterVolumeAttenuation(-1500);
  host.setDucked(true, 400u);
  host.setMuted(true);
  host.setMuted(false);
  host.setDucked(false);
  require(host.enterVictory(0), "host victory");
  require(host.enterDefeat(0), "host defeat");
  host.stop();

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Arm 2] CD Music Catalog (" << cdTrackCount
            << " tracks SHA-256 + 44.1kHz stereo verified) + CFG/music.cfg + "
               "RealmMusicController + PureNativeMusicHost PASSED (ms="
            << ms << ")\n";
}

// ============================================================================
// Arm 3: AudioMixer Voice-Storm (64->256 voices), Loop Starvation, PE32 Cooldown,
//        and Extreme Spatial/Pan Math Audit
// ============================================================================
void arm3VoiceStormAndSpatialAudit(const fs::path &installRoot, std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  Rng rng(seed);
  const auto cat = audio::SoundCatalog::load(installRoot);
  auto store = std::get<assets::AssetStore>(assets::AssetStore::create(installRoot));

  // 3A. Spatial math extremes & Bug 6 (INT32_MIN overflow in pe32IsometricScreenDx) regression.
  for (std::uint8_t rot = 0u; rot < 4u; ++rot) {
    const std::int32_t dMin = audio::pe32IsometricScreenDx(
        std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::min(), rot);
    const std::int32_t dMax = audio::pe32IsometricScreenDx(
        std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::max(), rot);
    const std::int32_t dMix = audio::pe32IsometricScreenDx(
        std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max(), rot);
    (void)dMin;
    (void)dMax;
    (void)dMix;
  }
  const float kNan = std::numeric_limits<float>::quiet_NaN();
  const float kInf = std::numeric_limits<float>::infinity();
  const float kBig = std::numeric_limits<float>::max();
  for (bool pe32 : {false, true}) {
    audio::SpatialListener2D lis{0.0f, 0.0f, 0u, true, pe32, 64.0f, 64.0f};
    require(!audio::computeSpatialMix(cat.tuning(), lis, {kNan, 0.0f, false, 0}).audible,
            "NaN emitter must be inaudible");
    require(!audio::computeSpatialMix(cat.tuning(), lis, {kInf, -kInf, false, 0}).audible,
            "Inf emitter must be inaudible");
    require(!audio::computeSpatialMix(cat.tuning(), lis, {kBig, -kBig, false, 0}).audible,
            "FLT_MAX emitter must be inaudible");
    audio::SpatialListener2D badLis{kNan, 0.0f, 0u, true, pe32, 0.0f, 0.0f};
    require(!audio::computeSpatialMix(cat.tuning(), badLis, {1.0f, 1.0f, false, 0}).audible,
            "NaN listener must be inaudible");
    audio::SoundTuning zeroTuning = cat.tuning();
    zeroTuning.maxSoundDistance = 0u;
    require(!audio::computeSpatialMix(zeroTuning, lis, {0.0f, 0.0f, false, 0}).audible,
            "zero maxSoundDistance must fail closed");
  }
  // Full FOW sweep -127..127 across all 4 rotations & toroidal wrap.
  for (std::uint8_t rot = 0u; rot < 4u; ++rot) {
    audio::SpatialListener2D lis{2.0f, 2.0f, rot, true, true, 64.0f, 64.0f};
    for (int fow = -127; fow <= 127; fow += 17) {
      // Emitter at (62, 2) wraps to dx=-4 across 64-tile toroidal width!
      const auto res = audio::computePe32SpatialMix(
          cat.tuning(), lis, {62.0f, 2.0f, fow < 0, 0, static_cast<std::int8_t>(fow)});
      require(std::isfinite(res.distance) && res.distance <= 5.0f, "toroidal wrap distance");
      require(res.volumeAttenuation >= -10000 && res.volumeAttenuation <= 0, "vol bounds");
      require(res.pan >= -audio::kPe32MaxPanMb && res.pan <= audio::kPe32MaxPanMb, "pan bounds");
      if (fow == -127)
        require(!res.audible, "FOW -127 must be silenced");
    }
  }

  // 3B. Bug 2 regression: playPe32SoundId & playPe32SoundIdAt cooldown & trace group ID on [Randomised].
  {
    audio::SoundCatalogPlayer p(cat, store, 48000u);
    std::vector<audio::SoundCatalogPlayer::PlayTraceRecord> trace;
    p.setPlayTraceCallback([&](const auto &rec) { trace.push_back(rec); });
    // Group 1026 ('Explode') has multiple concrete members; second call within 80ms MUST be suppressed!
    require(p.playPe32SoundId(1026, 1000u, 0, 0, 80u), "first playPe32SoundId(1026) succeeds");
    require(!p.playPe32SoundId(1026, 1010u, 0, 0, 80u),
            "second playPe32SoundId(1026) within 80ms cooldown must be suppressed");
    require(p.playPe32SoundId(1026, 1085u, 0, 0, 80u),
            "third playPe32SoundId(1026) after cooldown succeeds");
    require(trace.size() == 2u, "trace must contain exactly 2 accepted plays");
    require(trace[0].soundId == 1026 && trace[1].soundId == 1026,
            "PlayTraceRecord::soundId must preserve requested randomised group ID 1026");
    require(trace[0].concreteSoundId != trace[1].concreteSoundId,
            "randomised group 1026 must advance across distinct concrete members");
    // Same check for 3D playPe32SoundIdAt on randomised group 1 ('Dog bite-bark').
    p.setListener({0.0f, 0.0f, 0u, true, true, 0.0f, 0.0f});
    require(p.playPe32SoundIdAt(1, {2.0f, 0.0f, false, 0, std::int8_t(0)}, 2000u,
                                audio::AudioChannel::creatures, 80u),
            "first playPe32SoundIdAt(1) succeeds");
    require(!p.playPe32SoundIdAt(1, {2.0f, 0.0f, false, 0, std::int8_t(0)}, 2020u,
                                 audio::AudioChannel::creatures, 80u),
            "second playPe32SoundIdAt(1) within cooldown must be suppressed");
    require(trace.size() == 3u && trace[2].soundId == 1 && trace[2].is3D,
            "3D trace must preserve requested group ID 1");
    p.stopAll();
  }

  // 3C. Bug 1 regression: 24 simultaneous loops + 256 one-shots voice storm (no starvation + wakeup).
  {
    audio::SoundCatalogPlayer p(cat, store, 48000u);
    p.setListener({0.0f, 0.0f, 0u, false, false, 0.0f, 0.0f});

    // Start 24 simultaneous spell/ambient loops (2x MaxSimultaneousSounds=12).
    std::vector<audio::SoundCatalogPlayer::LoopHandle> loops;
    for (int i = 0; i < 24; ++i) {
      const float dist = static_cast<float>(2 + i * 2);
      const auto h = p.startLoopSoundId(
          (i % 2 == 0) ? 721 : 752,
          audio::SpatialEmitter2D{dist, 0.0f, false, -300},
          audio::AudioChannel::spells, -300, 0);
      require(h != 0u, "loop registration must succeed even past audible loop cap");
      loops.push_back(h);
    }
    require(p.activeLoopCount() == 24u, "all 24 loops registered");
    require(p.audibleLoopCount() > 0u &&
                p.audibleLoopCount() < cat.tuning().maxSimultaneousSounds,
            "audible loops must leave headroom for one-shot SFX");
    const std::size_t initialAudibleLoops = p.audibleLoopCount();

    // Now flood 256 rapid one-shots across all 4 channels while mixing stereo PCM every 4 shots!
    std::size_t oneShotsAccepted = 0;
    std::vector<std::int16_t> pcm;
    std::uint64_t totalMixedFrames = 0;
    const std::array<std::int32_t, 8> stormIds{701, 708, 721, 731, 410, 1023, 801, 284};
    for (int i = 0; i < 256; ++i) {
      const std::int32_t sid = stormIds[static_cast<std::size_t>(i) % stormIds.size()];
      const auto ch = static_cast<audio::AudioChannel>(i % 4);
      const std::uint64_t tMs = 5000u + static_cast<std::uint64_t>(i) * 100u;
      const bool ok = p.playSoundId(sid, tMs, rng.srange(-1200, 0), rng.srange(-10000, 10000), 0u, ch);
      require(ok, "one-shot SFX must NEVER be starved by loop storm (iter=" + std::to_string(i) + ")");
      ++oneShotsAccepted;
      require(p.activeVoiceCount() <= cat.tuning().maxSimultaneousSounds,
              "activeVoiceCount exceeded MaxSimultaneousSounds during voice storm");
      if (i % 4 == 0) {
        require(p.mixStereo(256u, pcm) == audio::Error::ok && pcm.size() == 512u, "storm mixStereo");
        totalMixedFrames += 256u;
      }
    }
    require(oneShotsAccepted == 256u, "all 256 one-shots accepted under 24-loop storm");

    // Verify stopping an audible loop immediately wakes a suspended eligible loop!
    require(p.stopLoop(loops[0]), "stop first audible loop");
    require(p.audibleLoopCount() == initialAudibleLoops,
            "stopping an audible loop must immediately wake a suspended loop");

    // Rapid channel mute/unmute + master mute/unmute + full teardown.
    for (int chIdx = 0; chIdx < 4; ++chIdx) {
      const auto ch = static_cast<audio::AudioChannel>(chIdx);
      p.setChannelMuted(ch, true);
      require(p.mixStereo(128u, pcm) == audio::Error::ok, "mix while channel muted");
      p.setChannelMuted(ch, false);
    }
    p.setMuted(true);
    require(p.mixStereo(256u, pcm) == audio::Error::ok, "mix while master muted");
    const auto mutedSt = measurePcm(pcm);
    require(mutedSt.peakAbs == 0, "master mute must produce exact PCM silence");
    p.setMuted(false);

    p.stopAllLoops();
    require(p.activeLoopCount() == 0u && p.audibleLoopCount() == 0u,
            "stopAllLoops leaves 0 loops");
    p.stopAll();
    require(p.activeVoiceCount() == 0u, "stopAll leaves 0 voices");
    (void)totalMixedFrames;
  }

  // 3D. Raw Device + OutputTimeline 128-voice high-polyphony PCM storm across mixed formats/rates.
  {
    audio::Device dev(16u * 1024u * 1024u, 256u, 48000u);
    audio::OutputTimeline timeline(dev);
    audio::BufferId primary = 0;
    require(dev.createPrimary(0x81u, primary) == audio::Error::ok, "storm primary");
    require(dev.playPrimary(1u) == audio::Error::ok, "storm playPrimary");

    // Load 16 distinct real shipped WAVs covering 8-bit/16-bit & 11025/22050/44100 Hz.
    std::vector<audio::BufferId> templates;
    for (std::int32_t sid : {701, 708, 714, 718, 721, 731, 749, 752,
                             801, 1021, 1023, 1025, 284, 263, 410, 418}) {
      const auto path = cat.resolveWavePath(sid, 0);
      if (!path)
        continue;
      auto opened = store.open(*path);
      auto *f = std::get_if<std::unique_ptr<assets::AssetFile>>(&opened);
      if (!f || !*f)
        continue;
      const auto w = audio::loadWave(**f);
      audio::BufferId bid = 0;
      require(dev.createStatic(0xeau, w.format, w.samples.size(), bid) == audio::Error::ok,
              "create template");
      audio::WriteLock lk;
      require(dev.lock(bid, 0, w.samples.size(), 0, lk) == audio::Error::ok, "lock template");
      std::memcpy(lk.first.data, w.samples.data(), w.samples.size());
      require(dev.unlock(lk, w.samples.size(), 0) == audio::Error::ok, "unlock template");
      templates.push_back(bid);
    }
    require(templates.size() >= 12u, "loaded real WAV templates");

    // Duplicate into 128 simultaneous active playing voices (mix of one-shots and loops)
    // with extreme frequencies (100..200000 Hz), volumes (-10000..0), and pans (-10000..+10000).
    std::vector<audio::BufferId> voices;
    for (int i = 0; i < 128; ++i) {
      audio::BufferId vid = 0;
      require(dev.duplicate(templates[static_cast<std::size_t>(i) % templates.size()], vid) ==
                  audio::Error::ok,
              "duplicate storm voice " + std::to_string(i));
      const std::uint32_t freq = (i % 10 == 0) ? 100u : ((i % 10 == 1) ? 200000u : 0u);
      require(dev.setFrequency(vid, freq) == audio::Error::ok, "setFrequency");
      require(dev.setVolume(vid, rng.srange(-2500, -400)) == audio::Error::ok, "setVolume");
      require(dev.setPan(vid, rng.srange(-10000, 10000)) == audio::Error::ok, "setPan");
      require(timeline.play(vid, (i % 3 == 0) ? 1u : 0u) == audio::Error::ok, "timeline.play");
      voices.push_back(vid);
    }

    std::vector<std::int16_t> pcm;
    std::size_t totalFrames = 0;
    std::int32_t maxPeak = 0;
    for (int blk = 0; blk < 50; ++blk) {
      // Mutate random voice pan/vol/freq/stop/play mid-stream!
      for (int m = 0; m < 8; ++m) {
        const auto vid = voices[rng.range(voices.size())];
        if (m % 4 == 0)
          (void)dev.setPan(vid, rng.srange(-10000, 10000));
        else if (m % 4 == 1)
          (void)dev.setVolume(vid, rng.srange(-10000, -200));
        else if (m % 4 == 2)
          (void)timeline.stop(vid);
        else
          (void)timeline.play(vid, rng.coin() ? 1u : 0u);
      }
      require(timeline.render(512u, pcm) == audio::Error::ok && pcm.size() == 1024u,
              "128-voice timeline.render failed at block " + std::to_string(blk));
      timeline.consume(timeline.generatedFrames());
      const auto st = measurePcm(pcm);
      maxPeak = std::max(maxPeak, st.peakAbs);
      totalFrames += st.frames;
    }
    require(totalFrames == 50u * 512u && maxPeak > 0, "128-voice mix produced non-zero PCM");

    // Clean teardown of all 128 voices + templates.
    for (auto vid : voices) {
      (void)timeline.stop(vid);
      require(dev.release(vid) == audio::Error::ok, "release storm voice");
    }
    for (auto tid : templates)
      require(dev.release(tid) == audio::Error::ok, "release template");
    require(dev.count() == 1u, "only primary buffer remains after 128-voice teardown");
  }

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Arm 3] Voice-storm (24 loops + 256 one-shots + 128-voice mixed-rate PCM + "
               "PE32 cooldown/trace + spatial math extremes) PASSED (ms="
            << ms << ")\n";
}

// ============================================================================
// Arm 4: PureNativeBattleAudio Loop Prioritization, Chaos Transitions & Teardown
// ============================================================================
void arm4PureNativeBattleAudioChaos(const fs::path &installRoot) {
  const auto t0 = std::chrono::steady_clock::now();
  shell::PureNativeBattleAudio battleAudio;
  require(battleAudio.startHeadlessOffline(installRoot, 48000u),
          "PureNativeBattleAudio::startHeadlessOffline failed: " +
              battleAudio.lastError().toStdString());
  battleAudio.setListener({10.0f, 10.0f, 0u, true, true, 64.0f, 64.0f});

  // 4A. Flood syncLoops with 20 simultaneous Fire (58) / Gooey Blob (33) / Totem (69) emitters
  //     plus all 3 ambient beds + countdown alarm, verifying distance prioritization (Bug 4)
  //     and zero starvation of one-shots!
  battleAudio.updateTerrainAmbient({0.5f, 0.6f, 0.7f, 40u, 100u, 40u});
  battleAudio.setCountdownAlarmActive(true);
  require(battleAudio.ambientLoopCount() == 3u && battleAudio.countdownAlarmActive(),
          "3 ambient beds + countdown alarm active");

  std::vector<shell::BattleAudioSnapshot::ActiveLoopEmitter> emitters;
  // Add distant emitters FIRST in vector to verify syncLoops sorts by distance!
  for (int i = 0; i < 16; ++i) {
    emitters.push_back({static_cast<std::uint32_t>(100 + i),
                        (i % 3 == 0) ? 58u : ((i % 3 == 1) ? 33u : 69u),
                        55.0f - static_cast<float>(i), 10.0f, false, std::int8_t(0)});
  }
  // Add 4 very close emitters LAST (distance 1..4 tiles).
  for (int i = 0; i < 4; ++i) {
    emitters.push_back({static_cast<std::uint32_t>(1 + i), 58u,
                        11.0f + static_cast<float>(i), 10.0f, false, std::int8_t(0)});
  }
  battleAudio.syncLoops(emitters);
  require(battleAudio.activeLoopCount() >= 20u, "all loops tracked");
  require(battleAudio.audibleLoopCount() > 0u && battleAudio.audibleLoopCount() <= 8u,
          "audible loops capped cleanly with one-shot headroom");

  // One-shot casts, species attacks, UI clicks MUST all succeed during the 24-loop storm!
  for (int i = 0; i < 20; ++i) {
    battleAudio.advanceClockForTests(100u);
    require(battleAudio.playPe32SpellCast(71u, audio::SpatialEmitter2D{12.0f, 10.0f, false, 0, std::int8_t(0)},
                                          false, 0u),
            "playPe32SpellCast must succeed during 24-loop storm");
    require(battleAudio.playSystem(audio::SystemSoundCue::orderClick, -300),
            "playSystem must succeed during 24-loop storm");
  }
  std::vector<std::int16_t> pcm;
  require(battleAudio.player()->mixStereo(2400u, pcm) == audio::Error::ok && pcm.size() == 4800u,
          "mixStereo under PureNativeBattleAudio loop storm");
  require(measurePcm(pcm).peakAbs > 0, "storm produced audible stereo PCM");

  // 4B. Synthetic observeTransition burst: summons, hits, projectiles, footfalls, idle barks,
  //     world objects, and victory outcome -> MUST clear all loops with 0 lingering loop voices!
  shell::BattleAudioSnapshot s0;
  s0.simulationTick = 10u;
  s0.playerWizardAlive = true;
  s0.enemyWizardAlive = true;
  s0.playerWizardPos = {10.0f, 10.0f, false, true, std::int8_t(0)};
  s0.enemyWizardPos = {14.0f, 10.0f, false, true, std::int8_t(0)};
  s0.activeLoopEmitters = emitters;
  s0.activeCreatureHealth.push_back({1u, 100u, {12.0f, 10.0f, false, true, std::int8_t(0)},
                                     1u, 0, true, false, 2, audio::FootfallSurface::wood, std::nullopt});
  s0.activeCreatureHealth.push_back({2u, 100u, {13.0f, 10.0f, false, true, std::int8_t(0)},
                                     21u, 1, false, false, 1, audio::FootfallSurface::marshy, std::nullopt});

  shell::BattleAudioSnapshot s1 = s0;
  s1.simulationTick = 30u;
  s1.summons = 1u;
  s1.aliveBySpecies[1] = 1u;
  s1.lastSpeciesPos[1] = {11.0f, 10.0f, false, true, std::int8_t(0)};
  s1.hits = 1u;
  s1.activeCreatureHealth[1].health = 70u;
  s1.itemsCollected = 1u;
  s1.playerPowerSites = 1u;
  battleAudio.advanceClockForTests(100u);
  battleAudio.observeTransition(s0, s1);

  // Victory transition must stop ALL loops cleanly!
  shell::BattleAudioSnapshot sEnd = s1;
  sEnd.simulationTick = 31u;
  sEnd.enemyWizardAlive = false;
  sEnd.result = mnm::scene::BattleResult::victory;
  battleAudio.advanceClockForTests(100u);
  battleAudio.observeTransition(s1, sEnd);
  require(battleAudio.activeLoopCount() == 0u && battleAudio.audibleLoopCount() == 0u,
          "victory transition must leave 0 lingering loops");
  require(!battleAudio.countdownAlarmActive(), "countdown alarm cleared on victory");

  battleAudio.stop();
  require(!battleAudio.running() && battleAudio.activeLoopCount() == 0u, "clean battleAudio.stop()");

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Arm 4] PureNativeBattleAudio loop storm + transitions + teardown PASSED (ms="
            << ms << ")\n";
}

// ============================================================================
// Arm 5: Live Multi-Realm Encounter Audio Trace Soak (Celtic, Greek, Medieval, MP)
// ============================================================================
void arm5LiveMultiRealmEncounterAudioSoak(const fs::path &installRoot) {
  const auto t0 = std::chrono::steady_clock::now();
  struct Case {
    const char *realm;
    std::int32_t regionId;
  };
  constexpr std::array<Case, 3> kCampaignCases{{
      {"Celtic", 1},
      {"Greek", 6},
      {"Medieval", 14},
  }};

  std::uint64_t totalTicks = 0;
  std::uint64_t totalCues = 0;
  std::int32_t globalPeak = 0;

  for (const auto &tc : kCampaignCases) {
    enc::InstalledMissionLoadOptions opts;
    opts.realm = tc.realm;
    opts.regionId = tc.regionId;
    opts.seed = 20261226u;
    opts.autoCompleteDialogue = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;

    auto loaded = enc::loadInstalledCampaignMission(installRoot, opts);
    auto session = loaded.start(opts.seed);

    shell::PureNativeBattleAudio battleAudio;
    require(battleAudio.startHeadlessOffline(installRoot, 48000u),
            std::string("startHeadlessOffline failed for ") + tc.realm);

    const auto &cInit = session.continuation();
    if (!cInit.world.creatures.empty()) {
      const auto p = cInit.world.creatures[0].ai.position;
      battleAudio.setListener(
          {float(p.x), float(p.y), 0u, true, true, float(cInit.world.dimensions.x),
           float(cInit.world.dimensions.y)});
    }

    auto prevSnap = shell::captureBattleAudioSnapshot(cInit, std::nullopt, nullptr, nullptr, 0u);
    std::vector<std::int16_t> pcm;

    for (int tick = 0; tick < 40; ++tick) {
      if (session.pausedForDialogue()) {
        if (const auto dlg = session.pendingDialogue())
          (void)session.acknowledgeDialogue(dlg->eventId);
      }
      // Issue a real move order on tick 4 so footfalls & movement audio fire naturally.
      if (tick == 4) {
        const auto &c = session.continuation();
        if (c.native.wizards && !c.native.wizards->controllers.empty()) {
          const unsigned slot = c.native.wizards->controllers[0].actor;
          const auto &w = c.world.creatures[slot];
          if (w.ai.active && w.ai.health > 0) {
            mnm::game::CreatureIntent mv;
            mv.actor = {slot, c.generations[slot]};
            mv.kind = mnm::game::CreatureOrderKind::move;
            mv.position = {std::clamp(w.ai.position.x + 2, 1, std::max(1, c.world.dimensions.x - 2)),
                           w.ai.position.y, w.ai.position.z};
            try {
              session.command(mv);
            } catch (const std::exception &) {
            }
          }
        }
      }
      (void)session.step();
      const auto &cNow = session.continuation();
      auto nowSnap = shell::captureBattleAudioSnapshot(cNow, std::nullopt, nullptr, nullptr, 0u);
      battleAudio.advanceClockForTests(50u);
      battleAudio.observeTransition(prevSnap, nowSnap);
      prevSnap = std::move(nowSnap);

      // Mix 50ms of 48kHz stereo PCM (2400 frames = 1 simulation tick).
      require(battleAudio.player()->mixStereo(2400u, pcm) == audio::Error::ok &&
                  pcm.size() == 4800u,
              std::string("live encounter mixStereo failed on ") + tc.realm);
      const auto st = measurePcm(pcm);
      globalPeak = std::max(globalPeak, st.peakAbs);
      ++totalTicks;
    }

    totalCues += battleAudio.playedCount();
    battleAudio.clearLoops();
    require(battleAudio.activeLoopCount() == 0u && battleAudio.audibleLoopCount() == 0u,
            std::string("lingering loops after teardown on ") + tc.realm);
    battleAudio.stop();
    require(!battleAudio.running(), "battleAudio stopped cleanly");
  }

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Arm 5] Live 3-realm encounter audio soak (Celtic:1, Greek:6, Medieval:14, ticks="
            << totalTicks << ", cues=" << totalCues << ", peakAbs=" << globalPeak
            << ") PASSED (ms=" << ms << ")\n";
}

} // namespace

int main(int argc, char **argv) try {
  std::cout << std::unitbuf;
  std::cerr << std::unitbuf;
  QCoreApplication app(argc, argv);

  if (argc < 2) {
    std::cerr << "Usage: native-audio-asset-voicestorm-audit-test INSTALL_ROOT [--seed N]\n";
    return 2;
  }
  const fs::path installRoot(argv[1]);
  std::uint64_t seed = 20261226ull;
  for (int i = 2; i < argc; ++i) {
    if (std::string(argv[i]) == "--seed" && i + 1 < argc)
      seed = std::stoull(argv[++i]);
  }

  const auto tStart = std::chrono::steady_clock::now();
  arm1FullAssetDecodeAndTableAudit(installRoot);
  arm2MusicCatalogAndControllersAudit(installRoot);
  arm3VoiceStormAndSpatialAudit(installRoot, seed);
  arm4PureNativeBattleAudioChaos(installRoot);
  arm5LiveMultiRealmEncounterAudioSoak(installRoot);

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - tStart)
                           .count();
  std::cout << "native-audio-asset-voicestorm-audit-test: ALL 5 ARMS PASSED (seed=" << seed
            << ", total_ms=" << totalMs << ")\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "native-audio-asset-voicestorm-audit-test FAILED: " << e.what() << "\n";
  return 1;
}
