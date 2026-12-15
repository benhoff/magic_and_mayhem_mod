#include "persistence/battle_replay.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace mnm::game {
namespace {

constexpr std::array<std::uint8_t, 8> kReplayMagic = {
    'M', 'N', 'M', 'R', 'E', 'P', '0', '1',
};

void appendU8(Bytes& out, std::uint8_t v) { out.push_back(v); }

void appendU16(Bytes& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
}

void appendU32(Bytes& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xffu));
}

void appendU64(Bytes& out, std::uint64_t v) {
    for (int i = 0; i < 8; ++i)
        out.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xffu));
}

void appendString(Bytes& out, const std::string& s) {
    appendU32(out, static_cast<std::uint32_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
}

void appendBytes(Bytes& out, const Bytes& b) {
    appendU32(out, static_cast<std::uint32_t>(b.size()));
    out.insert(out.end(), b.begin(), b.end());
}

class Reader {
public:
    Reader(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}

    std::size_t remaining() const { return size_ - pos_; }

    std::uint8_t readU8() {
        require(1);
        return data_[pos_++];
    }

    std::uint16_t readU16() {
        require(2);
        const std::uint16_t v = static_cast<std::uint16_t>(data_[pos_]) |
                                static_cast<std::uint16_t>(std::uint16_t(data_[pos_ + 1]) << 8);
        pos_ += 2;
        return v;
    }

    std::uint32_t readU32() {
        require(4);
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
            v |= std::uint32_t(data_[pos_ + static_cast<std::size_t>(i)]) << (i * 8);
        pos_ += 4;
        return v;
    }

    std::uint64_t readU64() {
        require(8);
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i)
            v |= std::uint64_t(data_[pos_ + static_cast<std::size_t>(i)]) << (i * 8);
        pos_ += 8;
        return v;
    }

    std::string readString(std::size_t maxLen) {
        const std::uint32_t len = readU32();
        if (len > maxLen)
            throw std::invalid_argument("Replay string exceeds maximum length");
        require(len);
        std::string out(reinterpret_cast<const char*>(data_ + pos_), len);
        pos_ += len;
        return out;
    }

    Bytes readBytes(std::size_t maxLen) {
        const std::uint32_t len = readU32();
        if (len > maxLen)
            throw std::invalid_argument("Replay byte blob exceeds maximum length");
        require(len);
        Bytes out(data_ + pos_, data_ + pos_ + len);
        pos_ += len;
        return out;
    }

private:
    void require(std::size_t n) const {
        if (n > size_ - pos_)
            throw std::invalid_argument("Truncated MNMREP01 replay stream");
    }

    const std::uint8_t* data_;
    std::size_t size_;
    std::size_t pos_ = 0;
};

void validatePrintableString(const std::string& s, std::size_t maxLen, const char* field) {
    if (s.size() > maxLen)
        throw std::invalid_argument(std::string("Replay field exceeds max length: ") + field);
    for (unsigned char c : s) {
        if (c < 0x20u || c == 0x7fu)
            throw std::invalid_argument(std::string("Replay field contains control bytes: ") + field);
    }
}

void writeAllFd(int fd, const std::uint8_t* data, std::size_t size) {
    std::size_t written = 0;
    while (written < size) {
        const ssize_t n = ::write(fd, data + written, size - written);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            throw std::runtime_error("Failed writing replay file: " + std::string(std::strerror(errno)));
        }
        written += static_cast<std::size_t>(n);
    }
}

} // namespace

std::uint64_t computeReplayDigest(const Bytes& data) {
    std::uint64_t hash = 14695981039346656037ull;
    for (std::uint8_t byte : data) {
        hash ^= static_cast<std::uint64_t>(byte);
        hash *= 1099511628211ull;
    }
    return hash;
}

