#include "doors_gates.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <stdexcept>

namespace mnm::game {
namespace {

void need(bool cond, const char* why) {
    if (!cond)
        throw std::invalid_argument(why);
}

std::string asciiLower(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::string trim(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && (sv[a] == ' ' || sv[a] == '\t' || sv[a] == '\r' || sv[a] == '\n'))
        ++a;
    std::size_t b = sv.size();
    while (b > a && (sv[b - 1] == ' ' || sv[b - 1] == '\t' || sv[b - 1] == '\r' || sv[b - 1] == '\n'))
        --b;
    return std::string(sv.substr(a, b - a));
}

bool eqIgnoreCase(std::string_view a, std::string_view b) {
    return asciiLower(trim(a)) == asciiLower(trim(b));
}

bool containsDoorKeyword(std::string_view text) {
    const std::string low = asciiLower(text);
    return low.find("door") != std::string::npos ||
           low.find("gate") != std::string::npos ||
           low.find("blockade") != std::string::npos ||
           low.find("portcullis") != std::string::npos;
}

// Binary codec constants for MNMDR01 v1.
constexpr std::array<std::uint8_t, 8> kDoorMagic{{'M', 'N', 'M', 'D', 'R', '0', '1', '\0'}};
constexpr std::uint32_t kDoorVersion = 1;
constexpr std::size_t kMaxDoorBytes = 2u * 1024u * 1024u;
constexpr std::uint32_t kMaxDoorString = 1024u;

struct DoorWriter {
    Bytes out;
    void u8(std::uint8_t v) {
        need(out.size() < kMaxDoorBytes, "door checkpoint exceeds byte limit");
        out.push_back(v);
    }
    void u32(std::uint32_t v) {
        for (unsigned i = 0; i < 4; ++i)
            u8(static_cast<std::uint8_t>((v >> (8u * i)) & 0xffu));
    }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void u64(std::uint64_t v) {
        for (unsigned i = 0; i < 8; ++i)
            u8(static_cast<std::uint8_t>((v >> (8u * i)) & 0xffu));
    }
    void str(const std::string& s) {
        need(s.size() <= kMaxDoorString, "door checkpoint string exceeds limit");
        u32(static_cast<std::uint32_t>(s.size()));
        need(s.size() <= kMaxDoorBytes - out.size(), "door checkpoint exceeds byte limit");
        out.insert(out.end(), s.begin(), s.end());
    }
    void optI32(const std::optional<std::int32_t>& v) {
        u8(v.has_value() ? 1u : 0u);
        if (v)
            i32(*v);
    }
};

struct DoorReader {
    const Bytes& in;
    std::size_t pos = 0;
    void require(std::size_t n) const {
        need(n <= in.size() - pos, "truncated door checkpoint");
    }
    std::uint8_t u8() {
        require(1);
        return in[pos++];
    }
    bool flag() {
        const auto v = u8();
        need(v <= 1u, "invalid boolean flag in door checkpoint");
        return v != 0u;
    }
    std::uint32_t u32() {
        require(4);
        std::uint32_t v = 0;
        for (unsigned i = 0; i < 4; ++i)
            v |= static_cast<std::uint32_t>(in[pos++]) << (8u * i);
        return v;
    }
    std::int32_t i32() {
        const auto raw = u32();
        return raw <= 0x7fffffffu
                   ? static_cast<std::int32_t>(raw)
                   : static_cast<std::int32_t>(static_cast<std::int64_t>(raw) - 0x100000000LL);
    }
    std::uint64_t u64() {
        require(8);
        std::uint64_t v = 0;
        for (unsigned i = 0; i < 8; ++i)
            v |= static_cast<std::uint64_t>(in[pos++]) << (8u * i);
        return v;
    }
    std::string str() {
        const auto n = u32();
        need(n <= kMaxDoorString, "door checkpoint string exceeds limit");
        require(n);
        std::string s(in.begin() + static_cast<std::ptrdiff_t>(pos),
                      in.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
        return s;
    }
    std::optional<std::int32_t> optI32() {
        if (!flag())
            return std::nullopt;
        return i32();
    }
};

} // namespace

const DoorRuleSpec* DoorCatalog::find(std::uint32_t doorTypeId) const {
    for (const auto& spec : specs) {
        if (spec.doorTypeId == doorTypeId)
            return &spec;
    }
    return nullptr;
}

DoorCatalog buildDoorCatalog(const assets::DoorConfigCatalog& cfg) {
    DoorCatalog out;
    out.specs.reserve(cfg.doors.size());
    for (const auto& def : cfg.doors) {
        DoorRuleSpec spec;
        spec.doorTypeId = def.id;
        spec.tileHeight = std::clamp(def.height > 0 ? def.height : 4, 1, DoorGateSystem::kMaxTileHeight);
        spec.openAnim = def.openAnim;
        spec.closeAnim = def.closeAnim;
        spec.soundNum = def.soundNum;
        spec.requiredObjectNum = def.requiredObjectNum;
        spec.openDurationTicks = 6u;
        spec.closeDurationTicks = 6u;
        out.specs.push_back(spec);
    }
    std::sort(out.specs.begin(), out.specs.end(),
              [](const DoorRuleSpec& a, const DoorRuleSpec& b) {
                  return a.doorTypeId < b.doorTypeId;
              });
    return out;
}

DoorCatalog canonicalInstalledDoorCatalog() {
    // Matches installed CFG/doors.cfg: 4 door types (DOOR_0..DOOR_3).
    DoorCatalog out;
    out.specs.push_back({0u, 4, 32, 38, 1012, std::nullopt, 6u, 6u});
    out.specs.push_back({1u, 4, 98, 102, 1012, std::nullopt, 6u, 6u});
    out.specs.push_back({2u, 4, 98, 102, 1012, std::nullopt, 6u, 6u});
    out.specs.push_back({3u, 4, 98, 102, 1012, std::nullopt, 6u, 6u});
    return out;
}

const char* doorStateName(DoorState state) {
    switch (state) {
    case DoorState::closed: return "closed";
    case DoorState::opening: return "opening";
    case DoorState::open: return "open";
    case DoorState::closing: return "closing";
    case DoorState::destroyed: return "destroyed";
    }
    return "unknown";
}

const char* doorLockModeName(DoorLockMode mode) {
    switch (mode) {
    case DoorLockMode::unlocked: return "unlocked";
    case DoorLockMode::keyObject: return "keyObject";
    case DoorLockMode::scriptSealed: return "scriptSealed";
    }
    return "unknown";
}

bool DoorInstance::blocksPassage() const {
    return state == DoorState::closed ||
           state == DoorState::opening ||
           state == DoorState::closing;
}

bool DoorInstance::containsFootprintXY(Point p) const {
    return p.x >= minCorner.x && p.x <= maxCorner.x &&
           p.y >= minCorner.y && p.y <= maxCorner.y;
}

bool DoorInstance::containsCell(Point p) const {
    const std::int32_t h = std::max<std::int32_t>(1, tileHeight);
    return containsFootprintXY(p) &&
           p.z >= minCorner.z && p.z < minCorner.z + h;
}

std::int32_t DoorInstance::distanceXY(Point p) const {
    const std::int32_t dx =
        p.x < minCorner.x ? (minCorner.x - p.x)
        : (p.x > maxCorner.x ? (p.x - maxCorner.x) : 0);
    const std::int32_t dy =
        p.y < minCorner.y ? (minCorner.y - p.y)
        : (p.y > maxCorner.y ? (p.y - maxCorner.y) : 0);
    return std::max(dx, dy);
}

std::vector<Point> DoorInstance::occupiedCells() const {
    std::vector<Point> cells;
    const std::int32_t h = std::max<std::int32_t>(1, tileHeight);
    const std::size_t count =
        static_cast<std::size_t>(maxCorner.x - minCorner.x + 1) *
        static_cast<std::size_t>(maxCorner.y - minCorner.y + 1) *
        static_cast<std::size_t>(h);
    cells.reserve(count);
    for (std::int32_t z = minCorner.z; z < minCorner.z + h; ++z) {
        for (std::int32_t y = minCorner.y; y <= maxCorner.y; ++y) {
            for (std::int32_t x = minCorner.x; x <= maxCorner.x; ++x)
                cells.push_back({x, y, z});
        }
    }
    return cells;
}

DoorGateSystem::DoorGateSystem(DoorCatalog catalog)
    : catalog_(std::move(catalog)) {}

DoorInstance* DoorGateSystem::findDoorMutable(std::uint32_t doorId) {
    for (auto& d : doors_) {
        if (d.id == doorId)
            return &d;
    }
    return nullptr;
}

DoorRuleSpec DoorGateSystem::resolveSpec(std::uint32_t doorTypeId) const {
    if (const auto* s = catalog_.find(doorTypeId))
        return *s;
    if (!catalog_.specs.empty())
        return catalog_.specs.front();
    return DoorRuleSpec{};
}

bool DoorGateSystem::actorHasKey(const DoorActorProbe& actor, std::int32_t keyObjectId) const {
    return std::find(actor.carriedObjects.begin(), actor.carriedObjects.end(), keyObjectId) !=
           actor.carriedObjects.end();
}

bool DoorGateSystem::anyOccupantInside(const DoorInstance& door,
                                       const std::vector<DoorActorProbe>& actors,
                                       std::int32_t extraMargin) const {
    const std::int32_t h = std::max<std::int32_t>(1, door.tileHeight);
    for (const auto& a : actors) {
        if (!a.alive)
            continue;
        if (door.distanceXY(a.position) <= extraMargin &&
            a.position.z >= door.minCorner.z - 1 &&
            a.position.z < door.minCorner.z + h + 1) {
            return true;
        }
    }
    return false;
}

void DoorGateSystem::emitTerrainDeltas(const DoorInstance& door,
                                       bool passable,
                                       DoorStepResult* out) const {
    if (!out)
        return;
    const std::int32_t tileKind = passable ? door.openTileKind : door.closedTileKind;
    for (const auto& cell : door.occupiedCells())
        out->terrainDeltas.push_back({door.id, cell, passable, tileKind});
}

void DoorGateSystem::emitEvent(std::uint32_t doorId,
                               DoorEventKind kind,
                               std::int32_t animId,
                               std::int32_t soundId,
                               std::optional<std::int32_t> objectId,
                               std::string actorName,
                               DoorStepResult* out) const {
    if (!out)
        return;
    out->events.push_back({tick_, doorId, kind, animId, soundId, objectId, std::move(actorName)});
}

std::uint32_t DoorGateSystem::addDoor(DoorInstance spec) {
    need(doors_.size() < kMaxDoors, "door system capacity reached");
    // Normalize footprint corners.
    const Point minPt{std::min(spec.minCorner.x, spec.maxCorner.x),
                      std::min(spec.minCorner.y, spec.maxCorner.y),
                      std::min(spec.minCorner.z, spec.maxCorner.z)};
    const Point maxPt{std::max(spec.minCorner.x, spec.maxCorner.x),
                      std::max(spec.minCorner.y, spec.maxCorner.y),
                      minPt.z};
    need(maxPt.x - minPt.x < kMaxFootprintSpan && maxPt.y - minPt.y < kMaxFootprintSpan,
         "door footprint exceeds maximum span");
    spec.minCorner = minPt;
    spec.maxCorner = maxPt;

    const DoorRuleSpec rule = resolveSpec(spec.doorTypeId);
    if (spec.tileHeight <= 0)
        spec.tileHeight = rule.tileHeight;
    need(spec.tileHeight >= 1 && spec.tileHeight <= kMaxTileHeight,
         "door tileHeight out of range");

    if (!spec.requiredObjectNum.has_value() && rule.requiredObjectNum.has_value())
        spec.requiredObjectNum = rule.requiredObjectNum;
    if (spec.requiredObjectNum.has_value() && spec.lockMode == DoorLockMode::unlocked)
        spec.lockMode = DoorLockMode::keyObject;
    need(spec.proximityRadius >= 0 && spec.proximityRadius <= 16,
         "door proximityRadius out of range");

    spec.id = nextDoorId_++;
    if (spec.name.empty()) {
        spec.name = !spec.locationName.empty()
                        ? spec.locationName
                        : ("Door_" + std::to_string(spec.id));
    }
    doors_.push_back(std::move(spec));
    return doors_.back().id;
}

const DoorInstance* DoorGateSystem::findDoor(std::uint32_t doorId) const {
    for (const auto& d : doors_) {
        if (d.id == doorId)
            return &d;
    }
    return nullptr;
}

const DoorInstance* DoorGateSystem::findDoorByLocation(std::string_view locationName) const {
    const std::string want = asciiLower(trim(locationName));
    if (want.empty())
        return nullptr;
    for (const auto& d : doors_) {
        if (asciiLower(trim(d.locationName)) == want)
            return &d;
    }
    return nullptr;
}

std::vector<const DoorInstance*>
DoorGateSystem::findDoorsAtLocation(std::string_view locationName) const {
    std::vector<const DoorInstance*> out;
    const std::string want = asciiLower(trim(locationName));
    if (want.empty())
        return out;
    for (const auto& d : doors_) {
        if (asciiLower(trim(d.locationName)) == want)
            out.push_back(&d);
    }
    return out;
}

const DoorInstance* DoorGateSystem::doorBlockingCell(Point cell) const {
    for (const auto& d : doors_) {
        if (d.blocksPassage() && d.containsCell(cell))
            return &d;
    }
    return nullptr;
}

bool DoorGateSystem::isCellBlocked(Point cell) const {
    return doorBlockingCell(cell) != nullptr;
}

std::vector<Point> DoorGateSystem::allBlockedCells() const {
    std::vector<Point> out;
    for (const auto& d : doors_) {
        if (!d.blocksPassage())
            continue;
        auto cells = d.occupiedCells();
        out.insert(out.end(), cells.begin(), cells.end());
    }
    return out;
}

DoorInteractionResult DoorGateSystem::tryOpen(std::uint32_t doorId,
                                              const DoorActorProbe& actor,
                                              DoorStepResult* out) {
    auto* door = findDoorMutable(doorId);
    if (!door)
        return DoorInteractionResult::notFound;
    if (door->state == DoorState::destroyed)
        return DoorInteractionResult::destroyed;
    if (door->state == DoorState::open || door->state == DoorState::opening)
        return DoorInteractionResult::alreadyOpen;

    const DoorRuleSpec rule = resolveSpec(door->doorTypeId);
    if (!actor.alive ||
        (door->allowedOwner.has_value() && actor.owner != *door->allowedOwner)) {
        return DoorInteractionResult::unauthorizedOwner;
    }

    bool unlockedNow = false;
    if (door->lockMode == DoorLockMode::scriptSealed) {
        emitEvent(door->id, DoorEventKind::blockedScriptSealed, 0, 0,
                  std::nullopt, actor.actorName, out);
        return DoorInteractionResult::lockedScriptSealed;
    }
    if (door->lockMode == DoorLockMode::keyObject) {
        const auto reqKey = door->requiredObjectNum;
        if (!reqKey.has_value() || !actorHasKey(actor, *reqKey)) {
            emitEvent(door->id, DoorEventKind::blockedMissingKey, 0, 0,
                      reqKey, actor.actorName, out);
            return DoorInteractionResult::lockedMissingKey;
        }
        door->lockMode = DoorLockMode::unlocked;
        unlockedNow = true;
        emitEvent(door->id, DoorEventKind::unlocked, 0, rule.soundNum,
                  reqKey, actor.actorName, out);
        if (door->consumeKeyOnUnlock) {
            emitEvent(door->id, DoorEventKind::keyConsumed, 0, 0,
                      reqKey, actor.actorName, out);
            if (out)
                out->consumedKeys.emplace_back(actor.actorName, *reqKey);
        }
    }

    door->clearTicksSinceOpen = 0u;
    if (rule.openDurationTicks == 0u) {
        door->state = DoorState::open;
        door->transitionRemainingTicks = 0u;
        emitEvent(door->id, DoorEventKind::opened, rule.openAnim, rule.soundNum,
                  std::nullopt, actor.actorName, out);
        emitTerrainDeltas(*door, true, out);
    } else {
        door->state = DoorState::opening;
        door->transitionRemainingTicks = rule.openDurationTicks;
        emitEvent(door->id, DoorEventKind::opening, rule.openAnim, rule.soundNum,
                  std::nullopt, actor.actorName, out);
    }
    return unlockedNow ? DoorInteractionResult::unlockedAndOpened
                       : DoorInteractionResult::opened;
}

DoorInteractionResult DoorGateSystem::tryClose(std::uint32_t doorId,
                                               const std::vector<DoorActorProbe>& actors,
                                               DoorStepResult* out) {
    auto* door = findDoorMutable(doorId);
    if (!door)
        return DoorInteractionResult::notFound;
    if (door->state == DoorState::destroyed)
        return DoorInteractionResult::destroyed;
    if (door->state == DoorState::closed || door->state == DoorState::closing)
        return DoorInteractionResult::alreadyClosed;

    if (anyOccupantInside(*door, actors, 0)) {
        door->clearTicksSinceOpen = 0u;
        emitEvent(door->id, DoorEventKind::closeDeferredOccupant, 0, 0,
                  std::nullopt, {}, out);
        return DoorInteractionResult::blockedByOccupant;
    }

    const DoorRuleSpec rule = resolveSpec(door->doorTypeId);
    const bool wasPassable = !door->blocksPassage();
    if (rule.closeDurationTicks == 0u) {
        door->state = DoorState::closed;
        door->transitionRemainingTicks = 0u;
        emitEvent(door->id, DoorEventKind::closed, rule.closeAnim, rule.soundNum,
                  std::nullopt, {}, out);
    } else {
        door->state = DoorState::closing;
        door->transitionRemainingTicks = rule.closeDurationTicks;
        emitEvent(door->id, DoorEventKind::closing, rule.closeAnim, rule.soundNum,
                  std::nullopt, {}, out);
    }
    if (wasPassable)
        emitTerrainDeltas(*door, false, out);
    return DoorInteractionResult::closed;
}

DoorInteractionResult DoorGateSystem::tryToggle(std::uint32_t doorId,
                                                const DoorActorProbe& actor,
                                                const std::vector<DoorActorProbe>& allActors,
                                                DoorStepResult* out) {
    const auto* door = findDoor(doorId);
    if (!door)
        return DoorInteractionResult::notFound;
    if (door->state == DoorState::open || door->state == DoorState::opening)
        return tryClose(doorId, allActors, out);
    return tryOpen(doorId, actor, out);
}

bool DoorGateSystem::unlockByScript(std::uint32_t doorId,
                                    bool alsoOpen,
                                    DoorStepResult* out) {
    auto* door = findDoorMutable(doorId);
    if (!door || door->state == DoorState::destroyed)
        return false;
    const DoorRuleSpec rule = resolveSpec(door->doorTypeId);
    if (door->lockMode != DoorLockMode::unlocked) {
        door->lockMode = DoorLockMode::unlocked;
        emitEvent(door->id, DoorEventKind::unlocked, 0, rule.soundNum,
                  door->requiredObjectNum, {}, out);
    }
    if (alsoOpen && door->state != DoorState::open && door->state != DoorState::opening) {
        door->clearTicksSinceOpen = 0u;
        if (rule.openDurationTicks == 0u) {
            door->state = DoorState::open;
            door->transitionRemainingTicks = 0u;
            emitEvent(door->id, DoorEventKind::opened, rule.openAnim, rule.soundNum,
                      std::nullopt, {}, out);
            emitTerrainDeltas(*door, true, out);
        } else {
            door->state = DoorState::opening;
            door->transitionRemainingTicks = rule.openDurationTicks;
            emitEvent(door->id, DoorEventKind::opening, rule.openAnim, rule.soundNum,
                      std::nullopt, {}, out);
        }
    }
    return true;
}

bool DoorGateSystem::sealByScript(std::uint32_t doorId,
                                  std::optional<std::int32_t> createdTileKind,
                                  DoorStepResult* out) {
    auto* door = findDoorMutable(doorId);
    if (!door)
        return false;
    const DoorRuleSpec rule = resolveSpec(door->doorTypeId);
    const bool wasPassable = !door->blocksPassage();
    if (createdTileKind)
        door->closedTileKind = *createdTileKind;
    door->lockMode = DoorLockMode::scriptSealed;
    door->state = DoorState::closed;
    door->transitionRemainingTicks = 0u;
    door->clearTicksSinceOpen = 0u;
    emitEvent(door->id, DoorEventKind::sealed, rule.closeAnim, rule.soundNum,
              std::nullopt, {}, out);
    if (wasPassable || createdTileKind.has_value())
        emitTerrainDeltas(*door, false, out);
    return true;
}

bool DoorGateSystem::destroyDoor(std::uint32_t doorId, DoorStepResult* out) {
    auto* door = findDoorMutable(doorId);
    if (!door || door->state == DoorState::destroyed)
        return false;
    const DoorRuleSpec rule = resolveSpec(door->doorTypeId);
    const bool wasBlocking = door->blocksPassage();
    door->lockMode = DoorLockMode::unlocked;
    door->state = DoorState::destroyed;
    door->transitionRemainingTicks = 0u;
    door->clearTicksSinceOpen = 0u;
    emitEvent(door->id, DoorEventKind::destroyed, rule.openAnim, rule.soundNum,
              std::nullopt, {}, out);
    if (wasBlocking)
        emitTerrainDeltas(*door, true, out);
    return true;
}

DoorStepResult DoorGateSystem::step(const std::vector<DoorActorProbe>& actors) {
    ++tick_;
    DoorStepResult result;
    result.tick = tick_;

    for (auto& door : doors_) {
        if (door.state == DoorState::destroyed)
            continue;
        const DoorRuleSpec rule = resolveSpec(door.doorTypeId);

        // 1. Advance active open/close transitions.
        if (door.state == DoorState::opening) {
            if (door.transitionRemainingTicks > 0u)
                --door.transitionRemainingTicks;
            if (door.transitionRemainingTicks == 0u) {
                door.state = DoorState::open;
                door.clearTicksSinceOpen = 0u;
                emitEvent(door.id, DoorEventKind::opened, rule.openAnim, rule.soundNum,
                          std::nullopt, {}, &result);
                emitTerrainDeltas(door, true, &result);
            }
            continue;
        }
        if (door.state == DoorState::closing) {
            // Re-open smoothly if an actor steps into the doorway before it shuts.
            if (anyOccupantInside(door, actors, 0)) {
                door.state = DoorState::open;
                door.transitionRemainingTicks = 0u;
                door.clearTicksSinceOpen = 0u;
                emitEvent(door.id, DoorEventKind::closeDeferredOccupant, rule.openAnim,
                          rule.soundNum, std::nullopt, {}, &result);
                emitTerrainDeltas(door, true, &result);
                continue;
            }
            if (door.transitionRemainingTicks > 0u)
                --door.transitionRemainingTicks;
            if (door.transitionRemainingTicks == 0u) {
                door.state = DoorState::closed;
                emitEvent(door.id, DoorEventKind::closed, rule.closeAnim, rule.soundNum,
                          std::nullopt, {}, &result);
            }
            continue;
        }

        // 2. Proximity auto-open when closed.
        if (door.state == DoorState::closed && door.proximityAutoOpen) {
            const std::int32_t h = std::max<std::int32_t>(1, door.tileHeight);
            for (const auto& actor : actors) {
                if (!actor.alive)
                    continue;
                if (door.distanceXY(actor.position) > door.proximityRadius)
                    continue;
                if (actor.position.z < door.minCorner.z - 1 ||
                    actor.position.z >= door.minCorner.z + h + 1)
                    continue;
                const auto res = tryOpen(door.id, actor, &result);
                if (res == DoorInteractionResult::opened ||
                    res == DoorInteractionResult::unlockedAndOpened) {
                    break;
                }
            }
            continue;
        }

        // 3. Occupant-safe auto-close when open.
        if (door.state == DoorState::open && door.autoCloseDelayTicks > 0u) {
            const std::int32_t holdMargin = door.proximityAutoOpen ? door.proximityRadius : 0;
            if (anyOccupantInside(door, actors, holdMargin)) {
                door.clearTicksSinceOpen = 0u;
            } else {
                ++door.clearTicksSinceOpen;
                if (door.clearTicksSinceOpen >= door.autoCloseDelayTicks) {
                    door.clearTicksSinceOpen = 0u;
                    (void)tryClose(door.id, actors, &result);
                }
            }
        }
    }

    return result;
}

std::size_t DoorGateSystem::registerDoorsFromScript(const assets::ScenarioScript& script,
                                                    const ScenarioAreaIndex& areas,
                                                    std::uint32_t defaultDoorTypeId,
                                                    bool doorsAndGatesOnly) {
    std::size_t added = 0;
    for (const auto& ev : script.events) {
        if (ev.type != assets::ScenarioEventType::trap)
            continue;
        if (!ev.trap.terrainEvent.has_value() || !ev.trap.trapTargetLocation.has_value())
            continue;
        const std::string terrainEv = asciiLower(trim(*ev.trap.terrainEvent));
        if (terrainEv != "destruction" && terrainEv != "creation")
            continue;
        const std::string locName = trim(*ev.trap.trapTargetLocation);
        if (locName.empty())
            continue;
        if (doorsAndGatesOnly) {
            const bool locMatches = containsDoorKeyword(locName);
            const bool commentMatches = !ev.comment.empty() && containsDoorKeyword(ev.comment);
            if (!locMatches && !commentMatches)
                continue;
        }

        // Update existing door(s) if already registered for this location.
        if (findDoorByLocation(locName) != nullptr) {
            if (ev.trap.createdTerrain.has_value()) {
                for (auto& d : doors_) {
                    if (eqIgnoreCase(d.locationName, locName))
                        d.closedTileKind = *ev.trap.createdTerrain;
                }
            }
            continue;
        }

        const auto boxes = areas.findAreas(locName);
        if (boxes.empty())
            continue;
        for (const auto& box : boxes) {
            if (doors_.size() >= kMaxDoors)
                break;
            DoorInstance inst;
            inst.doorTypeId = defaultDoorTypeId;
            inst.name = locName;
            inst.locationName = locName;
            inst.minCorner = box.minPoint;
            inst.maxCorner = box.maxPoint;
            // Clamp oversized trigger boxes safely so footprint span invariant holds.
            if (inst.maxCorner.x - inst.minCorner.x >= kMaxFootprintSpan)
                inst.maxCorner.x = inst.minCorner.x + kMaxFootprintSpan - 1;
            if (inst.maxCorner.y - inst.minCorner.y >= kMaxFootprintSpan)
                inst.maxCorner.y = inst.minCorner.y + kMaxFootprintSpan - 1;
            inst.closedTileKind = ev.trap.createdTerrain.value_or(0);
            inst.openTileKind = 0;
            inst.state = (terrainEv == "creation") ? DoorState::open : DoorState::closed;
            inst.lockMode = DoorLockMode::scriptSealed;
            (void)addDoor(std::move(inst));
            ++added;
        }
    }
    return added;
}

std::size_t DoorGateSystem::applyScenarioTrap(const ScenarioTrapAction& trap,
                                              DoorStepResult* out) {
    const std::string terrainEv = asciiLower(trim(trap.terrainEvent));
    if (terrainEv != "destruction" && terrainEv != "creation")
        return 0u;

    std::vector<std::uint32_t> matchedIds;
    if (!trap.trapTargetLocation.empty()) {
        for (const auto& d : doors_) {
            if (eqIgnoreCase(d.locationName, trap.trapTargetLocation))
                matchedIds.push_back(d.id);
        }
    }
    if (matchedIds.empty() && trap.resolvedTargetLocation.has_value()) {
        const Point pt = *trap.resolvedTargetLocation;
        for (const auto& d : doors_) {
            if (d.containsFootprintXY(pt) || d.distanceXY(pt) <= 1)
                matchedIds.push_back(d.id);
        }
    }

    std::size_t applied = 0;
    for (std::uint32_t id : matchedIds) {
        if (terrainEv == "destruction") {
            if (destroyDoor(id, out))
                ++applied;
        } else if (terrainEv == "creation") {
            if (sealByScript(id, trap.createdTerrain, out))
                ++applied;
        }
    }
    return applied;
}

Bytes encodeDoorSystemState(const DoorGateSystem& system) {
    DoorWriter w;
    for (std::uint8_t b : kDoorMagic)
        w.u8(b);
    w.u32(kDoorVersion);
    w.u64(system.tick_);
    w.u32(system.nextDoorId_);
    need(system.doors_.size() <= DoorGateSystem::kMaxDoors, "door count exceeds limit");
    w.u32(static_cast<std::uint32_t>(system.doors_.size()));
    for (const auto& d : system.doors_) {
        w.u32(d.id);
        w.u32(d.doorTypeId);
        w.str(d.name);
        w.str(d.locationName);
        w.i32(d.minCorner.x);
        w.i32(d.minCorner.y);
        w.i32(d.minCorner.z);
        w.i32(d.maxCorner.x);
        w.i32(d.maxCorner.y);
        w.i32(d.maxCorner.z);
        w.i32(d.tileHeight);
        w.i32(d.closedTileKind);
        w.i32(d.openTileKind);
        w.u8(static_cast<std::uint8_t>(d.state));
        w.u8(static_cast<std::uint8_t>(d.lockMode));
        w.optI32(d.requiredObjectNum);
        w.u8(d.consumeKeyOnUnlock ? 1u : 0u);
        w.optI32(d.allowedOwner);
        w.u8(d.proximityAutoOpen ? 1u : 0u);
        w.i32(d.proximityRadius);
        w.u32(d.autoCloseDelayTicks);
        w.u32(d.transitionRemainingTicks);
        w.u32(d.clearTicksSinceOpen);
    }
    return w.out;
}

DoorGateSystem decodeDoorSystemState(const Bytes& bytes, DoorCatalog catalog) {
    need(bytes.size() <= kMaxDoorBytes, "door checkpoint exceeds byte limit");
    DoorReader r{bytes, 0};
    for (std::uint8_t expected : kDoorMagic)
        need(r.u8() == expected, "invalid door checkpoint magic");
    need(r.u32() == kDoorVersion, "unsupported door checkpoint version");

    DoorGateSystem sys(std::move(catalog));
    sys.tick_ = r.u64();
    sys.nextDoorId_ = r.u32();
    const std::uint32_t count = r.u32();
    need(count <= DoorGateSystem::kMaxDoors, "door checkpoint count exceeds limit");
    sys.doors_.reserve(count);

    std::uint32_t maxSeenId = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        DoorInstance d;
        d.id = r.u32();
        need(d.id > 0u, "door checkpoint contains zero door id");
        for (const auto& prev : sys.doors_)
            need(prev.id != d.id, "duplicate door id in door checkpoint");
        maxSeenId = std::max(maxSeenId, d.id);
        d.doorTypeId = r.u32();
        d.name = r.str();
        d.locationName = r.str();
        d.minCorner.x = r.i32();
        d.minCorner.y = r.i32();
        d.minCorner.z = r.i32();
        d.maxCorner.x = r.i32();
        d.maxCorner.y = r.i32();
        d.maxCorner.z = r.i32();
        need(d.minCorner.x <= d.maxCorner.x && d.minCorner.y <= d.maxCorner.y &&
                 d.minCorner.z == d.maxCorner.z,
             "invalid door footprint in checkpoint");
        need(d.maxCorner.x - d.minCorner.x < DoorGateSystem::kMaxFootprintSpan &&
                 d.maxCorner.y - d.minCorner.y < DoorGateSystem::kMaxFootprintSpan,
             "door footprint span exceeds limit");
        d.tileHeight = r.i32();
        need(d.tileHeight >= 1 && d.tileHeight <= DoorGateSystem::kMaxTileHeight,
             "door tileHeight out of range in checkpoint");
        d.closedTileKind = r.i32();
        d.openTileKind = r.i32();
        const std::uint8_t rawState = r.u8();
        need(rawState <= static_cast<std::uint8_t>(DoorState::destroyed),
             "invalid DoorState in checkpoint");
        d.state = static_cast<DoorState>(rawState);
        const std::uint8_t rawLock = r.u8();
        need(rawLock <= static_cast<std::uint8_t>(DoorLockMode::scriptSealed),
             "invalid DoorLockMode in checkpoint");
        d.lockMode = static_cast<DoorLockMode>(rawLock);
        d.requiredObjectNum = r.optI32();
        d.consumeKeyOnUnlock = r.flag();
        d.allowedOwner = r.optI32();
        d.proximityAutoOpen = r.flag();
        d.proximityRadius = r.i32();
        need(d.proximityRadius >= 0 && d.proximityRadius <= 16,
             "door proximityRadius out of range in checkpoint");
        d.autoCloseDelayTicks = r.u32();
        d.transitionRemainingTicks = r.u32();
        d.clearTicksSinceOpen = r.u32();
        sys.doors_.push_back(std::move(d));
    }
    need(sys.nextDoorId_ > maxSeenId, "door checkpoint nextDoorId invariant violated");
    need(r.pos == bytes.size(), "trailing bytes in door checkpoint");
    return sys;
}

} // namespace mnm::game
