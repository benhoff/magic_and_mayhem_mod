#pragma once

#include "asset_file.hpp"
#include "buffers.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace mnm::audio {

// Parsed tuning & optimization limits from installed Sounds/Sounds.ini.
struct SoundTuning {
    std::uint32_t maxSoundDistance = 60;
    std::uint32_t maxPanDistance = 20;
    std::int32_t soundsInDarkness = -65;
    std::uint32_t singleSoundDistance = 5;
    std::uint32_t maxSimultaneousSounds = 12;
};

// One entry from [Sounds] or [Randomised] in Sounds/Sounds.ini.
struct SoundEntry {
    std::int32_t id = 0;
    std::string name;
    std::string relativePath; // Empty for pure randomised groups or missing files.
    bool isRandomGroup = false;
    bool playable = false;
    std::vector<std::int32_t> members; // Populated for [Randomised] group IDs.
};

enum class SpeciesSoundAction {
    meleeAttack,
    rangedAttack,
    death,
    flinch,
    summonAck,
    idle,
    movement,
};

struct SpeciesSoundProfile {
    std::uint32_t speciesId = 0;
    std::string name;
    std::int32_t meleeAttack = 0;
    std::int32_t rangedAttack = 0;
    std::int32_t death = 0;
    std::int32_t flinch = 0;
    std::int32_t summonAck = 0;
    std::int32_t idle = 0;
    std::int32_t movement = 0;
};

enum class SpellSoundPhase {
    cast,
    impact,
    loop,
    expire,
    interrupt,
};

enum class SpellSoundFamily {
    unknown,
    summon,
    targetedBuff,
    targetedDebuff,
    projectile,
    lightning,
    hazard,
    totem,
    teleport,
    sacrifice,
    terrainEdit,
    dispel,
};

struct SpellSoundProfile {
    std::uint32_t spellId = 0;
    SpellSoundFamily family = SpellSoundFamily::unknown;
    std::int32_t spellBoxSound = 0; // Raw SpellBoxSound from CFG/Encrypted/spells.cfg (0 if absent).
    std::int32_t cast = 0;
    std::int32_t impact = 0;
    std::int32_t loop = 0;
    std::int32_t expire = 0;
    std::int32_t interrupt = 0;
};

enum class SystemSoundCue {
    orderClick,
    spellClick,
    scannerClick,
    pageTurn,
    interfaceEnter,
    castGeneric,
    castFail,
    castInterrupt,
    summonCast,
    manaRecharge,
    manaSprite,
    itemPickup,
    eatFood,
    drink,
    portalOpen,
    switchToggle,
    doorOpen,
    doorClose,
    bridgeCollapse,
    buildingFall,
    genericMeleeHit,
    creatureExplode,
    friendlyWizardDeath,
    enemyWizardDeath,
    victorySting,
    defeatSting,
};

// Pure-native data-driven sound catalog parsed from installed Sounds/Sounds.ini
// and CFG/Encrypted/spells.cfg. Independent of Qt, widgets, Wine, and DirectSound.
class SoundCatalog final {
public:
    static SoundCatalog load(const std::filesystem::path& assetsRoot);

    const SoundTuning& tuning() const { return tuning_; }
    const std::filesystem::path& root() const { return root_; }
    bool hasSpellsCfg() const { return hasSpellsCfg_; }

    const SoundEntry* entry(std::int32_t soundId) const;
    std::optional<std::int32_t> resolveSoundId(std::int32_t soundId,
                                               std::uint32_t selectionSeed = 0) const;
    std::optional<std::string> resolveWavePath(std::int32_t soundId,
                                               std::uint32_t selectionSeed = 0) const;

    std::optional<SpeciesSoundProfile> speciesProfile(std::uint32_t speciesId,
                                                      bool enemyWizard = false) const;
    std::optional<std::int32_t> speciesSoundId(std::uint32_t speciesId,
                                               SpeciesSoundAction action,
                                               bool enemyWizard = false) const;

