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

// Stitched map section entry stored in RegionManager::Save (0x00542d81,
// 36 * 0x124 bytes at maintenance tail + 0x3f28). Used by RegionManager::FindSection
// (0x0053f980), CollapseManager::Update (0x0046f880), and EVT trap rotation (0x0056a429).
struct SavedWorldMapSection {
    std::int32_t x0 = 0;
    std::int32_t y0 = 0;
    std::int32_t x1 = 0;
    std::int32_t y1 = 0;
    std::int32_t rotation = 0;
    std::string name;
    std::int32_t sectionId = 0;
    std::int32_t collapseBudget = 512; // +0x118 (0x41d5 - 0x40bd), clamped to 0x200 at 0x0046f887
    std::int32_t field11c = -1;        // +0x11c (map header +0x44)
    std::int32_t field120 = -1;        // +0x120 (map header +0x48)
};

// Complete template-free PE32 World::Save (0x004713a0) synthesis input.
// Builds a self-contained SavedWorld byte stream (`worldTail`) from scratch
// without requiring any base Wine `.sav` template file.
struct SavedWorldSynthesisInput {
    std::string mapPath; // e.g. "Realms\\Celtic\\Forest" (Win32 backslashes)
    std::array<std::uint32_t, 4> globals4{1u, 0u, 0u, 0u};
    std::uint32_t worldTick = 0u;
    std::uint32_t mapWidth = 0u;
    std::uint32_t mapHeight = 0u;
    std::uint32_t mapDepth = 0u;
    std::uint32_t waterLevel = 0u;
    std::vector<SavedWorldMapCell> mapCells;
    // Places of Power (up to 15): {x, y, z, owner, manaValue}.
    std::vector<std::array<std::int32_t, 5>> placesOfPower;
    std::vector<std::array<std::int32_t, 3>> manaSpriteRespawnCells;
    std::uint32_t activeManaSpriteCount = 0u;
    bool hasMapObservationIntel = false;
    std::array<std::array<std::int32_t, 8>, 15> mapPopHolders1b0{};
    std::array<std::array<std::uint32_t, 8>, 15> mapPopTimers390{};
    // Persistent 3D FOW shroud grid (size == mapWidth * mapHeight * ((mapDepth+1)/2)).
    // If empty, initialized to all -127 (unexplored).
    std::vector<std::int8_t> mapShroudGrid;
    std::vector<SavedWorldEventArea> mapEventAreas;
    std::vector<SavedWorldLightningSegment> lightningSegments;
    std::vector<SavedWorldStateSlot> stateSlots;
    std::vector<SavedWorldCreature> creatures;
    std::optional<SavedWorldCreatureSchedulerPatch> creatureScheduler;
    std::vector<SavedWorldEffect> effects;
    std::vector<SavedWorldObject> worldObjects;
    std::vector<SavedWorldNavigationRegion> navigationRegions;
    std::vector<SavedWorldMapSection> mapSections;
    std::vector<SavedWorldMagicMistColumn> magicMistColumns;
    std::uint32_t magicMistPhase = 0u;
    std::vector<std::array<std::uint8_t, 0x47cu>> rawEvents;
    std::uint32_t nextManaSpriteRegenTick = 5000u;
    std::uint32_t savedMaxManaSprites = 0u;
    std::uint32_t savedManaSpriteRegenRate = 5000u;
    std::uint32_t cameraZoom = 2u;
    std::uint32_t cameraRotation = 0u;
};

PersistenceResult<Bytes> synthesizeSavedWorld(
    const SavedWorldSynthesisInput& input);

// Complete template-free PE32 Version-20 SavedGame (0x004ea5a0) synthesis input.
// Builds a full retail-compatible SavedGame (decodeSavedGame / decodeSavedCampaign /
// decodeSavedWorld / Chaos.exe Game::Load + World::Load) with zero template .sav.
struct SavedGameSynthesisInput {
    std::string realmName = "Celtic";
    std::string realmConfigPath; // defaults to "realms\\<realm>\\<realm>.CFG"
    std::string nextRealmPath;   // defaults to canonical next realm path
    std::int32_t playerWizardIndex = 0;
    std::int32_t wizardCount = 9;
    std::int32_t lastRegion = 9;
    std::uint32_t gameMode = 5u;
    std::uint32_t difficulty = 1u;
    std::uint32_t battleRegionId = 1u;
    std::uint32_t battlePrngSeed = 18u;
    std::optional<RealmConfig> realmConfig;
    std::string playerName = "Cornelius";
    std::string playerAnimationFile = "noname";
    std::int32_t playerMaxMana = 50;
    std::int32_t playerMaxHealth = 200;
    std::int32_t playerControlLimit = 15;
    std::int32_t playerMagicResistance = 45;
    std::int32_t playerIntelligence = 45;
    std::uint32_t playerExperience = 0u;
    std::array<std::int32_t, 9> playerAiWeights{100, 100, 100, 100, 100, 25, 100, 100, 100};
    std::array<std::uint32_t, 3> playerTalismans{1u, 1u, 1u};
    std::vector<std::uint32_t> playerIngredients;
    std::vector<std::uint32_t> playerUnlockedSpells;
    std::vector<SavedScriptCharacter> scriptCharacters;
    std::vector<std::uint32_t> activeFlags;
    std::vector<std::uint32_t> completedRegionFlags;
    SavedWorldSynthesisInput world;
};

PersistenceResult<SavedGame> synthesizeSavedGame(
    const SavedGameSynthesisInput& input);

} // namespace mnm::assets
