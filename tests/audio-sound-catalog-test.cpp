#include "sound_catalog.hpp"
#include "persistence.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error("FAILED: " + message);
}

void writeLe16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
}

void writeLe32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xffu));
}

void writeToneWav(const std::filesystem::path& path,
                  std::uint32_t sampleRate,
                  std::uint32_t frames,
                  std::int16_t amplitude) {
    std::vector<std::uint8_t> bytes;
    const std::uint32_t dataBytes = frames * 2u; // mono 16-bit
    bytes.reserve(44 + dataBytes);
    const char* riff = "RIFF";
    bytes.insert(bytes.end(), riff, riff + 4);
    writeLe32(bytes, 36u + dataBytes);
    const char* wave = "WAVEfmt ";
    bytes.insert(bytes.end(), wave, wave + 8);
    writeLe32(bytes, 16u);
    writeLe16(bytes, 1u); // PCM
    writeLe16(bytes, 1u); // mono
    writeLe32(bytes, sampleRate);
    writeLe32(bytes, sampleRate * 2u);
    writeLe16(bytes, 2u);
    writeLe16(bytes, 16u);
    const char* data = "data";
    bytes.insert(bytes.end(), data, data + 4);
    writeLe32(bytes, dataBytes);
    for (std::uint32_t i = 0; i < frames; ++i) {
        const std::int16_t sample = ((i % 16u) < 8u) ? amplitude : static_cast<std::int16_t>(-amplitude);
        writeLe16(bytes, static_cast<std::uint16_t>(sample));
    }
    std::ofstream out(path, std::ios::binary);
    require(bool(out), "Unable to write synthetic WAV: " + path.string());
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    require(bool(out), "Short write on synthetic WAV: " + path.string());
}

void writeTextFile(const std::filesystem::path& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary);
    require(bool(out), "Unable to write text file: " + path.string());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    require(bool(out), "Short write on text file: " + path.string());
}

bool hasNonZeroPcm(const std::vector<std::int16_t>& pcm) {
    return std::any_of(pcm.begin(), pcm.end(), [](std::int16_t s) { return s != 0; });
}

void testSyntheticCatalogAndNegativeControls() {
    const auto tmpRoot =
        std::filesystem::temp_directory_path() / "mnm-audio-sound-catalog-test-synth";
    std::filesystem::remove_all(tmpRoot);
    std::filesystem::create_directories(tmpRoot / "Sounds");

    // 1. Negative control: missing Sounds.ini refuses cleanly.
    bool threwMissing = false;
    try {
        (void)mnm::audio::SoundCatalog::load(tmpRoot);
    } catch (const std::exception&) {
        threwMissing = true;
    }
    require(threwMissing, "Expected missing Sounds/Sounds.ini to throw");

    // 2. Negative control: empty/comment-only Sounds.ini refuses cleanly.
    writeTextFile(tmpRoot / "Sounds/Sounds.ini", "; empty sound table\n[Sounds]\n");
    bool threwEmpty = false;
    try {
        (void)mnm::audio::SoundCatalog::load(tmpRoot);
    } catch (const std::exception&) {
        threwEmpty = true;
    }
    require(threwEmpty, "Expected empty Sounds/Sounds.ini to throw");

    // 3. Synthetic catalog verifying tuning, randomised groups, dequote leaf,
    //    missing-file reporting, cooldowns, voice cap, mute, and PCM mixing.
    writeToneWav(tmpRoot / "Sounds/Alpha 1.wav", 22050, 1024, 12000);
    writeToneWav(tmpRoot / "Sounds/Alpha 2.wav", 22050, 1024, 18000);
    writeToneWav(tmpRoot / "Sounds/Death.wav", 22050, 1024, 16000);
    writeToneWav(tmpRoot / "Sounds/Bury.wav", 22050, 1024, 14000);
    writeToneWav(tmpRoot / "Sounds/Spell fail 1.wav", 22050, 512, 10000);
    writeToneWav(tmpRoot / "Sounds/Spell fail 2.wav", 22050, 512, 10000);

    writeTextFile(tmpRoot / "Sounds/Sounds.ini",
                  "[Tuning]\n"
                  "MaxSoundDistance=55\n"
                  "MaxPanDistance=18\n"
                  "SoundsInDarkness=-70\n"
                  "SingleSoundDistance=4\n"
                  "[Optimisation]\n"
                  "MaxSimultaneousSounds=2\n"
                  "[Sounds]\n"
                  "1='Alpha'\n"
                  "12='Alpha 1'\n"
                  "13='Alpha 2'\n"
                  "731='Bury'\n"
                  "1011='Spell fail 1'\n"
                  "1012='Spell fail 2'\n"
                  "1016='Stream'\n"
                  "1017='Death' ;commented leaf\n"
                  "[Randomised]\n"
                  "1=12,13\n");

    auto cat = mnm::audio::SoundCatalog::load(tmpRoot);
    require(!cat.hasSpellsCfg(), "Synthetic fixture has no spells.cfg");
    require(cat.tuning().maxSoundDistance == 55, "Tuning MaxSoundDistance");
    require(cat.tuning().maxPanDistance == 18, "Tuning MaxPanDistance");
    require(cat.tuning().soundsInDarkness == -70, "Tuning SoundsInDarkness");
    require(cat.tuning().singleSoundDistance == 4, "Tuning SingleSoundDistance");
    require(cat.tuning().maxSimultaneousSounds == 2, "Optimisation MaxSimultaneousSounds");
    require(cat.groupCount() == 1, "Synthetic group count");

    // Verify randomised group alternates across members 12 and 13.
    const auto r0 = cat.resolveSoundId(1, 0);
    const auto r1 = cat.resolveSoundId(1, 1);
    require(r0 && *r0 == 12 && r1 && *r1 == 13, "Randomised group deterministic selection");
    // Verify commented leaf 1017 resolves cleanly to Sounds/Death.wav.
    const auto dPath = cat.resolveWavePath(1017);
    require(dPath && *dPath == "Sounds/Death.wav", "Commented leaf resolution");
    // Verify genuinely missing Stream (1016) is reported missing without guessing.
    require(!cat.resolveSoundId(1016).has_value(), "Missing Stream must remain unplayable");
    const auto missing = cat.missingSoundIds();
    require(std::find(missing.begin(), missing.end(), 1016) != missing.end(),
            "Stream (1016) must appear in missingSoundIds()");

    // Verify SoundCatalogPlayer: PCM mixing, cooldowns, voice cap=2, mute.
    auto store = std::get<mnm::assets::AssetStore>(mnm::assets::AssetStore::create(tmpRoot));
    mnm::audio::SoundCatalogPlayer player(cat, std::move(store), 48000);
    require(player.playSoundId(1, 100, -200, 0, 50), "Play randomised group 1");
    require(!player.playSoundId(1, 120, -200, 0, 50), "Cooldown must suppress repeat within 50ms");
    require(player.playSoundId(731, 120, -200, -2000, 50), "Play Bury (731)");
    require(player.activeVoiceCount() == 2, "Active voice count before cap");
    // Third simultaneous voice must evict the oldest to honor MaxSimultaneousSounds=2.
    require(player.playSoundId(1017, 130, -200, 2000, 50), "Play Death (1017) with cap=2");
    require(player.activeVoiceCount() == 2, "MaxSimultaneousSounds=2 enforced");

    std::vector<std::int16_t> pcm;
    require(player.mixStereo(256, pcm) == mnm::audio::Error::ok, "mixStereo ok");
    require(pcm.size() == 512 && hasNonZeroPcm(pcm), "Headless mixer must emit non-zero stereo PCM");

    // Verify mute silences output cleanly.
    player.setMuted(true);
    require(player.muted(), "Muted state");
    pcm.clear();
    require(player.mixStereo(256, pcm) == mnm::audio::Error::ok, "Muted mixStereo ok");
    require(pcm.size() == 512 && !hasNonZeroPcm(pcm), "Muted player must mix pure silence");

    player.stopAll();
    require(player.activeVoiceCount() == 0, "stopAll clears active voices");
    std::filesystem::remove_all(tmpRoot);
}

void testSpatialMixAndNegativeControls() {
    mnm::audio::SoundTuning tuning;
    tuning.maxSoundDistance = 60;
    tuning.maxPanDistance = 20;
    tuning.soundsInDarkness = -65;
    tuning.singleSoundDistance = 5;
    tuning.maxSimultaneousSounds = 12;

    const mnm::audio::SpatialListener2D origin{0.0f, 0.0f, 0, false};

    // 1. Center emitter: zero rolloff, centered pan.
    const auto center = mnm::audio::computeSpatialMix(tuning, origin, {0.0f, 0.0f, false, -200});
    require(center.audible && center.volumeAttenuation == -200 && center.pan == 0,
            "Center spatial mix");

    // 2. Near-field within singleSoundDistance (5): zero distance rolloff, gentle right pan.
    const auto nearRight = mnm::audio::computeSpatialMix(tuning, origin, {4.0f, 0.0f, false, -200});
    require(nearRight.audible && nearRight.volumeAttenuation == -200 && nearRight.pan == 2000,
            "Near-field zero rolloff + proportional pan");

    // 3. Mid-field distance rolloff and hard stereo pan clamping at maxPanDistance (20).
    const auto midRight = mnm::audio::computeSpatialMix(tuning, origin, {25.0f, 0.0f, false, -200});
    require(midRight.audible && midRight.volumeAttenuation < -200 &&
                midRight.volumeAttenuation > -5000 && midRight.pan == 10000,
            "Mid-field right rolloff & hard-right pan clamp");
    const auto midLeft = mnm::audio::computeSpatialMix(tuning, origin, {-25.0f, 0.0f, false, -200});
    require(midLeft.audible && midLeft.volumeAttenuation == midRight.volumeAttenuation &&
                midLeft.pan == -10000,
            "Mid-field left symmetry & hard-left pan clamp");

    // 4. Beyond maxSoundDistance (60): culled cleanly.
    const auto tooFar = mnm::audio::computeSpatialMix(tuning, origin, {60.0f, 0.0f, false, -200});
    require(!tooFar.audible && tooFar.volumeAttenuation == -10000, "Distance >= 60 culled");

    // 5. Isometric camera orientation quadrants flip lateral pan cleanly.
    const mnm::audio::SpatialListener2D iso0{0.0f, 0.0f, 0, true};
    const mnm::audio::SpatialListener2D iso2{0.0f, 0.0f, 2, true};
    const auto p0 = mnm::audio::computeSpatialMix(tuning, iso0, {10.0f, -10.0f, false, -200});
    const auto p2 = mnm::audio::computeSpatialMix(tuning, iso2, {10.0f, -10.0f, false, -200});
    require(p0.audible && p2.audible && p0.pan > 0 && p2.pan == -p0.pan,
            "Isometric quadrant rotation flips lateral pan");

    // 6. Fog-of-war darkness attenuation (-65 -> audible close, muffled, culled when far or -100).
    const auto darkClose = mnm::audio::computeSpatialMix(tuning, origin, {2.0f, 0.0f, true, -200});
    require(darkClose.audible && darkClose.volumeAttenuation < center.volumeAttenuation - 1500,
            "FOW darkness attenuates close emitter");
    const auto darkFar = mnm::audio::computeSpatialMix(tuning, origin, {45.0f, 0.0f, true, -200});
    require(!darkFar.audible, "FOW darkness pushes distant emitter below -5000 silence floor");
    auto fullDarkTuning = tuning;
    fullDarkTuning.soundsInDarkness = -100;
    require(!mnm::audio::computeSpatialMix(fullDarkTuning, origin, {0.0f, 0.0f, true, 0}).audible,
            "soundsInDarkness=-100 fully mutes dark emitters");

    // 7. Negative controls: NaN / Inf / maxSoundDistance == 0 fail closed.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    require(!mnm::audio::computeSpatialMix(tuning, origin, {nan, 0.0f, false, -200}).audible,
            "NaN emitter fails closed");
    require(!mnm::audio::computeSpatialMix(tuning, {inf, 0.0f, 0, false}, {0.0f, 0.0f, false, -200}).audible,
            "Inf listener fails closed");
    auto zeroDist = tuning;
    zeroDist.maxSoundDistance = 0;
    require(!mnm::audio::computeSpatialMix(zeroDist, origin, {0.0f, 0.0f, false, 0}).audible,
            "maxSoundDistance=0 fails closed");
}

