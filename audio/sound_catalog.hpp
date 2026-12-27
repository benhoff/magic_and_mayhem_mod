#pragma once

#include "asset_file.hpp"
#include "buffers.hpp"
#include "pe32_spatial_math.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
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

// Per-category SFX channel volume & mute groups for pure-native mixing.
enum class AudioChannel : std::uint8_t {
    ui = 0,
    spells = 1,
    creatures = 2,
    ambient = 3,
};

// Listener (camera/focus) in world/grid coordinates for 2D spatial audio.
struct SpatialListener2D {
    float x = 0.0f;
    float y = 0.0f;
    std::uint8_t orientation = 0; // 0..3 isometric camera quadrant (used when isometric == true).
    bool isometric = false;
    bool pe32SpatialModel = false; // When true, computeSpatialMix uses exact PE32 attenuation/FOW/pan.
    float mapWidth = 0.0f;  // Toroidal map wrap width (>0 wraps dx to shortest signed delta).
    float mapHeight = 0.0f; // Toroidal map wrap height (>0 wraps dy to shortest signed delta).
};

// Emitter (spell, creature, totem, hazard, world object) in world/grid coordinates.
struct SpatialEmitter2D {
    float x = 0.0f;
    float y = 0.0f;
    bool inDarkness = false;
    std::int32_t baseAttenuation = -200; // Hundredths of a decibel [-10000, 0].
    std::optional<std::int8_t> fowVisibility = std::nullopt; // Signed PE32 FOW grid value (-127..127).
};

// Result of pure-native 2D spatialization derived from Sounds.ini [Tuning].
struct SpatialMixResult {
    bool audible = false;
    std::int32_t volumeAttenuation = -10000; // [-10000, 0] hundredths of a dB.
    std::int32_t pan = 0;                    // [-10000, 10000] left..right (PE32 clamps [-3333, 3333]).
    float distance = 0.0f;
};

// Computes exact PE32 distance attenuation (-5000 mB cutoff), FOW muffling, and
// rotation-aware stereo pan (+/-3333 mB cap). Fails closed on non-finite coords.
SpatialMixResult computePe32SpatialMix(const SoundTuning& tuning,
                                       const SpatialListener2D& listener,
                                       const SpatialEmitter2D& emitter);

// Computes distance rolloff, stereo pan, and fog-of-war darkness attenuation
// using Sounds.ini [Tuning] parameters. Delegates to computePe32SpatialMix when
// listener.pe32SpatialModel is true; fails closed on non-finite coordinates or
// zero MaxSoundDistance.
SpatialMixResult computeSpatialMix(const SoundTuning& tuning,
                                   const SpatialListener2D& listener,
                                   const SpatialEmitter2D& emitter);

// Exact static PE32 PlaySpellCastSound (0x00571180) table: maps 66 castable
// spell IDs (in 1..102) to their 15 authoritative cast sound IDs.
std::optional<std::int32_t> pe32SpellCastSoundId(std::uint32_t spellId);

// Exact static PE32 SoundManager::PlaySpecialOrderAck (0x00570e10, called at 0x004fe2b2):
// For player-owned creatures (creatureOwner == localPlayerOwner), returns
// 284 (0x11c, 'Hero ok') for species 5 (Hero) and 263 (0x107, 'Faun OK')
// for species 19 (Faun); std::nullopt for all other species or non-player owners.
std::optional<std::int32_t> pe32SpecialOrderSoundId(std::uint32_t speciesId,
                                                    std::int32_t creatureOwner = 0,
                                                    std::int32_t localPlayerOwner = 0) noexcept;

enum class WizardVoiceStage : std::uint8_t {
    young = 0,  // Celtic Cornelius (Ywiz 450..495; PE32 creature+0x95e == 0)
    middle = 1, // Greek Cornelius (Mwiz 465..496; PE32 creature+0x95e == 1)
    old = 2,    // Medieval Cornelius (Owiz 480..497; PE32 creature+0x95e == 2)
    enemy = 3,  // Enemy wizard (Ewiz 1100..1102; PE32 creature+0x95e == 3)
    female = 4, // Friendly / Female wizard (Fwiz 1200..1202; PE32 creature+0x95e == 4)
};

// Exact Chaos.exe 0x00592bb7 & 0x00592c8e Wizard::Spawn voice-bank (+0x95e)
// classifier (GAP-1K-18, #07 G04/G05): strips directory path & extension from
// the .wzd anim filename (or mode-5 player portrait lookup), then maps
// wizard1/2 -> young (0), wizard3/4 -> middle (1), wizard5/6 -> old (2),
// greek_female/Ariadne -> female (4), else enemy (3).
WizardVoiceStage pe32ClassifyWizardVoiceStage(std::string_view animOrPortraitPath,
                                              bool isMode5Player = false,
                                              std::int32_t mode5PortraitIndex = -1) noexcept;

