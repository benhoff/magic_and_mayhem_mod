#include "sound_catalog.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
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

void testInstalledGameCatalog(const std::filesystem::path& gameRoot) {
    const auto cat = mnm::audio::SoundCatalog::load(gameRoot);
    require(cat.hasSpellsCfg(), "Installed game must decode CFG/Encrypted/spells.cfg");
    require(cat.tuning().maxSimultaneousSounds == 12, "Installed Sounds.ini MaxSimultaneousSounds=12");
    require(cat.entryCount() >= 350, "Installed Sounds.ini entry count");
    require(cat.playableEntryCount() >= 340, "Installed Sounds.ini playable entry count");
    require(cat.groupCount() >= 50, "Installed Sounds.ini randomised group count");

    // Verify Stream (1016) is explicitly reported missing (known original absence), not guessed.
    require(!cat.resolveSoundId(1016).has_value(), "Stream (1016) remains unplayable");

    // 1. Verify ALL 23 creature species have playable attack, death, flinch, summonAck, idle, movement!
    const auto speciesIds = cat.supportedSpeciesIds();
    require(speciesIds.size() == 23, "All 23 creature species must be mapped");
    constexpr std::array<mnm::audio::SpeciesSoundAction, 7> kAllActions = {
        mnm::audio::SpeciesSoundAction::meleeAttack,
        mnm::audio::SpeciesSoundAction::rangedAttack,
        mnm::audio::SpeciesSoundAction::death,
        mnm::audio::SpeciesSoundAction::flinch,
        mnm::audio::SpeciesSoundAction::summonAck,
        mnm::audio::SpeciesSoundAction::idle,
        mnm::audio::SpeciesSoundAction::movement,
    };
    for (std::uint32_t sp : speciesIds) {
        for (auto act : kAllActions) {
            const auto sid = cat.speciesSoundId(sp, act);
            require(sid.has_value(),
                    "Missing sound ID for species " + std::to_string(sp));
            const auto path = cat.resolveWavePath(*sid, 0);
            require(path.has_value(),
                    "Unplayable WAV for species " + std::to_string(sp) +
                        " id=" + std::to_string(*sid));
        }
    }
    // Verify friendly & enemy wizards (species 0 and 24..27).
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
    require(cat.spellProfile(69)->cast == 754, "Totem of Life uses 754");
    require(cat.spellProfile(85)->cast == 712, "Invisibility uses 712");
    require(cat.spellProfile(54)->cast == 737, "Subversion uses 737");
    require(cat.spellProfile(80)->cast == 716, "Levitate uses 716");

    // Verify randomised thunder group (903) expands across all 4 Thunder WAVs (910..913).
    std::set<std::int32_t> thunderMembers;
    for (std::uint32_t seed = 0; seed < 4; ++seed) {
        auto id = cat.resolveSoundId(903, seed);
        require(id.has_value(), "Thunder group member missing");
        thunderMembers.insert(*id);
    }
    require(thunderMembers == std::set<std::int32_t>({910, 911, 912, 913}),
            "Thunder group 903 must cycle 910..913");

    // 3. Verify all SystemSoundCues resolve cleanly.
    constexpr std::array<mnm::audio::SystemSoundCue, 26> kSystemCues = {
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
    };
    for (auto cue : kSystemCues) {
        const auto id = cat.systemCueSoundId(cue, 0);
        require(cat.resolveWavePath(id, 0).has_value(), "System cue WAV missing");
    }

    // 4. Exercise headless SoundCatalogPlayer on real installed WAVs across species, spells, & system cues!
    auto store = std::get<mnm::assets::AssetStore>(mnm::assets::AssetStore::create(gameRoot));
    mnm::audio::SoundCatalogPlayer player(cat, std::move(store), 48000);
    std::uint64_t nowMs = 1000;
    for (std::uint32_t sp : speciesIds) {
        require(player.playSpecies(sp, mnm::audio::SpeciesSoundAction::meleeAttack, nowMs, -500, 0, false, 0),
                "Play species meleeAttack " + std::to_string(sp));
        nowMs += 100;
        require(player.playSpecies(sp, mnm::audio::SpeciesSoundAction::death, nowMs, -500, 0, false, 0),
                "Play species death " + std::to_string(sp));
        nowMs += 100;
    }
    for (std::uint32_t spId : {33u, 38u, 43u, 55u, 69u, 71u, 85u, 87u, 90u}) {
        require(player.playSpell(spId, mnm::audio::SpellSoundPhase::cast, nowMs, -400, 0, 0),
                "Play spell cast " + std::to_string(spId));
        nowMs += 100;
    }
    require(player.playSystem(mnm::audio::SystemSoundCue::castInterrupt, nowMs, -400, 0, 0),
            "Play castInterrupt");
    require(player.activeVoiceCount() <= cat.tuning().maxSimultaneousSounds,
            "Active voices bounded by Sounds.ini MaxSimultaneousSounds");

    std::vector<std::int16_t> mixBuf;
    require(player.mixStereo(512, mixBuf) == mnm::audio::Error::ok, "Installed mixStereo ok");
    require(mixBuf.size() == 1024 && hasNonZeroPcm(mixBuf),
            "Real installed WAV mix must produce non-zero stereo PCM");
    require(player.cachedBufferCount() >= 40, "Real installed WAV buffers cached");

    std::cout << "audio-sound-catalog-test PASS (installed): entries=" << cat.entryCount()
              << " playable=" << cat.playableEntryCount()
              << " groups=" << cat.groupCount()
              << " species=23 spells=" << kStageS6Spells.size()
              << " cached_wavs=" << player.cachedBufferCount()
              << " played=" << player.playedCount() << '\n';
}

} // namespace

int main(int argc, char** argv) {
    try {
        testSyntheticCatalogAndNegativeControls();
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
