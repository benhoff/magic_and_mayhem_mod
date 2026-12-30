#include "scenario_runner_internal.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>

namespace mnm::game {
using namespace scenario_detail;

namespace {

constexpr std::array<std::uint8_t, 8> kRunnerMagic{{'M', 'N', 'M', 'S', 'C', 'R', '0', '1'}};
constexpr std::uint32_t kRunnerVersionV1 = 1;
constexpr std::uint32_t kRunnerVersionV2 = 2;
constexpr std::uint32_t kRunnerVersionV3 = 3;
constexpr std::uint32_t kRunnerVersionV4 = 4;
constexpr std::uint32_t kRunnerVersion = 5;
constexpr std::size_t kMaxSnapshotBytes = 8 * 1024 * 1024;
constexpr std::uint32_t kMaxSlots = 4096;
constexpr std::uint32_t kMaxArmies = 64;
constexpr std::uint32_t kMaxStringBytes = 4096;
constexpr std::uint32_t kMaxRecords = 4096;

[[noreturn]] void failSnap(const char* why) { throw std::invalid_argument(why); }

void validateSnapshot(const ScenarioRunnerSnapshot& s) {
    if (s.config.difficulty < 0 || s.config.difficulty > 3)
        failSnap("scenario runner snapshot difficulty out of bounds");
    if (s.config.maxActionsPerTick == 0 || s.config.maxActionsPerTick > 4096)
        failSnap("scenario runner snapshot maxActionsPerTick out of bounds");
    if (s.slots.size() > kMaxSlots)
        failSnap("scenario runner snapshot slots exceed bound");
    if (s.activeFlags.size() > kMaxRecords)
        failSnap("scenario runner snapshot activeFlags exceed bound");
    if (s.pendingDialogueEventId.has_value() != s.pendingDialogueSlot.has_value())
        failSnap("scenario runner snapshot pending dialogue mismatch");
    if (s.pendingDialogueSlot && *s.pendingDialogueSlot >= s.slots.size())
        failSnap("scenario runner snapshot pending dialogue slot out of range");
    const std::size_t n = s.diplomacy.armyNames.size();
    if (n > kMaxArmies || s.diplomacy.controlCodes.size() != n || s.diplomacy.matrix.size() != n)
        failSnap("scenario runner snapshot diplomacy dimensions mismatch");
    if (!s.diplomacy.visionMatrix.empty() && s.diplomacy.visionMatrix.size() != n)
        failSnap("scenario runner snapshot vision matrix dimensions mismatch");
    if (!s.diplomacy.allianceLockMatrix.empty() && s.diplomacy.allianceLockMatrix.size() != n)
        failSnap("scenario runner snapshot alliance lock matrix dimensions mismatch");
    for (std::size_t i = 0; i < n; ++i) {
        if (s.diplomacy.armyNames[i].size() > kMaxStringBytes)
            failSnap("scenario runner snapshot army name exceeds limit");
        if (s.diplomacy.matrix[i].size() != n)
            failSnap("scenario runner snapshot diplomacy row size mismatch");
        for (auto rel : s.diplomacy.matrix[i]) {
            if (static_cast<std::uint32_t>(rel) > static_cast<std::uint32_t>(assets::ArmyRelation::enemy))
                failSnap("scenario runner snapshot invalid diplomacy relation");
        }
        if (!s.diplomacy.visionMatrix.empty()) {
            if (s.diplomacy.visionMatrix[i].size() != n)
                failSnap("scenario runner snapshot vision row size mismatch");
            for (auto vis : s.diplomacy.visionMatrix[i]) {
                if (vis > 1u)
                    failSnap("scenario runner snapshot invalid vision flag");
            }
        }
        if (!s.diplomacy.allianceLockMatrix.empty()) {
            if (s.diplomacy.allianceLockMatrix[i].size() != n)
                failSnap("scenario runner snapshot alliance lock row size mismatch");
            for (auto locked : s.diplomacy.allianceLockMatrix[i]) {
                if (locked > 1u)
                    failSnap("scenario runner snapshot invalid alliance lock flag");
            }
        }
    }
    if (s.awardedExperience.size() > kMaxRecords || s.openedPortals.size() > kMaxRecords ||
        s.gainedItems.size() > kMaxRecords || s.lastActorPositions.size() > kMaxRecords) {
        failSnap("scenario runner snapshot log exceeds bound");
    }
    for (const auto& [name, pt] : s.lastActorPositions) {
        (void)pt;
        if (name.size() > kMaxStringBytes)
            failSnap("scenario runner snapshot actor position key exceeds limit");
    }
}

struct SnapWriter {
    Bytes out;
    void u8(std::uint8_t v) {
        if (out.size() >= kMaxSnapshotBytes) failSnap("scenario runner snapshot size limit");
        out.push_back(v);
    }
    void u32(std::uint32_t v) {
        for (unsigned i = 0; i < 4; ++i) u8(static_cast<std::uint8_t>((v >> (8 * i)) & 0xffu));
    }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void u64(std::uint64_t v) {
        for (unsigned i = 0; i < 8; ++i) u8(static_cast<std::uint8_t>((v >> (8 * i)) & 0xffu));
    }
    void i64(std::int64_t v) { u64(static_cast<std::uint64_t>(v)); }
    void str(const std::string& s) {
        if (s.size() > kMaxStringBytes) failSnap("scenario runner snapshot string limit");
        u32(static_cast<std::uint32_t>(s.size()));
        if (s.size() > kMaxSnapshotBytes - out.size()) failSnap("scenario runner snapshot size limit");
        out.insert(out.end(), s.begin(), s.end());
    }
};

struct SnapReader {
    const Bytes& in;
    std::size_t pos = 0;
    void need(std::size_t n) const {
        if (n > in.size() - pos) failSnap("truncated scenario runner snapshot");
    }
    std::uint8_t u8() { need(1); return in[pos++]; }
    bool flag() { const auto v = u8(); if (v > 1) failSnap("invalid scenario runner flag"); return v != 0; }
    std::uint32_t u32() {
        need(4);
        std::uint32_t v = 0;
        for (unsigned i = 0; i < 4; ++i) v |= std::uint32_t(in[pos++]) << (8 * i);
        return v;
    }
    std::int32_t i32() {
        const auto raw = u32();
        return raw <= 0x7fffffffu ? static_cast<std::int32_t>(raw)
                                  : static_cast<std::int32_t>(static_cast<std::int64_t>(raw) - 0x100000000LL);
    }
    std::uint64_t u64() {
        need(8);
        std::uint64_t v = 0;
        for (unsigned i = 0; i < 8; ++i) v |= std::uint64_t(in[pos++]) << (8 * i);
        return v;
    }
    std::int64_t i64() { return static_cast<std::int64_t>(u64()); }
    std::string str() {
        const auto n = u32();
        if (n > kMaxStringBytes) failSnap("scenario runner snapshot string limit");
        need(n);
        std::string s(in.begin() + static_cast<std::ptrdiff_t>(pos),
                      in.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
        return s;
    }
};

} // namespace

Bytes encodeScenarioRunnerSnapshot(const ScenarioRunnerSnapshot& s) {
    validateSnapshot(s);
    SnapWriter w;
    for (auto b : kRunnerMagic) w.u8(b);
    w.u32(kRunnerVersion);
    w.u64(s.elapsedTicks);
    w.i32(s.config.difficulty);
    w.u8(s.config.autoCompleteDialogue ? 1 : 0);
    w.u8(s.config.strictAreaZ ? 1 : 0);
    w.u32(s.config.maxActionsPerTick);

    w.u32(static_cast<std::uint32_t>(s.slots.size()));
    for (const auto& sl : s.slots) {
        w.u32(sl.actionsExecuted);
        w.i32(sl.prePauseRemaining);
        w.i32(sl.postPauseRemaining);
        w.u8(sl.completed ? 1 : 0);
    }

    w.u32(static_cast<std::uint32_t>(s.activeFlags.size()));
    for (auto fl : s.activeFlags) w.i32(fl);

    w.u8(s.pendingDialogueEventId.has_value() ? 1 : 0);
    if (s.pendingDialogueEventId) {
        w.u32(*s.pendingDialogueEventId);
        w.u32(static_cast<std::uint32_t>(*s.pendingDialogueSlot));
    }

    const std::size_t n = s.diplomacy.armyNames.size();
    w.u32(static_cast<std::uint32_t>(n));
    for (std::size_t i = 0; i < n; ++i) {
        w.str(s.diplomacy.armyNames[i]);
        w.i32(s.diplomacy.controlCodes[i]);
    }
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j)
            w.u8(static_cast<std::uint8_t>(s.diplomacy.matrix[i][j]));
    }
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            const std::uint8_t v =
                !s.diplomacy.visionMatrix.empty() ? s.diplomacy.visionMatrix[i][j] : (i == j ? 1u : 0u);
            w.u8(v);
        }
    }

    w.u32(static_cast<std::uint32_t>(s.awardedExperience.size()));
    for (const auto& xp : s.awardedExperience) {
        w.str(xp.character);
        w.i32(xp.points);
        w.str(xp.text);
        w.str(xp.experienceType);
        w.u8(xp.itemGained.has_value() ? 1u : 0u);
        if (xp.itemGained) w.i32(*xp.itemGained);
    }
    w.i64(s.totalExperiencePoints);

    w.u32(static_cast<std::uint32_t>(s.openedPortals.size()));
    for (const auto& p : s.openedPortals) {
        w.str(p.portalPosition);
        w.str(p.portalLocation);
        w.str(p.portalCharacter);
        w.u8(p.resolvedLocation.has_value() ? 1 : 0);
        if (p.resolvedLocation) {
            w.i32(p.resolvedLocation->x);
            w.i32(p.resolvedLocation->y);
            w.i32(p.resolvedLocation->z);
        }
        w.u8(p.countdown.has_value() ? 1 : 0);
        if (p.countdown) w.i32(*p.countdown);
        w.u8(p.rangeFromCharacter.has_value() ? 1 : 0);
        if (p.rangeFromCharacter) w.i32(*p.rangeFromCharacter);
    }

    w.u32(static_cast<std::uint32_t>(s.gainedItems.size()));
    for (auto itemId : s.gainedItems) w.i32(itemId);

    // MNMSCR01 v3 tail: per-event artefactTriggerCount, allianceLockMatrix, and
    // remaining ScenarioPortalAction fields.
    for (const auto& sl : s.slots)
        w.i32(sl.artefactTriggerCount);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            const std::uint8_t locked =
                !s.diplomacy.allianceLockMatrix.empty() ? s.diplomacy.allianceLockMatrix[i][j] : 0u;
            w.u8(locked);
        }
    }
    for (const auto& p : s.openedPortals) {
        w.str(p.dependentCharacter);
        w.str(p.dependentCharacterStatus);
        w.u8(p.portalArtefact.has_value() ? 1u : 0u);
        if (p.portalArtefact) w.i32(*p.portalArtefact);
        w.str(p.sound);
        w.u8(p.soundDelay.has_value() ? 1u : 0u);
        if (p.soundDelay) w.i32(*p.soundDelay);
    }

    // MNMSCR01 v4 tail: deferred COMMAND lifecycle config and per-slot activeCommand flags.
    w.u8(s.config.deferCommandCompletion ? 1u : 0u);
    for (const auto& sl : s.slots)
        w.u8(sl.activeCommand ? 1u : 0u);

    // MNMSCR01 v5 tail: previous-tick actor cell positions for repeatable TriggerLocation gating.
    w.u32(static_cast<std::uint32_t>(s.lastActorPositions.size()));
    for (const auto& [name, pt] : s.lastActorPositions) {
        w.str(name);
        w.i32(pt.x);
        w.i32(pt.y);
        w.i32(pt.z);
    }
    return w.out;
}