// Exact static PE32 species melee strike vocalization switch (0x00570480:
// wizard table 0x005ed960 indexed by creature+0x95e 0..4, creatures 1..23 table 0x005ed970).
std::optional<std::int32_t> pe32SpeciesMeleeStrikeSoundId(
    std::uint32_t speciesId,
    WizardVoiceStage wizardVoice = WizardVoiceStage::young);

// Exact static PE32 melee impact SFX matrix (0x00570510, table 0x005ed9d4):
// emits 0..3 layered 3D impact sounds at the defender's tile on melee hit (0x0050c0d0).
struct Pe32MeleeImpactSounds {
    std::uint8_t count = 0;
    std::array<std::int32_t, 3> ids{0, 0, 0};
};

Pe32MeleeImpactSounds pe32MeleeImpactSoundIds(
    std::uint32_t attackerSpecies,
    WizardVoiceStage attackerVoice,
    std::uint32_t defenderSpecies,
    WizardVoiceStage defenderVoice);

// Exact static PE32 species flinch/hurt sound switch (0x005708e0, table 0x00570a0c,
// wizard sub-table 0x00570a78): covers species 0..26 (wizards 0,24..26 dispatch
// via creature+0x95e in 0..4; species 11 Skeleton, 13 Wraith, and 22 Eye return
// std::nullopt because 0x005708e0 is silent for those species).
std::optional<std::int32_t> pe32SpeciesFlinchSoundId(
    std::uint32_t speciesId,
    WizardVoiceStage wizardVoice = WizardVoiceStage::young);

// Exact static PE32 species death sound switch (0x00570bd0, table 0x00570d1c,
// wizard sub-table 0x00570d88): covers species 0..26 (wizards 0,24..26 dispatch
// via creature+0x95e in 0..4).
std::optional<std::int32_t> pe32SpeciesDeathSoundId(
    std::uint32_t speciesId,
    WizardVoiceStage wizardVoice = WizardVoiceStage::young);

// Exact static PE32 species taunt/gesture sound switch (0x00570a90, table
// 0x00570b74, base=1, cases 1..23): called by 0x0050f090 action 6 event 3.
// Species 23 (Champion of Chaos) emits TWO sounds (391 and 398); species
// {0, 3, 5, 11, 12, 15, 16, 17, 22, 24, 25, 26} are explicitly silent (count == 0).
struct Pe32SpeciesTauntSounds {
    std::uint8_t count = 0;
    std::array<std::int32_t, 2> ids{0, 0};
};

Pe32SpeciesTauntSounds pe32SpeciesTauntSoundIds(std::uint32_t speciesId);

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
    eat,
};

enum class FootfallSurface : std::uint8_t {
    grass = 0,
    hard = 1,
    wood = 2,
    marshy = 3,
    wet = 4,
    undergrowth = 5,
};

enum class ObjectSoundAction : std::uint8_t {
    pickup = 0,
    activate = 1,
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
    std::int32_t eat = 0;
};

enum class SpellSoundPhase {
    cast,
    impact,
    loop,
    expire,
    interrupt,
    pe32Cast,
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
    std::int32_t pe32Cast = 0;      // Exact Chaos.exe PlaySpellCastSound (0x00571180) cast sound ID.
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
    keyClick,
    grimoireImageOpen,
    grimoireImageClose,
    spellResearchComplete,
    talismanEquip,
    gateOpen,
    portalAmbient,
    countdownTick,
    ambientCrickets,
    ambientWater,
};

constexpr std::size_t kSystemSoundCueCount = 36;
constexpr std::uint32_t kWorldObjectCount = 123;

// Canonical 63 player-castable spell IDs from CFG/Encrypted/mitems.cfg (sorted ascending).
const std::vector<std::uint32_t>& canonicalPlayerSpellIds();

// Structured coverage audit summary over Sounds.ini, 63+11 spells, 23 species,
// 5 wizard voice stages, 123 world objects/artifacts, and 36 system/UI/ambient cues.
struct SoundCatalogAuditReport {
    std::size_t totalIniEntries = 0;
    std::size_t playableIniEntries = 0;
    std::size_t groupCount = 0;
    std::vector<std::int32_t> missingIniIds;

