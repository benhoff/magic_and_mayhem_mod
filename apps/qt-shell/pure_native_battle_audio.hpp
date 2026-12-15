#pragma once

#include "../../audio/qt_output.hpp"
#include "../../audio/sound_catalog.hpp"
#include "../native-encounter/encounter.hpp"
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
  std::array<std::uint16_t, 32> aliveBySpecies{};
  mnm::scene::BattleResult result = mnm::scene::BattleResult::playing;

  struct ActiveEventAnchor {
    float x = 0.0f;
    float y = 0.0f;
    bool inDarkness = false;
    bool valid = false;
  };
  struct ActiveLoopEmitter {
    std::uint32_t key = 0;
    std::uint32_t spellId = 0;
    float x = 0.0f;
    float y = 0.0f;
    bool inDarkness = false;
  };

  ActiveEventAnchor playerWizardPos;
  ActiveEventAnchor enemyWizardPos;
  std::array<ActiveEventAnchor, 32> lastSpeciesPos{};
  ActiveEventAnchor lastFireballEmitter;
  ActiveEventAnchor lastLightningEmitter;
  ActiveEventAnchor lastBombardmentEmitter;
  ActiveEventAnchor lastHazardEmitter;
  ActiveEventAnchor lastTotemEmitter;
  std::vector<ActiveLoopEmitter> activeLoopEmitters;
};

BattleAudioSnapshot captureBattleAudioSnapshot(
    const mnm::command_session::Continuation &c,
    const std::optional<mnm::scene::BattleStatus> &status,
    const std::vector<std::uint8_t> *minimapVisibility = nullptr);

// Application-layer audio adapter owning mnm::audio::SoundCatalogPlayer + QtOutput.
// Falls back cleanly to QtOutput::startSilent() when no hardware sink exists.
class PureNativeBattleAudio final : public QObject {
public:
  explicit PureNativeBattleAudio(QObject *parent = nullptr);
  ~PureNativeBattleAudio() override;

  bool start(const std::filesystem::path &assetsRoot, bool preferSilent = false);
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
  bool playSpeciesAt(std::uint32_t speciesId,
                     mnm::audio::SpeciesSoundAction action,
                     const mnm::audio::SpatialEmitter2D &emitter,
                     bool enemyWizard = false);
  void syncLoops(const std::vector<BattleAudioSnapshot::ActiveLoopEmitter> &emitters);
  void clearLoops();

  void observeTransition(const BattleAudioSnapshot &before,
                         const BattleAudioSnapshot &after);

  void setMuted(bool muted);
  bool muted() const { return muted_; }
  void setMasterVolume(std::int32_t attenuation);
  std::int32_t masterVolume() const { return masterVolume_; }
  bool running() const { return output_ && output_->running(); }
  bool silent() const { return output_ && output_->silent(); }
  std::size_t loadedCueCount() const;
  std::size_t catalogEntryCount() const;
  std::size_t playableEntryCount() const;
  std::size_t spellProfileCount() const;
  std::size_t activeLoopCount() const;
  std::size_t audibleLoopCount() const;
  std::uint64_t playedCount() const;
  std::uint64_t culledDistanceCount() const;
  std::optional<BattleAudioCue> lastCue() const { return lastCue_; }
  std::optional<std::int32_t> lastSoundId() const;
  QString lastError() const { return error_; }

private:
  std::uint64_t nowMs() const;

  std::unique_ptr<mnm::audio::SoundCatalogPlayer> player_;
  std::unique_ptr<mnm::audio::QtOutput> output_;
  QElapsedTimer clock_;
  bool muted_ = false;
  std::int32_t masterVolume_ = -200;
  mnm::audio::SpatialListener2D listener_{};
  std::unordered_map<std::uint64_t, mnm::audio::SoundCatalogPlayer::LoopHandle> managedLoops_;
  std::optional<BattleAudioCue> lastCue_;
  QString error_;
};

} // namespace mnm::shell