ScenarioRunnerSnapshot decodeScenarioRunnerSnapshot(const Bytes& bytes) {
    if (bytes.size() > kMaxSnapshotBytes) failSnap("scenario runner snapshot exceeds limit");
    SnapReader r{bytes};
    for (auto b : kRunnerMagic) {
        if (r.u8() != b) failSnap("invalid scenario runner snapshot signature");
    }
    const auto version = r.u32();
    if (version != kRunnerVersionV1 && version != kRunnerVersionV2 &&
        version != kRunnerVersionV3 && version != kRunnerVersionV4 &&
        version != kRunnerVersion)
        failSnap("unsupported scenario runner snapshot version");

    ScenarioRunnerSnapshot s;
    s.elapsedTicks = r.u64();
    s.config.difficulty = r.i32();
    s.config.autoCompleteDialogue = r.flag();
    s.config.strictAreaZ = r.flag();
    s.config.maxActionsPerTick = r.u32();

    const auto slotCount = r.u32();
    if (slotCount > kMaxSlots) failSnap("scenario runner snapshot slot count exceeds bound");
    s.slots.reserve(slotCount);
    for (std::uint32_t i = 0; i < slotCount; ++i) {
        ScenarioEventSlotSnapshot sl;
        sl.actionsExecuted = r.u32();
        sl.prePauseRemaining = r.i32();
        sl.postPauseRemaining = r.i32();
        sl.completed = r.flag();
        s.slots.push_back(sl);
    }

    const auto flagCount = r.u32();
    if (flagCount > kMaxRecords) failSnap("scenario runner snapshot flag count exceeds bound");
    s.activeFlags.reserve(flagCount);
    for (std::uint32_t i = 0; i < flagCount; ++i) s.activeFlags.push_back(r.i32());

    if (r.flag()) {
        s.pendingDialogueEventId = r.u32();
        s.pendingDialogueSlot = r.u32();
    }

    const auto armyCount = r.u32();
    if (armyCount > kMaxArmies) failSnap("scenario runner snapshot army count exceeds bound");
    s.diplomacy.armyNames.reserve(armyCount);
    s.diplomacy.controlCodes.reserve(armyCount);
    for (std::uint32_t i = 0; i < armyCount; ++i) {
        s.diplomacy.armyNames.push_back(r.str());
        s.diplomacy.controlCodes.push_back(r.i32());
    }
    s.diplomacy.matrix.assign(armyCount, std::vector<assets::ArmyRelation>(armyCount));
    for (std::uint32_t i = 0; i < armyCount; ++i) {
        for (std::uint32_t j = 0; j < armyCount; ++j) {
            const auto v = r.u8();
            if (v > static_cast<std::uint8_t>(assets::ArmyRelation::enemy))
                failSnap("invalid diplomacy relation byte in snapshot");
            s.diplomacy.matrix[i][j] = static_cast<assets::ArmyRelation>(v);
        }
    }
    s.diplomacy.visionMatrix.assign(armyCount, std::vector<std::uint8_t>(armyCount, 0u));
    for (std::uint32_t i = 0; i < armyCount; ++i)
        s.diplomacy.visionMatrix[i][i] = 1u;
    if (version >= kRunnerVersionV2) {
        for (std::uint32_t i = 0; i < armyCount; ++i) {
            for (std::uint32_t j = 0; j < armyCount; ++j)
                s.diplomacy.visionMatrix[i][j] = r.flag() ? 1u : 0u;
        }
    }

    const auto xpCount = r.u32();
    if (xpCount > kMaxRecords) failSnap("scenario runner snapshot xp count exceeds bound");
    s.awardedExperience.reserve(xpCount);
    for (std::uint32_t i = 0; i < xpCount; ++i) {
        ScenarioExperienceAction xp;
        xp.character = r.str();
        xp.points = r.i32();
        xp.text = r.str();
        xp.experienceType = r.str();
        if (version >= kRunnerVersionV2 && r.flag())
            xp.itemGained = r.i32();
        s.awardedExperience.push_back(std::move(xp));
    }
    s.totalExperiencePoints = r.i64();

    const auto portalCount = r.u32();
    if (portalCount > kMaxRecords) failSnap("scenario runner snapshot portal count exceeds bound");
    s.openedPortals.reserve(portalCount);
    for (std::uint32_t i = 0; i < portalCount; ++i) {
        ScenarioPortalAction p;
        p.portalPosition = r.str();
        p.portalLocation = r.str();
        p.portalCharacter = r.str();
        if (r.flag()) {
            const auto x = r.i32(), y = r.i32(), z = r.i32();
            p.resolvedLocation = Point{x, y, z};
        }
        if (r.flag()) p.countdown = r.i32();
        if (version >= kRunnerVersionV2 && r.flag()) p.rangeFromCharacter = r.i32();
        s.openedPortals.push_back(std::move(p));
    }

    if (version >= kRunnerVersionV2) {
        const auto itemCount = r.u32();
        if (itemCount > kMaxRecords) failSnap("scenario runner snapshot gained item count exceeds bound");
        s.gainedItems.reserve(itemCount);
        for (std::uint32_t i = 0; i < itemCount; ++i)
            s.gainedItems.push_back(r.i32());
    }

    s.diplomacy.allianceLockMatrix.assign(armyCount, std::vector<std::uint8_t>(armyCount, 0u));
    if (version >= kRunnerVersionV3) {
        for (std::uint32_t i = 0; i < slotCount; ++i)
            s.slots[i].artefactTriggerCount = r.i32();
        for (std::uint32_t i = 0; i < armyCount; ++i) {
            for (std::uint32_t j = 0; j < armyCount; ++j)
                s.diplomacy.allianceLockMatrix[i][j] = r.flag() ? 1u : 0u;
        }
        for (std::uint32_t i = 0; i < portalCount; ++i) {
            auto& p = s.openedPortals[i];
            p.dependentCharacter = r.str();
            p.dependentCharacterStatus = r.str();
            if (r.flag()) p.portalArtefact = r.i32();
            p.sound = r.str();
            if (r.flag()) p.soundDelay = r.i32();
        }
    }
    if (version >= kRunnerVersionV4) {
        s.config.deferCommandCompletion = r.flag();
        for (std::uint32_t i = 0; i < slotCount; ++i)
            s.slots[i].activeCommand = r.flag();
    }
    if (version >= kRunnerVersion) {
        const auto posCount = r.u32();
        if (posCount > kMaxRecords)
            failSnap("scenario runner snapshot actor positions count exceeds bound");
        for (std::uint32_t i = 0; i < posCount; ++i) {
            std::string name = r.str();
            const auto x = r.i32(), y = r.i32(), z = r.i32();
            s.lastActorPositions[std::move(name)] = Point{x, y, z};
        }
    }

    if (r.pos != bytes.size()) failSnap("unexpected trailing bytes in scenario runner snapshot");
    validateSnapshot(s);
    return s;
}

