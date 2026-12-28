#pragma once
#include "save_world.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace mnm::assets {

struct CreatureRoundtripDiff {
    std::uint32_t creatureId = 0u;
    std::uint32_t speciesId = 0u;
    bool origActive = false;
    bool encodedActive = false;
    std::size_t origBytes = 0u;
    std::size_t encodedBytes = 0u;
    std::size_t mismatchBytes = 0u;
    std::vector<std::size_t> sampleMismatchOffsets;
};

struct EffectRoundtripDiff {
    std::uint32_t effectId = 0u;
    std::uint32_t effectType = 0u;
    bool origActive = false;
    bool encodedActive = false;
    std::size_t origBytes = 0u;
    std::size_t encodedBytes = 0u;
    std::size_t mismatchBytes = 0u;
    std::vector<std::size_t> sampleMismatchOffsets;
};

struct ObjectRoundtripDiff {
    std::uint32_t objectId = 0u;
    std::uint32_t objectType = 0u;
    bool origActive = false;
    bool encodedActive = false;
    std::size_t origBytes = 0u;
    std::size_t encodedBytes = 0u;
    std::size_t mismatchBytes = 0u;
    std::vector<std::size_t> sampleMismatchOffsets;
};

struct WorldReencodeReport {
    std::uint32_t worldTick = 0u;
    std::size_t totalSlots = 0u;
    std::size_t activeSlots = 0u;
    std::size_t exactMatchSlots = 0u;
    std::size_t sizeMismatchSlots = 0u;
    std::size_t byteMismatchSlots = 0u;
    std::size_t effectTotalSlots = 0u;
    std::size_t effectActiveSlots = 0u;
    std::size_t effectExactMatchSlots = 0u;
    std::size_t effectSizeMismatchSlots = 0u;
    std::size_t effectByteMismatchSlots = 0u;
    std::size_t objectTotalSlots = 0u;
    std::size_t objectActiveSlots = 0u;
    std::size_t objectExactMatchSlots = 0u;
    std::size_t objectSizeMismatchSlots = 0u;
    std::size_t objectByteMismatchSlots = 0u;
    std::size_t origWorldBytes = 0u;
    std::size_t encodedWorldBytes = 0u;
    std::vector<CreatureRoundtripDiff> diffs;
    std::vector<EffectRoundtripDiff> effectDiffs;
    std::vector<ObjectRoundtripDiff> objectDiffs;
};

struct WorldReencodeResult {
    Bytes worldTail;
    WorldReencodeReport report;
};

// Re-encode every creature slot in `world` from scratch using Native's
// `encodeSavedWorldCreature` (no raw creature byte copying) and splice the
// regenerated creature stream back into `world.raw`.
// If `overrideCreatures` is non-null, active creature states are taken from it
// keyed by `creatureId`; otherwise `world.creatures` is used.
PersistenceResult<WorldReencodeResult> reencodeSavedWorldCreatures(
    const SavedWorld& world,
    const std::vector<SavedWorldCreature>* overrideCreatures = nullptr);

// Optional creature-scheduler tail update in CreatureManager::Save (16*4 bytes).
struct SavedWorldCreatureSchedulerPatch {
    std::optional<std::uint32_t> cursor;
    std::optional<std::uint32_t> phase20;
    std::optional<std::uint32_t> visPhase;
    std::optional<std::uint32_t> phase90;
    bool clearPendingRoute = false;
};

// Optional live-world patch specification applied on top of `world.raw`
// (world tick, map cells, shroud grid, diplomacy state slots, Magic Mist columns,
// events, creatures, effects, world objects).
struct SavedWorldLivePatch {
    std::optional<std::uint32_t> worldTick;
    const std::vector<SavedWorldMapCell>* mapCells = nullptr;
    const std::vector<std::int8_t>* mapShroudGrid = nullptr;
    const std::vector<SavedWorldStateSlot>* stateSlots = nullptr;
    const std::vector<SavedWorldMagicMistColumn>* magicMistColumns = nullptr;
    std::optional<std::uint32_t> magicMistPhase;
    const std::vector<SavedWorldEvent>* events = nullptr;
    const std::vector<SavedWorldCreature>* creatures = nullptr;
    const std::vector<SavedWorldEffect>* effects = nullptr;
    bool reencodeAllEffects = false;
    const std::vector<SavedWorldObject>* worldObjects = nullptr;
    bool reencodeAllWorldObjects = false;
    std::optional<SavedWorldCreatureSchedulerPatch> creatureScheduler;
};

PersistenceResult<WorldReencodeResult> applySavedWorldLivePatch(
    const SavedWorld& world,
    const SavedWorldLivePatch& patch);

} // namespace mnm::assets