std::uint32_t computeReplayCrc32(const std::uint8_t* data, std::size_t size) {
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= static_cast<std::uint32_t>(data[i]);
        for (int bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = static_cast<std::uint32_t>(-static_cast<std::int32_t>(crc & 1u));
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return ~crc;
}

void validateBattleReplay(const BattleReplay& replay, const ReplayLimits& limits) {
    const auto& h = replay.header;
    if (h.formatVersion != kBattleReplayFormatVersion)
        throw std::invalid_argument("Unsupported MNMREP01 format version");
    if (h.scenarioId.empty())
        throw std::invalid_argument("Replay scenarioId must not be empty");
    validatePrintableString(h.scenarioId, limits.maxStringLength, "scenarioId");
    validatePrintableString(h.mode, limits.maxStringLength, "mode");
    validatePrintableString(h.recordedUtc, limits.maxStringLength, "recordedUtc");
    if (h.playerCount < 1u || h.playerCount > 4u)
        throw std::invalid_argument("Replay playerCount must be in 1..4");
    if (h.tickRateHz == 0u || h.tickRateHz > 240u)
        throw std::invalid_argument("Replay tickRateHz must be in 1..240");
    if (h.initialSnapshot.size() > limits.maxSnapshotBytes)
        throw std::invalid_argument("Replay initialSnapshot exceeds maxSnapshotBytes");
    if (h.metadata.size() > limits.maxMetadataEntries)
        throw std::invalid_argument("Replay metadata exceeds maxMetadataEntries");
    for (const auto& [k, v] : h.metadata) {
        if (k.empty())
            throw std::invalid_argument("Replay metadata key must not be empty");
        validatePrintableString(k, limits.maxStringLength, "metadata.key");
        validatePrintableString(v, limits.maxStringLength, "metadata.value");
    }

    if (replay.inputs.size() > limits.maxInputFrames)
        throw std::invalid_argument("Replay input frame count exceeds maxInputFrames");
    std::optional<std::uint32_t> prevInputTick;
    for (const auto& f : replay.inputs) {
        if (prevInputTick && f.tick < *prevInputTick)
            throw std::invalid_argument("Replay input ticks must be non-decreasing");
        if (f.playerSlot >= h.playerCount)
            throw std::invalid_argument("Replay input playerSlot out of range");
        if (f.commandBytes.empty() || f.commandBytes.size() > limits.maxCommandBytes)
            throw std::invalid_argument("Replay input commandBytes empty or exceeds limit");
        if (f.tick > replay.footer.finalTick)
            throw std::invalid_argument("Replay input tick exceeds finalTick");
        prevInputTick = f.tick;
    }

    if (replay.checkpoints.size() > limits.maxCheckpoints)
        throw std::invalid_argument("Replay checkpoint count exceeds maxCheckpoints");
    std::optional<std::uint32_t> prevCkTick;
    for (const auto& ck : replay.checkpoints) {
        if (prevCkTick && ck.tick <= *prevCkTick)
            throw std::invalid_argument("Replay checkpoint ticks must be strictly increasing");
        if (ck.tick > replay.footer.finalTick)
            throw std::invalid_argument("Replay checkpoint tick exceeds finalTick");
        if (ck.worldSnapshot.size() > limits.maxSnapshotBytes)
            throw std::invalid_argument("Replay checkpoint snapshot exceeds maxSnapshotBytes");
        prevCkTick = ck.tick;
    }

    const auto outcomeVal = static_cast<std::uint32_t>(replay.footer.outcome);
    if (outcomeVal > static_cast<std::uint32_t>(ReplayOutcome::draw))
        throw std::invalid_argument("Unsupported ReplayOutcome value");
}

Bytes encodeBattleReplay(const BattleReplay& replay, const ReplayLimits& limits) {
    validateBattleReplay(replay, limits);

    Bytes out;
    out.reserve(256 + replay.header.initialSnapshot.size() + replay.inputs.size() * 24);
    out.insert(out.end(), kReplayMagic.begin(), kReplayMagic.end());
    appendU32(out, replay.header.formatVersion);
    appendU32(out, replay.header.flags);
    appendString(out, replay.header.scenarioId);
    appendString(out, replay.header.mode);
    appendU32(out, replay.header.seed);
    appendU8(out, replay.header.playerCount);
    appendU16(out, replay.header.tickRateHz);
    appendString(out, replay.header.recordedUtc);
    appendBytes(out, replay.header.initialSnapshot);

    appendU32(out, static_cast<std::uint32_t>(replay.header.metadata.size()));
    for (const auto& [k, v] : replay.header.metadata) {
        appendString(out, k);
        appendString(out, v);
    }

    appendU32(out, static_cast<std::uint32_t>(replay.inputs.size()));
    for (const auto& f : replay.inputs) {
        appendU32(out, f.tick);
        appendU8(out, f.playerSlot);
        appendBytes(out, f.commandBytes);
    }

    appendU32(out, static_cast<std::uint32_t>(replay.checkpoints.size()));
    for (const auto& ck : replay.checkpoints) {
        appendU32(out, ck.tick);
        appendU64(out, ck.stateHash);
        appendBytes(out, ck.worldSnapshot);
    }

    appendU32(out, replay.footer.finalTick);
    appendU64(out, replay.footer.finalStateHash);
    appendU32(out, static_cast<std::uint32_t>(replay.footer.outcome));

    if (out.size() + 4u > limits.maxTotalBytes)
        throw std::invalid_argument("Encoded replay exceeds maxTotalBytes");

    const std::uint32_t crc = computeReplayCrc32(out.data(), out.size());
    appendU32(out, crc);
    return out;
}

BattleReplay decodeBattleReplay(const Bytes& bytes, const ReplayLimits& limits) {
    if (bytes.size() < kReplayMagic.size() + 12u || bytes.size() > limits.maxTotalBytes)
        throw std::invalid_argument("Replay size outside valid bounds");
    if (!std::equal(kReplayMagic.begin(), kReplayMagic.end(), bytes.begin()))
        throw std::invalid_argument("Invalid MNMREP01 magic header");

    const std::size_t payloadLen = bytes.size() - 4u;
    std::uint32_t storedCrc = 0;
    for (int i = 0; i < 4; ++i)
        storedCrc |= std::uint32_t(bytes[payloadLen + static_cast<std::size_t>(i)]) << (i * 8);
    const std::uint32_t actualCrc = computeReplayCrc32(bytes.data(), payloadLen);
    if (storedCrc != actualCrc)
        throw std::invalid_argument("MNMREP01 CRC32 integrity check failed");

    Reader r(bytes.data() + kReplayMagic.size(), payloadLen - kReplayMagic.size());
    BattleReplay replay;
    replay.header.formatVersion = r.readU32();
    if (replay.header.formatVersion != kBattleReplayFormatVersion)
        throw std::invalid_argument("Unsupported MNMREP01 version");
    replay.header.flags = r.readU32();
    replay.header.scenarioId = r.readString(limits.maxStringLength);
    replay.header.mode = r.readString(limits.maxStringLength);
    replay.header.seed = r.readU32();
    replay.header.playerCount = r.readU8();
    replay.header.tickRateHz = r.readU16();
    replay.header.recordedUtc = r.readString(limits.maxStringLength);
    replay.header.initialSnapshot = r.readBytes(limits.maxSnapshotBytes);

    const std::uint32_t metaCount = r.readU32();
    if (metaCount > limits.maxMetadataEntries)
        throw std::invalid_argument("Replay metadata count exceeds limit");
    for (std::uint32_t i = 0; i < metaCount; ++i) {
        const std::string k = r.readString(limits.maxStringLength);
        const std::string v = r.readString(limits.maxStringLength);
        if (!replay.header.metadata.emplace(k, v).second)
            throw std::invalid_argument("Duplicate metadata key in replay");
    }

    const std::uint32_t inputCount = r.readU32();
    if (inputCount > limits.maxInputFrames)
        throw std::invalid_argument("Replay input frame count exceeds limit");
    replay.inputs.reserve(inputCount);
    for (std::uint32_t i = 0; i < inputCount; ++i) {
        ReplayInputFrame f;
        f.tick = r.readU32();
        f.playerSlot = r.readU8();
        f.commandBytes = r.readBytes(limits.maxCommandBytes);
        replay.inputs.push_back(std::move(f));
    }

    const std::uint32_t ckCount = r.readU32();
    if (ckCount > limits.maxCheckpoints)
        throw std::invalid_argument("Replay checkpoint count exceeds limit");
    replay.checkpoints.reserve(ckCount);
    for (std::uint32_t i = 0; i < ckCount; ++i) {
        ReplayCheckpoint ck;
        ck.tick = r.readU32();
        ck.stateHash = r.readU64();
        ck.worldSnapshot = r.readBytes(limits.maxSnapshotBytes);
        replay.checkpoints.push_back(std::move(ck));
    }

    replay.footer.finalTick = r.readU32();
    replay.footer.finalStateHash = r.readU64();
    const std::uint32_t rawOutcome = r.readU32();
    if (rawOutcome > static_cast<std::uint32_t>(ReplayOutcome::draw))
        throw std::invalid_argument("Invalid ReplayOutcome in footer");
    replay.footer.outcome = static_cast<ReplayOutcome>(rawOutcome);

    if (r.remaining() != 0u)
        throw std::invalid_argument("Trailing unparsed bytes in MNMREP01 stream");

    validateBattleReplay(replay, limits);
    return replay;
}

CommitResult saveBattleReplay(const std::filesystem::path& path,
                              const BattleReplay& replay,
                              bool overwrite,
                              const ReplayLimits& limits) {
    const Bytes encoded = encodeBattleReplay(replay, limits);
    std::error_code ec;
    if (std::filesystem::is_symlink(path, ec))
        throw std::invalid_argument("Refusing symlinked replay destination");
    if (!overwrite && std::filesystem::exists(path, ec))
        throw std::invalid_argument("Replay destination already exists");

    const auto parent = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
    if (std::filesystem::is_symlink(parent, ec))
        throw std::invalid_argument("Refusing symlinked replay directory");
    std::filesystem::create_directories(parent);

    const std::filesystem::path tempPath =
        parent / (".tmp-" + path.filename().string() + "-" + std::to_string(::getpid()));
    int fd = ::open(tempPath.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
    if (fd < 0)
        throw std::runtime_error("Failed creating temporary replay file");
    try {
        writeAllFd(fd, encoded.data(), encoded.size());
        if (::fsync(fd) != 0)
            throw std::runtime_error("Failed fsync on temporary replay file");
        ::close(fd);
        fd = -1;
        if (!overwrite && std::filesystem::exists(path, ec))
            throw std::invalid_argument("Replay destination appeared before publish");
        if (::rename(tempPath.c_str(), path.c_str()) != 0)
            throw std::runtime_error("Failed publishing replay file");
    } catch (...) {
        if (fd >= 0)
            ::close(fd);
        std::filesystem::remove(tempPath, ec);
        throw;
    }

    CommitResult res;
    int dirFd = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY);
    if (dirFd >= 0) {
        if (::fsync(dirFd) != 0) {
            res.durable = false;
            res.detail = "Directory fsync failed after atomic replay publish";
        }
        ::close(dirFd);
    } else {
        res.durable = false;
        res.detail = "Could not open replay directory for fsync";
    }
    return res;
}

BattleReplay loadBattleReplay(const std::filesystem::path& path, const ReplayLimits& limits) {
    int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        throw std::invalid_argument("Failed opening replay file (missing or symlink)");
    Bytes raw;
    try {
        struct stat st{};
        if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
            throw std::invalid_argument("Replay path is not a regular file");
        if (st.st_size < 0 || static_cast<std::uint64_t>(st.st_size) > limits.maxTotalBytes)
            throw std::invalid_argument("Replay file exceeds maxTotalBytes");
        raw.resize(static_cast<std::size_t>(st.st_size));
        std::size_t offset = 0;
        while (offset < raw.size()) {
            const ssize_t n = ::read(fd, raw.data() + offset, raw.size() - offset);
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                throw std::runtime_error("Read error while loading replay");
            }
            if (n == 0)
                throw std::invalid_argument("Unexpected EOF while reading replay");
            offset += static_cast<std::size_t>(n);
        }
        ::close(fd);
    } catch (...) {
        ::close(fd);
        throw;
    }
    return decodeBattleReplay(raw, limits);
}