ScenarioRunnerSnapshot ScenarioRunner::snapshot() const {
    ScenarioRunnerSnapshot s;
    s.elapsedTicks = elapsedTicks_;
    s.config = config_;
    s.slots.reserve(slots_.size());
    for (const auto& sl : slots_) {
        s.slots.push_back({sl.actionsExecuted, sl.prePauseRemaining, sl.postPauseRemaining,
                           sl.completed, sl.activeCommand, sl.activeDialogue,
                           sl.artefactTriggerCount, sl.dialogueDismissRemaining});
    }
    for (std::size_t idx = 0; idx < flagTable_.size(); ++idx) {
        if (flagTable_[idx] != 0u)
            s.activeFlags.push_back(static_cast<std::int32_t>(idx));
    }
    s.pendingDialogueEventId = pendingDialogueEventId_;
    s.pendingDialogueSlot = pendingDialogueSlot_;
    s.diplomacy.armyNames = diplomacy_.armyNames();
    s.diplomacy.controlCodes = diplomacy_.controlCodes();
    s.diplomacy.matrix = diplomacy_.relationMatrix();
    s.diplomacy.visionMatrix = diplomacy_.visionMatrix();
    s.diplomacy.allianceLockMatrix = diplomacy_.allianceLockMatrix();
    s.awardedExperience = awardedExperience_;
    s.totalExperiencePoints = totalExperiencePoints_;
    s.openedPortals = openedPortals_;
    s.gainedItems = gainedItems_;
    s.lastActorPositions = lastActorPositions_;
    return s;
}

