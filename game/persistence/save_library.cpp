#include "save_library.hpp"
#include "../simulation/doors_gates.hpp"
#include "../simulation/scenario_runner.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace mnm::game {
namespace {

constexpr std::array<std::uint8_t, 8> kCampaignMagic{{'M', 'N', 'M', 'C', 'A', 'M', 'P', 0}};
constexpr std::array<std::uint8_t, 8> kWorldMagic{{'M', 'N', 'M', 'N', 'W', 'L', 'D', 0}};
constexpr std::array<std::uint8_t, 8> kBattleMagic{{'M', 'N', 'M', 'B', 'A', 'T', '0', '1'}};
constexpr std::array<std::uint8_t, 8> kSkirmishMagic{{'M', 'N', 'M', 'M', 'A', 'P', '0', '1'}};
constexpr std::array<std::uint8_t, 8> kWizardMagic{{'M', 'N', 'M', 'W', 'I', 'Z', '0', '1'}};
constexpr std::array<std::uint8_t, 8> kMissionMagic{{'M', 'N', 'M', 'M', 'I', 'S', '0', '1'}};
constexpr std::array<std::uint8_t, 8> kReplayMagic{{'M', 'N', 'M', 'R', 'E', 'P', '0', '1'}};
constexpr std::array<std::uint8_t, 8> kDoorMagic{{'M', 'N', 'M', 'D', 'R', '0', '1', 0}};
constexpr std::array<std::uint8_t, 4> kLegacySavMagic{{'S', 'A', 'V', 0}};

constexpr std::uint32_t kMissionVersionV1 = 1u;
constexpr std::uint32_t kMissionVersionV2 = 2u;
constexpr std::uint32_t kMissionMaxString = 8192u;
constexpr std::uint32_t kMissionMaxList = 4096u;
constexpr std::uint32_t kLegacySavVersion = 20u;
constexpr std::size_t kLegacySavMinBytes = 12u + 0x200u;

template <std::size_t N>
bool hasPrefix(const Bytes& b, const std::array<std::uint8_t, N>& magic) {
    return b.size() >= N && std::equal(magic.begin(), magic.end(), b.begin());
}

std::uint32_t readU32Le(const Bytes& b, std::size_t offset) {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
        v |= static_cast<std::uint32_t>(b[offset + i]) << (8u * i);
    return v;
}

std::string clampMetadataString(std::string value, std::size_t limit) {
    if (value.size() > limit) value.resize(limit);
    return value;
}

std::runtime_error errnoError(const char* action, int err) {
    return std::runtime_error(std::string(action) + ": " + std::strerror(err));
}

struct FdGuard {
    int fd = -1;
    ~FdGuard() {
        if (fd >= 0) ::close(fd);
    }
    FdGuard() = default;
    explicit FdGuard(int handle) : fd(handle) {}
    FdGuard(const FdGuard&) = delete;
    FdGuard& operator=(const FdGuard&) = delete;
};

struct DirGuard {
    DIR* dir = nullptr;
    ~DirGuard() {
        if (dir != nullptr) ::closedir(dir);
    }
    DirGuard() = default;
    explicit DirGuard(DIR* handle) : dir(handle) {}
    DirGuard(const DirGuard&) = delete;
    DirGuard& operator=(const DirGuard&) = delete;
};

struct TempFileGuard {
    int fd = -1;
    std::string path;
    ~TempFileGuard() {
        if (fd >= 0) ::close(fd);
        if (!path.empty()) ::unlink(path.c_str());
    }
    TempFileGuard() = default;
    TempFileGuard(const TempFileGuard&) = delete;
    TempFileGuard& operator=(const TempFileGuard&) = delete;
};

void checkNoNul(const std::filesystem::path& path, const char* label) {
    if (path.native().find('\0') != std::string::npos)
        throw std::invalid_argument(std::string(label) + " contains NUL byte");
}

struct MisReader {
    const Bytes& data;
    std::size_t pos = 0;