    std::size_t playerSpellsCovered = 0;
    std::size_t totalSpellsCovered = 0;
    std::vector<std::uint32_t> missingPlayerSpells;

    std::size_t speciesCovered = 0;
    std::size_t wizardStagesCovered = 0;
    std::vector<std::uint32_t> missingSpeciesIds;

    std::size_t objectsCovered = 0;
    std::vector<std::uint32_t> missingObjectIds;

    std::size_t systemCuesCovered = 0;
    std::vector<SystemSoundCue> missingSystemCues;

    std::size_t reachableConcreteWaveCount = 0;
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
    // INTENTIONAL NATIVE FIX (RBF-04 & RBF-13, see docs/retail-bug-fixes.md):
    // When strictPe32Fallback=false (native default):
    // - RBF-04: missing commented-out ID 1024 ('Creature shatter', 0x00513ece)
    //   maps to 1023 ('Creature explode') when playable.
    // - RBF-13: unplayable ID 1016 ('Stream', missing Stream.wav on retail CD)
    //   maps to 1021 ('Water') when playable.
    // Pass strictPe32Fallback=true for raw PE32 410 ('Generic impact') fallback.
    std::optional<std::int32_t> resolveSoundIdWithPe32Fallback(
        std::int32_t soundId,
        std::uint32_t selectionSeed = 0,
        bool strictPe32Fallback = false) const;
    std::optional<std::string> resolveWavePath(std::int32_t soundId,
                                               std::uint32_t selectionSeed = 0) const;

    std::optional<SpeciesSoundProfile> speciesProfile(std::uint32_t speciesId,
                                                      bool enemyWizard = false) const;
    std::optional<std::int32_t> speciesSoundId(std::uint32_t speciesId,
                                               SpeciesSoundAction action,
                                               bool enemyWizard = false) const;
    std::optional<std::int32_t> speciesMovementSoundId(std::uint32_t speciesId,
                                                       FootfallSurface surface) const;
    // Exact Chaos.exe 0x00570e10 player-owned special order acknowledgment sound:
    // 284 ('Hero ok') for species 5, 263 ('Faun OK') for species 19 when playable.
    std::optional<std::int32_t> specialOrderSoundId(std::uint32_t speciesId,
                                                    std::int32_t creatureOwner = 0,
                                                    std::int32_t localPlayerOwner = 0) const;

    SpeciesSoundProfile wizardProfile(WizardVoiceStage stage) const;
    std::optional<std::int32_t> wizardSoundId(WizardVoiceStage stage,
                                              SpeciesSoundAction action) const;

    std::optional<SpellSoundProfile> spellProfile(std::uint32_t spellId) const;
    std::optional<std::int32_t> spellSoundId(std::uint32_t spellId,
                                             SpellSoundPhase phase = SpellSoundPhase::cast) const;

    std::optional<std::int32_t> objectSoundId(std::uint32_t objectId,
                                              ObjectSoundAction action = ObjectSoundAction::activate) const;

    std::int32_t systemCueSoundId(SystemSoundCue cue,
                                  std::uint32_t selectionSeed = 0) const;

    SoundCatalogAuditReport auditCoverage() const;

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
// Enforces Sounds.ini MaxSimultaneousSounds, per-ID cooldowns, 2D spatial
// attenuation/panning, fog-of-war darkness dampening, active looping cues,
// per-channel volume/mute groups, lazy PCM buffer caching, and stereo mixing
// without opening hardware audio.
class SoundCatalogPlayer final {
public:
    using LoopHandle = std::uint64_t;

    SoundCatalogPlayer(SoundCatalog catalog,
                       mnm::assets::AssetStore store,
                       std::uint32_t outputRate = 48000,
                       std::uint32_t memoryBudgetBytes = 64u * 1024u * 1024u);

    bool playSoundId(std::int32_t soundId,
                     std::uint64_t nowMs,
                     std::int32_t volumeAttenuation = -400,
                     std::int32_t pan = 0,
                     std::uint64_t cooldownMs = 50,
                     AudioChannel channel = AudioChannel::spells);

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

    bool playWizard(WizardVoiceStage stage,
                    SpeciesSoundAction action,
                    std::uint64_t nowMs,
                    std::int32_t volumeAttenuation = -450,
                    std::int32_t pan = 0,
                    std::uint64_t cooldownMs = 80);

    bool playSpeciesMovement(std::uint32_t speciesId,
                             FootfallSurface surface,
                             std::uint64_t nowMs,
                             std::int32_t volumeAttenuation = -600,
                             std::int32_t pan = 0,
                             std::uint64_t cooldownMs = 120);