void ScenarioRunner::restore(const ScenarioRunnerSnapshot& s) {
    validateSnapshot(s);
    if (s.slots.size() != script_.events.size())
        failSnap("scenario runner snapshot slot count does not match script");
    if (s.pendingDialogueSlot && script_.events[*s.pendingDialogueSlot].id != *s.pendingDialogueEventId)
        failSnap("scenario runner snapshot pending dialogue event ID mismatch");

    ScenarioDiplomacyState nextDip;
    const std::size_t n = s.diplomacy.armyNames.size();
    for (std::size_t i = 0; i < n; ++i)
        nextDip.addArmy(s.diplomacy.armyNames[i], s.diplomacy.controlCodes[i]);
    if (nextDip.armyCount() != n)
        failSnap("scenario runner snapshot contains duplicate army names");
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            if (i != j)
                nextDip.setRelation(s.diplomacy.armyNames[i], s.diplomacy.armyNames[j],
                                    s.diplomacy.matrix[i][j], false);
            if (!s.diplomacy.visionMatrix.empty())
                nextDip.setCanView(s.diplomacy.armyNames[i], s.diplomacy.armyNames[j],
                                   s.diplomacy.visionMatrix[i][j] != 0u);
            if (!s.diplomacy.allianceLockMatrix.empty())
                nextDip.setAllianceLocked(s.diplomacy.armyNames[i], s.diplomacy.armyNames[j],
                                          s.diplomacy.allianceLockMatrix[i][j] != 0u, false);
        }
    }

    std::vector<EventSlotState> nextSlots;
    nextSlots.reserve(s.slots.size());
    for (const auto& sl : s.slots)
        nextSlots.push_back({sl.actionsExecuted, sl.prePauseRemaining, sl.postPauseRemaining,
                             sl.completed, sl.activeCommand, sl.activeDialogue,
                             sl.artefactTriggerCount, sl.dialogueDismissRemaining});

    // Commit staged state atomically.
    elapsedTicks_ = s.elapsedTicks;
    config_ = s.config;
    slots_ = std::move(nextSlots);
    flagTable_.fill(0u);
    for (std::int32_t flagId : s.activeFlags) {
        if (simulation::pe32EvtFlagIndexValid(flagId))
            flagTable_[static_cast<std::size_t>(flagId)] = 1u;
    }
    pendingDialogueEventId_ = s.pendingDialogueEventId;
    pendingDialogueSlot_ = s.pendingDialogueSlot;
    diplomacy_ = std::move(nextDip);
    awardedExperience_ = s.awardedExperience;
    totalExperiencePoints_ = s.totalExperiencePoints;
    openedPortals_ = s.openedPortals;
    gainedItems_ = s.gainedItems;
    lastActorPositions_ = s.lastActorPositions;
    recomputeTutorialWatch();
}

Bytes ScenarioRunner::exportSnapshot() const {
    return encodeScenarioRunnerSnapshot(snapshot());
}

void ScenarioRunner::importSnapshot(const Bytes& bytes) {
    restore(decodeScenarioRunnerSnapshot(bytes));
}

} // namespace mnm::game