void testSpatialLoopsAndChannels(const std::filesystem::path& gameRoot,
                                 const mnm::audio::SoundCatalog& cat) {
    auto store = std::get<mnm::assets::AssetStore>(mnm::assets::AssetStore::create(gameRoot));
    mnm::audio::SoundCatalogPlayer player(cat, std::move(store), 48000);
    player.setListener({0.0f, 0.0f, 0, false});

    auto channelEnergies = [](const std::vector<std::int16_t>& stereo) {
        std::uint64_t left = 0, right = 0;
        for (std::size_t i = 0; i + 1 < stereo.size(); i += 2) {
            left += static_cast<std::uint64_t>(std::abs(static_cast<int>(stereo[i])));
            right += static_cast<std::uint64_t>(std::abs(static_cast<int>(stereo[i + 1])));
        }
        return std::pair<std::uint64_t, std::uint64_t>{left, right};
    };

    // 1. Real stereo PCM pan energy check (hard right vs hard left).
    require(player.playSpellAt(71u, mnm::audio::SpellSoundPhase::cast, {20.0f, 0.0f, false, -100}, 1000, 0),
            "Positional Fireball right");
    std::vector<std::int16_t> pcm;
    require(player.mixStereo(1024, pcm) == mnm::audio::Error::ok, "Mix hard-right");
    const auto [lRight, rRight] = channelEnergies(pcm);
    require(rRight > 0 && rRight > lRight * 4, "Hard-right emitter concentrates energy in right channel");

    player.stopAll();
    require(player.playSpellAt(71u, mnm::audio::SpellSoundPhase::cast, {-20.0f, 0.0f, false, -100}, 2000, 0),
            "Positional Fireball left");
    pcm.clear();
    require(player.mixStereo(1024, pcm) == mnm::audio::Error::ok, "Mix hard-left");
    const auto [lLeft, rLeft] = channelEnergies(pcm);
    require(lLeft > 0 && lLeft > rLeft * 4, "Hard-left emitter concentrates energy in left channel");
    player.stopAll();

    // 2. Out-of-range positional one-shots are culled and do not allocate voices.
    require(!player.playSpeciesAt(21u, mnm::audio::SpeciesSoundAction::death,
                                  {75.0f, 0.0f, false, -200}, 3000, false, 0),
            "Out-of-range positional species sound culled");
    require(player.culledDistanceCount() == 1 && player.activeVoiceCount() == 0,
            "Culled sound increments counter without allocating a voice");

    // 3. Managed looping cue: Totem of Life (69) loop with dynamic listener suspension/resumption.
    require(player.startSpellLoop(41u, mnm::audio::SpatialEmitter2D{0.0f, 0.0f}) == 0,
            "Spell without loop phase (Cure 41) returns invalid LoopHandle 0");
    require(!player.stopLoop(999999u), "Unknown LoopHandle stop returns false");

    const auto loopH = player.startSpellLoop(69u, mnm::audio::SpatialEmitter2D{5.0f, 0.0f, false, -200});
    require(loopH != 0 && player.isLoopActive(loopH) && player.activeLoopCount() == 1 &&
                player.audibleLoopCount() == 1,
            "Totem of Life spatial loop started");
    const auto infoNear = player.loopVoiceInfo(loopH);
    require(infoNear.has_value() && infoNear->looping && infoNear->playback == mnm::audio::Playback::playing,
            "Loop voice is actively looping");

    // Move listener out of range -> loop automatically suspends and releases its Device voice!
    player.setListener({120.0f, 0.0f, 0, false});
    require(player.isLoopActive(loopH) && player.activeLoopCount() == 1 &&
                player.audibleLoopCount() == 0 && !player.loopVoiceInfo(loopH).has_value() &&
                player.activeVoiceCount() == 0,
            "Out-of-range loop suspends voice slot while staying registered");

    // Move listener back in range -> loop automatically resumes!
    player.setListener({0.0f, 0.0f, 0, false});
    require(player.audibleLoopCount() == 1 && player.loopVoiceInfo(loopH).has_value() &&
                player.loopVoiceInfo(loopH)->looping,
            "In-range listener automatically resumes suspended loop");

    // Update loop position + FOW darkness in place.
    require(player.updateLoop(loopH, {18.0f, 0.0f, true, -200}), "updateLoop in-place");
    const auto infoDark = player.loopVoiceInfo(loopH);
    require(infoDark.has_value() && infoDark->pan > 8000 && infoDark->volume < infoNear->volume,
            "updateLoop applies new pan and darkness attenuation in-place");

    // 4. Voice-cap loop preservation: flooding > MaxSimultaneousSounds one-shots preserves the loop!
    require(player.updateLoop(loopH, {2.0f, 0.0f, false, -200}), "Recenter loop");
    for (int i = 0; i < 16; ++i) {
        require(player.playSystem(mnm::audio::SystemSoundCue::orderClick, 4000u + std::uint64_t(i) * 100u,
                                  -400, 0, 0),
                "Flood one-shot");
    }
    require(player.activeVoiceCount() <= cat.tuning().maxSimultaneousSounds &&
                player.isLoopActive(loopH) && player.audibleLoopCount() == 1,
            "FIFO one-shot eviction preserves active loops within MaxSimultaneousSounds");

    // 5. Per-channel mute & volume controls.
    player.setChannelMuted(mnm::audio::AudioChannel::spells, true);
    require(player.channelMuted(mnm::audio::AudioChannel::spells), "Spells channel muted");
    require(!player.playSpell(71u, mnm::audio::SpellSoundPhase::cast, 9000, -300, 0, 0),
            "Muted spells channel blocks spell one-shots");
    require(player.audibleLoopCount() == 0, "Muted spells channel suspends spell loop");
    require(player.playSystem(mnm::audio::SystemSoundCue::orderClick, 9100, -300, 0, 0),
            "UI channel remains audible while spells channel is muted");

    player.setChannelMuted(mnm::audio::AudioChannel::spells, false);
    require(player.audibleLoopCount() == 1, "Unmuting spells channel resumes spell loop");
    const auto volBefore = player.loopVoiceInfo(loopH)->volume;
    player.setChannelVolume(mnm::audio::AudioChannel::spells, -1000);
    require(player.channelVolume(mnm::audio::AudioChannel::spells) == -1000 &&
                player.loopVoiceInfo(loopH)->volume == volBefore - 1000,
            "Channel volume adjustment updates active loop immediately");

    require(player.stopLoop(loopH) && !player.isLoopActive(loopH) && player.activeLoopCount() == 0,
            "stopLoop cleans up active loop");

    // 6. Non-positional ambient terrain loop (Water 1021) dynamic volume & voice auto-suspend.
    const auto waterLoop = player.startLoopSoundId(1021, std::nullopt, mnm::audio::AudioChannel::ambient, -1200, 0);
    require(waterLoop != 0 && player.isLoopActive(waterLoop) && player.audibleLoopCount() == 1,
            "Ambient Water (1021) loop starts audible");
    require(player.setLoopVolume(waterLoop, -10000, 0), "setLoopVolume to -10000 succeeds");
    require(player.isLoopActive(waterLoop) && player.audibleLoopCount() == 0 &&
                !player.loopVoiceInfo(waterLoop).has_value(),
            "Ambient loop at -10000 suspends and frees voice slot");
    require(player.setLoopVolume(waterLoop, -800, 1200), "setLoopVolume back to audible succeeds");
    const auto waterInfo = player.loopVoiceInfo(waterLoop);
    require(player.audibleLoopCount() == 1 && waterInfo.has_value() &&
                waterInfo->volume == -800 && waterInfo->pan == 1200,
            "Ambient loop resumes with updated volume and pan");
    require(!player.setLoopVolume(999999u, -500, 0), "Unknown LoopHandle setLoopVolume returns false");
    require(player.stopLoop(waterLoop), "Stop ambient water loop");

    player.stopAll();
    require(player.activeVoiceCount() == 0, "Final stopAll clean");
}