    void need(bool ok, const char* msg) const {
        if (!ok) throw std::invalid_argument(msg);
    }
    std::uint8_t u8() {
        need(pos < data.size(), "truncated MNMMIS01 mission checkpoint");
        return data[pos++];
    }
    bool flag() {
        const auto v = u8();
        need(v <= 1u, "invalid boolean flag in MNMMIS01 mission checkpoint");
        return v != 0u;
    }
    std::uint32_t u32() {
        need(data.size() - pos >= 4u, "truncated MNMMIS01 u32 field");
        const auto v = readU32Le(data, pos);
        pos += 4u;
        return v;
    }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    std::uint64_t u64() {
        need(data.size() - pos >= 8u, "truncated MNMMIS01 u64 field");
        std::uint64_t v = 0;
        for (unsigned i = 0; i < 8; ++i)
            v |= static_cast<std::uint64_t>(data[pos + i]) << (8u * i);
        pos += 8u;
        return v;
    }
    std::int64_t i64() { return static_cast<std::int64_t>(u64()); }
    Bytes blob() {
        const auto len = u32();
        need(len <= data.size() - pos, "truncated MNMMIS01 binary blob");
        Bytes out(data.begin() + static_cast<std::ptrdiff_t>(pos),
                  data.begin() + static_cast<std::ptrdiff_t>(pos + len));
        pos += len;
        return out;
    }
    std::string str() {
        const auto len = u32();
        need(len <= kMissionMaxString, "MNMMIS01 string exceeds limit");
        need(len <= data.size() - pos, "truncated MNMMIS01 string");
        std::string out(reinterpret_cast<const char*>(data.data() + pos), len);
        pos += len;
        return out;
    }
};

void populateFromCampaign(const CampaignState& c,
                          SaveEntryMetadata& out,
                          const SaveLibraryLimits& limits) {
    out.player = clampMetadataString(c.player, limits.maxMetadataStringBytes);
    out.realm = clampMetadataString(c.realm, limits.maxMetadataStringBytes);
    out.region = clampMetadataString(c.region, limits.maxMetadataStringBytes);
    std::uint32_t completedCount = 0;
    for (const auto& realm : c.realms) {
        for (const auto& reg : realm.regions) {
            if (reg.completed) ++completedCount;
        }
    }
    if (completedCount == 0u && c.graph.has_value())
        completedCount = static_cast<std::uint32_t>(c.graph->completed.size());
    out.completedRegionCount = completedCount;
    out.difficulty = static_cast<std::int32_t>(c.difficulty);

    std::uint64_t xp = 0;
    bool foundPlayer = false;
    for (const auto& w : c.wizards) {
        if (w.id == c.player) {
            xp = w.experience;
            foundPlayer = true;
            break;
        }
    }
    if (!foundPlayer && !c.wizards.empty()) xp = c.wizards.front().experience;
    out.experience = static_cast<std::int64_t>(xp);
}

void inspectCampaignStateBytes(const Bytes& bytes,
                               SaveEntryMetadata& out,
                               const SaveLibraryLimits& limits) {
    out.format = SaveFormatKind::campaignState;
    if (bytes.size() >= 12u) out.formatVersion = readU32Le(bytes, 8u);
    const auto campaign = decodeCampaign(bytes, limits.campaignLimits);
    populateFromCampaign(campaign, out, limits);
    out.valid = true;
}

void populateRealmBattleHeaderMetadata(const Bytes& campaignBlob,
                                       SaveEntryMetadata& out,
                                       const SaveLibraryLimits& limits) {
    if (!hasPrefix(campaignBlob, kBattleMagic) || campaignBlob.size() < 24u)
        return;
    const auto labelLen = readU32Le(campaignBlob, 20u);
    if (labelLen == 0u || labelLen > 256u || 24u + labelLen > campaignBlob.size())
        return;
    const std::string label(reinterpret_cast<const char*>(campaignBlob.data() + 24u), labelLen);
    out.scenarioId = clampMetadataString(label, limits.maxMetadataStringBytes);
    const auto slash = label.find('/');
    if (slash != std::string::npos && slash > 0u) {
        out.realm = clampMetadataString(label.substr(0u, slash), limits.maxMetadataStringBytes);
        const std::string rest = label.substr(slash + 1u);
        if (rest.rfind("REGION", 0u) == 0u && rest.size() > 6u) {
            out.region = clampMetadataString("Region " + rest.substr(6u),
                                             limits.maxMetadataStringBytes);
        }
    }
}

void inspectWorldSnapshotBytes(const Bytes& bytes,
                               SaveEntryMetadata& out,
                               const SaveLibraryLimits& limits) {
    out.format = SaveFormatKind::worldSnapshot;
    if (bytes.size() >= 12u) out.formatVersion = readU32Le(bytes, 8u);

    auto worldLimits = limits.worldLimits;
    if (worldLimits.bytes < limits.maxFileBytes)
        worldLimits.bytes = std::min(limits.maxFileBytes, std::size_t{16u * 1024u * 1024u});

    const auto state = decodeSnapshot(bytes, worldLimits);
    out.tick = state.tick;
    std::uint32_t activeEntities = 0;
    for (const auto& slot : state.slots) {
        if (slot.entity.has_value()) ++activeEntities;
    }
    out.actorCount = activeEntities;
    if (!state.map.empty())
        out.scenarioId = clampMetadataString(state.map, limits.maxMetadataStringBytes);

    if (hasPrefix(state.campaign, kCampaignMagic)) {
        out.format = SaveFormatKind::campaignCheckpoint;
        const auto campaign = decodeCampaign(state.campaign, limits.campaignLimits);
        populateFromCampaign(campaign, out, limits);
    } else if (hasPrefix(state.campaign, kBattleMagic)) {
        out.format = SaveFormatKind::realmBattleSnapshot;
        populateRealmBattleHeaderMetadata(state.campaign, out, limits);
    } else if (hasPrefix(state.campaign, kSkirmishMagic)) {
        out.format = SaveFormatKind::skirmishSnapshot;
    } else if (hasPrefix(state.campaign, kWizardMagic)) {
        out.format = SaveFormatKind::wizardEncounterSnapshot;
    }
    out.valid = true;
}

void inspectMissionCheckpointBytes(const Bytes& bytes,
                                   SaveEntryMetadata& out,
                                   const SaveLibraryLimits& limits) {
    out.format = SaveFormatKind::missionCheckpoint;
    MisReader r{bytes};
    for (auto b : kMissionMagic)
        r.need(r.u8() == b, "invalid MNMMIS01 mission checkpoint signature");
    const auto version = r.u32();
    out.formatVersion = version;
    r.need(version == kMissionVersionV1 || version == kMissionVersionV2,
           "unsupported MNMMIS01 mission checkpoint version");

    Limits worldLimits = limits.worldLimits;
    worldLimits.bytes = std::max(worldLimits.bytes, std::size_t{16u * 1024u * 1024u});
    const auto simState = decodeSnapshot(r.blob(), worldLimits);
    const auto runnerBlob = r.blob();
    (void)decodeScenarioRunnerSnapshot(runnerBlob);

    const auto playerName = r.str();
    (void)r.str(); // playerArmy
    const auto rivalName = r.str();
    (void)r.str(); // rivalArmy
    (void)r.flag(); // startEnemyWizardDormant
    (void)r.flag(); // pauseSimulationOnDialogue
    (void)r.i32(); (void)r.i32(); (void)r.i32(); (void)r.i32(); // coordTransform
    const auto regCount = r.u32();
    r.need(regCount <= kMissionMaxList, "MNMMIS01 completedRegions count exceeds limit");
    for (std::uint32_t i = 0; i < regCount; ++i) (void)r.i32();

    const auto actorCount = r.u32();
    r.need(actorCount <= kMissionMaxList, "MNMMIS01 actors count exceeds limit");
    for (std::uint32_t i = 0; i < actorCount; ++i) {
        (void)r.str(); // name
        (void)r.str(); // army
        (void)r.u32(); // slot
        (void)r.u32(); // generation
        const auto owner = r.i32();
        r.need(owner >= 0 && owner < 8, "MNMMIS01 actor owner out of range");
        (void)r.i32(); // speciesId
        (void)r.flag(); (void)r.flag(); (void)r.flag(); (void)r.flag(); (void)r.flag();
        const auto artCount = r.u32();
        r.need(artCount <= 64u, "MNMMIS01 actor artefact count exceeds limit");
        for (std::uint32_t j = 0; j < artCount; ++j) (void)r.i32();
        for (int k = 0; k < 6; ++k) (void)r.i32(); // script & arena positions
    }

    const auto armyCount = r.u32();
    r.need(armyCount <= 64u, "MNMMIS01 armyOwners count exceeds limit");
    for (std::uint32_t i = 0; i < armyCount; ++i) {
        (void)r.str();
        const auto owner = r.i32();
        r.need(owner >= 0 && owner < 8, "MNMMIS01 army owner out of range");
    }

    const auto portalCount = r.u32();
    r.need(portalCount <= kMissionMaxList, "MNMMIS01 portals count exceeds limit");
    for (std::uint32_t i = 0; i < portalCount; ++i) {
        (void)r.u32(); // eventId
        (void)r.str(); // locationName
        for (int k = 0; k < 6; ++k) (void)r.i32();
        if (r.flag()) (void)r.i32(); // countdown
        (void)r.flag(); // open
    }

    const auto dlgCount = r.u32();
    r.need(dlgCount <= kMissionMaxList, "MNMMIS01 dialogues count exceeds limit");
    for (std::uint32_t i = 0; i < dlgCount; ++i) {
        (void)r.u32(); // eventId
        (void)r.u64(); // tick
        (void)r.str(); (void)r.str(); (void)r.str(); (void)r.str();
        (void)r.flag();
    }

    const auto itemCount = r.u32();
    r.need(itemCount <= kMissionMaxList, "MNMMIS01 gainedItems count exceeds limit");
    for (std::uint32_t i = 0; i < itemCount; ++i) (void)r.i32();

    const auto ingCount = r.u32();
    r.need(ingCount <= 64u, "MNMMIS01 awardedIngredients count exceeds limit");
    for (std::uint32_t i = 0; i < ingCount; ++i) (void)r.u32();

    const auto totalExperience = r.i64();
    const auto outcomeRaw = r.u32();
    r.need(outcomeRaw <= 2u, "invalid MNMMIS01 mission outcome");
    for (int k = 0; k < 9; ++k) (void)r.u32(); // stats
    std::uint32_t doorCount = 0u;
    if (version >= kMissionVersionV2) {
        (void)r.u32(); // doorsTriggered
        const auto doorsBlob = r.blob();
        if (!doorsBlob.empty()) {
            const auto doorSystem = decodeDoorSystemState(doorsBlob);
            doorCount = static_cast<std::uint32_t>(doorSystem.doors().size());
        }
    }
    r.need(r.pos == bytes.size(), "unexpected trailing bytes in MNMMIS01 mission checkpoint");

    out.player = clampMetadataString(playerName, limits.maxMetadataStringBytes);
    out.rival = clampMetadataString(rivalName, limits.maxMetadataStringBytes);
    populateRealmBattleHeaderMetadata(simState.campaign, out, limits);
    out.completedRegionCount = regCount;
    out.actorCount = actorCount;
    out.doorCount = doorCount;
    out.tick = simState.tick;
    out.experience = totalExperience;
    out.outcome = outcomeRaw;
    out.valid = true;
}

void inspectBattleReplayBytes(const Bytes& bytes,
                              SaveEntryMetadata& out,
                              const SaveLibraryLimits& limits) {
    out.format = SaveFormatKind::battleReplay;
    const auto replay = decodeBattleReplay(bytes, limits.replayLimits);
    out.formatVersion = replay.header.formatVersion;
    out.scenarioId = clampMetadataString(replay.header.scenarioId, limits.maxMetadataStringBytes);
    out.mode = clampMetadataString(replay.header.mode, limits.maxMetadataStringBytes);
    out.recordedUtc = clampMetadataString(replay.header.recordedUtc, limits.maxMetadataStringBytes);
    out.playerCount = replay.header.playerCount;
    out.tick = replay.footer.finalTick;
    out.outcome = static_cast<std::uint32_t>(replay.footer.outcome);
    out.inputCount = static_cast<std::uint32_t>(replay.inputs.size());
    out.checkpointCount = static_cast<std::uint32_t>(replay.checkpoints.size());
    out.valid = true;
}

void inspectDoorCheckpointBytes(const Bytes& bytes,
                                SaveEntryMetadata& out) {
    out.format = SaveFormatKind::doorCheckpoint;
    if (bytes.size() >= 12u) out.formatVersion = readU32Le(bytes, 8u);
    const auto system = decodeDoorSystemState(bytes);
    out.tick = system.tick();
    out.doorCount = static_cast<std::uint32_t>(system.doors().size());
    out.valid = true;
}

void inspectLegacySavBytes(const Bytes& bytes, SaveEntryMetadata& out) {
    out.format = SaveFormatKind::legacyOriginalSave;
    out.isLegacyImportCandidate = true;
    if (bytes.size() < 8u) {
        out.errorDetail = "truncated legacy SAV header";
        return;
    }
    const auto version = readU32Le(bytes, 4u);
    out.formatVersion = version;
    if (version != kLegacySavVersion) {
        out.errorDetail = "unsupported legacy SAV version (expected 20)";
        return;
    }
    if (bytes.size() < kLegacySavMinBytes) {
        out.errorDetail = "truncated legacy SAV payload";
        return;
    }
    out.valid = true;
}

struct ReadRegularResult {
    bool ok = false;
    std::string error;
    Bytes bytes;
    std::uint64_t sizeBytes = 0;
    std::int64_t modifiedEpochSeconds = 0;
};

ReadRegularResult readRegularFd(int fd, std::size_t maxBytes) {
    ReadRegularResult res;
    struct stat st{};
    if (::fstat(fd, &st) != 0) {
        res.error = std::string("stat save file: ") + std::strerror(errno);
        return res;
    }
    if (!S_ISREG(st.st_mode)) {
        res.error = "save path is not a regular file";
        return res;
    }
    res.modifiedEpochSeconds = static_cast<std::int64_t>(st.st_mtime);
    if (st.st_size < 0) {
        res.error = "save file has negative size";
        return res;
    }
    res.sizeBytes = static_cast<std::uint64_t>(st.st_size);
    if (res.sizeBytes > maxBytes) {
        res.error = "save file exceeds maximum allowed byte limit";
        return res;
    }

    res.bytes.reserve(static_cast<std::size_t>(res.sizeBytes));
    std::array<std::uint8_t, 16384> chunk{};
    for (;;) {
        const auto n = ::read(fd, chunk.data(), chunk.size());
        if (n < 0) {
            if (errno == EINTR) continue;
            res.error = std::string("read save file: ") + std::strerror(errno);
            return res;
        }
        if (n == 0) break;
        const auto count = static_cast<std::size_t>(n);
        if (count > maxBytes - res.bytes.size()) {
            res.error = "save file grew beyond maximum allowed byte limit";
            return res;
        }
        res.bytes.insert(res.bytes.end(), chunk.begin(),
                         chunk.begin() + static_cast<std::ptrdiff_t>(count));
    }
    res.sizeBytes = res.bytes.size();
    res.ok = true;
    return res;
}

ReadRegularResult readRegularPathNoFollow(const std::filesystem::path& path,
                                          std::size_t maxBytes) {
    ReadRegularResult res;
    if (path.empty()) {
        res.error = "save path is empty";
        return res;
    }
    if (path.native().find('\0') != std::string::npos) {
        res.error = "save path contains NUL byte";
        return res;
    }
    struct stat lst{};
    if (::lstat(path.c_str(), &lst) != 0) {
        res.error = std::string("stat save file: ") + std::strerror(errno);
        return res;
    }
    if (S_ISLNK(lst.st_mode)) {
        res.error = "refusing to read symlinked save file";
        return res;
    }
    if (!S_ISREG(lst.st_mode)) {
        res.error = "save path is not a regular file";
        return res;
    }

    FdGuard fd(::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
    if (fd.fd < 0) {
        if (errno == ELOOP) {
            res.error = "refusing to read symlinked save file";
        } else {
            res.error = std::string("open save file: ") + std::strerror(errno);
        }
        return res;
    }
    return readRegularFd(fd.fd, maxBytes);
}

bool formatMatchesFilter(SaveFormatKind format,
                         const std::vector<SaveFormatKind>& filter) {
    if (filter.empty()) return true;
    return std::find(filter.begin(), filter.end(), format) != filter.end();
}

void sortEntries(std::vector<SaveEntryMetadata>& entries, SaveSortOrder order) {
    std::stable_sort(entries.begin(), entries.end(),
                     [order](const SaveEntryMetadata& a, const SaveEntryMetadata& b) {
                         switch (order) {
                         case SaveSortOrder::modifiedDescending:
                             if (a.modifiedEpochSeconds != b.modifiedEpochSeconds)
                                 return a.modifiedEpochSeconds > b.modifiedEpochSeconds;
                             return a.filename < b.filename;
                         case SaveSortOrder::modifiedAscending:
                             if (a.modifiedEpochSeconds != b.modifiedEpochSeconds)
                                 return a.modifiedEpochSeconds < b.modifiedEpochSeconds;
                             return a.filename < b.filename;
                         case SaveSortOrder::filenameAscending:
                             return a.filename < b.filename;
                         case SaveSortOrder::filenameDescending:
                             return a.filename > b.filename;
                         case SaveSortOrder::formatThenModifiedDescending:
                             if (a.format != b.format)
                                 return static_cast<std::uint8_t>(a.format) <
                                        static_cast<std::uint8_t>(b.format);
                             if (a.modifiedEpochSeconds != b.modifiedEpochSeconds)
                                 return a.modifiedEpochSeconds > b.modifiedEpochSeconds;
                             return a.filename < b.filename;
                         }
                         return a.filename < b.filename;
                     });
}

int openDirectoryNoFollow(const std::filesystem::path& dir, const char* action) {
    checkNoNul(dir, "save directory");
    if (dir.empty()) throw std::invalid_argument("save directory is empty");
    const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        const int err = errno;
        if (err == ELOOP)
            throw std::invalid_argument("refusing symlinked save directory");
        throw errnoError(action, err);
    }
    return fd;
}

} // namespace

