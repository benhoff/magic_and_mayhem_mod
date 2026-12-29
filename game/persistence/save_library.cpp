#include "save_library.hpp"
#include "mission_checkpoint_format.hpp"
#include "../simulation/doors_gates.hpp"
#include "../simulation/scenario_actions.hpp"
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
constexpr std::array<std::uint8_t, 8> kMissionMagic = kMissionCheckpointMagic;
constexpr std::array<std::uint8_t, 8> kReplayMagic{{'M', 'N', 'M', 'R', 'E', 'P', '0', '1'}};
constexpr std::array<std::uint8_t, 8> kDoorMagic{{'M', 'N', 'M', 'D', 'R', '0', '1', 0}};
constexpr std::array<std::uint8_t, 4> kLegacySavMagic{{'S', 'A', 'V', 0}};

constexpr std::uint32_t kMissionVersionV2 = kMissionCheckpointV2;
constexpr std::uint32_t kMissionVersionV3 = kMissionCheckpointV3;
constexpr std::uint32_t kMissionVersionV4 = kMissionCheckpointV4;
constexpr std::uint32_t kMissionVersionV5 = kMissionCheckpointV5;
constexpr std::uint32_t kMissionVersionV6 = kMissionCheckpointV6;
constexpr std::uint32_t kMissionVersionV7 = kMissionCheckpointV7;
constexpr std::uint32_t kMissionVersionV8 = kMissionCheckpointV8;
constexpr std::uint32_t kMissionVersionV9 = kMissionCheckpointV9;
constexpr std::uint32_t kMissionVersionV10 = kMissionCheckpointV10;
constexpr std::uint32_t kMissionVersionV11 = kMissionCheckpointV11;
constexpr std::uint32_t kMissionVersionV12 = kMissionCheckpointV12;
constexpr std::uint32_t kMissionVersionV13 = kMissionCheckpointV13;
constexpr std::uint32_t kMissionVersionV14 = kMissionCheckpointV14;
constexpr std::uint32_t kMissionVersionV15 = kMissionCheckpointV15;
constexpr std::uint32_t kMissionVersionV16 = kMissionCheckpointV16;
static_assert(kMissionCheckpointCurrentVersion == kMissionVersionV16,
              "Update inspectMissionCheckpointBytes() when bumping kMissionCheckpointCurrentVersion");