BattleReplayRecorder::BattleReplayRecorder(ReplayLimits limits) : limits_(limits) {}

void BattleReplayRecorder::begin(ReplayHeader header) {
    BattleReplay probe;
    probe.header = std::move(header);
    probe.footer.finalTick = 0;
    validateBattleReplay(probe, limits_);
    replay_ = std::move(probe);
    active_ = true;
    lastInputTick_.reset();
    lastCheckpointTick_.reset();
}

void BattleReplayRecorder::recordInput(std::uint32_t tick,
                                       std::uint8_t playerSlot,
                                       Bytes commandBytes) {
    if (!active_)
        throw std::logic_error("BattleReplayRecorder::recordInput called before begin()");
    if (lastInputTick_ && tick < *lastInputTick_)
        throw std::invalid_argument("Replay input tick moved backward");
    if (playerSlot >= replay_.header.playerCount)
        throw std::invalid_argument("Replay input playerSlot exceeds playerCount");
    if (commandBytes.empty() || commandBytes.size() > limits_.maxCommandBytes)
        throw std::invalid_argument("Replay input commandBytes empty or exceeds limit");
    if (replay_.inputs.size() >= limits_.maxInputFrames)
        throw std::invalid_argument("Replay input frame limit exceeded");

    replay_.inputs.push_back(ReplayInputFrame{tick, playerSlot, std::move(commandBytes)});
    lastInputTick_ = tick;
}