std::string_view saveFormatName(SaveFormatKind format) {
    switch (format) {
    case SaveFormatKind::unknown: return "unknown";
    case SaveFormatKind::campaignState: return "campaign-state";
    case SaveFormatKind::campaignCheckpoint: return "campaign-checkpoint";
    case SaveFormatKind::realmBattleSnapshot: return "realm-battle-snapshot";
    case SaveFormatKind::skirmishSnapshot: return "skirmish-snapshot";
    case SaveFormatKind::wizardEncounterSnapshot: return "wizard-encounter-snapshot";
    case SaveFormatKind::worldSnapshot: return "world-snapshot";
    case SaveFormatKind::missionCheckpoint: return "mission-checkpoint";
    case SaveFormatKind::battleReplay: return "battle-replay";
    case SaveFormatKind::doorCheckpoint: return "door-checkpoint";
    case SaveFormatKind::legacyOriginalSave: return "legacy-original-save";
    }
    return "unknown";
}

std::string_view saveFormatExtension(SaveFormatKind format) {
    switch (format) {
    case SaveFormatKind::unknown: return ".bin";
    case SaveFormatKind::campaignState: return ".mnmcamp";
    case SaveFormatKind::campaignCheckpoint: return ".mnmchk";
    case SaveFormatKind::realmBattleSnapshot: return ".mnmbat";
    case SaveFormatKind::skirmishSnapshot: return ".mnmmap";
    case SaveFormatKind::wizardEncounterSnapshot: return ".mnmwiz";
    case SaveFormatKind::worldSnapshot: return ".mnmwld";
    case SaveFormatKind::missionCheckpoint: return ".mnmmis";
    case SaveFormatKind::battleReplay: return ".mnmrep";
    case SaveFormatKind::doorCheckpoint: return ".mnmdr";
    case SaveFormatKind::legacyOriginalSave: return ".sav";
    }
    return ".bin";
}