constexpr std::uint32_t kMissionMaxString = kMissionCheckpointMaxString;
constexpr std::uint32_t kMissionMaxList = kMissionCheckpointMaxList;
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
    r.need(version >= kMissionCheckpointMinVersion && version <= kMissionCheckpointCurrentVersion,
           "unsupported MNMMIS01 mission checkpoint version");

    Limits worldLimits = limits.worldLimits;
    worldLimits.bytes = std::max(worldLimits.bytes, std::size_t{16u * 1024u * 1024u});
    const auto simState = decodeSnapshot(r.blob(), worldLimits);
    const auto runnerBlob = r.blob();
    const auto runnerSnap = decodeScenarioRunnerSnapshot(runnerBlob);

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
    std::uint32_t piCount = 0u;
    if (version >= kMissionVersionV3) {
        piCount = r.u32();
        r.need(piCount <= kMissionMaxList, "MNMMIS01 pendingInteractions count exceeds limit");
        for (std::uint32_t i = 0; i < piCount; ++i) {
            (void)r.str(); // actorName
            (void)r.str(); // targetActorName
            const auto kindRaw = r.u8();
            r.need(kindRaw <= 3u, "invalid MNMMIS01 interaction action kind");
            (void)r.i32(); // artefactId
            (void)r.u32(); // worldObjectId
            (void)r.i32(); (void)r.i32(); (void)r.i32(); // destination
            (void)r.flag(); // hasDestination
            (void)r.i32(); // arrivalRange
            (void)r.i32(); // remainingTicks
            (void)r.i32(); // ticksElapsed
        }
    }
    if (version >= kMissionVersionV4) {
        (void)r.flag(); // suppressDialogues
        const auto pe32ArmyCount = r.u32();
        r.need(pe32ArmyCount <= 64u, "MNMMIS01 pe32ArmyIndices count exceeds limit");
        for (std::uint32_t i = 0; i < pe32ArmyCount; ++i) {
            (void)r.str();
            (void)r.i32();
        }
        const auto usedCount = r.u32();
        r.need(usedCount <= kMissionMaxList, "MNMMIS01 usedArtefacts count exceeds limit");
        for (std::uint32_t i = 0; i < usedCount; ++i) (void)r.i32();
        const auto pickedCount = r.u32();
        r.need(pickedCount <= kMissionMaxList, "MNMMIS01 pickedUpArtefacts count exceeds limit");
        for (std::uint32_t i = 0; i < pickedCount; ++i) (void)r.i32();
        (void)r.str(); // defeatReason
        (void)r.str(); // selectedActorLower
        const auto ifaceCount = r.u32();
        r.need(ifaceCount <= kMissionMaxList,
               "MNMMIS01 observedInterfaceCommands count exceeds limit");
        for (std::uint32_t i = 0; i < ifaceCount; ++i) (void)r.str();
        const auto tutCount = r.u32();
        r.need(tutCount <= kMissionMaxList,
               "MNMMIS01 observedTutorialCommands count exceeds limit");
        for (std::uint32_t i = 0; i < tutCount; ++i) (void)r.str();
        if (r.flag()) (void)r.i32(); // selectedTutorialSpell
        if (r.flag()) (void)r.i32(); // selectedCreatureType
    }
    if (version >= kMissionVersionV5) {
        const auto keyCount = r.u32();
        r.need(keyCount <= 64u, "MNMMIS01 keyUsesRemaining count exceeds limit");
        for (std::uint32_t i = 0; i < keyCount; ++i) {
            (void)r.i32(); // keyId
            (void)r.i32(); // usesLeft
        }
        if (r.flag()) (void)r.i32(); // highlightedTutorialSpell
    }
    if (version >= kMissionVersionV6) {
        (void)r.flag(); // multiplayer
        (void)r.flag(); // strictPe32PortalScatter
        (void)r.flag(); // strictPe32BossDeathPortal
        for (std::uint32_t i = 0; i < portalCount; ++i) {
            (void)r.str(); // exitCharacter
            if (r.flag()) (void)r.i32(); // exitDelayTicks
            (void)r.flag(); // entryStarted
            (void)r.flag(); // forcedAirbornePortal
            (void)r.u32(); // entryElapsedTicks
            if (r.flag()) (void)r.u32(); // exitingSlot
            (void)r.u32(); // openedTick
            (void)r.u32(); // effectType
        }
        for (std::uint32_t i = 0; i < dlgCount; ++i) {
            if (r.flag()) (void)r.i32(); // scrollType
            (void)r.flag(); // illuminate
            (void)r.flag(); // dontScrollBack
            (void)r.flag(); // disembodied
            (void)r.str(); // sound
            (void)r.str(); // locationName
            if (r.flag()) {
                (void)r.i32();
                (void)r.i32();
                (void)r.i32();
            }
            (void)r.flag(); // hermesAtCharacter
            (void)r.flag(); // hermesWait
            (void)r.flag(); // interrupt
            (void)r.str(); // speechArtefact
            (void)r.str(); // tutorialCommand
            if (r.flag()) (void)r.i32(); // tutorialSpell
            if (r.flag()) (void)r.i32(); // tutorialSelected
        }
    }
    if (version >= kMissionVersionV7) {
        for (std::uint32_t i = 0; i < piCount; ++i)
            (void)r.u32(); // pendingInteraction.eventId
        for (std::uint32_t i = 0; i < actorCount; ++i)
            (void)r.u32(); // actor.prevHealth
    }
    if (version >= kMissionVersionV8) {
        // Exact PE32 Map+0x7dc 3D explored FOW shroud grid blob.
        const auto shroudLen = r.u32();
        r.need(shroudLen <= bytes.size() - r.pos, "truncated MNMMIS01 shroud grid blob");
        r.pos += shroudLen;
    }
    if (version >= kMissionVersionV9) {
        (void)r.u32(); // savedWorldCounter
    }
    if (version >= kMissionVersionV10) {
        const auto deadCount = r.u32();
        r.need(deadCount <= kMissionMaxList, "MNMMIS01 deadCampaignCharacters count exceeds limit");
        for (std::uint32_t i = 0; i < deadCount; ++i)
            (void)r.str();
        const auto flagCount = r.u32();
        r.need(flagCount <= kMissionMaxList, "MNMMIS01 initialCampaignFlags count exceeds limit");
        for (std::uint32_t i = 0; i < flagCount; ++i)
            (void)r.i32();
        for (std::uint32_t i = 0; i < actorCount; ++i)
            (void)r.flag(); // actor.temporary
    }
    if (version >= kMissionVersionV11) {
        const auto eventAreaCount = r.u32();
        r.need(eventAreaCount <= kMissionMaxList, "MNMMIS01 eventAreas count exceeds limit");
        for (std::uint32_t i = 0; i < eventAreaCount; ++i) {
            (void)r.str(); // name
            (void)r.i32(); // minPoint.x
            (void)r.i32(); // minPoint.y
            (void)r.i32(); // minPoint.z
            (void)r.i32(); // maxPoint.x
            (void)r.i32(); // maxPoint.y
            (void)r.i32(); // maxPoint.z
            (void)r.i32(); // sectionRotation
        }
    }
    if (version >= kMissionVersionV12) {
        (void)r.flag(); // hasOwnerMarkerColors
        for (int i = 0; i < 8; ++i)
            (void)r.u32(); // ownerMarkerColors
        const auto armyColorCount = r.u32();
        r.need(armyColorCount <= 64u, "MNMMIS01 pe32ArmyMarkerColors count exceeds limit");
        for (std::uint32_t i = 0; i < armyColorCount; ++i) {
            (void)r.str(); // army
            (void)r.u32(); // color
        }
    }
    if (version >= kMissionVersionV13) {
        const auto lsCount = r.u32();
        r.need(lsCount <= kMissionCheckpointMaxLightningSegments,
               "MNMMIS01 savedLightningSegments count exceeds limit");
        for (std::uint32_t i = 0; i < lsCount; ++i) {
            (void)r.i32(); // x0
            (void)r.i32(); // y0
            (void)r.i32(); // z0
            (void)r.i32(); // x1
            (void)r.i32(); // y1
            (void)r.i32(); // z1
            (void)r.i32(); // remainingTicks
            (void)r.i32(); // style
            (void)r.i32(); // param20
            (void)r.i32(); // param24
        }
    }
    if (version >= kMissionVersionV14) {
        const auto pfxCount = r.u32();
        r.need(pfxCount <= kMissionMaxList, "MNMMIS01 savedCreaturePrintFx count exceeds limit");
        for (std::uint32_t i = 0; i < pfxCount; ++i) {
            (void)r.u32(); // slot
            (void)r.u32(); // programId
            (void)r.u32(); // stepIndex
            (void)r.u32(); // stepTick
            (void)r.u32(); // colorLutPalette
        }
    }
    if (version >= kMissionVersionV15) {
        const auto spCount = r.u32();
        r.need(spCount <= kMissionMaxList, "MNMMIS01 savedBlastSparkles count exceeds limit");
        for (std::uint32_t i = 0; i < spCount; ++i) {
            (void)r.i32(); // cell.x
            (void)r.i32(); // cell.y
            (void)r.i32(); // cell.z
            (void)r.i32(); // fine.x
            (void)r.i32(); // fine.y
            (void)r.i32(); // fine.z
            (void)r.u32(); // delayTicks
            (void)r.u32(); // startFrame
        }
    }
    if (version >= kMissionVersionV16) {
        const auto dobBlob = r.blob();
        if (!dobBlob.empty()) {
            r.need(dobBlob.size() >= 12u, "truncated MNMMIS01 dualOwnerBrainSnapshot header");
            for (std::size_t i = 0u; i < kDualOwnerBrainSnapshotMagic.size(); ++i) {
                r.need(dobBlob[i] == kDualOwnerBrainSnapshotMagic[i],
                       "invalid MNMMIS01 dualOwnerBrainSnapshot signature");
            }
            const std::uint32_t dobVer =
                std::uint32_t(dobBlob[8]) |
                (std::uint32_t(dobBlob[9]) << 8u) |
                (std::uint32_t(dobBlob[10]) << 16u) |
                (std::uint32_t(dobBlob[11]) << 24u);
            r.need(dobVer >= 1u && dobVer <= kDualOwnerBrainSnapshotCurrentVersion,
                   "unsupported MNMMIS01 dualOwnerBrainSnapshot version");
        }
    }
    r.need(r.pos == bytes.size(), "unexpected trailing bytes in MNMMIS01 mission checkpoint");

    out.player = clampMetadataString(playerName, limits.maxMetadataStringBytes);
    out.rival = clampMetadataString(rivalName, limits.maxMetadataStringBytes);
    populateRealmBattleHeaderMetadata(simState.campaign, out, limits);
    out.completedRegionCount = regCount;
    out.difficulty = runnerSnap.config.difficulty;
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

