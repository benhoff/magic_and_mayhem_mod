#pragma once

#include "pure_native_battle_entry.hpp"
#include "../scene-session/encounter_scene.hpp"
#include "../../game/persistence/battle_replay.hpp"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace mnm::shell {

inline constexpr std::uint8_t kBattleReplayCommandVersion = 1;
inline constexpr std::uint32_t kDefaultReplayKeyframeIntervalTicks = 600; // 30s at 20 Hz

enum class BattleReplayCommandKind : std::uint8_t {
  castSpell = 1,
  castAtCell = 2,
  moveGroup = 3,
  targetGroup = 4,
  stopGroup = 5,
  ackDialogue = 6,
  missionInterface = 7,
  activateArtifact = 8,
  interactDoor = 9,
  attackWorldObject = 10,
  setWizardAiControl = 11,
};

struct BattleReplayCommand {
  BattleReplayCommandKind kind = BattleReplayCommandKind::stopGroup;
  scene::SceneIdentity wizard{};
  std::uint32_t spellId = 0; // Also carries inventory slot index for activateArtifact
  std::optional<scene::SceneIdentity> target{};
  game::Point cell{};
  std::vector<scene::SceneIdentity> members{};
  encounter::Formation formation = encounter::Formation::line;
  bool queued = false;
  bool patrol = false;
  bool guard = false;
  std::uint32_t dialogueEventId = 0;
  bool skipDialogueChain = false;
  bool updateSelection = false;
  std::string selectedActorName;
  std::optional<std::int32_t> selectedCreatureType;
  std::optional<std::int32_t> tutorialSpellId;
  std::string interfaceCommand;
  std::uint32_t doorId = 0;
  std::uint32_t worldObjectId = 0;
  std::uint8_t aiOwner = 0;
  bool aiControlled = false;
};

// Versioned little-endian wire codec ("RCMD" v1) for camera/pixel-independent replay commands.
game::Bytes encodeReplayCommand(const BattleReplayCommand &cmd);
BattleReplayCommand decodeReplayCommand(const game::Bytes &bytes);

// Apply one decoded semantic command against a live EncounterScene.
// Returns true when accepted/applied cleanly.
bool applyReplayCommand(scene::EncounterScene &scene, const BattleReplayCommand &cmd);

// Returns true when the replay carries an MNMMIS01 mission snapshot.
bool isMissionReplay(const game::BattleReplay &replay);

// Format an ISO-8601 UTC timestamp for replay headers.
std::string currentReplayUtcTimestamp();

// Compute deterministic FNV-1a digest of an EncounterScene's current snapshot bytes.
std::pair<game::Bytes, std::uint64_t> captureReplaySnapshotAndHash(const scene::EncounterScene &scene);

// Session-side controller for MNMREP01 battle recording and deterministic keyframe playback.
class BattleReplayController final {
public:
  enum class Mode {
    inactive,
    recording,
    playback,
  };

  using RestoreSceneFn =
      std::function<std::unique_ptr<scene::EncounterScene>(const game::Bytes &snapshotBytes)>;

  BattleReplayController() = default;

  Mode mode() const { return mode_; }
  bool isRecording() const { return mode_ == Mode::recording; }
  bool isPlayback() const { return mode_ == Mode::playback; }
  void reset();

  void setKeyframeIntervalTicks(std::uint32_t interval) {
    keyframeIntervalTicks_ = interval > 0 ? interval : 1u;
  }
  std::uint32_t keyframeIntervalTicks() const { return keyframeIntervalTicks_; }

  // Recording lifecycle.
  void beginRecording(const scene::EncounterScene &scene,
                      std::string scenarioId,
                      std::string modeName,
                      std::uint32_t seed,
                      std::uint8_t playerCount = 1,
                      std::map<std::string, std::string> metadata = {});
  void recordCommand(std::uint32_t tick, const BattleReplayCommand &cmd, std::uint8_t playerSlot = 0);
  void onRecordedTickAdvanced(const scene::EncounterScene &scene);
  game::BattleReplay buildRecordingSnapshot(const scene::EncounterScene &scene,
                                            game::ReplayOutcome outcome) const;
  game::CommitResult saveRecordingTo(const std::filesystem::path &path,
                                     const scene::EncounterScene &scene,
                                     game::ReplayOutcome outcome,
                                     bool overwrite = true) const;

  std::size_t recordedInputCount() const { return recorder_.recordedInputCount(); }
  std::size_t recordedCheckpointCount() const { return recorder_.recordedCheckpointCount(); }
  bool recordingAutoSaved() const { return recordingAutoSaved_; }
  void markRecordingAutoSaved() { recordingAutoSaved_ = true; }

  // Playback lifecycle.
  void loadPlaybackFile(const std::filesystem::path &path);
  void setPlayback(game::BattleReplay replay, std::filesystem::path sourcePath = {});
  const game::BattleReplayPlayer *player() const { return player_.get(); }
  const std::filesystem::path &sourcePath() const { return sourcePath_; }
  std::uint32_t finalTick() const { return player_ ? player_->footer().finalTick : 0u; }
  std::uint32_t currentTick() const { return playbackTick_; }
  bool atEnd() const { return player_ && playbackTick_ >= player_->footer().finalTick; }

  // Replay all inputs scheduled for `tick` before calling scene.step().
  std::size_t applyScheduledInputs(scene::EncounterScene &scene, std::uint32_t tick);
  // Check state hash at checkpoints and finalTick after scene.step().
  void verifyPlaybackState(const scene::EncounterScene &scene);
  // Check any periodic checkpoint hash at scene.tick(), apply any commands recorded
  // while paused at finalTick, and verify the finalTick state hash.
  void completeAndVerifyPlaybackTick(scene::EncounterScene &scene);
  // Jump to `targetTick` using keyframe checkpoints and deterministic fast-forward.
  // Returns the replacement scene if a snapshot restore occurred, or nullptr when
  // advancing incrementally in place.
  std::unique_ptr<scene::EncounterScene> seekToTick(std::uint32_t targetTick,
                                                    scene::EncounterScene *currentScene,
                                                    const RestoreSceneFn &restoreScene);

  std::size_t verifiedCheckpointCount() const { return verifiedCheckpoints_; }
  bool finalHashVerified() const { return finalHashVerified_; }
  const std::optional<game::ReplayDesync> &lastDesync() const { return lastDesync_; }

private:
  Mode mode_ = Mode::inactive;
  std::uint32_t keyframeIntervalTicks_ = kDefaultReplayKeyframeIntervalTicks;

  // Recording state.
  game::BattleReplayRecorder recorder_;
  std::uint32_t lastRecordedCheckpointTick_ = 0;
  std::size_t recordedSnapshotBytes_ = 0;
  bool recordingAutoSaved_ = false;

  // Playback state.
  std::unique_ptr<game::BattleReplayPlayer> player_;
  std::filesystem::path sourcePath_;
  std::uint32_t playbackTick_ = 0;
  std::size_t verifiedCheckpoints_ = 0;
  bool finalHashVerified_ = false;
  std::optional<game::ReplayDesync> lastDesync_;
};

} // namespace mnm::shell