void testInstalledGameCatalog(const std::filesystem::path& gameRoot) {
    const auto cat = mnm::audio::SoundCatalog::load(gameRoot);
    require(cat.hasSpellsCfg(), "Installed game must decode CFG/Encrypted/spells.cfg");
    require(cat.tuning().maxSimultaneousSounds == 12, "Installed Sounds.ini MaxSimultaneousSounds=12");
    require(cat.entryCount() >= 350, "Installed Sounds.ini entry count");
    require(cat.playableEntryCount() >= 340, "Installed Sounds.ini playable entry count");
    require(cat.groupCount() >= 50, "Installed Sounds.ini randomised group count");

    // Verify Stream (1016) is explicitly reported missing (known original absence), not guessed.
    require(!cat.resolveSoundId(1016).has_value(), "Stream (1016) remains unplayable");

    // 1. Verify ALL 23 creature species have playable attack, death, flinch, summonAck, idle, movement, eat
    //    AND all 6 surface-aware footfall groups!
    const auto speciesIds = cat.supportedSpeciesIds();
    require(speciesIds.size() == 23, "All 23 creature species must be mapped");
    constexpr std::array<mnm::audio::SpeciesSoundAction, 8> kAllActions = {
        mnm::audio::SpeciesSoundAction::meleeAttack,
        mnm::audio::SpeciesSoundAction::rangedAttack,
        mnm::audio::SpeciesSoundAction::death,
        mnm::audio::SpeciesSoundAction::flinch,
        mnm::audio::SpeciesSoundAction::summonAck,
        mnm::audio::SpeciesSoundAction::idle,
        mnm::audio::SpeciesSoundAction::movement,
        mnm::audio::SpeciesSoundAction::eat,
    };
    constexpr std::array<mnm::audio::FootfallSurface, 6> kAllSurfaces = {
        mnm::audio::FootfallSurface::grass,
        mnm::audio::FootfallSurface::hard,
        mnm::audio::FootfallSurface::wood,
        mnm::audio::FootfallSurface::marshy,
        mnm::audio::FootfallSurface::wet,
        mnm::audio::FootfallSurface::undergrowth,
    };
    for (std::uint32_t sp : speciesIds) {
        for (auto act : kAllActions) {
            const auto sid = cat.speciesSoundId(sp, act);
            if (act == mnm::audio::SpeciesSoundAction::flinch &&
                !mnm::audio::pe32SpeciesFlinchSoundId(sp).has_value()) {
                require(!sid.has_value(),
                        "PE32 0x005708e0 silent-flinch species must return nullopt: " +
                            std::to_string(sp));
                continue;
            }
            require(sid.has_value(),
                    "Missing sound ID for species " + std::to_string(sp));
            const auto path = cat.resolveWavePath(*sid, 0);
            require(path.has_value(),
                    "Unplayable WAV for species " + std::to_string(sp) +
                        " id=" + std::to_string(*sid));
        }
        // Verify exact PE32 0x005708e0 (flinch) and 0x00570bd0 (death) parity.
        require(cat.speciesSoundId(sp, mnm::audio::SpeciesSoundAction::flinch) ==
                    mnm::audio::pe32SpeciesFlinchSoundId(sp),
                "Species flinch ID must match PE32 0x005708e0 for species " + std::to_string(sp));
        require(cat.speciesSoundId(sp, mnm::audio::SpeciesSoundAction::death) ==
                    mnm::audio::pe32SpeciesDeathSoundId(sp),
                "Species death ID must match PE32 0x00570bd0 for species " + std::to_string(sp));
        for (auto surf : kAllSurfaces) {
            const auto mid = cat.speciesMovementSoundId(sp, surf);
            require(mid.has_value() && cat.resolveWavePath(*mid, 0).has_value(),
                    "Missing surface movement WAV for species " + std::to_string(sp));
        }
    }
    // Verify species-specific eating cues & surface footfall overrides.
    require(cat.speciesSoundId(18, mnm::audio::SpeciesSoundAction::eat) == 37, "Dragon eating 37");
    require(cat.speciesSoundId(2, mnm::audio::SpeciesSoundAction::eat) == 73, "Centaur eat-drink 73");
    require(cat.speciesSoundId(9, mnm::audio::SpeciesSoundAction::eat) == 93, "Manticore eating 93");
    require(cat.speciesSoundId(14, mnm::audio::SpeciesSoundAction::eat) == 124, "Zombie slurp 124");
    require(cat.speciesSoundId(21, mnm::audio::SpeciesSoundAction::eat) == 192, "Troll eating-drinking 192");
    require(cat.speciesSoundId(19, mnm::audio::SpeciesSoundAction::eat) == 256, "Faun eat-drink 256");
    require(cat.speciesMovementSoundId(1, mnm::audio::FootfallSurface::wood) == 500, "Biped wood 500");
    require(cat.speciesMovementSoundId(1, mnm::audio::FootfallSurface::undergrowth) == 516, "Undergrowth 516");
    require(cat.speciesMovementSoundId(8, mnm::audio::FootfallSurface::grass) == 506, "Quadruped grass 506");
    require(cat.speciesMovementSoundId(8, mnm::audio::FootfallSurface::wood) == 528, "Quadruped wood 528");
    require(cat.speciesMovementSoundId(17, mnm::audio::FootfallSurface::wet) == 529, "Crocodile water splash 529");
    require(!cat.speciesMovementSoundId(99, mnm::audio::FootfallSurface::grass).has_value(),
            "Out-of-range species movement returns nullopt");

    // Verify all 5 wizard voice stages (PE32 creature+0x95e order 0..4:
    // 0=young, 1=middle, 2=old, 3=enemy, 4=female) across all 8 actions.
    constexpr std::array<mnm::audio::WizardVoiceStage, 5> kAllWizardStages = {
        mnm::audio::WizardVoiceStage::young,
        mnm::audio::WizardVoiceStage::middle,
        mnm::audio::WizardVoiceStage::old,
        mnm::audio::WizardVoiceStage::enemy,
        mnm::audio::WizardVoiceStage::female,
    };
    for (auto stage : kAllWizardStages) {
        for (auto act : kAllActions) {
            const auto wid = cat.wizardSoundId(stage, act);
            require(wid.has_value() && cat.resolveWavePath(*wid, 0).has_value(),
                    "Wizard stage sound missing");
        }
        require(cat.wizardSoundId(stage, mnm::audio::SpeciesSoundAction::flinch) ==
                    mnm::audio::pe32SpeciesFlinchSoundId(0u, stage),
                "Wizard flinch ID must match PE32 0x005708e0 sub-table 0x00570a78");
        require(cat.wizardSoundId(stage, mnm::audio::SpeciesSoundAction::death) ==
                    mnm::audio::pe32SpeciesDeathSoundId(0u, stage),
                "Wizard death ID must match PE32 0x00570bd0 sub-table 0x00570d88");
    }
    require(cat.wizardSoundId(mnm::audio::WizardVoiceStage::young, mnm::audio::SpeciesSoundAction::death) == 495,
            "Young Cornelius Ywiz die 495");
    require(cat.wizardSoundId(mnm::audio::WizardVoiceStage::middle, mnm::audio::SpeciesSoundAction::death) == 496,
            "Middle Cornelius Mwiz die 496");
    require(cat.wizardSoundId(mnm::audio::WizardVoiceStage::old, mnm::audio::SpeciesSoundAction::death) == 497,
            "Old Cornelius Owiz die 497");
    require(cat.wizardSoundId(mnm::audio::WizardVoiceStage::enemy, mnm::audio::SpeciesSoundAction::flinch) == 1101 &&
                cat.wizardSoundId(mnm::audio::WizardVoiceStage::enemy, mnm::audio::SpeciesSoundAction::death) == 1102,
            "Enemy wizard voice slot 3 (Ewiz 1101/1102)");
    require(cat.wizardSoundId(mnm::audio::WizardVoiceStage::female, mnm::audio::SpeciesSoundAction::flinch) == 1201 &&
                cat.wizardSoundId(mnm::audio::WizardVoiceStage::female, mnm::audio::SpeciesSoundAction::death) == 1202,
            "Female/Friendly wizard voice slot 4 (Fwiz 1201/1202)");
    for (bool enemy : {false, true}) {
        require(cat.speciesSoundId(0, mnm::audio::SpeciesSoundAction::meleeAttack, enemy).has_value(),
                "Wizard attack sound");
        require(cat.speciesSoundId(0, mnm::audio::SpeciesSoundAction::death, enemy).has_value(),
                "Wizard death sound");
        require(cat.speciesSoundId(0, mnm::audio::SpeciesSoundAction::flinch, enemy).has_value(),
                "Wizard flinch sound");
    }

    // 2. Verify ALL Stage S6 spell families resolve to playable WAV cues!
    const std::vector<std::uint32_t> kStageS6Spells = {
        // Summons (1..23)
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23,
        // Targeted buffs
        41, 42, 74, 78, 82, 83, 84, 85, 86,
        // Targeted debuffs
        44, 46, 50, 54, 68, 80, 97,
        // Projectiles & AoE
        62, 71, 73, 89, 93, 94, 95, 96, 98, 99,
        // Lightning & trails
        72, 87, 88, 100,
        // Hazards & bombardment
        33, 34, 35, 58, 65, 75, 76, 77, 81,
        // Totems
        69, 70, 91, 92,
        // Teleport, sacrifice, Raise Dead, Bury, Disenchant
        36, 38, 43, 52, 55, 60, 79, 90,
    };
    std::set<mnm::audio::SpellSoundFamily> coveredFamilies;
    for (std::uint32_t spellId : kStageS6Spells) {
        const auto prof = cat.spellProfile(spellId);
        require(prof.has_value(), "Missing spell profile for spell " + std::to_string(spellId));
        coveredFamilies.insert(prof->family);
        const auto castId = cat.spellSoundId(spellId, mnm::audio::SpellSoundPhase::cast);
        const auto impactId = cat.spellSoundId(spellId, mnm::audio::SpellSoundPhase::impact);
        const auto interruptId = cat.spellSoundId(spellId, mnm::audio::SpellSoundPhase::interrupt);
        require(castId && cat.resolveWavePath(*castId).has_value(),
                "Unplayable cast WAV for spell " + std::to_string(spellId));
        require(impactId && cat.resolveWavePath(*impactId).has_value(),
                "Unplayable impact WAV for spell " + std::to_string(spellId));
        require(interruptId && cat.resolveWavePath(*interruptId).has_value(),
                "Unplayable interrupt WAV for spell " + std::to_string(spellId));
    }
    require(coveredFamilies.size() == 11, "All 11 Stage S6 spell families covered");

    // Verify specific authoritative spells.cfg SpellBoxSound ingestions:
    require(cat.spellProfile(38)->cast == 731, "Bury uses Sounds.ini 731");
    require(cat.spellProfile(43)->cast == 733, "Disenchant uses Sounds.ini 733");
    require(cat.spellProfile(55)->cast == 738, "Teleport uses Sounds.ini 738");
    require(cat.spellProfile(87)->cast == 903, "Chain Lightning uses Thunder group 903");
    require(cat.spellProfile(33)->cast == 702, "Gooey Blob uses group 702");
    require(cat.spellProfile(33)->loop == 752, "Gooey Blob continuous ambient loop uses 752");
    require(cat.spellProfile(69)->cast == 754, "Totem of Life uses 754");
    require(cat.spellProfile(85)->cast == 712, "Invisibility uses 712");
    require(cat.spellProfile(54)->cast == 737, "Subversion uses 737");
    require(cat.spellProfile(80)->cast == 716, "Levitate uses 716");
    require(cat.spellProfile(65)->loop == 713, "Pestilence loops 713");
    require(cat.spellProfile(84)->impact == 753, "Magic Wings impact uses 753");
    require(cat.spellProfile(33)->expire == 752, "Gooey Blob expire uses 752");
    require(mnm::audio::canonicalPlayerSpellIds().size() == 63u, "63 canonical player spells");

    // Verify randomised thunder group (903) expands across all 4 Thunder WAVs (910..913).
    std::set<std::int32_t> thunderMembers;
    for (std::uint32_t seed = 0; seed < 4; ++seed) {
        auto id = cat.resolveSoundId(903, seed);
        require(id.has_value(), "Thunder group member missing");
        thunderMembers.insert(*id);
    }
    require(thunderMembers == std::set<std::int32_t>({910, 911, 912, 913}),
            "Thunder group 903 must cycle 910..913");

    // 3. Verify ALL 123 world objects (0..122) across pickup & activate.
    for (std::uint32_t objId = 0; objId < mnm::audio::kWorldObjectCount; ++objId) {
        const auto pId = cat.objectSoundId(objId, mnm::audio::ObjectSoundAction::pickup);
        const auto aId = cat.objectSoundId(objId, mnm::audio::ObjectSoundAction::activate);
        require(pId.has_value() && cat.resolveWavePath(*pId, 0).has_value(),
                "Missing pickup WAV for object " + std::to_string(objId));
        require(aId.has_value() && cat.resolveWavePath(*aId, 0).has_value(),
                "Missing activate WAV for object " + std::to_string(objId));
    }
    require(cat.objectSoundId(0u, mnm::audio::ObjectSoundAction::activate) == 1027, "Meat -> Eat food 1027");
    require(cat.objectSoundId(3u, mnm::audio::ObjectSoundAction::activate) == 1027, "Fish -> Eat food 1027");
    require(cat.objectSoundId(4u, mnm::audio::ObjectSoundAction::activate) == 1028, "Wine -> Drink 1028");
    require(cat.objectSoundId(7u, mnm::audio::ObjectSoundAction::activate) == 747, "Gauntlet of Might 747");
    require(cat.objectSoundId(10u, mnm::audio::ObjectSoundAction::activate) == 903, "Thor's Hammer Thunder 903");
    require(cat.objectSoundId(11u, mnm::audio::ObjectSoundAction::activate) == 745, "Campaniform Bell 745");
    require(cat.objectSoundId(13u, mnm::audio::ObjectSoundAction::activate) == 746, "Drum of Convocation 746");
    require(cat.objectSoundId(14u, mnm::audio::ObjectSoundAction::activate) == 1011, "Skull of Baaal buzzer 1011");
    require(cat.objectSoundId(16u, mnm::audio::ObjectSoundAction::activate) == 1046, "Hand of Glory unlock 1046");
    require(cat.objectSoundId(17u, mnm::audio::ObjectSoundAction::activate) == 714, "Hex Pendant ward 714");
    require(cat.objectSoundId(19u, mnm::audio::ObjectSoundAction::pickup) == 1025, "Mana Sprite pickup 1025");
    require(cat.objectSoundId(20u, mnm::audio::ObjectSoundAction::activate) == 1011, "Golden Wishbone buzzer 1011");
    require(cat.objectSoundId(27u, mnm::audio::ObjectSoundAction::activate) == 744, "Syrinx Pipes 744");
    require(cat.objectSoundId(50u, mnm::audio::ObjectSoundAction::activate) == 1046, "Treasure Chest open 1046");
    require(cat.objectSoundId(51u, mnm::audio::ObjectSoundAction::activate) == 1046, "Door Key unlock 1046");
    require(cat.objectSoundId(52u, mnm::audio::ObjectSoundAction::activate) == 1046, "Chest Key unlock 1046");
    require(cat.objectSoundId(53u, mnm::audio::ObjectSoundAction::activate) == 808, "Spell Scroll page turn 808");
    require(cat.objectSoundId(58u, mnm::audio::ObjectSoundAction::activate) == 726, "Summon Champion of Chaos 726");
    require(cat.objectSoundId(60u, mnm::audio::ObjectSoundAction::activate) == 704, "Tangle Seed Tanglevine 704");
    require(cat.objectSoundId(120u, mnm::audio::ObjectSoundAction::activate) == 745, "The Grail fanfare 745");
    require(cat.objectSoundId(121u, mnm::audio::ObjectSoundAction::activate) == 745, "Golden Fleece fanfare 745");
    require(cat.objectSoundId(122u, mnm::audio::ObjectSoundAction::activate) == 745, "Emerald Tablet fanfare 745");
    require(!cat.objectSoundId(123u, mnm::audio::ObjectSoundAction::activate).has_value(),
            "Out-of-range object 123 returns nullopt");

    // 4. Verify all 36 SystemSoundCues (UI, Grimoire, Spell Research, Doors/Gates, Portals, Ambient).
    constexpr std::array<mnm::audio::SystemSoundCue, mnm::audio::kSystemSoundCueCount> kSystemCues = {
        mnm::audio::SystemSoundCue::orderClick,
        mnm::audio::SystemSoundCue::spellClick,
        mnm::audio::SystemSoundCue::scannerClick,
        mnm::audio::SystemSoundCue::pageTurn,
        mnm::audio::SystemSoundCue::interfaceEnter,
        mnm::audio::SystemSoundCue::castGeneric,
        mnm::audio::SystemSoundCue::castFail,
        mnm::audio::SystemSoundCue::castInterrupt,
        mnm::audio::SystemSoundCue::summonCast,
        mnm::audio::SystemSoundCue::manaRecharge,
        mnm::audio::SystemSoundCue::manaSprite,
        mnm::audio::SystemSoundCue::itemPickup,
        mnm::audio::SystemSoundCue::eatFood,
        mnm::audio::SystemSoundCue::drink,
        mnm::audio::SystemSoundCue::portalOpen,
        mnm::audio::SystemSoundCue::switchToggle,
        mnm::audio::SystemSoundCue::doorOpen,
        mnm::audio::SystemSoundCue::doorClose,
        mnm::audio::SystemSoundCue::bridgeCollapse,
        mnm::audio::SystemSoundCue::buildingFall,
        mnm::audio::SystemSoundCue::genericMeleeHit,
        mnm::audio::SystemSoundCue::creatureExplode,
        mnm::audio::SystemSoundCue::friendlyWizardDeath,
        mnm::audio::SystemSoundCue::enemyWizardDeath,
        mnm::audio::SystemSoundCue::victorySting,
        mnm::audio::SystemSoundCue::defeatSting,
        mnm::audio::SystemSoundCue::keyClick,
        mnm::audio::SystemSoundCue::grimoireImageOpen,
        mnm::audio::SystemSoundCue::grimoireImageClose,
        mnm::audio::SystemSoundCue::spellResearchComplete,
        mnm::audio::SystemSoundCue::talismanEquip,
        mnm::audio::SystemSoundCue::gateOpen,
        mnm::audio::SystemSoundCue::portalAmbient,
        mnm::audio::SystemSoundCue::countdownTick,
        mnm::audio::SystemSoundCue::ambientCrickets,
        mnm::audio::SystemSoundCue::ambientWater,
    };
    for (auto cue : kSystemCues) {
        for (std::uint32_t seed = 0; seed < 3u; ++seed) {
            const auto id = cat.systemCueSoundId(cue, seed);
            require(cat.resolveWavePath(id, seed).has_value(), "System cue WAV missing");
        }
    }
    require(cat.systemCueSoundId(mnm::audio::SystemSoundCue::keyClick, 0) == 801 &&
                cat.systemCueSoundId(mnm::audio::SystemSoundCue::keyClick, 1) == 802 &&
                cat.systemCueSoundId(mnm::audio::SystemSoundCue::keyClick, 2) == 803,
            "keyClick cycles 801..803");
    require(cat.systemCueSoundId(mnm::audio::SystemSoundCue::portalAmbient, 0) == 1040 &&
                cat.systemCueSoundId(mnm::audio::SystemSoundCue::portalAmbient, 1) == 1041 &&
                cat.systemCueSoundId(mnm::audio::SystemSoundCue::portalAmbient, 2) == 1042,
            "portalAmbient cycles 1040..1042");
    require(cat.systemCueSoundId(mnm::audio::SystemSoundCue::gateOpen) == 1019, "gateOpen 1019");
    require(cat.systemCueSoundId(mnm::audio::SystemSoundCue::grimoireImageOpen) == 812 &&
                cat.systemCueSoundId(mnm::audio::SystemSoundCue::grimoireImageClose) == 813,
            "Grimoire Picview1/Picview2 812/813");

    // 5. Run programmatic SoundCatalog::auditCoverage() gate!
    const auto audit = cat.auditCoverage();
    require(audit.playerSpellsCovered == 63u && audit.missingPlayerSpells.empty(),
            "Audit: 63/63 player spells must be covered");
    require(audit.totalSpellsCovered == 76u, "Audit: all 76 catalog spells must be covered");
    require(cat.spellSoundId(101u, mnm::audio::SpellSoundPhase::cast) == 384,
            "Champion of Law Paralysis Ray (SPELL_101) cast sound must resolve to 384 (COL ranged combat)");
    {
        const auto hermes = cat.speciesProfile(27u, false);
        require(hermes.has_value() && hermes->flinch == 0,
                "Hermes (species 27) profile must have silent flinch (0) per 0x005708e0");
    }
    require(audit.speciesCovered == 23u && audit.missingSpeciesIds.empty(),
            "Audit: 23/23 species must be covered across all 8 actions and 6 footfall surfaces");
    require(audit.wizardStagesCovered == 5u, "Audit: all 5 wizard voice stages must be covered");
    require(audit.objectsCovered == 123u && audit.missingObjectIds.empty(),
            "Audit: 123/123 world objects must be covered across pickup and activate");
    require(audit.systemCuesCovered == mnm::audio::kSystemSoundCueCount &&
                audit.missingSystemCues.empty(),
            "Audit: 36/36 system/UI/ambient cues must be covered");
    require(audit.missingIniIds == std::vector<std::int32_t>({1016}),
            "Audit: only known original missing entry 1016 (Stream) should be unplayable");
    require(audit.reachableConcreteWaveCount >= 220u,
            "Audit: high concrete WAV coverage reachable via catalog APIs");

    // 6. Exercise headless SoundCatalogPlayer on ALL 63 player spells, ALL 23 species,
    //    5 wizard stages, key artifacts, UI cues, AND decode every playable WAV in Sounds.ini!
    auto store = std::get<mnm::assets::AssetStore>(mnm::assets::AssetStore::create(gameRoot));
    mnm::audio::SoundCatalogPlayer player(cat, std::move(store), 48000, 128u * 1024u * 1024u);
    std::uint64_t nowMs = 1000;
    for (std::uint32_t sp : speciesIds) {
        require(player.playSpecies(sp, mnm::audio::SpeciesSoundAction::meleeAttack, nowMs, -500, 0, false, 0),
                "Play species meleeAttack " + std::to_string(sp));
        nowMs += 100;
        require(player.playSpecies(sp, mnm::audio::SpeciesSoundAction::death, nowMs, -500, 0, false, 0),
                "Play species death " + std::to_string(sp));
        nowMs += 100;
        require(player.playSpeciesMovement(sp, mnm::audio::FootfallSurface::wood, nowMs, -600, 0, 0),
                "Play species movement " + std::to_string(sp));
        nowMs += 100;
    }
    for (auto stage : kAllWizardStages) {
        require(player.playWizard(stage, mnm::audio::SpeciesSoundAction::meleeAttack, nowMs, -450, 0, 0),
                "Play wizard stage attack");
        nowMs += 100;
    }
    for (std::uint32_t spId : mnm::audio::canonicalPlayerSpellIds()) {
        require(player.playSpell(spId, mnm::audio::SpellSoundPhase::cast, nowMs, -400, 0, 0),
                "Play canonical player spell cast " + std::to_string(spId));
        nowMs += 100;
    }
    for (std::uint32_t objId : {0u, 3u, 7u, 10u, 11u, 13u, 19u, 27u, 50u, 53u, 120u}) {
        require(player.playObject(objId, mnm::audio::ObjectSoundAction::activate, nowMs, -400, 0, 0),
                "Play object activate " + std::to_string(objId));
        nowMs += 100;
    }
    require(player.playObjectAt(7u, mnm::audio::ObjectSoundAction::activate, {4.0f, 0.0f, false, -200}, nowMs, 0),
            "Play spatial Gauntlet of Might");
    nowMs += 100;
    require(player.playSpeciesMovementAt(4u, mnm::audio::FootfallSurface::grass,
                                         {4.0f, 0.0f, false, -200}, nowMs, 0) &&
                player.lastPlayedSoundId() == 515,
            "Play spatial Griffin wingbeats 515");
    nowMs += 100;
    require(player.playSpeciesMovementAt(17u, mnm::audio::FootfallSurface::wet,
                                         {4.0f, 0.0f, false, -200}, nowMs, 0) &&
                player.lastPlayedSoundId() == 529,
            "Play spatial Crocodile water splash 529");
    nowMs += 100;
    require(player.playSystem(mnm::audio::SystemSoundCue::grimoireImageOpen, nowMs, -400, 0, 0),
            "Play grimoireImageOpen");
    nowMs += 100;
    require(player.playSystem(mnm::audio::SystemSoundCue::gateOpen, nowMs, -400, 0, 0),
            "Play gateOpen");
    nowMs += 100;
    require(player.playSystem(mnm::audio::SystemSoundCue::castInterrupt, nowMs, -400, 0, 0),
            "Play castInterrupt");
    require(player.activeVoiceCount() <= cat.tuning().maxSimultaneousSounds,
            "Active voices bounded by Sounds.ini MaxSimultaneousSounds");

    // Exhaustive PCM WAV decode audit: verify every single playable concrete WAV in Sounds.ini
    // decodes cleanly through wave_loader + Device::createStatic without errors!
    std::size_t decodedConcreteWavs = 0;
    for (std::int32_t id = 1; id <= 1300; ++id) {
        const auto* e = cat.entry(id);
        if (!e || !e->playable || e->isRandomGroup || e->relativePath.empty())
            continue;
        require(player.preloadSoundId(id),
                "Failed to decode installed WAV for Sounds.ini ID " + std::to_string(id) +
                    " (" + e->relativePath + ")");
        ++decodedConcreteWavs;
    }
    require(decodedConcreteWavs >= 340u, "Decoded all 340+ playable Sounds.ini WAVs");

    std::vector<std::int16_t> mixBuf;
    require(player.mixStereo(512, mixBuf) == mnm::audio::Error::ok, "Installed mixStereo ok");
    require(mixBuf.size() == 1024 && hasNonZeroPcm(mixBuf),
            "Real installed WAV mix must produce non-zero stereo PCM");
    require(player.cachedBufferCount() == decodedConcreteWavs,
            "All decoded installed WAVs cached in Device");

    std::cout << "audio-sound-catalog-test PASS (installed): entries=" << audit.totalIniEntries
              << " playable=" << audit.playableIniEntries
              << " groups=" << audit.groupCount
              << " species=" << audit.speciesCovered << "/23"
              << " wizards=" << audit.wizardStagesCovered << "/5"
              << " player_spells=" << audit.playerSpellsCovered << "/63"
              << " total_spells=" << audit.totalSpellsCovered << "/76"
              << " objects=" << audit.objectsCovered << "/123"
              << " system_cues=" << audit.systemCuesCovered << "/" << mnm::audio::kSystemSoundCueCount
              << " reachable_wavs=" << audit.reachableConcreteWaveCount
              << " decoded_wavs=" << decodedConcreteWavs
              << " played=" << player.playedCount() << '\n';

    testSpatialLoopsAndChannels(gameRoot, cat);

    // 7. Exact static PE32 PlaySpellCastSound (0x00571180), 410 fallback (0x0056f0f1),
    //    and Calc3DVolumeAndPan (0x005715b0..0x00571918) parity verification.
    std::size_t mappedPe32Spells = 0;
    for (std::uint32_t sid = 1u; sid <= 102u; ++sid) {
        if (const auto pe32Id = mnm::audio::pe32SpellCastSoundId(sid)) {
            ++mappedPe32Spells;
            require(cat.resolveWavePath(*pe32Id, 0).has_value(),
                    "PE32 PlaySpellCastSound ID must resolve to playable WAV for spell " +
                        std::to_string(sid));
        }
    }
    require(mappedPe32Spells == 66u, "Exact 66 PE32 castable spells in 1..102");
    require(mnm::audio::pe32SpellCastSoundId(1u) == 701 &&
                mnm::audio::pe32SpellCastSoundId(23u) == 701 &&
                mnm::audio::pe32SpellCastSoundId(41u) == 749 &&
                mnm::audio::pe32SpellCastSoundId(55u) == 738 &&
                mnm::audio::pe32SpellCastSoundId(62u) == 708 &&
                mnm::audio::pe32SpellCastSoundId(71u) == 708 &&
                mnm::audio::pe32SpellCastSoundId(77u) == 739 &&
                mnm::audio::pe32SpellCastSoundId(81u) == 715 &&
                mnm::audio::pe32SpellCastSoundId(89u) == 708 &&
                mnm::audio::pe32SpellCastSoundId(92u) == 717 &&
                mnm::audio::pe32SpellCastSoundId(93u) == 415 &&
                mnm::audio::pe32SpellCastSoundId(94u) == 418 &&
                mnm::audio::pe32SpellCastSoundId(95u) == 71 &&
                mnm::audio::pe32SpellCastSoundId(96u) == 95 &&
                mnm::audio::pe32SpellCastSoundId(97u) == 6 &&
                mnm::audio::pe32SpellCastSoundId(98u) == 751 &&
                mnm::audio::pe32SpellCastSoundId(99u) == 35 &&
                mnm::audio::pe32SpellCastSoundId(102u) == 394 &&
                !mnm::audio::pe32SpellCastSoundId(34u).has_value() &&
                !mnm::audio::pe32SpellCastSoundId(73u).has_value(),
            "PE32 PlaySpellCastSound 66-spell mapping spot checks");

    // Verify aligned non-SpellBoxSound projectile/debuff cast IDs & SpellSoundPhase::pe32Cast.
    for (const auto [spId, expectedCast] : std::array<std::pair<std::uint32_t, std::int32_t>, 10>{{
             {62u, 708}, {89u, 708}, {93u, 415}, {94u, 418}, {95u, 71},
             {96u, 95}, {97u, 6}, {98u, 751}, {99u, 35}, {102u, 394},
         }}) {
        const auto prof = cat.spellProfile(spId);
        require(prof.has_value() && prof->pe32Cast == expectedCast &&
                    cat.spellSoundId(spId, mnm::audio::SpellSoundPhase::pe32Cast) == expectedCast,
                "PE32 cast ID mismatch for spell " + std::to_string(spId));
        if (prof->spellBoxSound <= 0 || prof->spellBoxSound == 9999 || prof->spellBoxSound == 1000) {
            require(prof->cast == expectedCast,
                    "Aligned fallback cast ID mismatch for spell " + std::to_string(spId) +
                        " got=" + std::to_string(prof->cast) +
                        " expected=" + std::to_string(expectedCast));
        }
    }
    require(cat.spellSoundId(1u, mnm::audio::SpellSoundPhase::pe32Cast) == 701 &&
                cat.spellSoundId(41u, mnm::audio::SpellSoundPhase::pe32Cast) == 749,
            "SpellSoundPhase::pe32Cast resolves authoritative PE32 cast ID");

    // Verify missing PE32 sound ID 1024 ('Creature shatter', RBF-04) and
    // missing Stream.wav sound ID 1016 ('Stream', RBF-13):
    // raw Sounds.ini lookup is empty; native fallback aliases to 1023 / 1021;
    // strict PE32 fallback maps both to 410 ('Generic impact').
    require(!cat.resolveSoundId(1024).has_value(), "1024 absent in raw Sounds.ini lookup");
    require(cat.resolveSoundIdWithPe32Fallback(1024) == 1023,
            "RBF-04 native fix aliases missing ID 1024 ('Creature shatter') -> 1023 ('Creature explode')");
    require(cat.resolveSoundIdWithPe32Fallback(1024, 0, true) == 410,
            "RBF-04 strict PE32 fallback maps missing ID 1024 -> 410 ('Generic impact')");
    require(!cat.resolveSoundId(1016).has_value(), "1016 ('Stream') unplayable in raw Sounds.ini lookup");
    require(cat.resolveSoundIdWithPe32Fallback(1016) == 1021,
            "RBF-13 native fix aliases missing ID 1016 ('Stream') -> 1021 ('Water')");
    require(cat.resolveSoundIdWithPe32Fallback(1016, 0, true) == 410,
            "RBF-13 strict PE32 fallback maps missing ID 1016 -> 410 ('Generic impact')");

    // Verify exact PE32 distance attenuation, FOW muffling, rotation projection & +/-3333 pan.
    require(mnm::audio::pe32DistanceVolumeMb(0, 60) == 0 &&
                mnm::audio::pe32DistanceVolumeMb(30, 60) == -2500 &&
                mnm::audio::pe32DistanceVolumeMb(60, 60) == -5000 &&
                mnm::audio::pe32DistanceVolumeMb(61, 60) == -5000,
            "PE32 distance attenuation exact mB");
    require(mnm::audio::pe32ApplyFowMufflingMb(0, -65, -65) == 0 &&
                mnm::audio::pe32ApplyFowMufflingMb(0, -96, -65) == -2500 &&
                mnm::audio::pe32ApplyFowMufflingMb(0, -127, -65) == -5000,
            "PE32 FOW muffling exact mB");
    require(mnm::audio::pe32IsometricScreenDx(10, 4, 0u) == 3 &&
                mnm::audio::pe32IsometricScreenDx(10, 4, 1u) == 7 &&
                mnm::audio::pe32IsometricScreenDx(10, 4, 2u) == -3 &&
                mnm::audio::pe32IsometricScreenDx(10, 4, 3u) == -7,
            "PE32 isometric rotation screen_dx projection");
    require(mnm::audio::pe32StereoPanMb(0, 20) == 0 &&
                mnm::audio::pe32StereoPanMb(10, 20) == 1666 &&
                mnm::audio::pe32StereoPanMb(20, 20) == 3333 &&
                mnm::audio::pe32StereoPanMb(-25, 20) == -3333,
            "PE32 stereo pan +/-3333 mB clamp");

    const mnm::audio::SpatialListener2D pe32Lis{0.0f, 0.0f, 0u, true, true};
    const auto pe32FarRight =
        mnm::audio::computeSpatialMix(cat.tuning(), pe32Lis, {40.0f, -10.0f, false, 0, std::int8_t(0)});
    require(pe32FarRight.audible && pe32FarRight.pan == 3333,
            "PE32 spatial mix caps stereo pan at +3333 mB");
    const auto pe32Shroud =
        mnm::audio::computeSpatialMix(cat.tuning(), pe32Lis, {0.0f, 0.0f, true, 0, std::int8_t(-96)});
    require(pe32Shroud.audible && pe32Shroud.volumeAttenuation == -2500,
            "PE32 explored shroud (-96) muffles to -2500 mB");
    const auto pe32Dark =
        mnm::audio::computeSpatialMix(cat.tuning(), pe32Lis, {0.0f, 0.0f, true, 0, std::int8_t(-127)});
    require(!pe32Dark.audible && pe32Dark.volumeAttenuation == -5000,
            "PE32 unexplored darkness (-127) silences at -5000 mB cutoff");

    // Exercise SoundCatalogPlayer PE32 playback: RBF-04 aliases 1024 -> 1023 ('Creature explode'),
    // while other missing IDs still fall back to 410 ('Generic impact').
    player.stopAll();
    player.setListener(pe32Lis);
    require(player.playPe32SoundId(1024, 20000, 0, 0, 0) && player.lastPlayedSoundId() == 1023,
            "playPe32SoundId(1024) must play RBF-04 alias 1023 ('Creature explode')");
    require(player.playPe32SoundId(99999, 20050, 0, 0, 0) && player.lastPlayedSoundId() == 410,
            "playPe32SoundId(99999) must fall back to 410 ('Generic impact')");
    require(player.playPe32SpellCast(1u, std::nullopt, true, 20100, 0) &&
                player.lastPlayedSoundId() == 701,
            "playPe32SpellCast(1, global) must play 701 ('Generic spell cast')");
    std::vector<mnm::audio::SoundCatalogPlayer::PlayTraceRecord> traceRecs;
    player.setPlayTraceCallback([&](const mnm::audio::SoundCatalogPlayer::PlayTraceRecord& rec) {
        traceRecs.push_back(rec);
    });
    require(player.playPe32SpellCast(71u, mnm::audio::SpatialEmitter2D{10.0f, 0.0f, false, 0, std::int8_t(0)},
                                     false, 20200, 0) &&
                player.lastPlayedSoundId() == 708,
            "playPe32SpellCast(71, 3D) must play 708 ('Fireball')");
    require(!player.playPe32SpellCast(71u, mnm::audio::SpatialEmitter2D{0.0f, 0.0f, true, 0, std::int8_t(-127)},
                                      false, 20300, 0),
            "playPe32SpellCast in unexplored darkness (-127) must be silenced");
    require(traceRecs.size() == 2u &&
                traceRecs[0].soundId == 708 && traceRecs[0].is3D && !traceRecs[0].culled &&
                traceRecs[1].soundId == 708 && traceRecs[1].is3D && traceRecs[1].culled,
            "PlayTraceCallback must report culled=false for audible 3D casts and culled=true for PE32-culled 3D casts");
    player.setPlayTraceCallback({});

    // Exercise exact 0x00570e10 player-owned special order sounds (Hero 5 -> 284, Faun 19 -> 263).
    require(mnm::audio::pe32SpecialOrderSoundId(5u, 0, 0) == 284,
            "0x00570e10 player Hero (5) must map to 284 ('Hero ok')");
    require(mnm::audio::pe32SpecialOrderSoundId(19u, 0, 0) == 263,
            "0x00570e10 player Faun (19) must map to 263 ('Faun OK')");
    require(!mnm::audio::pe32SpecialOrderSoundId(5u, 1, 0).has_value() &&
                !mnm::audio::pe32SpecialOrderSoundId(19u, 1, 0).has_value(),
            "0x00570e10 non-player-owned Hero/Faun must return nullopt");
    require(!mnm::audio::pe32SpecialOrderSoundId(1u, 0, 0).has_value(),
            "0x00570e10 other species must return nullopt");
    require(cat.specialOrderSoundId(5u, 0, 0) == 284 &&
                cat.resolveWavePath(284).has_value(),
            "Installed catalog resolves Hero special order sound 284");
    require(cat.specialOrderSoundId(19u, 0, 0) == 263 &&
                cat.resolveWavePath(263).has_value(),
            "Installed catalog resolves Faun special order sound 263");
    require(player.playSpecialOrder(5u, 0, 0, 20400, -400, 0, 0) &&
                player.lastPlayedSoundId() == 284,
            "playSpecialOrder(Hero, player) plays 284");
    require(player.playSpecialOrder(19u, 0, 0, 20500, -400, 0, 0) &&
                player.lastPlayedSoundId() == 263,
            "playSpecialOrder(Faun, player) plays 263");
    require(!player.playSpecialOrder(19u, 1, 0, 20600, -400, 0, 0),
            "playSpecialOrder(Faun, enemy) refuses cleanly");
    require(player.playSpecialOrderAt(19u, 0, 0,
                                      mnm::audio::SpatialEmitter2D{5.0f, 0.0f, false, -400, std::int8_t(0)},
                                      20700, 0) &&
                player.lastPlayedSoundId() == 263,
            "playSpecialOrderAt(Faun, player) plays 263 spatially");
    player.stopAll();
}