    std::optional<SpellSoundProfile> spellProfile(std::uint32_t spellId) const;
    std::optional<std::int32_t> spellSoundId(std::uint32_t spellId,
                                             SpellSoundPhase phase = SpellSoundPhase::cast) const;

    std::int32_t systemCueSoundId(SystemSoundCue cue,
                                  std::uint32_t selectionSeed = 0) const;

    std::size_t entryCount() const { return entries_.size(); }
    std::size_t playableEntryCount() const;
    std::size_t groupCount() const;
    std::size_t spellProfileCount() const { return spells_.size(); }
    std::vector<std::int32_t> missingSoundIds() const;
    std::vector<std::uint32_t> supportedSpeciesIds() const;
    std::vector<std::uint32_t> supportedSpellIds() const;

private:
    std::filesystem::path root_;
    SoundTuning tuning_;
    bool hasSpellsCfg_ = false;
    std::map<std::int32_t, SoundEntry> entries_;
    std::map<std::uint32_t, SpellSoundProfile> spells_;
};

// Headless pure-C++ sound player driving mnm::audio::Device from SoundCatalog.
// Enforces Sounds.ini MaxSimultaneousSounds, per-ID cooldowns, lazy PCM buffer
// caching, mute attenuation, and stereo mixing without opening hardware audio.
class SoundCatalogPlayer final {
public:
    SoundCatalogPlayer(SoundCatalog catalog,
                       mnm::assets::AssetStore store,
                       std::uint32_t outputRate = 48000,
                       std::uint32_t memoryBudgetBytes = 64u * 1024u * 1024u);

    bool playSoundId(std::int32_t soundId,
                     std::uint64_t nowMs,
                     std::int32_t volumeAttenuation = -400,
                     std::int32_t pan = 0,
                     std::uint64_t cooldownMs = 50);

    bool playSpecies(std::uint32_t speciesId,
                     SpeciesSoundAction action,
                     std::uint64_t nowMs,
                     std::int32_t volumeAttenuation = -500,
                     std::int32_t pan = 0,
                     bool enemyWizard = false,
                     std::uint64_t cooldownMs = 80);

    bool playSpell(std::uint32_t spellId,
                   SpellSoundPhase phase,
                   std::uint64_t nowMs,
                   std::int32_t volumeAttenuation = -400,
                   std::int32_t pan = 0,
                   std::uint64_t cooldownMs = 90);

    bool playSystem(SystemSoundCue cue,
                    std::uint64_t nowMs,
                    std::int32_t volumeAttenuation = -400,
                    std::int32_t pan = 0,
                    std::uint64_t cooldownMs = 60);

    bool preloadSoundId(std::int32_t soundId);
    void setMuted(bool muted);
    bool muted() const { return muted_; }
    void setMasterVolume(std::int32_t attenuation);
    std::int32_t masterVolume() const { return masterVolume_; }

    void reapCompleted();
    void stopAll();
    Error mixStereo(std::size_t frames, std::vector<std::int16_t>& output);

    Device& device() { return device_; }
    const Device& device() const { return device_; }
    const SoundCatalog& catalog() const { return catalog_; }

    std::size_t cachedBufferCount() const { return bufferCache_.size(); }
    std::size_t activeVoiceCount() const { return activeVoices_.size(); }
    std::uint64_t playedCount() const { return playedCount_; }
    std::optional<std::int32_t> lastPlayedSoundId() const { return lastSoundId_; }

private:
    std::optional<BufferId> ensureBufferLoaded(std::int32_t concreteSoundId);

    SoundCatalog catalog_;
    mnm::assets::AssetStore store_;
    Device device_;
    BufferId primary_ = 0;
    std::unordered_map<std::int32_t, BufferId> bufferCache_;
    std::unordered_map<std::int32_t, std::uint64_t> lastPlayedMs_;
    std::vector<BufferId> activeVoices_;
    std::uint32_t selectionCounter_ = 0;
    std::uint64_t playedCount_ = 0;
    std::optional<std::int32_t> lastSoundId_;
    std::int32_t masterVolume_ = -200;
    bool muted_ = false;
};

} // namespace mnm::audio