std::string readFixedAscii(const Bytes& b, std::size_t offset, std::size_t maxLen) {
    std::string out;
    if (offset >= b.size()) return out;
    const std::size_t limit = std::min(maxLen, b.size() - offset);
    for (std::size_t i = 0; i < limit; ++i) {
        const std::uint8_t ch = b[offset + i];
        if (ch == 0u) break;
        if (ch < 32u || ch == 127u) return {};
        out.push_back(static_cast<char>(ch));
    }
    return out;
}

std::string normalizeLegacyRealmName(std::string raw) {
    std::string low = raw;
    for (char& ch : low) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    if (low == "celtic") return "Celtic";
    if (low == "greek") return "Greek";
    if (low == "medieval") return "Medieval";
    return raw;
}

std::uint32_t packedContainerChecksum(const std::uint8_t* data, std::size_t len) {
    std::uint32_t v = 0u;
    for (std::size_t p = 0u; p + 4u <= len; p += 4u) {
        std::uint32_t w = 0u;
        for (unsigned i = 0u; i < 4u; ++i)
            w |= static_cast<std::uint32_t>(data[p + i]) << (8u * i);
        if ((p / 4u) & 1u) v += w;
        else v ^= w;
    }
    return v;
}

// Self-contained No-CD 1998 packed .sav container unpacker (0x004a1c00)
// preserving the exact No-CD remainder-byte quirk (0x004a1c90..0x004a1caf).
bool tryUnpackNoCdSavContainer(const Bytes& bytes,
                               std::size_t maxDecodedBytes,
                               Bytes& decodedOut,
                               std::string* errorOut = nullptr) {
    if (bytes.size() < 20u) return false;
    Bytes clear = bytes;
    std::uint32_t seed = readU32Le(clear, 0u);
    std::array<std::uint32_t, 250> state{};
    for (std::size_t i = 250u; i-- > 0u;) {
        const std::uint64_t product = static_cast<std::uint64_t>(seed) * 0x41c64e6dull;
        const auto oldSeed = static_cast<std::uint32_t>(product);
        seed = oldSeed + 0x3039u;
        const auto high = static_cast<std::uint32_t>((product >> 32u) << 16u) +
                          0xffffu + static_cast<std::uint32_t>(seed < oldSeed);
        state[i] = (seed >> 16u) | (high & 0xffff0000u);
    }
    std::uint32_t bit = 0x80000000u;
    std::uint32_t keep = 0xffffffffu;
    for (std::size_t i = 3u; i < 224u; i += 7u) {
        state[i] = (state[i] & keep) | bit;
        bit >>= 1u;
        keep >>= 1u;
    }
    std::size_t left = 0u, right = 103u;
    auto nextRng = [&]() -> std::uint32_t {
        const std::uint32_t v = state[left] ^ state[right];
        state[left] = v;
        left = (left + 1u) % 250u;
        right = (right + 1u) % 250u;
        return v;
    };

    std::size_t p = 4u;
    for (; p + 4u <= clear.size(); p += 4u) {
        const std::uint32_t v = readU32Le(clear, p) ^ nextRng();
        for (unsigned i = 0u; i < 4u; ++i)
            clear[p + i] = static_cast<std::uint8_t>(v >> (8u * i));
    }
    const std::size_t rem = clear.size() - p;
    for (std::size_t i = 0u; i < rem; ++i) {
        clear[p] ^= static_cast<std::uint8_t>(nextRng()); // Exact No-CD quirk: esi not incremented.
    }

    const std::uint32_t decodedSize = readU32Le(clear, 4u);
    const std::uint32_t packedCsum = readU32Le(clear, 8u);
    const std::uint32_t decodedCsum = readU32Le(clear, 12u);
    const std::uint32_t mode = readU32Le(clear, 16u);
    if (mode > 2u || decodedSize < 8u || decodedSize > maxDecodedBytes) return false;

    const std::uint8_t* payload = clear.data() + 20u;
    const std::size_t payloadLen = clear.size() - 20u;
    if (packedContainerChecksum(payload, payloadLen) != packedCsum) return false;

    Bytes out;
    out.reserve(decodedSize);
    if (mode == 0u) {
        if (payloadLen < decodedSize) {
            if (errorOut) *errorOut = "truncated raw packed SAV payload";
            return false;
        }
        out.assign(payload, payload + decodedSize);
    } else if (mode == 1u) {
        std::size_t idx = 0u;
        while (out.size() < decodedSize) {
            if (idx >= payloadLen) {
                if (errorOut) *errorOut = "truncated RLE packed SAV payload";
                return false;
            }
            const std::uint8_t control = payload[idx++];
            if (control == 0u) continue;
            const std::size_t count = control < 128u ? control : (256u - control);
            if (count > decodedSize - out.size()) {
                if (errorOut) *errorOut = "RLE run exceeds decoded SAV length";
                return false;
            }
            if (control < 128u) {
                if (idx >= payloadLen) return false;
                out.insert(out.end(), count, payload[idx++]);
            } else {
                if (idx + count > payloadLen) return false;
                out.insert(out.end(), payload + idx, payload + idx + count);
                idx += count;
            }
        }
    } else {
        std::size_t bytePos = 0u;
        unsigned bitPos = 0u;
        auto getBits = [&](unsigned n, unsigned& valOut) -> bool {
            unsigned v = 0u;
            while (n--) {
                if (bytePos >= payloadLen) return false;
                v = (v << 1u) | ((payload[bytePos] >> (7u - bitPos)) & 1u);
                if (++bitPos == 8u) {
                    bitPos = 0u;
                    ++bytePos;
                }
            }
            valOut = v;
            return true;
        };
        std::array<std::uint8_t, 4096> ring{};
        std::size_t writePos = 1u;
        auto append = [&](std::uint8_t b) {
            out.push_back(b);
            ring[writePos] = b;
            writePos = (writePos + 1u) & 4095u;
        };
        while (out.size() < decodedSize) {
            unsigned flag = 0u;
            if (!getBits(1u, flag)) return false;
            if (flag) {
                unsigned ch = 0u;
                if (!getBits(8u, ch)) return false;
                append(static_cast<std::uint8_t>(ch));
            } else {
                unsigned readIdx = 0u;
                if (!getBits(12u, readIdx)) return false;
                if (readIdx == 0u) break;
                unsigned rawCount = 0u;
                if (!getBits(4u, rawCount)) return false;
                const std::size_t count = rawCount + 2u;
                if (count > decodedSize - out.size()) return false;
                for (std::size_t i = 0u; i < count; ++i)
                    append(ring[(readIdx + i) & 4095u]);
            }
        }
    }

    if (out.size() != decodedSize) {
        if (errorOut) *errorOut = "decoded packed SAV length mismatch";
        return false;
    }
    if (packedContainerChecksum(out.data(), out.size()) != decodedCsum) {
        if (errorOut) *errorOut = "decoded packed SAV checksum mismatch";
        return false;
    }
    if (!hasPrefix(out, kLegacySavMagic)) return false;
    decodedOut = std::move(out);
    return true;
}