void testPe32SpeciesSoundTables() {
    using mnm::audio::WizardVoiceStage;
    // Exact PE32 creature+0x95e wizard voice stage ordinals (0..4):
    // 0=young, 1=middle, 2=old, 3=enemy (Ewiz 1101/1102), 4=female (Fwiz 1201/1202).
    require(static_cast<std::uint8_t>(WizardVoiceStage::young) == 0u &&
                static_cast<std::uint8_t>(WizardVoiceStage::middle) == 1u &&
                static_cast<std::uint8_t>(WizardVoiceStage::old) == 2u &&
                static_cast<std::uint8_t>(WizardVoiceStage::enemy) == 3u &&
                static_cast<std::uint8_t>(WizardVoiceStage::female) == 4u,
            "WizardVoiceStage ordinals must match PE32 creature+0x95e (3=enemy, 4=female)");

    // Wizard species 0, 24, 25, 26 all route through the 5-slot creature+0x95e sub-tables.
    const std::array<std::pair<WizardVoiceStage, std::pair<std::int32_t, std::int32_t>>, 5> kWiz = {{
        {WizardVoiceStage::young, {451, 495}},
        {WizardVoiceStage::middle, {466, 496}},
        {WizardVoiceStage::old, {481, 497}},
        {WizardVoiceStage::enemy, {1101, 1102}},
        {WizardVoiceStage::female, {1201, 1202}},
    }};
    for (std::uint32_t sp : {0u, 24u, 25u, 26u}) {
        for (const auto& [stage, expected] : kWiz) {
            require(mnm::audio::pe32SpeciesFlinchSoundId(sp, stage) == expected.first,
                    "PE32 0x005708e0 wizard flinch mismatch");
            require(mnm::audio::pe32SpeciesDeathSoundId(sp, stage) == expected.second,
                    "PE32 0x00570bd0 wizard death mismatch");
        }
        const auto badStage = static_cast<WizardVoiceStage>(5u);
        require(!mnm::audio::pe32SpeciesFlinchSoundId(sp, badStage).has_value() &&
                    !mnm::audio::pe32SpeciesDeathSoundId(sp, badStage).has_value(),
                "Out-of-range wizard voice > 4 returns nullopt");
    }

    // Exact 23-species PE32 0x005708e0 (flinch) and 0x00570bd0 (death) tables (0 = silent).
    constexpr std::array<std::int32_t, 24> kExpectedFlinch = {
        451, 211, 72, 231, 142, 271, 331, 22, 2, 92, 52, 0,
        311, 0, 122, 171, 292, 112, 32, 251, 382, 191, 0, 392,
    };
    constexpr std::array<std::int32_t, 24> kExpectedDeath = {
        495, 214, 76, 232, 142, 273, 333, 22, 5, 97, 55, 371,
        311, 351, 122, 171, 294, 112, 36, 253, 383, 196, 125, 393,
    };
    for (std::uint32_t sp = 1u; sp <= 23u; ++sp) {
        const auto f = mnm::audio::pe32SpeciesFlinchSoundId(sp);
        if (kExpectedFlinch[sp] == 0) {
            require(!f.has_value(), "Expected silent PE32 flinch for species " + std::to_string(sp));
        } else {
            require(f == kExpectedFlinch[sp],
                    "PE32 0x005708e0 flinch mismatch for species " + std::to_string(sp));
        }
        require(mnm::audio::pe32SpeciesDeathSoundId(sp) == kExpectedDeath[sp],
                "PE32 0x00570bd0 death mismatch for species " + std::to_string(sp));
    }
    require(!mnm::audio::pe32SpeciesFlinchSoundId(27u).has_value() &&
                !mnm::audio::pe32SpeciesDeathSoundId(27u).has_value(),
            "Out-of-range species 27 (Hermes) returns nullopt");

    // 0x00570a90 (table 0x00570b74, base=1, cases 1..23): species taunt/gesture SFX
    const std::array<std::pair<std::uint32_t, std::int32_t>, 14> singleTaunts = {{
        {1u, 212}, {2u, 74}, {4u, 144}, {6u, 332}, {7u, 24},
        {8u, 4},   {9u, 98}, {10u, 53}, {13u, 350}, {14u, 123},
        {18u, 33}, {19u, 254}, {20u, 381}, {21u, 194},
    }};
    for (const auto& [sp, expectedId] : singleTaunts) {
        const auto res = mnm::audio::pe32SpeciesTauntSoundIds(sp);
        require(res.count == 1u && res.ids[0] == expectedId,
                "0x00570a90 taunt sound mismatch for species " + std::to_string(sp));
    }
    const auto cocTaunt = mnm::audio::pe32SpeciesTauntSoundIds(23u);
    require(cocTaunt.count == 2u && cocTaunt.ids[0] == 391 && cocTaunt.ids[1] == 398,
            "0x00570a90 Champion of Chaos (23) must emit dual taunt sounds 391 and 398");
    for (const std::uint32_t silentSp : {0u, 3u, 5u, 11u, 12u, 15u, 16u, 17u, 22u, 24u, 25u, 26u, 27u}) {
        require(mnm::audio::pe32SpeciesTauntSoundIds(silentSp).count == 0u,
                "0x00570a90 must be silent for species " + std::to_string(silentSp));
    }

    // 0x00592780 G04/G05 (Wizard::Spawn voice-bank classifier + mode-5 portrait lookup):
    using Stage = mnm::audio::WizardVoiceStage;
    require(mnm::audio::pe32ClassifyWizardVoiceStage("Anims\\Wizard1.ani") == Stage::young &&
                mnm::audio::pe32ClassifyWizardVoiceStage("anims/WIZARD2.ANI") == Stage::young &&
                mnm::audio::pe32ClassifyWizardVoiceStage("wizard3") == Stage::middle &&
                mnm::audio::pe32ClassifyWizardVoiceStage("WIZARD4.ani") == Stage::middle &&
                mnm::audio::pe32ClassifyWizardVoiceStage("wizard5") == Stage::old &&
                mnm::audio::pe32ClassifyWizardVoiceStage("wizard6.ani") == Stage::old &&
                mnm::audio::pe32ClassifyWizardVoiceStage("Greek_Female.ani") == Stage::female &&
                mnm::audio::pe32ClassifyWizardVoiceStage("ARIADNE") == Stage::female &&
                mnm::audio::pe32ClassifyWizardVoiceStage("Camulos.ani") == Stage::enemy,
            "0x00592c8e wizard voice-bank classifier must match exact strcmpi chain");
    require(mnm::audio::pe32ClassifyWizardVoiceStage("Camulos.ani", true, 0) == Stage::young &&
                mnm::audio::pe32ClassifyWizardVoiceStage("Camulos.ani", true, 2) == Stage::middle &&
                mnm::audio::pe32ClassifyWizardVoiceStage("Camulos.ani", true, 4) == Stage::old &&
                mnm::audio::pe32ClassifyWizardVoiceStage("Camulos.ani", true, 9) == Stage::enemy,
            "0x00592bb7 mode-5 player portrait lookup must override anim basename");

    // 0x00570480 (tables 0x005ed960 / 0x005ed970): species & wizard melee strike vocalization
    require(mnm::audio::pe32SpeciesMeleeStrikeSoundId(0u, Stage::young) == 450 &&
                mnm::audio::pe32SpeciesMeleeStrikeSoundId(0u, Stage::middle) == 465 &&
                mnm::audio::pe32SpeciesMeleeStrikeSoundId(0u, Stage::old) == 480 &&
                mnm::audio::pe32SpeciesMeleeStrikeSoundId(0u, Stage::enemy) == 1100 &&
                mnm::audio::pe32SpeciesMeleeStrikeSoundId(26u, Stage::female) == 1200,
            "0x00570480 wizard strike table 0x005ed960 mismatch");
    constexpr std::array<std::int32_t, 24> kExpectedStrike = {
        450, 403, 71, 407, 141, 404, 331, 21, 1, 91, 51, 402,
        312, 417, 418, 171, 291, 111, 31, 418, 380, 402, 402, 390,
    };
    for (std::uint32_t sp = 1u; sp <= 23u; ++sp) {
        require(mnm::audio::pe32SpeciesMeleeStrikeSoundId(sp) == kExpectedStrike[sp],
                "0x00570480 creature strike table 0x005ed970 mismatch for species " +
                    std::to_string(sp));
    }

    // 0x00570510 (table 0x005ed9d4): 30x30x3 attacker x defender melee impact SFX matrix
    {
        const auto heroHitsRedcap =
            mnm::audio::pe32MeleeImpactSoundIds(5u, Stage::young, 10u, Stage::young);
        require(heroHitsRedcap.count == 3u && heroHitsRedcap.ids[0] == 279 &&
                    heroHitsRedcap.ids[1] == 404 && heroHitsRedcap.ids[2] == 410,
                "0x00570510 Hero vs Redcap must emit 279, 404, 410");
        const auto trollHitsFaun =
            mnm::audio::pe32MeleeImpactSoundIds(21u, Stage::young, 19u, Stage::young);
        require(trollHitsFaun.count == 2u && trollHitsFaun.ids[0] == 402 &&
                    trollHitsFaun.ids[1] == 410,
                "0x00570510 Troll vs Faun must emit 402, 410");
        const auto vampireHitsSkel =
            mnm::audio::pe32MeleeImpactSoundIds(12u, Stage::young, 11u, Stage::young);
        require(vampireHitsSkel.count == 1u && vampireHitsSkel.ids[0] == 414,
                "0x00570510 Vampire vs Skeleton bone impact must emit 414");
        const auto eyeHitsAny =
            mnm::audio::pe32MeleeImpactSoundIds(22u, Stage::young, 10u, Stage::young);
        require(eyeHitsAny.count == 0u, "0x00570510 Eye melee impact row must be silent");
    }
}