    bool playSpeciesMovementAt(std::uint32_t speciesId,
                               FootfallSurface surface,
                               const SpatialEmitter2D& emitter,
                               std::uint64_t nowMs,
                               std::uint64_t cooldownMs = 120);

    bool playObject(std::uint32_t objectId,
                    ObjectSoundAction action,
                    std::uint64_t nowMs,
                    std::int32_t volumeAttenuation = -400,
                    std::int32_t pan = 0,
                    std::uint64_t cooldownMs = 60);

    bool playObjectAt(std::uint32_t objectId,
                      ObjectSoundAction action,
                      const SpatialEmitter2D& emitter,
                      std::uint64_t nowMs,
                      std::uint64_t cooldownMs = 60);

    // 2D spatial listener & positional one-shot playback using Sounds.ini [Tuning].
    void setListener(const SpatialListener2D& listener);
    SpatialListener2D listener() const { return listener_; }

    bool playSoundIdAt(std::int32_t soundId,
                       const SpatialEmitter2D& emitter,
                       std::uint64_t nowMs,
                       AudioChannel channel = AudioChannel::spells,
                       std::uint64_t cooldownMs = 50);

    bool playSpeciesAt(std::uint32_t speciesId,
                       SpeciesSoundAction action,
                       const SpatialEmitter2D& emitter,
                       std::uint64_t nowMs,
                       bool enemyWizard = false,
                       std::uint64_t cooldownMs = 80);

    bool playSpellAt(std::uint32_t spellId,
                     SpellSoundPhase phase,
                     const SpatialEmitter2D& emitter,
                     std::uint64_t nowMs,
                     std::uint64_t cooldownMs = 90);

    // Exact PE32 three-layer dispatch helpers:
    // - playPe32SoundId: expands [Randomised] and falls back to 410 ('Generic impact') on missing IDs.
    // - playPe32SoundIdAt: evaluates computePe32SpatialMix (-5000 mB cutoff, +/-3333 mB pan) + fallback.
    // - playPe32SpellCast: PlaySpellCastSound (0x00571180) 66-spell cast dispatch (global or 3D).
    bool playPe32SoundId(std::int32_t soundId,
                         std::uint64_t nowMs,
                         std::int32_t volumeAttenuation = 0,
                         std::int32_t pan = 0,
                         std::uint64_t cooldownMs = 50,
                         AudioChannel channel = AudioChannel::spells);

    bool playPe32SoundIdAt(std::int32_t soundId,
                           const SpatialEmitter2D& emitter,
                           std::uint64_t nowMs,
                           AudioChannel channel = AudioChannel::spells,
                           std::uint64_t cooldownMs = 50);

    bool playPe32SpellCast(std::uint32_t spellId,
                           const std::optional<SpatialEmitter2D>& emitter,
                           bool isGlobal,
                           std::uint64_t nowMs,
                           std::uint64_t cooldownMs = 80);

    bool playSpecialOrder(std::uint32_t speciesId,
                          std::int32_t creatureOwner,
                          std::int32_t localPlayerOwner,
                          std::uint64_t nowMs,
                          std::int32_t volumeAttenuation = -450,
                          std::int32_t pan = 0,
                          std::uint64_t cooldownMs = 80);

    bool playSpecialOrderAt(std::uint32_t speciesId,
                            std::int32_t creatureOwner,
                            std::int32_t localPlayerOwner,
                            const SpatialEmitter2D& emitter,
                            std::uint64_t nowMs,
                            std::uint64_t cooldownMs = 80);

    // Managed looping cues (e.g. spell hazards, totems, ambient loops).
    // Returns 0 on failure (unknown/unplayable sound ID).
    LoopHandle startLoopSoundId(std::int32_t soundId,
                                std::optional<SpatialEmitter2D> emitter = std::nullopt,
                                AudioChannel channel = AudioChannel::ambient,
                                std::int32_t volumeAttenuation = -400,
                                std::int32_t pan = 0);

    LoopHandle startSpellLoop(std::uint32_t spellId,
                              std::optional<SpatialEmitter2D> emitter = std::nullopt);

    bool updateLoop(LoopHandle handle, const SpatialEmitter2D& emitter);
    bool setLoopVolume(LoopHandle handle, std::int32_t volumeAttenuation, std::int32_t pan = 0);
    bool stopLoop(LoopHandle handle);
    void stopAllLoops();
    bool isLoopActive(LoopHandle handle) const;
    std::optional<VoiceInfo> loopVoiceInfo(LoopHandle handle) const;
    std::size_t activeLoopCount() const { return activeLoops_.size(); }
    std::size_t audibleLoopCount() const;