void inspectLegacySavDecoded(const Bytes& decoded, SaveEntryMetadata& out, bool wasPacked) {
    out.format = SaveFormatKind::legacyOriginalSave;
    out.isLegacyImportCandidate = true;
    if (decoded.size() < 8u) {
        out.errorDetail = "truncated legacy SAV header";
        return;
    }
    const auto version = readU32Le(decoded, 4u);
    out.formatVersion = version;
    if (version != kLegacySavVersion) {
        out.errorDetail = "unsupported legacy SAV version (expected 20)";
        return;
    }
    if (decoded.size() < kLegacySavMinBytes) {
        out.errorDetail = "truncated legacy SAV payload";
        return;
    }
    const std::string realmShort = readFixedAscii(decoded, 0x0cu + 0x100u, 256u);
    const std::string realmCfg = readFixedAscii(decoded, 0x0cu, 256u);
    if (!realmShort.empty())
        out.realm = normalizeLegacyRealmName(realmShort);
    else if (!realmCfg.empty())
        out.realm = realmCfg;
    out.mode = wasPacked ? "packed-sav" : "unpacked-vas";
    out.valid = true;
}

void inspectLegacySavBytes(const Bytes& bytes,
                           SaveEntryMetadata& out,
                           const SaveLibraryLimits& limits) {
    if (hasPrefix(bytes, kLegacySavMagic)) {
        inspectLegacySavDecoded(bytes, out, false);
        return;
    }
    Bytes unpacked;
    std::string unpackErr;
    const std::size_t maxDecoded = std::max<std::size_t>(limits.maxFileBytes * 4u, 64u * 1024u * 1024u);
    if (tryUnpackNoCdSavContainer(bytes, maxDecoded, unpacked, &unpackErr)) {
        inspectLegacySavDecoded(unpacked, out, true);
        return;
    }
    out.format = SaveFormatKind::legacyOriginalSave;
    out.isLegacyImportCandidate = true;
    out.errorDetail = unpackErr.empty() ? "invalid packed legacy SAV container" : unpackErr;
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
    Bytes unpacked;
    if (bytes.size() >= 20u && bytes.size() <= 16u * 1024u * 1024u &&
        tryUnpackNoCdSavContainer(bytes, 64u * 1024u * 1024u, unpacked)) {
        return SaveFormatKind::legacyOriginalSave;
    }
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
            inspectLegacySavBytes(bytes, out, limits);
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
