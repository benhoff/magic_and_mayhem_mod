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
    // Exclude floor buttons/switches/levers/graphics whose names mention the gate/door
    // they actuate (e.g. Medieval R7 "M102 Gate Button" / "Change switch graphic").
    if (low.find("button") != std::string::npos ||
        low.find("switch") != std::string::npos ||
        low.find("lever") != std::string::npos ||
        low.find("graphic") != std::string::npos) {
        return false;
    }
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
    const std::size_t maxDoors = static_cast<std::size_t>(
        pe32DoorClampCount(static_cast<std::int32_t>(cfg.doors.size())));
    out.specs.reserve(maxDoors);
    for (std::size_t i = 0; i < maxDoors; ++i) {
        const auto& def = cfg.doors[i];
        DoorRuleSpec spec;
        spec.doorTypeId = def.id;
        const std::int32_t clampedH = pe32DoorClampHeight(def.height > 0 ? def.height : 4);
        spec.tileHeight = std::clamp(clampedH > 0 ? clampedH : 1, 1, DoorGateSystem::kMaxTileHeight);
        spec.openAnim = pe32DoorClampU16Cap(def.openAnim);
        spec.closeAnim = pe32DoorClampU16Cap(def.closeAnim);
        spec.soundNum = pe32DoorClampU16Cap(def.soundNum);
        if (def.requiredObjectNum.has_value())
            spec.requiredObjectNum = pe32DoorClampU16Cap(*def.requiredObjectNum);
        else
            spec.requiredObjectNum = std::nullopt;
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

std::int32_t DoorInstance::effectiveTileHeight() const {
    // Exact Chaos.exe 0x004f372c..0x004f37c4: Map::OpenDoor computes limit = Height * spanMultiplier
    // AND increments acc += spanMultiplier per slice (z += 1), clearing exactly Height slices.
    const std::int32_t baseH = std::max<std::int32_t>(1, tileHeight);
    return std::min<std::int32_t>(baseH, DoorGateSystem::kMaxTileHeight);
}

std::uint16_t DoorInstance::pe32TileFlags() const {
    if (state == DoorState::open || state == DoorState::destroyed ||
        lockMode == DoorLockMode::scriptSealed) {
        return 0u;
    }
    if (lockMode == DoorLockMode::keyObject)
        return kPe32DoorTileFlagLocked;
    return kPe32DoorTileFlagUnlocked;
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
    const std::int32_t h = effectiveTileHeight();
    return containsFootprintXY(p) &&
           p.z >= minCorner.z && p.z < minCorner.z + h;
}

bool DoorInstance::isOrthogonallyAdjacentXY(const DoorInstance& other,
                                            std::int32_t mapWidth,
                                            std::int32_t mapHeight) const {
    if (minCorner.z != other.minCorner.z)
        return false;
    auto wrapCoord = [](std::int32_t v, std::int32_t span) -> std::int32_t {
        if (span <= 0)
            return v;
        std::int32_t r = v % span;
        return r < 0 ? r + span : r;
    };
    const bool overlapX = minCorner.x <= other.maxCorner.x && other.minCorner.x <= maxCorner.x;
    const bool overlapY = minCorner.y <= other.maxCorner.y && other.minCorner.y <= maxCorner.y;
    const bool touchX =
        (maxCorner.x + 1 == other.minCorner.x) ||
        (other.maxCorner.x + 1 == minCorner.x) ||
        (mapWidth > 0 &&
         (wrapCoord(maxCorner.x + 1, mapWidth) == wrapCoord(other.minCorner.x, mapWidth) ||
          wrapCoord(other.maxCorner.x + 1, mapWidth) == wrapCoord(minCorner.x, mapWidth)));
    const bool touchY =
        (maxCorner.y + 1 == other.minCorner.y) ||
        (other.maxCorner.y + 1 == minCorner.y) ||
        (mapHeight > 0 &&
         (wrapCoord(maxCorner.y + 1, mapHeight) == wrapCoord(other.minCorner.y, mapHeight) ||
          wrapCoord(other.maxCorner.y + 1, mapHeight) == wrapCoord(minCorner.y, mapHeight)));
    return (touchX && overlapY) || (touchY && overlapX);
}

std::int32_t DoorInstance::distanceXY(Point p) const {
    const std::int64_t dx =
        p.x < minCorner.x ? (static_cast<std::int64_t>(minCorner.x) - p.x)
        : (p.x > maxCorner.x ? (static_cast<std::int64_t>(p.x) - maxCorner.x) : 0);
    const std::int64_t dy =
        p.y < minCorner.y ? (static_cast<std::int64_t>(minCorner.y) - p.y)
        : (p.y > maxCorner.y ? (static_cast<std::int64_t>(p.y) - maxCorner.y) : 0);
    return static_cast<std::int32_t>(std::min<std::int64_t>(
        std::max(dx, dy), std::numeric_limits<std::int32_t>::max()));
}

std::vector<Point> DoorInstance::occupiedCells() const {
    std::vector<Point> cells;
    const std::int32_t h = effectiveTileHeight();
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
    const std::int32_t h = door.effectiveTileHeight();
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
    need(static_cast<std::int64_t>(maxPt.x) - static_cast<std::int64_t>(minPt.x) <
                 kMaxFootprintSpan &&
             static_cast<std::int64_t>(maxPt.y) - static_cast<std::int64_t>(minPt.y) <
                 kMaxFootprintSpan,
         "door footprint exceeds maximum span");
    need(maxPt.x < std::numeric_limits<std::int32_t>::max() &&
             maxPt.y < std::numeric_limits<std::int32_t>::max() &&
             minPt.z > std::numeric_limits<std::int32_t>::min() &&
             static_cast<std::int64_t>(minPt.z) + kMaxTileHeight + 1 <=
                 std::numeric_limits<std::int32_t>::max(),
         "door coordinates out of range");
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
    if (pe32RulesEnabled_)
        return tryOpenPe32(doorId, actor, out, false);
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

void DoorGateSystem::openOrthogonalNeighborsPe32(std::uint32_t seedDoorId,
                                                 const std::string& actorName,
                                                 DoorStepResult* out) {
    // Exact 0x004F35D0 recursive 4-neighbor orthogonal door chain clearing.
    std::vector<std::uint32_t> frontier{seedDoorId};
    for (std::size_t head = 0; head < frontier.size(); ++head) {
        const auto* current = findDoor(frontier[head]);
        if (!current)
            continue;
        const DoorInstance snapshot = *current;
        for (auto& neighbor : doors_) {
            if (neighbor.id == snapshot.id ||
                neighbor.state == DoorState::open ||
                neighbor.state == DoorState::destroyed ||
                neighbor.lockMode == DoorLockMode::scriptSealed) {
                continue;
            }
            if (!snapshot.isOrthogonallyAdjacentXY(neighbor, mapWidth_, mapHeight_))
                continue;
            neighbor.lockMode = DoorLockMode::unlocked;
            neighbor.state = DoorState::open;
            neighbor.transitionRemainingTicks = 0u;
            neighbor.clearTicksSinceOpen = 0u;
            emitEvent(neighbor.id, DoorEventKind::opened, 0, kPe32DoorHardcodedSoundId,
                      std::nullopt, actorName, out);
            emitTerrainDeltas(neighbor, true, out);
            frontier.push_back(neighbor.id);
        }
    }
}

bool DoorGateSystem::actorMatchesPe32Proximity(const DoorInstance& door,
                                               const DoorActorProbe& actor) const {
    const auto& offsets =
        actor.footprint2x2 ? kPe32DoorProximity2x2Offsets : kPe32DoorProximity1x1Offsets;
    const std::int32_t h = door.effectiveTileHeight();
    if (actor.position.z < door.minCorner.z - 1 ||
        actor.position.z >= door.minCorner.z + h + 1) {
        return false;
    }
    auto wrapCoord = [](std::int64_t v, std::int32_t span) -> std::int32_t {
        if (span <= 0) {
            return static_cast<std::int32_t>(std::clamp<std::int64_t>(
                v, std::numeric_limits<std::int32_t>::min(),
                std::numeric_limits<std::int32_t>::max()));
        }
        std::int64_t r = v % static_cast<std::int64_t>(span);
        return static_cast<std::int32_t>(r < 0 ? r + span : r);
    };
    for (const auto& [dx, dy] : offsets) {
        const std::int64_t px = static_cast<std::int64_t>(actor.position.x) + dx;
        const std::int64_t py = static_cast<std::int64_t>(actor.position.y) + dy;
        const Point probe{
            wrapCoord(px, mapWidth_),
            wrapCoord(py, mapHeight_),
            door.minCorner.z};
        if (door.containsFootprintXY(probe))
            return true;
    }
    return false;
}

DoorInteractionResult DoorGateSystem::tryOpenPe32(std::uint32_t doorId,
                                                  const DoorActorProbe& actor,
                                                  DoorStepResult* out,
                                                  bool cheatOverride) {
    auto* door = findDoorMutable(doorId);
    if (!door)
        return DoorInteractionResult::notFound;
    if (door->state == DoorState::destroyed)
        return DoorInteractionResult::destroyed;
    if (door->state == DoorState::open || door->state == DoorState::opening)
        return DoorInteractionResult::alreadyOpen;

    if (!actor.alive ||
        (door->allowedOwner.has_value() && actor.owner != *door->allowedOwner)) {
        return DoorInteractionResult::unauthorizedOwner;
    }
    if (door->lockMode == DoorLockMode::scriptSealed) {
        emitEvent(door->id, DoorEventKind::blockedScriptSealed, 0, 0,
                  std::nullopt, actor.actorName, out);
        return DoorInteractionResult::lockedScriptSealed;
    }

    std::vector<Pe32DoorInventorySlot> inv;
    inv.reserve(actor.carriedObjects.size());
    for (std::int32_t objId : actor.carriedObjects)
        inv.push_back({objId, true});

    const std::uint16_t flags = door->pe32TileFlags();
    const auto check = pe32DoorCanOpenTile(flags, actor.speciesId, inv, cheatOverride);
    if (!check.canOpen) {
        const auto fallbackKey = door->requiredObjectNum.value_or(kPe32DoorKeySingleUseObjectId);
        emitEvent(door->id, DoorEventKind::blockedMissingKey, 0, 0,
                  fallbackKey, actor.actorName, out);
        return DoorInteractionResult::lockedMissingKey;
    }

    bool unlockedNow = false;
    if (door->lockMode == DoorLockMode::keyObject) {
        const std::optional<std::int32_t> usedKey =
            check.matchedInventorySlot.has_value()
                ? std::optional<std::int32_t>(inv[*check.matchedInventorySlot].objectId)
                : std::nullopt;
        door->lockMode = DoorLockMode::unlocked;
        unlockedNow = true;
        emitEvent(door->id, DoorEventKind::unlocked, 0, kPe32DoorHardcodedSoundId,
                  usedKey, actor.actorName, out);
        if (usedKey.has_value() && door->consumeKeyOnUnlock) {
            emitEvent(door->id, DoorEventKind::keyConsumed, 0, 0,
                      usedKey, actor.actorName, out);
            if (out)
                out->consumedKeys.emplace_back(actor.actorName, *usedKey);
        }
    }

    // Exact 0x004F35D0: immediate tile clear + hardcoded sound 813 + recursive
    // 4-neighbor orthogonal door chain opening.
    door->state = DoorState::open;
    door->transitionRemainingTicks = 0u;
    door->clearTicksSinceOpen = 0u;
    emitEvent(door->id, DoorEventKind::opened, 0, kPe32DoorHardcodedSoundId,
              std::nullopt, actor.actorName, out);
    emitTerrainDeltas(*door, true, out);
    openOrthogonalNeighborsPe32(door->id, actor.actorName, out);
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

bool DoorGateSystem::restoreDoorState(std::uint32_t doorId,
                                      DoorState state,
                                      DoorLockMode lockMode,
                                      DoorStepResult* out) {
    auto* door = findDoorMutable(doorId);
    if (!door)
        return false;
    const bool wasPassable = !door->blocksPassage();
    door->state = state;
    door->lockMode = lockMode;
    door->transitionRemainingTicks = 0u;
    door->clearTicksSinceOpen = 0u;
    const bool nowPassable = !door->blocksPassage();
    if (nowPassable != wasPassable)
        emitTerrainDeltas(*door, nowPassable, out);
    return true;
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
            const std::int32_t h = door.effectiveTileHeight();
            for (const auto& actor : actors) {
                if (!actor.alive)
                    continue;
                if (pe32RulesEnabled_) {
                    if (!actorMatchesPe32Proximity(door, actor))
                        continue;
                } else {
                    if (door.distanceXY(actor.position) > door.proximityRadius)
                        continue;
                    if (actor.position.z < door.minCorner.z - 1 ||
                        actor.position.z >= door.minCorner.z + h + 1)
                        continue;
                }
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
        const auto terrainEventKind = pe32TrapParseTerrainEvent(*ev.trap.terrainEvent);
        if (terrainEventKind == Pe32TrapTerrainEvent::None)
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
            inst.minCorner = {std::min(box.minPoint.x, box.maxPoint.x),
                              std::min(box.minPoint.y, box.maxPoint.y),
                              std::min(box.minPoint.z, box.maxPoint.z)};
            inst.maxCorner = {std::max(box.minPoint.x, box.maxPoint.x),
                              std::max(box.minPoint.y, box.maxPoint.y),
                              std::max(box.minPoint.z, box.maxPoint.z)};
            // Clamp oversized trigger boxes safely so footprint span invariant holds.
            if (static_cast<std::int64_t>(inst.maxCorner.x) -
                    static_cast<std::int64_t>(inst.minCorner.x) >=
                kMaxFootprintSpan)
                inst.maxCorner.x = inst.minCorner.x + kMaxFootprintSpan - 1;
            if (static_cast<std::int64_t>(inst.maxCorner.y) -
                    static_cast<std::int64_t>(inst.minCorner.y) >=
                kMaxFootprintSpan)
                inst.maxCorner.y = inst.minCorner.y + kMaxFootprintSpan - 1;
            inst.closedTileKind = ev.trap.createdTerrain.value_or(0);
            inst.openTileKind = 0;
            inst.state = (terrainEventKind == Pe32TrapTerrainEvent::Creation)
                             ? DoorState::open
                             : DoorState::closed;
            inst.lockMode = DoorLockMode::scriptSealed;
            (void)addDoor(std::move(inst));
            ++added;
        }
    }
    return added;
}

std::size_t DoorGateSystem::applyScenarioTrap(const ScenarioTrapAction& trap,
                                              DoorStepResult* out) {
    const auto terrainEventKind = pe32TrapParseTerrainEvent(trap.terrainEvent);
    if (terrainEventKind == Pe32TrapTerrainEvent::None)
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
        if (terrainEventKind == Pe32TrapTerrainEvent::Destruction ||
            terrainEventKind == Pe32TrapTerrainEvent::Collapse) {
            if (destroyDoor(id, out))
                ++applied;
        } else if (terrainEventKind == Pe32TrapTerrainEvent::Creation) {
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
        need(static_cast<std::int64_t>(d.maxCorner.x) -
                     static_cast<std::int64_t>(d.minCorner.x) <
                 DoorGateSystem::kMaxFootprintSpan &&
             static_cast<std::int64_t>(d.maxCorner.y) -
                     static_cast<std::int64_t>(d.minCorner.y) <
                 DoorGateSystem::kMaxFootprintSpan,
             "door footprint span exceeds limit");
        need(d.maxCorner.x < std::numeric_limits<std::int32_t>::max() &&
                 d.maxCorner.y < std::numeric_limits<std::int32_t>::max() &&
                 d.minCorner.z > std::numeric_limits<std::int32_t>::min() &&
                 static_cast<std::int64_t>(d.minCorner.z) + DoorGateSystem::kMaxTileHeight + 1 <=
                     std::numeric_limits<std::int32_t>::max(),
             "door coordinates out of range in checkpoint");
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