std::uint64_t fnv1a64(const Bytes& bytes) {
    std::uint64_t h = 14695981039346656037ull;
    for (std::uint8_t b : bytes) {
        h ^= static_cast<std::uint64_t>(b);
        h *= 1099511628211ull;
    }
    return h;
}

SaveFormatKind sniffSaveFormat(const Bytes& bytes) {
    if (hasPrefix(bytes, kCampaignMagic)) return SaveFormatKind::campaignState;
    if (hasPrefix(bytes, kWorldMagic)) return SaveFormatKind::worldSnapshot;
    if (hasPrefix(bytes, kMissionMagic)) return SaveFormatKind::missionCheckpoint;
    if (hasPrefix(bytes, kReplayMagic)) return SaveFormatKind::battleReplay;
    if (hasPrefix(bytes, kDoorMagic)) return SaveFormatKind::doorCheckpoint;
    if (hasPrefix(bytes, kLegacySavMagic)) return SaveFormatKind::legacyOriginalSave;
    return SaveFormatKind::unknown;
}

SaveEntryMetadata inspectSaveBytes(const Bytes& bytes,
                                   std::string_view filenameHint,
                                   const SaveLibraryLimits& limits) {
    SaveEntryMetadata out;
    out.filename = std::string(filenameHint);
    out.sizeBytes = bytes.size();
    out.digestFnv1a64 = fnv1a64(bytes);

    if (bytes.size() > limits.maxFileBytes) {
        out.errorDetail = "save payload exceeds maximum allowed byte limit";
        return out;
    }
    if (bytes.empty()) {
        out.errorDetail = "empty save payload";
        return out;
    }

    const auto sniffed = sniffSaveFormat(bytes);
    out.format = sniffed;

    try {
        switch (sniffed) {
        case SaveFormatKind::campaignState:
            inspectCampaignStateBytes(bytes, out, limits);
            break;
        case SaveFormatKind::worldSnapshot:
            inspectWorldSnapshotBytes(bytes, out, limits);
            break;
        case SaveFormatKind::missionCheckpoint:
            inspectMissionCheckpointBytes(bytes, out, limits);
            break;
        case SaveFormatKind::battleReplay:
            inspectBattleReplayBytes(bytes, out, limits);
            break;
        case SaveFormatKind::doorCheckpoint:
            inspectDoorCheckpointBytes(bytes, out);
            break;
        case SaveFormatKind::legacyOriginalSave:
            inspectLegacySavBytes(bytes, out);
            break;
        case SaveFormatKind::campaignCheckpoint:
        case SaveFormatKind::realmBattleSnapshot:
        case SaveFormatKind::skirmishSnapshot:
        case SaveFormatKind::wizardEncounterSnapshot:
        case SaveFormatKind::unknown:
            out.errorDetail = "unrecognized save format signature";
            break;
        }
    } catch (const std::exception& ex) {
        out.valid = false;
        out.errorDetail = clampMetadataString(ex.what(), limits.maxMetadataStringBytes);
    }
    return out;
}