void BattleReplayRecorder::recordCheckpoint(std::uint32_t tick,
                                            std::uint64_t stateHash,
                                            Bytes worldSnapshot) {
    if (!active_)
        throw std::logic_error("BattleReplayRecorder::recordCheckpoint called before begin()");
    if (lastCheckpointTick_ && tick <= *lastCheckpointTick_)
        throw std::invalid_argument("Replay checkpoint ticks must strictly increase");
    if (worldSnapshot.size() > limits_.maxSnapshotBytes)
        throw std::invalid_argument("Replay checkpoint snapshot exceeds maxSnapshotBytes");
    if (replay_.checkpoints.size() >= limits_.maxCheckpoints)
        throw std::invalid_argument("Replay checkpoint limit exceeded");

    replay_.checkpoints.push_back(ReplayCheckpoint{tick, stateHash, std::move(worldSnapshot)});
    lastCheckpointTick_ = tick;
}

BattleReplay BattleReplayRecorder::finish(std::uint32_t finalTick,
                                          std::uint64_t finalStateHash,
                                          ReplayOutcome outcome) {
    if (!active_)
        throw std::logic_error("BattleReplayRecorder::finish called before begin()");
    if (lastInputTick_ && finalTick < *lastInputTick_)
        throw std::invalid_argument("finalTick precedes last recorded input tick");
    if (lastCheckpointTick_ && finalTick < *lastCheckpointTick_)
        throw std::invalid_argument("finalTick precedes last recorded checkpoint tick");

    replay_.footer.finalTick = finalTick;
    replay_.footer.finalStateHash = finalStateHash;
    replay_.footer.outcome = outcome;
    validateBattleReplay(replay_, limits_);
    active_ = false;
    return std::move(replay_);
}

