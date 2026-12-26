#pragma once

#include "../../audio/qt_output.hpp"
#include "../../audio/sound_catalog.hpp"
#include "../native-encounter/encounter_cues.hpp"
#include "../native-encounter/encounter_types.hpp"
#include "../scene-session/encounter_scene.hpp"
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace mnm::shell {

// Semantic battle audio cues routed through installed Sounds/Sounds.ini
// and CFG/Encrypted/spells.cfg via mnm::audio::SoundCatalogPlayer.
enum class BattleAudioCue {
  orderClick,
  spellClick,
  menuClick,
  summon,
  cure,
  bloodLust,
  magicSphere,
  castFail,
  meleeHit,
  creatureDeath,
  wizardDeath,
  manaPulse,
  victory,
  defeat,
  // Stage S5 + S6 extended effect & map-item cues.
  rangedShot,
  fireball,
  lightning,
  meteor,
  areaHazard,
  totem,
  bury,
  disenchant,
  teleport,
  invisibility,
  gorgonStare,
  levitate,
  subversion,
  buff,
  itemPickup,
  castInterrupt,
  portalOpen,
  portalEnter,
  portalVanish,
  portalClose,
};

BattleAudioCue audioCueForSpell(unsigned spellId);

struct BattleAudioSnapshot {
  unsigned hits = 0;
  unsigned deaths = 0;
  unsigned casts = 0;
  unsigned heals = 0;
  unsigned impacts = 0;
  unsigned summons = 0;
  unsigned regeneration = 0;
  unsigned interruptions = 0;
  unsigned subversions = 0;
  unsigned teleports = 0;
  unsigned terrainEdits = 0;
  unsigned dispels = 0;
  unsigned itemsCollected = 0;
  unsigned creatureProjectilesActive = 0;
  unsigned extendedProjectileActive = 0;
  unsigned extendedLightningActive = 0;
  unsigned extendedBombardmentActive = 0;
  unsigned extendedHazardActive = 0;
  unsigned extendedTotemActive = 0;
  unsigned worldObjectsActive = 0;
  bool playerWizardAlive = true;
  bool enemyWizardAlive = true;
  std::int32_t localOwner = 0;
  std::array<std::uint16_t, 32> aliveBySpecies{};
  mnm::scene::BattleResult result = mnm::scene::BattleResult::playing;

  struct ActiveEventAnchor {
    float x = 0.0f;
    float y = 0.0f;
    bool inDarkness = false;
    bool valid = false;
    std::optional<std::int8_t> fowVisibility = std::nullopt;
  };
  struct ActiveLoopEmitter {
    std::uint32_t key = 0;
    std::uint32_t spellId = 0;
    float x = 0.0f;
    float y = 0.0f;
    bool inDarkness = false;
    std::optional<std::int8_t> fowVisibility = std::nullopt;
  };
  struct ActiveCreatureProjectile {
    std::uint32_t slot = 0;
    std::uint32_t generation = 0;
    std::uint32_t spellId = 0;
    ActiveEventAnchor emitter;
    std::uint32_t attackerSpeciesId = 0;
    std::int32_t attackerOwner = 0;
    bool hasAttacker = false;
  };
  struct ActiveExtendedEffect {
    std::uint32_t slot = 0;
    std::uint32_t generation = 0;
    std::uint32_t spellId = 0;
    mnm::command_session::NativeExtendedEffectKind kind =
        mnm::command_session::NativeExtendedEffectKind::none;
    ActiveEventAnchor emitter;
    std::uint32_t placementType = 0;
  };
  struct ActiveWorldObject {
    std::uint32_t id = 0;
    std::uint32_t objectType = 0;
    mnm::command_session::NativeWorldObjectKind category =
        mnm::command_session::NativeWorldObjectKind::food;
    ActiveEventAnchor emitter;
  };
  struct ActiveCreatureHealth {
    std::uint32_t slot = 0;
    std::uint32_t health = 0;
    ActiveEventAnchor emitter;
    std::uint32_t speciesId = 0;
    std::int32_t owner = 0;
    bool motion = false;
    bool flying = false;
    std::int32_t targetSlot = -1;
    mnm::audio::FootfallSurface surface = mnm::audio::FootfallSurface::grass;
    // Exact Chaos.exe 0x005708e0 creature+0x95e voice stage for wizards (0..4).
    std::optional<std::uint8_t> wizardVoice = std::nullopt;
  };

  std::optional<unsigned> playerWizardMana;
  std::uint32_t playerPowerSites = 0;
  ActiveEventAnchor playerPowerSitePos;
  ActiveEventAnchor playerWizardPos;
  ActiveEventAnchor enemyWizardPos;
  std::uint32_t playerWizardSpecies = 0;
  std::uint32_t enemyWizardSpecies = 0;
  // Exact Chaos.exe 0x00570bd0 creature+0x95e voice stage (0=Ywiz, 1=Mwiz, 2=Owiz, 3=Ewiz, 4=Fwiz).
  std::uint8_t playerWizardVoice = 0;
  std::uint8_t enemyWizardVoice = 3;
  std::array<ActiveEventAnchor, 32> lastSpeciesPos{};
  ActiveEventAnchor lastFireballEmitter;
  ActiveEventAnchor lastLightningEmitter;
  ActiveEventAnchor lastBombardmentEmitter;
  ActiveEventAnchor lastHazardEmitter;
  ActiveEventAnchor lastTotemEmitter;
  std::vector<ActiveLoopEmitter> activeLoopEmitters;
  std::vector<ActiveCreatureProjectile> activeCreatureProjectiles;
  std::vector<ActiveExtendedEffect> activeExtendedEffects;
  std::vector<ActiveWorldObject> activeWorldObjects;
  struct ActiveSimulationCue {
    std::uint64_t seq = 0;
    mnm::encounter::SimulationCueKind kind = mnm::encounter::SimulationCueKind::cast;
    std::uint32_t spellOrCueId = 0;
    std::uint32_t actorSlot = 0;
    std::uint32_t auxArg = 0;
    ActiveEventAnchor emitter;
  };
  std::uint64_t simulationCueCursor = 0;
  std::vector<ActiveSimulationCue> simulationCues;
  std::vector<ActiveCreatureHealth> activeCreatureHealth;
  // Simulation tick from Continuation::native.tick when captured from a live engine;
  // when set, idle barks and footfall cadence are gated by simulation ticks rather than
  // wall-clock elapsed time (so slow headless/software-GL renders never skew audio timing).
  std::optional<std::uint64_t> simulationTick;
};

BattleAudioSnapshot captureBattleAudioSnapshot(
    const mnm::command_session::Continuation &c,
    const std::optional<mnm::scene::BattleStatus> &status,
    const std::vector<std::uint8_t> *minimapVisibility = nullptr,
    const std::vector<mnm::reconstruction::TerrainValidityRecord> *terrain = nullptr,
    unsigned waterLevel = 0u);

mnm::audio::FootfallSurface inferFootfallSurface(
    const mnm::command_session::Continuation &c,
    const mnm::reconstruction::combat::Cell &pos,
    const std::vector<mnm::reconstruction::TerrainValidityRecord> *terrain = nullptr,
    unsigned waterLevel = 0u);

// Camera-centered visible terrain composition driving AudioChannel::ambient beds.
struct TerrainAmbientState {
  float waterCoverage = 0.0f;   // 0..1 open water fraction around camera
  float landCoverage = 0.0f;    // 0..1 outdoor dry land fraction around camera
  float portalProximity = 0.0f; // 0..1 proximity to active portal or Place of Power
  std::uint32_t openWaterCells = 0;
  std::uint32_t sampledCells = 0;
  std::uint32_t nonWaterCount = 0; // Mirrors SM10 water-layer open-water count
};

TerrainAmbientState sampleTerrainAmbient(const mnm::scene::EncounterScene &scene);
std::int32_t ambientAttenuationFromCoverage(float coverage,
                                            std::int32_t fullAttenuation = -950,
                                            std::int32_t minAudibleAttenuation = -2800);

// Application-layer audio adapter owning mnm::audio::SoundCatalogPlayer + QtOutput.
// Falls back cleanly to QtOutput::startSilent() when no hardware sink exists.
class PureNativeBattleAudio final : public QObject {
public:
  explicit PureNativeBattleAudio(QObject *parent = nullptr);
  ~PureNativeBattleAudio() override;

  bool start(const std::filesystem::path &assetsRoot, bool preferSilent = false);
  // Deterministic offline headless mode (no QtOutput wall-clock timer): callers pull
  // exact per-tick PCM via player()->mixStereo(...) and step advanceClockForTests(50).
  bool startHeadlessOffline(const std::filesystem::path &assetsRoot,
                            std::uint32_t outputRate = 48000u);
  void stop();

  bool play(BattleAudioCue cue, std::int32_t volumeAttenuation = -500);
  bool playSpell(std::uint32_t spellId,
                 mnm::audio::SpellSoundPhase phase = mnm::audio::SpellSoundPhase::cast,
                 std::int32_t volumeAttenuation = -450);
  bool playSpecies(std::uint32_t speciesId,
                   mnm::audio::SpeciesSoundAction action,
                   bool enemyWizard = false,
                   std::int32_t volumeAttenuation = -500);
  bool playSystem(mnm::audio::SystemSoundCue cue,
                  std::int32_t volumeAttenuation = -450);

  void setListener(const mnm::audio::SpatialListener2D &listener);
  mnm::audio::SpatialListener2D listener() const { return listener_; }
  bool playSpellAt(std::uint32_t spellId,
                   mnm::audio::SpellSoundPhase phase,
                   const mnm::audio::SpatialEmitter2D &emitter);
  bool playPe32SpellCast(std::uint32_t spellId,
                         const std::optional<mnm::audio::SpatialEmitter2D> &emitter = std::nullopt,
                         bool isGlobal = false,
                         std::uint64_t cooldownMs = 80);
  bool playPe32SoundId(std::int32_t soundId,
                       std::int32_t volumeAttenuation = 0,
                       std::uint64_t cooldownMs = 50,
                       mnm::audio::AudioChannel channel = mnm::audio::AudioChannel::spells);
  bool playSoundIdAt(std::int32_t soundId,
                     const mnm::audio::SpatialEmitter2D &emitter,
                     mnm::audio::AudioChannel channel = mnm::audio::AudioChannel::spells,
                     std::uint64_t cooldownMs = 50);
  bool playSpeciesAt(std::uint32_t speciesId,
                     mnm::audio::SpeciesSoundAction action,
                     const mnm::audio::SpatialEmitter2D &emitter,
                     bool enemyWizard = false);
  bool playSpecialOrderAt(std::uint32_t speciesId,
                          std::int32_t creatureOwner,
                          std::int32_t localPlayerOwner,
                          const mnm::audio::SpatialEmitter2D &emitter,
                          std::uint64_t cooldownMs = 80);
  bool playObject(std::uint32_t objectId,
                  mnm::audio::ObjectSoundAction action = mnm::audio::ObjectSoundAction::activate,
                  std::int32_t volumeAttenuation = -450,
                  std::uint64_t cooldownMs = 60);
  bool playObjectAt(std::uint32_t objectId,
                    mnm::audio::ObjectSoundAction action,
                    const mnm::audio::SpatialEmitter2D &emitter,
                    std::uint64_t cooldownMs = 60);
  bool playFootfallAt(std::uint32_t speciesId,
                      mnm::audio::FootfallSurface surface,
                      const mnm::audio::SpatialEmitter2D &emitter,
                      std::uint64_t cooldownMs = 250);
  void syncLoops(const std::vector<BattleAudioSnapshot::ActiveLoopEmitter> &emitters);
  void clearLoops();

  // Terrain ambient bed crossfading (Water 1021, Crickets 1015, Portal 1040 on AudioChannel::ambient).
  void updateTerrainAmbient(const TerrainAmbientState &state);
  const TerrainAmbientState &terrainAmbientState() const { return terrainAmbient_; }
  std::size_t ambientLoopCount() const;
  std::size_t audibleAmbientLoopCount() const;
  std::int32_t ambientWaterVolume() const { return ambientWaterVolume_; }
  std::int32_t ambientNatureVolume() const { return ambientNatureVolume_; }
  std::int32_t ambientPortalVolume() const { return ambientPortalVolume_; }

  // PE32 TimerHUD::StartAlarmLoop (0x004de610): loops sound 1048
  // (SystemSoundCue::countdownTick, 'Timer') while a portal/mission countdown is active.
  void setCountdownAlarmActive(bool active);
  bool countdownAlarmActive() const;

  // Per-channel mix controls (AudioChannel::ui / spells / creatures / ambient).
  // Attenuation <= -5000 silences & suspends voices on that channel.
  void setChannelVolume(mnm::audio::AudioChannel channel, std::int32_t attenuation);
  std::int32_t channelVolume(mnm::audio::AudioChannel channel) const;
  void setChannelMuted(mnm::audio::AudioChannel channel, bool muted);
  bool channelMuted(mnm::audio::AudioChannel channel) const;

  void observeTransition(const BattleAudioSnapshot &before,
                         const BattleAudioSnapshot &after);

  void setMuted(bool muted);
  bool muted() const { return muted_; }
  void setMasterVolume(std::int32_t attenuation);
  std::int32_t masterVolume() const { return masterVolume_; }
  bool running() const { return (output_ && output_->running()) || (headlessOffline_ && bool(player_)); }
  bool silent() const { return (output_ && output_->silent()) || headlessOffline_; }
  mnm::audio::SoundCatalogPlayer *player() { return player_.get(); }
  const mnm::audio::SoundCatalogPlayer *player() const { return player_.get(); }
  std::size_t loadedCueCount() const;
  std::size_t catalogEntryCount() const;
  std::size_t playableEntryCount() const;
  std::size_t spellProfileCount() const;
  std::size_t activeLoopCount() const;
  std::size_t audibleLoopCount() const;
  std::uint64_t playedCount() const;
  std::uint64_t culledDistanceCount() const;
  struct PlayedSoundEvent {
    std::int32_t soundId = 0;         // Catalog/group sound ID (e.g. 903, 1026, 808, 266, 721)
    std::int32_t concreteSoundId = 0; // Resolved WAV sound ID (e.g. 910, 1013, 830, 267, 721)
    std::uint32_t spellId = 0;        // Spell ID when triggered for a spell (0 otherwise)
    std::int32_t objectId = -1;       // World object type 0..122 when object-triggered (-1 otherwise)
    std::int32_t speciesId = -1;      // Creature species ID 0..27 when creature-triggered (-1 otherwise)
  };

  const std::vector<PlayedSoundEvent> &recentPlayedEvents() const { return playedHistory_; }
  std::vector<std::int32_t> recentPlayedSoundIds() const;
  void clearPlayedHistory() { playedHistory_.clear(); }
  void advanceClockForTests(std::uint64_t deltaMs) { testClockOffsetMs_ += deltaMs; }

  std::optional<BattleAudioCue> lastCue() const { return lastCue_; }
  std::optional<std::int32_t> lastSoundId() const;
  QString lastError() const { return error_; }

private:
  std::uint64_t nowMs() const;
  static std::size_t channelIndex(mnm::audio::AudioChannel channel);
  void recordPlayedEvent(std::int32_t catalogSoundId,
                         std::uint32_t spellId = 0,
                         std::int32_t objectId = -1,
                         std::int32_t speciesId = -1);
  void syncAmbientBedLoop(mnm::audio::SoundCatalogPlayer::LoopHandle &handle,
                          std::int32_t soundId,
                          std::int32_t targetAttenuation);

  std::unique_ptr<mnm::audio::SoundCatalogPlayer> player_;
  std::unique_ptr<mnm::audio::QtOutput> output_;
  QElapsedTimer clock_;
  std::uint64_t testClockOffsetMs_ = 0;
  bool headlessOffline_ = false;
  bool muted_ = false;
  std::int32_t masterVolume_ = -600;
  std::array<std::int32_t, 4> channelVolumes_{0, 0, 0, 0};
  std::array<bool, 4> channelMuted_{false, false, false, false};
  mnm::audio::SpatialListener2D listener_{};
  std::unordered_map<std::uint64_t, mnm::audio::SoundCatalogPlayer::LoopHandle> managedLoops_;
  TerrainAmbientState terrainAmbient_{};
  mnm::audio::SoundCatalogPlayer::LoopHandle waterAmbientLoop_ = 0;
  mnm::audio::SoundCatalogPlayer::LoopHandle natureAmbientLoop_ = 0;
  mnm::audio::SoundCatalogPlayer::LoopHandle portalAmbientLoop_ = 0;
  mnm::audio::SoundCatalogPlayer::LoopHandle countdownAlarmLoop_ = 0;
  bool countdownAlarmActive_ = false;
  std::int32_t ambientWaterVolume_ = -10000;
  std::int32_t ambientNatureVolume_ = -10000;
  std::int32_t ambientPortalVolume_ = -10000;
  bool hasLastFootfall_ = false;
  std::uint64_t lastFootfallMs_ = 0;
  std::unordered_map<std::uint32_t, std::uint64_t> lastSpeciesFootfallMs_;
  std::uint64_t lastIdleBarkMs_ = 0;
  bool hasLastFootfallTick_ = false;
  std::uint64_t lastFootfallTick_ = 0;
  std::unordered_map<std::uint32_t, std::uint64_t> lastSpeciesFootfallTick_;
  bool hasLastIdleBarkTick_ = false;
  std::uint64_t lastIdleBarkTick_ = 0;
  std::size_t idleBarkCursor_ = 0;
  std::vector<PlayedSoundEvent> playedHistory_;
  std::optional<BattleAudioCue> lastCue_;
  QString error_;
};

} // namespace mnm::shell