SaveEntryMetadata inspectSaveFile(const std::filesystem::path& path,
                                  const SaveLibraryLimits& limits) {
    SaveEntryMetadata out;
    out.path = path;
    out.filename = path.filename().string();

    const auto readRes = readRegularPathNoFollow(path, limits.maxFileBytes);
    out.sizeBytes = readRes.sizeBytes;
    out.modifiedEpochSeconds = readRes.modifiedEpochSeconds;
    if (!readRes.ok) {
        out.valid = false;
        out.errorDetail = clampMetadataString(readRes.error, limits.maxMetadataStringBytes);
        return out;
    }

    out = inspectSaveBytes(readRes.bytes, out.filename, limits);
    out.path = path;
    out.modifiedEpochSeconds = readRes.modifiedEpochSeconds;
    return out;
}

SaveLibraryIndex scanSaveDirectory(const std::filesystem::path& directory,
                                   const SaveScanOptions& options,
                                   const SaveLibraryLimits& limits) {
    SaveLibraryIndex index;
    index.directory = directory;

    const int rawDirFd = openDirectoryNoFollow(directory, "open save directory");
    DirGuard dir(::fdopendir(rawDirFd));
    if (dir.dir == nullptr) {
        const int err = errno;
        ::close(rawDirFd);
        throw errnoError("enumerate save directory", err);
    }
    const int dirFd = ::dirfd(dir.dir);

    std::vector<std::string> candidateNames;
    errno = 0;
    while (struct dirent* ent = ::readdir(dir.dir)) {
        const std::string_view name(ent->d_name);
        if (name == "." || name == "..") continue;
        candidateNames.emplace_back(name);
        errno = 0;
    }
    if (errno != 0) throw errnoError("read save directory", errno);

    // Sort directory names before enforcing maxFilesPerScan so truncation is deterministic.
    std::sort(candidateNames.begin(), candidateNames.end());

    for (const auto& name : candidateNames) {
        struct stat st{};
        if (::fstatat(dirFd, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
            ++index.skippedHiddenOrNonRegularCount;
            continue;
        }
        if (S_ISLNK(st.st_mode)) {
            ++index.skippedSymlinkCount;
            continue;
        }
        if (!S_ISREG(st.st_mode)) {
            ++index.skippedHiddenOrNonRegularCount;
            continue;
        }
        if (!options.includeHiddenFiles && !name.empty() && name[0] == '.') {
            ++index.skippedHiddenOrNonRegularCount;
            continue;
        }
        if (index.scannedFileCount >= limits.maxFilesPerScan) {
            index.truncatedByFileLimit = true;
            break;
        }
        ++index.scannedFileCount;

        SaveEntryMetadata meta;
        meta.path = directory / name;
        meta.filename = name;
        meta.modifiedEpochSeconds = static_cast<std::int64_t>(st.st_mtime);

        FdGuard fd(::openat(dirFd, name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (fd.fd < 0) {
            meta.valid = false;
            meta.errorDetail = std::string("open save file: ") + std::strerror(errno);
        } else {
            const auto readRes = readRegularFd(fd.fd, limits.maxFileBytes);
            if (!readRes.ok) {
                meta.valid = false;
                meta.sizeBytes = readRes.sizeBytes;
                meta.modifiedEpochSeconds = readRes.modifiedEpochSeconds;
                meta.errorDetail = clampMetadataString(readRes.error, limits.maxMetadataStringBytes);
            } else {
                meta = inspectSaveBytes(readRes.bytes, name, limits);
                meta.path = directory / name;
                meta.modifiedEpochSeconds = readRes.modifiedEpochSeconds;
            }
        }

        if (options.validOnly && !meta.valid) continue;
        if (!options.includeUnknownFiles && meta.format == SaveFormatKind::unknown) continue;
        if (!formatMatchesFilter(meta.format, options.formatFilter)) continue;
        index.entries.push_back(std::move(meta));
    }

    sortEntries(index.entries, options.sortOrder);
    return index;
}

bool isValidSaveFilename(std::string_view filename, std::size_t maxFilenameBytes) {
    if (filename.empty() || filename.size() > maxFilenameBytes) return false;
    if (filename == "." || filename == "..") return false;
    if (filename.front() == '.') return false;
    for (unsigned char ch : filename) {
        if (ch == '/' || ch == '\\' || ch == '\0') return false;
        if (ch < 0x20u || ch == 0x7fu) return false;
    }
    return true;
}

void validateSaveFilename(std::string_view filename, std::size_t maxFilenameBytes) {
    if (!isValidSaveFilename(filename, maxFilenameBytes))
        throw std::invalid_argument("invalid save filename");
}

CommitResult atomicWriteSaveBytes(const std::filesystem::path& path,
                                  const Bytes& bytes,
                                  bool overwrite,
                                  const SaveLibraryLimits& limits) {
    checkNoNul(path, "save path");
    if (bytes.size() > limits.maxFileBytes)
        throw std::invalid_argument("save payload exceeds maximum allowed byte limit");

    const auto filename = path.filename().string();
    validateSaveFilename(filename, limits.maxFilenameBytes);

    auto parent = path.parent_path();
    if (parent.empty()) parent = ".";
    FdGuard dirFd(openDirectoryNoFollow(parent, "open save directory"));

    struct stat existing{};
    if (::fstatat(dirFd.fd, filename.c_str(), &existing, AT_SYMLINK_NOFOLLOW) == 0) {
        if (S_ISLNK(existing.st_mode))
            throw std::invalid_argument("refusing to overwrite symlinked save target");
        if (!S_ISREG(existing.st_mode))
            throw std::invalid_argument("save destination exists and is not a regular file");
        if (!overwrite)
            throw std::runtime_error("publish new save file: destination already exists");
    } else if (errno != ENOENT) {
        throw errnoError("stat save destination", errno);
    }

    const auto pattern = (parent / ".mnmsave.XXXXXX").string();
    std::vector<char> mutablePattern(pattern.begin(), pattern.end());
    mutablePattern.push_back('\0');

    TempFileGuard temp;
    temp.fd = ::mkstemp(mutablePattern.data());
    if (temp.fd < 0) throw errnoError("create save temporary", errno);
    temp.path = mutablePattern.data();

    std::size_t written = 0;
    while (written < bytes.size()) {
        const auto n = ::write(temp.fd, bytes.data() + written, bytes.size() - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            throw errnoError("write save temporary", errno);
        }
        if (n == 0) throw std::runtime_error("short write on save temporary");
        written += static_cast<std::size_t>(n);
    }

    if (::fsync(temp.fd) != 0) throw errnoError("sync save temporary", errno);
    const int fdToClose = temp.fd;
    temp.fd = -1;
    if (::close(fdToClose) != 0) throw errnoError("close save temporary", errno);

    const auto tempBasename = std::filesystem::path(temp.path).filename().string();
    if (overwrite) {
        if (::renameat(dirFd.fd, tempBasename.c_str(), dirFd.fd, filename.c_str()) != 0)
            throw errnoError("publish save file", errno);
        temp.path.clear();
    } else {
        // linkat fails atomically with EEXIST if another writer published concurrently.
        if (::linkat(dirFd.fd, tempBasename.c_str(), dirFd.fd, filename.c_str(), 0) != 0)
            throw errnoError("publish new save file", errno);
        if (::unlinkat(dirFd.fd, tempBasename.c_str(), 0) != 0) {
            temp.path.clear();
            return {false, "save published; temporary cleanup failed"};
        }
        temp.path.clear();
    }

    if (::fsync(dirFd.fd) != 0)
        return {false, "save published; directory sync failed"};
    return {};
}

CommitResult renameSaveEntry(const std::filesystem::path& directory,
                             std::string_view oldFilename,
                             std::string_view newFilename,
                             bool overwrite,
                             const SaveLibraryLimits& limits) {
    validateSaveFilename(oldFilename, limits.maxFilenameBytes);
    validateSaveFilename(newFilename, limits.maxFilenameBytes);

    FdGuard dirFd(openDirectoryNoFollow(directory, "open save directory"));
    const std::string oldStr(oldFilename);
    const std::string newStr(newFilename);

    struct stat srcStat{};
    if (::fstatat(dirFd.fd, oldStr.c_str(), &srcStat, AT_SYMLINK_NOFOLLOW) != 0)
        throw errnoError("stat source save", errno);
    if (S_ISLNK(srcStat.st_mode))
        throw std::invalid_argument("refusing to rename symlinked save entry");
    if (!S_ISREG(srcStat.st_mode))
        throw std::invalid_argument("source save entry is not a regular file");

    if (oldStr == newStr) return {};

    struct stat dstStat{};
    if (::fstatat(dirFd.fd, newStr.c_str(), &dstStat, AT_SYMLINK_NOFOLLOW) == 0) {
        if (S_ISLNK(dstStat.st_mode))
            throw std::invalid_argument("refusing to overwrite symlinked destination");
        if (!S_ISREG(dstStat.st_mode))
            throw std::invalid_argument("destination entry is not a regular file");
        if (!overwrite)
            throw std::runtime_error("rename save entry: destination already exists");
    } else if (errno != ENOENT) {
        throw errnoError("stat destination save", errno);
    }

    if (overwrite) {
        if (::renameat(dirFd.fd, oldStr.c_str(), dirFd.fd, newStr.c_str()) != 0)
            throw errnoError("rename save entry", errno);
    } else {
        if (::linkat(dirFd.fd, oldStr.c_str(), dirFd.fd, newStr.c_str(), 0) != 0)
            throw errnoError("rename save entry", errno);
        if (::unlinkat(dirFd.fd, oldStr.c_str(), 0) != 0)
            return {false, "save renamed; old link cleanup failed"};
    }

    if (::fsync(dirFd.fd) != 0)
        return {false, "save renamed; directory sync failed"};
    return {};
}

CommitResult deleteSaveEntry(const std::filesystem::path& directory,
                             std::string_view filename,
                             const SaveLibraryLimits& limits) {
    validateSaveFilename(filename, limits.maxFilenameBytes);
    FdGuard dirFd(openDirectoryNoFollow(directory, "open save directory"));
    const std::string nameStr(filename);

    struct stat st{};
    if (::fstatat(dirFd.fd, nameStr.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0)
        throw errnoError("stat save entry", errno);
    if (S_ISLNK(st.st_mode))
        throw std::invalid_argument("refusing to delete symlinked save entry");
    if (!S_ISREG(st.st_mode))
        throw std::invalid_argument("refusing to delete non-regular save entry");

    if (::unlinkat(dirFd.fd, nameStr.c_str(), 0) != 0)
        throw errnoError("delete save entry", errno);
    if (::fsync(dirFd.fd) != 0)
        return {false, "save deleted; directory sync failed"};
    return {};
}

CommitResult exportSaveEntry(const std::filesystem::path& sourcePath,
                             const std::filesystem::path& destPath,
                             bool overwrite,
                             const SaveLibraryLimits& limits) {
    checkNoNul(sourcePath, "source save path");
    checkNoNul(destPath, "destination save path");
    const auto readRes = readRegularPathNoFollow(sourcePath, limits.maxFileBytes);
    if (!readRes.ok) throw std::runtime_error(readRes.error);
    return atomicWriteSaveBytes(destPath, readRes.bytes, overwrite, limits);
}

} // namespace mnm::game