BattleReplayPlayer::BattleReplayPlayer(BattleReplay replay, const ReplayLimits& limits)
    : replay_(std::move(replay)) {
    validateBattleReplay(replay_, limits);
}

std::vector<ReplayInputFrame> BattleReplayPlayer::inputsForTick(std::uint32_t tick) const {
    auto beginIt = std::lower_bound(
        replay_.inputs.begin(), replay_.inputs.end(), tick,
        [](const ReplayInputFrame& f, std::uint32_t t) { return f.tick < t; });
    auto endIt = std::upper_bound(
        beginIt, replay_.inputs.end(), tick,
        [](std::uint32_t t, const ReplayInputFrame& f) { return t < f.tick; });
    return std::vector<ReplayInputFrame>(beginIt, endIt);
}

std::optional<ReplayCheckpoint> BattleReplayPlayer::checkpointAt(std::uint32_t tick) const {
    auto it = std::lower_bound(
        replay_.checkpoints.begin(), replay_.checkpoints.end(), tick,
        [](const ReplayCheckpoint& ck, std::uint32_t t) { return ck.tick < t; });
    if (it != replay_.checkpoints.end() && it->tick == tick)
        return *it;
    return std::nullopt;
}

std::optional<ReplayDesync> BattleReplayPlayer::verifyStateHash(std::uint32_t tick,
                                                                std::uint64_t actualHash) const {
    if (const auto ck = checkpointAt(tick)) {
        if (ck->stateHash != actualHash)
            return ReplayDesync{tick, ck->stateHash, actualHash, false};
    }
    if (tick == replay_.footer.finalTick && replay_.footer.finalStateHash != actualHash) {
        return ReplayDesync{tick, replay_.footer.finalStateHash, actualHash, true};
    }
    return std::nullopt;
}

ReplaySeekPlan BattleReplayPlayer::planSeek(std::uint32_t targetTick) const {
    const std::uint32_t clampedTarget = std::min(targetTick, replay_.footer.finalTick);
    ReplaySeekPlan plan;
    plan.targetTick = clampedTarget;

    // Pick the latest keyframe checkpoint (non-empty worldSnapshot) at or before clampedTarget.
    for (std::size_t i = replay_.checkpoints.size(); i > 0; --i) {
        const auto& ck = replay_.checkpoints[i - 1];
        if (ck.tick <= clampedTarget && !ck.worldSnapshot.empty()) {
            plan.useKeyframeCheckpoint = true;
            plan.checkpointIndex = i - 1;
            plan.startTick = ck.tick;
            break;
        }
    }

    auto beginIt = std::lower_bound(
        replay_.inputs.begin(), replay_.inputs.end(), plan.startTick,
        [](const ReplayInputFrame& f, std::uint32_t t) { return f.tick < t; });
    auto endIt = std::upper_bound(
        beginIt, replay_.inputs.end(), clampedTarget,
        [](std::uint32_t t, const ReplayInputFrame& f) { return t < f.tick; });
    plan.inputBeginIndex = static_cast<std::size_t>(std::distance(replay_.inputs.begin(), beginIt));
    plan.inputEndIndex = static_cast<std::size_t>(std::distance(replay_.inputs.begin(), endIt));
    return plan;
}

} // namespace mnm::game