std::vector<std::uint8_t> packCfgMode0(const std::string& text) {
    const std::vector<std::uint8_t> payload(text.begin(), text.end());
    auto rdWord = [](const std::vector<std::uint8_t>& b, std::size_t p) -> std::uint32_t {
        return std::uint32_t(b[p]) | (std::uint32_t(b[p + 1]) << 8) |
               (std::uint32_t(b[p + 2]) << 16) | (std::uint32_t(b[p + 3]) << 24);
    };
    std::uint32_t csum = 0;
    for (std::size_t p = 0; p + 4 <= payload.size(); p += 4) {
        if ((p / 4) & 1u)
            csum += rdWord(payload, p);
        else
            csum ^= rdWord(payload, p);
    }
    std::vector<std::uint8_t> out;
    out.reserve(20 + payload.size());
    const std::uint32_t seed = 0x13572468u;
    writeLe32(out, seed);
    writeLe32(out, static_cast<std::uint32_t>(payload.size()));
    writeLe32(out, csum);
    writeLe32(out, csum);
    writeLe32(out, 0u); // mode 0 uncompressed
    out.insert(out.end(), payload.begin(), payload.end());

    std::array<std::uint32_t, 250> st{};
    std::uint32_t s = seed;
    for (std::size_t i = 250; i-- > 0;) {
        const std::uint64_t prod = std::uint64_t(s) * 0x41c64e6du;
        const auto old = static_cast<std::uint32_t>(prod);
        s = old + 0x3039u;
        const auto high = static_cast<std::uint32_t>((prod >> 32) << 16) + 0xffffu +
                          std::uint32_t(s < old);
        st[i] = (s >> 16) | (high & 0xffff0000u);
    }
    std::uint32_t bit = 0x80000000u, keep = 0xffffffffu;
    for (std::size_t i = 3; i < 224; i += 7) {
        st[i] = (st[i] & keep) | bit;
        bit >>= 1;
        keep >>= 1;
    }
    std::size_t left = 0, right = 103;
    auto nextRng = [&]() -> std::uint32_t {
        const auto v = st[left] ^ st[right];
        st[left] = v;
        left = (left + 1) % 250;
        right = (right + 1) % 250;
        return v;
    };
    std::size_t p = 4;
    for (; p + 4 <= out.size(); p += 4) {
        const auto v = rdWord(out, p) ^ nextRng();
        for (unsigned i = 0; i < 4; ++i)
            out[p + i] = static_cast<std::uint8_t>(v >> (8 * i));
    }
    for (; p < out.size(); ++p)
        out[p] ^= static_cast<std::uint8_t>(nextRng());
    return out;
}