    // Master & per-channel mixing controls.
    bool preloadSoundId(std::int32_t soundId);
    void setMuted(bool muted);
    bool muted() const { return muted_; }
    void setMasterVolume(std::int32_t attenuation);
    std::int32_t masterVolume() const { return masterVolume_; }
    void setChannelVolume(AudioChannel channel, std::int32_t attenuation);
    std::int32_t channelVolume(AudioChannel channel) const;
    void setChannelMuted(AudioChannel channel, bool muted);
    bool channelMuted(AudioChannel channel) const;

    void reapCompleted();
    void stopAll();
    Error mixStereo(std::size_t frames, std::vector<std::int16_t>& output);

    Device& device() { return device_; }
    const Device& device() const { return device_; }
    const SoundCatalog& catalog() const { return catalog_; }

    struct PlayTraceRecord {
        std::int32_t soundId = 0;         // Requested catalog/group sound ID
        std::int32_t concreteSoundId = 0; // Resolved concrete WAV sound ID
        bool is3D = false;
        bool isLoop = false;
        std::int32_t volume = 0;          // Effective attenuation in millibels [-10000, 0]
        std::int32_t pan = 0;             // Stereo pan [-10000, 10000]
        AudioChannel channel = AudioChannel::spells;
        bool culled = false;              // True when authentically culled by PE32 distance/FOW
    };
    using PlayTraceCallback = std::function<void(const PlayTraceRecord&)>;
    void setPlayTraceCallback(PlayTraceCallback cb) { playTraceCallback_ = std::move(cb); }

    std::size_t cachedBufferCount() const { return bufferCache_.size(); }
    std::size_t activeVoiceCount() const;
    std::uint64_t playedCount() const { return playedCount_; }
    std::uint64_t culledDistanceCount() const { return culledDistanceCount_; }
    std::optional<std::int32_t> lastPlayedSoundId() const { return lastSoundId_; }

private:
    struct ActiveVoice {
        BufferId id = 0;
        AudioChannel channel = AudioChannel::spells;
        std::int32_t baseVolume = -400;
    };

    struct ActiveLoop {
        LoopHandle handle = 0;
        std::int32_t concreteSoundId = 0;
        BufferId templateBuffer = 0;
        BufferId voiceId = 0; // 0 when suspended out of range or channel-muted.
        AudioChannel channel = AudioChannel::ambient;
        std::int32_t baseVolume = -400;
        std::int32_t pan = 0;
        std::optional<SpatialEmitter2D> emitter;
        bool audible = false;
    };

    static std::size_t channelIndex(AudioChannel channel);
    std::size_t maxAudibleLoops() const;
    std::int32_t effectiveChannelVolume(AudioChannel channel, std::int32_t baseVolume) const;
    bool makeRoomForVoice(bool allowEvictingLoop);
    void applyLoopState(ActiveLoop& loop);
    void wakeSuspendedLoops();
    void refreshChannelVolumes(AudioChannel channel);
    std::optional<BufferId> ensureBufferLoaded(std::int32_t concreteSoundId);

    bool playSoundIdImpl(std::int32_t soundId,
                         std::uint64_t nowMs,
                         std::int32_t volumeAttenuation,
                         std::int32_t pan,
                         std::uint64_t cooldownMs,
                         AudioChannel channel,
                         bool is3D,
                         bool pe32Fallback = false);

    SoundCatalog catalog_;
    mnm::assets::AssetStore store_;
    Device device_;
    BufferId primary_ = 0;
    std::unordered_map<std::int32_t, BufferId> bufferCache_;
    std::unordered_map<std::int32_t, std::uint64_t> lastPlayedMs_;
    std::vector<ActiveVoice> activeVoices_;
    std::vector<ActiveLoop> activeLoops_;
    LoopHandle nextLoopHandle_ = 1;
    SpatialListener2D listener_{};
    std::array<std::int32_t, 4> channelVolumes_{0, 0, 0, 0};
    std::array<bool, 4> channelMuted_{false, false, false, false};
    std::uint32_t selectionCounter_ = 0;
    std::uint64_t playedCount_ = 0;
    std::uint64_t culledDistanceCount_ = 0;
    std::optional<std::int32_t> lastSoundId_;
    std::int32_t masterVolume_ = -200;
    bool muted_ = false;
    PlayTraceCallback playTraceCallback_;
};

} // namespace mnm::audio
