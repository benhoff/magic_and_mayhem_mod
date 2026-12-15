#pragma once

#include "../../audio/buffers.hpp"
#include "../../audio/qt_output.hpp"
#include "../native-encounter/encounter.hpp"
#include "../scene-session/encounter_scene.hpp"
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace mnm::shell {

// Pure-native semantic battle audio cues mapped to installed Sounds/*.wav assets.
// Native preview policy; independent of Wine/DirectSound hooks.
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
};

struct BattleAudioSnapshot {
  unsigned hits = 0;
  unsigned deaths = 0;
  unsigned casts = 0;
  unsigned heals = 0;
  unsigned impacts = 0;
  unsigned summons = 0;
  unsigned regeneration = 0;
  mnm::scene::BattleResult result = mnm::scene::BattleResult::playing;
};

BattleAudioSnapshot captureBattleAudioSnapshot(
    const mnm::command_session::Continuation &c,
    const std::optional<mnm::scene::BattleStatus> &status);

// Application-layer audio adapter owning mnm::audio::Device + QtOutput.
// Falls back cleanly to QtOutput::startSilent() when no hardware sink exists.
class PureNativeBattleAudio final : public QObject {
public:
  explicit PureNativeBattleAudio(QObject *parent = nullptr);
  ~PureNativeBattleAudio() override;

  bool start(const std::filesystem::path &assetsRoot, bool preferSilent = false);
  void stop();

  bool play(BattleAudioCue cue, std::int32_t volumeAttenuation = -600);
  void observeTransition(const BattleAudioSnapshot &before,
                         const BattleAudioSnapshot &after);

  void setMuted(bool muted);
  bool muted() const { return muted_; }
  bool running() const { return output_ && output_->running(); }
  bool silent() const { return output_ && output_->silent(); }
  std::size_t loadedCueCount() const { return cueBuffers_.size(); }
  std::uint64_t playedCount() const { return playedCount_; }
  std::optional<BattleAudioCue> lastCue() const { return lastCue_; }
  QString lastError() const { return error_; }

private:
  void reapCompletedVoices();

  std::unique_ptr<mnm::audio::Device> device_;
  std::unique_ptr<mnm::audio::QtOutput> output_;
  std::unordered_map<BattleAudioCue, mnm::audio::BufferId> cueBuffers_;
  std::unordered_map<BattleAudioCue, qint64> lastPlayedMs_;
  std::vector<mnm::audio::BufferId> activeVoices_;
  QElapsedTimer clock_;
  bool muted_ = false;
  std::uint64_t playedCount_ = 0;
  std::optional<BattleAudioCue> lastCue_;
  QString error_;
};

} // namespace mnm::shell