void testSyntheticFullSoundCatalogAndPlayer() {
    const auto tmpRoot =
        std::filesystem::temp_directory_path() / "mnm-audio-sound-catalog-test-full-synth";
    std::filesystem::remove_all(tmpRoot);
    std::filesystem::create_directories(tmpRoot / "Sounds");
    std::filesystem::create_directories(tmpRoot / "CFG/Encrypted");

    // Create a shared valid tone WAV and populate representative IDs across
    // species, wizards, spells, objects, cues, RBF-04 (1023/1024), RBF-13 (1016/1021),
    // PE32 fallback (410), and special orders (263, 284).
    writeToneWav(tmpRoot / "Sounds/Tone.wav", 22050, 2048, 12000);
    std::ostringstream ini;
    ini << "[Tuning]\n"
        << "MaxSoundDistance=60\nMaxPanDistance=20\nSoundsInDarkness=-65\nSingleSoundDistance=5\n"
        << "[Optimisation]\nMaxSimultaneousSounds=3\n"
        << "[Sounds]\n";
    // Emit concrete playable entries for IDs 1..1250 except 1016 (missing retail Stream.wav)
    // and 1024 (commented out in retail Sounds.ini), so auditCoverage & all lookup APIs run.
    for (int id = 1; id <= 1250; ++id) {
        if (id == 1016 || id == 1024 || id == 415)
            continue;
        ini << id << "=Tone\n";
    }
    ini << "1016=MissingStreamFile\n"
        << "[Randomised]\n"
        << "415=440,441\n"
        << "1299=9999\n";
    writeTextFile(tmpRoot / "Sounds/Sounds.ini", ini.str());

    // Synthetic packed CFG/Encrypted/spells.cfg covering multiple spell families.
    const std::string spellsCfg =
        "[SPELL_1]\nSpellBoxSound=726\n"
        "[SPELL_34]\nSpellBoxSound=708\n"
        "[SPELL_38]\nSpellBoxSound=701\n"
        "[SPELL_41]\nSpellBoxSound=0\n"
        "[SPELL_54]\nSpellBoxSound=0\n"
        "[SPELL_62]\nSpellBoxSound=721\n"
        "[SPELL_71]\nSpellBoxSound=708\n"
        "[SPELL_72]\nSpellBoxSound=712\n"
        "[SPELL_75]\nSpellBoxSound=729\n"
        "[SPELL_77]\nSpellBoxSound=716\n"
        "[SPELL_80]\nSpellBoxSound=0\n"
        "[SPELL_93]\nSpellBoxSound=1031\n"
        "[SPELL_97]\nSpellBoxSound=0\n"
        "[SPELL_101]\nSpellBoxSound=0\n"
        "[SPELL_103]\nSpellBoxSound=705\n";
    {
        const auto packed = packCfgMode0(spellsCfg);
        std::ofstream out(tmpRoot / "CFG/Encrypted/spells.cfg", std::ios::binary);
        require(bool(out), "Unable to write packed spells.cfg");
        out.write(reinterpret_cast<const char*>(packed.data()),
                  static_cast<std::streamsize>(packed.size()));
    }

    const auto catalog = mnm::audio::SoundCatalog::load(tmpRoot);
    require(catalog.hasSpellsCfg(), "Expected packed CFG/Encrypted/spells.cfg loaded");
    require(catalog.playableEntryCount() > 1000u, "Playable entry count populated");
    require(catalog.groupCount() >= 2u, "Randomised group count populated");
    require(!catalog.missingSoundIds().empty(), "1016 reported as missing");
    require(catalog.supportedSpeciesIds().size() == 23u, "23 supported creature species (1..23)");
    require(!catalog.supportedSpellIds().empty(), "Supported spells populated");
    require(mnm::audio::canonicalPlayerSpellIds().size() == 63u, "63 canonical player spells");

    // RBF-04 (1024 -> 1023 vs strict 410) & RBF-13 (1016 -> 1021 vs strict 410) & generic missing -> 410.
    require(catalog.resolveSoundIdWithPe32Fallback(1024, 0, false) == 1023, "RBF-04 1024 -> 1023");
    require(catalog.resolveSoundIdWithPe32Fallback(1024, 0, true) == 410, "Strict 1024 -> 410");
    require(catalog.resolveSoundIdWithPe32Fallback(1016, 0, false) == 1021, "RBF-13 1016 -> 1021");
    require(catalog.resolveSoundIdWithPe32Fallback(1016, 0, true) == 410, "Strict 1016 -> 410");
    require(catalog.resolveSoundIdWithPe32Fallback(99999, 0, false) == 410, "Unknown ID -> 410");
    require(catalog.resolveSoundIdWithPe32Fallback(415, 1, false) == 441, "Random group resolved");

    // Species profiles, all 8 SpeciesSoundActions, all 6 FootfallSurfaces, special orders.
    const std::array<mnm::audio::SpeciesSoundAction, 8> allActions = {
        mnm::audio::SpeciesSoundAction::meleeAttack,
        mnm::audio::SpeciesSoundAction::rangedAttack,
        mnm::audio::SpeciesSoundAction::death,
        mnm::audio::SpeciesSoundAction::flinch,
        mnm::audio::SpeciesSoundAction::summonAck,
        mnm::audio::SpeciesSoundAction::idle,
        mnm::audio::SpeciesSoundAction::movement,
        mnm::audio::SpeciesSoundAction::eat,
    };
    for (std::uint32_t sp : catalog.supportedSpeciesIds()) {
        require(catalog.speciesProfile(sp, false).has_value(), "speciesProfile valid");
        for (auto act : allActions)
            (void)catalog.speciesSoundId(sp, act, sp == 0u);
        for (std::uint8_t surf = 0; surf < 6; ++surf) {
            require(catalog.speciesMovementSoundId(sp, static_cast<mnm::audio::FootfallSurface>(surf))
                        .has_value(),
                    "speciesMovementSoundId valid");
        }
    }
    require(!catalog.speciesProfile(99u).has_value(), "Unknown species returns nullopt");
    require(catalog.specialOrderSoundId(5u, 0, 0) == 284, "Hero special order");
    require(catalog.specialOrderSoundId(19u, 0, 0) == 263, "Faun special order");
    require(!catalog.specialOrderSoundId(5u, 1, 0).has_value(), "Enemy Hero special order silent");
    require(!catalog.specialOrderSoundId(10u, 0, 0).has_value(), "Redcap special order silent");

    // Wizard profiles & actions across all 5 stages.
    for (std::uint8_t st = 0; st < 5; ++st) {
        const auto stage = static_cast<mnm::audio::WizardVoiceStage>(st);
        const auto wp = catalog.wizardProfile(stage);
        require(!wp.name.empty(), "wizardProfile named");
        for (auto act : allActions)
            (void)catalog.wizardSoundId(stage, act);
    }

    // Spell profiles & all 6 phases.
    const std::array<mnm::audio::SpellSoundPhase, 6> allPhases = {
        mnm::audio::SpellSoundPhase::cast,
        mnm::audio::SpellSoundPhase::impact,
        mnm::audio::SpellSoundPhase::loop,
        mnm::audio::SpellSoundPhase::expire,
        mnm::audio::SpellSoundPhase::interrupt,
        mnm::audio::SpellSoundPhase::pe32Cast,
    };
    for (std::uint32_t spId : catalog.supportedSpellIds()) {
        require(catalog.spellProfile(spId).has_value(), "spellProfile valid");
        for (auto ph : allPhases)
            (void)catalog.spellSoundId(spId, ph);
    }
    require(!catalog.spellProfile(999u).has_value(), "Unknown spell returns nullopt");

    // Object sound IDs (0..122 pickup & activate) + out-of-range.
    for (std::uint32_t oid = 0; oid < mnm::audio::kWorldObjectCount; ++oid) {
        (void)catalog.objectSoundId(oid, mnm::audio::ObjectSoundAction::pickup);
        (void)catalog.objectSoundId(oid, mnm::audio::ObjectSoundAction::activate);
    }
    require(!catalog.objectSoundId(500u).has_value(), "OOB object returns nullopt");

    // All 36 SystemSoundCue values.
    for (std::size_t i = 0; i < mnm::audio::kSystemSoundCueCount; ++i) {
        const auto cue = static_cast<mnm::audio::SystemSoundCue>(i);
        require(catalog.systemCueSoundId(cue, static_cast<std::uint32_t>(i)) > 0,
                "System cue resolves positive ID");
    }

    // Full auditCoverage() report.
    const auto audit = catalog.auditCoverage();
    require(audit.speciesCovered == 23u, "All 23 creature species covered");
    require(audit.wizardStagesCovered == 5u, "All 5 wizard voice stages covered");
    require(audit.systemCuesCovered == mnm::audio::kSystemSoundCueCount, "All 36 system cues covered");
    require(audit.objectsCovered == mnm::audio::kWorldObjectCount, "All 123 objects covered");
    require(audit.playerSpellsCovered == 63u, "All 63 player spells covered");

    // SoundCatalogPlayer full surface: preload, channel/master volumes & mutes,
    // spatial/isometric/PE32 emitters, special orders, loops + wakeSuspendedLoops.
    auto storeRes = mnm::assets::AssetStore::create(tmpRoot);
    require(std::holds_alternative<mnm::assets::AssetStore>(storeRes), "AssetStore created");
    mnm::audio::SoundCatalogPlayer player(
        catalog, std::get<mnm::assets::AssetStore>(std::move(storeRes)));

    require(player.preloadSoundId(708), "preloadSoundId succeeds");
    require(!player.preloadSoundId(99999), "preloadSoundId unknown fails");

    player.setMasterVolume(-500);
    require(player.masterVolume() == -500, "masterVolume updated");
    player.setChannelVolume(mnm::audio::AudioChannel::spells, -300);
    require(player.channelVolume(mnm::audio::AudioChannel::spells) == -300, "channelVolume updated");
    player.setChannelMuted(mnm::audio::AudioChannel::ui, true);
    require(player.channelMuted(mnm::audio::AudioChannel::ui), "channelMuted true");
    require(!player.playSystem(mnm::audio::SystemSoundCue::orderClick, 100), "Muted UI channel blocks cue");
    player.setChannelMuted(mnm::audio::AudioChannel::ui, false);
    require(player.playSystem(mnm::audio::SystemSoundCue::orderClick, 100), "Unmuted UI channel plays");

    mnm::audio::SpatialListener2D listener;
    listener.x = 10.0f;
    listener.y = 10.0f;
    listener.isometric = true;
    listener.orientation = 1;
    listener.pe32SpatialModel = true;
    listener.mapWidth = 200.0f;
    listener.mapHeight = 200.0f;
    player.setListener(listener);
    require(player.listener().orientation == 1u, "Listener persisted");

    const mnm::audio::SpatialEmitter2D nearEm{12.0f, 11.0f, false, -200, std::int8_t{100}};
    const mnm::audio::SpatialEmitter2D farEm{110.0f, 110.0f, true, -200, std::int8_t{-100}};
    require(player.playWizard(mnm::audio::WizardVoiceStage::young,
                              mnm::audio::SpeciesSoundAction::meleeAttack, 200),
            "playWizard");
    require(player.playSpecies(5u, mnm::audio::SpeciesSoundAction::meleeAttack, 300), "playSpecies");
    require(player.playSpeciesAt(10u, mnm::audio::SpeciesSoundAction::death, nearEm, 400),
            "playSpeciesAt");
    require(player.playSpeciesMovement(5u, mnm::audio::FootfallSurface::grass, 500),
            "playSpeciesMovement");
    require(player.playSpeciesMovementAt(5u, mnm::audio::FootfallSurface::wet, nearEm, 650),
            "playSpeciesMovementAt");
    require(player.playObject(1u, mnm::audio::ObjectSoundAction::pickup, 800), "playObject");
    require(player.playObjectAt(2u, mnm::audio::ObjectSoundAction::activate, nearEm, 950),
            "playObjectAt");
    require(player.playSpell(71u, mnm::audio::SpellSoundPhase::cast, 1100), "playSpell");
    require(player.playSpellAt(71u, mnm::audio::SpellSoundPhase::impact, nearEm, 1250),
            "playSpellAt");
    require(player.playPe32SoundId(1024, 1400), "playPe32SoundId RBF-04");
    require(player.playPe32SoundIdAt(708, nearEm, 1550), "playPe32SoundIdAt near");
    require(!player.playPe32SoundIdAt(708, farEm, 1700), "playPe32SoundIdAt far silent");
    require(player.playPe32SpellCast(71u, std::nullopt, true, 1850), "playPe32SpellCast global");
    require(player.playPe32SpellCast(71u, nearEm, false, 2000), "playPe32SpellCast 3D");
    require(player.playSpecialOrder(5u, 0, 0, 2150), "playSpecialOrder");
    require(player.playSpecialOrderAt(19u, 0, 0, nearEm, 2300), "playSpecialOrderAt");
    player.stopAll();

    // Managed looping cues exceeding maxAudibleLoops() (with MaxSimultaneousSounds=3 -> 2 audible)
    // exercise loop-slot saturation, suspension, and wakeSuspendedLoops().
    const auto h1 = player.startLoopSoundId(708, nearEm, mnm::audio::AudioChannel::ambient);
    const auto h2 = player.startLoopSoundId(709, nearEm, mnm::audio::AudioChannel::ambient);
    const auto h3 = player.startSpellLoop(75u, nearEm);
    const auto h4 = player.startLoopSoundId(710, nearEm, mnm::audio::AudioChannel::ambient);
    require(h1 && h2 && h3 && h4, "All 4 loop handles registered");
    require(player.activeLoopCount() == 4u && player.audibleLoopCount() == 2u,
            "Voice cap reserves one-shot headroom and suspends excess loops");
    require(player.isLoopActive(h1) && player.loopVoiceInfo(h1).has_value(), "Active loop has voice");
    require(player.updateLoop(h2, farEm), "Move loop far suspends it and wakes suspended h3");
    require(player.audibleLoopCount() == 2u && !player.loopVoiceInfo(h2).has_value()
                && player.loopVoiceInfo(h3).has_value(),
            "Suspended h3 woke after h2 moved out of range");
    require(player.setLoopVolume(h1, -600, 1000), "setLoopVolume");
    // Channel mute / unmute & volume transitions + voice eviction via one-shots.
    player.setChannelMuted(mnm::audio::AudioChannel::ambient, true);
    require(player.channelMuted(mnm::audio::AudioChannel::ambient), "Channel muted");
    player.setChannelMuted(mnm::audio::AudioChannel::ambient, false);
    player.setChannelVolume(mnm::audio::AudioChannel::ambient, -300);
    require(player.channelVolume(mnm::audio::AudioChannel::ambient) == -300, "Channel volume");
    // Listener move triggers setListener() suspend + wakeSuspendedLoops().
    auto movedListener = listener;
    movedListener.x = 120.0f;
    movedListener.y = 120.0f;
    player.setListener(movedListener);
    player.setListener(listener);
    // One-shots fill remaining cap and exercise makeRoomForVoice().
    require(player.playPe32SoundId(708, 3000), "One-shot 1 with active loops");
    require(player.playPe32SoundId(709, 3100), "One-shot 2 triggers makeRoomForVoice");
    std::vector<std::int16_t> stereo;
    require(player.mixStereo(256, stereo) == mnm::audio::Error::ok && hasNonZeroPcm(stereo),
            "mixStereo outputs non-zero loop audio");
    require(player.stopLoop(h1) && !player.isLoopActive(h1), "stopLoop");
    player.stopAllLoops();
    require(player.activeLoopCount() == 0u, "stopAllLoops cleared");

    std::filesystem::remove_all(tmpRoot);
}

} // namespace

int main(int argc, char** argv) {
    try {
        testPe32SpeciesSoundTables();
        testSyntheticCatalogAndNegativeControls();
        testSpatialMixAndNegativeControls();
        testSyntheticFullSoundCatalogAndPlayer();
        std::filesystem::path installedRoot;
        if (argc >= 2) {
            installedRoot = argv[1];
        } else {
            const std::filesystem::path probe = "working/game-nocd";
            if (std::filesystem::exists(probe / "Sounds/Sounds.ini"))
                installedRoot = probe;
        }
        if (!installedRoot.empty()) {
            testInstalledGameCatalog(installedRoot);
        } else {
            std::cout << "audio-sound-catalog-test PASS (synthetic only)\n";
        }
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
