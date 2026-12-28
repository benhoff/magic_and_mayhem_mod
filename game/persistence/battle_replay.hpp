#pragma once

#include "persistence/snapshot.hpp"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace mnm::game {

inline constexpr std::uint32_t kBattleReplayFormatVersion = 1;

enum class ReplayOutcome : std::uint32_t {
    inProgress = 0,
    victory = 1,
    defeat = 2,
    draw = 3,
};

struct ReplayLimits {
    std::size_t maxTotalBytes = 64u * 1024u * 1024u;
    std::size_t maxSnapshotBytes = 16u * 1024u * 1024u;
    std::size_t maxCommandBytes = 64u * 1024u;
    std::size_t maxInputFrames = 250000u;
    std::size_t maxCheckpoints = 4096u;
    std::size_t maxMetadataEntries = 64u;
    std::size_t maxStringLength = 512u;
};

struct ReplayHeader {
    std::uint32_t formatVersion = kBattleReplayFormatVersion;
    std::uint32_t flags = 0;
    std::string scenarioId;   // e.g. "Celtic/Forest/CFsec01" or "Multiplayer/MP01"
    std::string mode;         // e.g. "realm", "spellbook", "mission", "multiplayer"
    std::uint32_t seed = 0;
    std::uint8_t playerCount = 1; // 1..8
    std::uint16_t tickRateHz = 20;
    std::string recordedUtc;      // Optional ISO-8601 UTC timestamp
    Bytes initialSnapshot;        // Optional MNMBAT01 / MNMMIS01 / world snapshot at tick 0
    std::map<std::string, std::string> metadata;
};

struct ReplayInputFrame {
    std::uint32_t tick = 0;
    std::uint8_t playerSlot = 0;
    Bytes commandBytes; // Versioned CMD1 or semantic command payload
};

struct ReplayCheckpoint {
    std::uint32_t tick = 0;
    std::uint64_t stateHash = 0;
    Bytes worldSnapshot; // Optional keyframe snapshot for instant seeking/scrubbing
};

struct ReplayFooter {
    std::uint32_t finalTick = 0;
    std::uint64_t finalStateHash = 0;
    ReplayOutcome outcome = ReplayOutcome::inProgress;
};

struct BattleReplay {
    ReplayHeader header;
    std::vector<ReplayInputFrame> inputs;
    std::vector<ReplayCheckpoint> checkpoints;
    ReplayFooter footer;
};

struct ReplayDesync {
    std::uint32_t tick = 0;
    std::uint64_t expectedHash = 0;
    std::uint64_t actualHash = 0;
    bool isFinalHash = false;
};

struct ReplaySeekPlan {
    bool useKeyframeCheckpoint = false;
    std::size_t checkpointIndex = 0;
    std::uint32_t startTick = 0;
    std::uint32_t targetTick = 0;
    std::size_t inputBeginIndex = 0;
    std::size_t inputEndIndex = 0;
};

// Deterministic 64-bit FNV-1a digest helper for state/snapshot hashing.
std::uint64_t computeReplayDigest(const Bytes& data);
// Standard IEEE 802.3 CRC32 used to seal MNMREP01 binary payloads.
std::uint32_t computeReplayCrc32(const std::uint8_t* data, std::size_t size);

void validateBattleReplay(const BattleReplay& replay, const ReplayLimits& limits = {});
Bytes encodeBattleReplay(const BattleReplay& replay, const ReplayLimits& limits = {});
BattleReplay decodeBattleReplay(const Bytes& bytes, const ReplayLimits& limits = {});

CommitResult saveBattleReplay(const std::filesystem::path& path,
                              const BattleReplay& replay,
                              bool overwrite = false,
                              const ReplayLimits& limits = {});
BattleReplay loadBattleReplay(const std::filesystem::path& path,
                              const ReplayLimits& limits = {});

// Incremental recorder enforcing monotonic ticks, valid player slots, and bounded sizes.
class BattleReplayRecorder final {
public:
    explicit BattleReplayRecorder(ReplayLimits limits = {});

    void begin(ReplayHeader header);
    bool recording() const { return active_; }

    void recordInput(std::uint32_t tick, std::uint8_t playerSlot, Bytes commandBytes);
    void recordCheckpoint(std::uint32_t tick,
                          std::uint64_t stateHash,
                          Bytes worldSnapshot = {});
    BattleReplay finish(std::uint32_t finalTick,
                        std::uint64_t finalStateHash,
                        ReplayOutcome outcome);

    std::size_t recordedInputCount() const { return replay_.inputs.size(); }
    std::size_t recordedCheckpointCount() const { return replay_.checkpoints.size(); }

private:
    ReplayLimits limits_;
    BattleReplay replay_;
    bool active_ = false;
    std::optional<std::uint32_t> lastInputTick_;
    std::optional<std::uint32_t> lastCheckpointTick_;
};

// Deterministic playback, checkpoint hash verification, and keyframe seek planner.
class BattleReplayPlayer final {
public:
    explicit BattleReplayPlayer(BattleReplay replay, const ReplayLimits& limits = {});

    const BattleReplay& replay() const { return replay_; }
    const ReplayHeader& header() const { return replay_.header; }
    const ReplayFooter& footer() const { return replay_.footer; }

    std::vector<ReplayInputFrame> inputsForTick(std::uint32_t tick) const;
    std::optional<ReplayCheckpoint> checkpointAt(std::uint32_t tick) const;
    std::optional<ReplayDesync> verifyStateHash(std::uint32_t tick,
                                                std::uint64_t actualHash) const;
    ReplaySeekPlan planSeek(std::uint32_t targetTick) const;

private:
    BattleReplay replay_;
};

} // namespace mnm::game
