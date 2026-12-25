#pragma once

#include "pe32_ai_tactical.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mnm::game {

// PE32 AI Wizard Loadout Scorer & Trial Optimizer (0x00579D30, 0x00579F70),
// Map::GetWizardStartPos (0x004F09E0), World::DeployBattleWizards (0x00470500),
// and Effect::SpawnScriptedWizard (0x0048F930).

// ===========================================================================
// PE32 AI Wizard Talisman/Spellbook Loadout Scorer & Trial Optimizer
// ===========================================================================
inline constexpr std::uint32_t kPe32AiCreatureRoleScout = 0x1u;
inline constexpr std::uint32_t kPe32AiCreatureRoleAttacker = 0x2u;
inline constexpr std::uint32_t kPe32AiCreatureRoleDefender = 0x4u;
inline constexpr std::size_t kPe32AiLoadoutMaxOwnedItems = 25u; // 0x19

std::uint32_t pe32ParseAiCreatureCategory(std::string_view value) noexcept;

struct Pe32AiLoadoutSpellInfo {
    std::uint32_t manaCost = 0u;     // SpellDef +0x08 (0x006B1270)
    std::uint32_t damage = 0u;       // SpellDef +0x15D (0x006B13C5)
    bool aiOffensivePowerUp = false; // SpellDef +0x295 != 0
    bool aiDefensivePowerUp = false; // SpellDef +0x299 != 0
};

struct Pe32AiLoadoutCreatureInfo {
    bool canFly = false;           // CreatureDef +0x3C != 0 (0x006A5FBC)
    bool hasRanged = false;        // CreatureDef +0x58 != 0 (0x006A5FD8)
    std::uint32_t roleFlags = 0u;  // CreatureDef +0x595 (0x006A6515)
};

struct Pe32AiLoadoutCatalog {
    std::array<Pe32AiLoadoutSpellInfo, 104> spells{};
    std::array<Pe32AiLoadoutCreatureInfo, 28> creatures{};
    std::uint32_t gorgonShatterDamageThreshold = 10u;
    std::array<std::array<std::uint8_t, 3>, 21> recipes{};
};

std::int32_t pe32ScoreAiWizardLoadout(
    const std::vector<std::uint8_t>& spells,
    const std::vector<std::int32_t>& ownedItems,
    std::uint32_t maxMana,
    const Pe32AiLoadoutCatalog& catalog,
    const std::function<std::uint32_t()>& rngNext = {});

struct Pe32AiLoadoutTrialResult {
    std::int32_t score = 0;
    std::vector<std::uint8_t> spells;
    std::vector<std::pair<std::int32_t, std::uint8_t>> pairings;
};

Pe32AiLoadoutTrialResult pe32RunAiWizardLoadoutTrial(
    const std::vector<std::int32_t>& ownedItems,
    std::array<std::uint32_t, 3> talismanCounts,
    std::uint32_t maxMana,
    const Pe32AiLoadoutCatalog& catalog,
    const std::function<std::uint32_t()>& rngNext);

Pe32AiLoadoutTrialResult pe32OptimizeAiWizardLoadout(
    const std::vector<std::int32_t>& ownedItems,
    std::array<std::uint32_t, 3> talismanCounts,
    std::uint32_t maxMana,
    const Pe32AiLoadoutCatalog& catalog,
    std::uint32_t trials,
    const std::function<std::uint32_t()>& rngNext);

// ===========================================================================
// PE32 Map::GetWizardStartPos (0x004F09E0, GAP-1K-08)
// ===========================================================================
struct Pe32WizardStartAnchor {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    std::int32_t mode = 1;    // 1=friendly, 2=enemy, 3=multiplayer
    std::int32_t chance = 0;  // 100 => immediate pick with 0 RNG draws
    std::int32_t owner = -1;  // entry +0x18 (used when mode == 2)
    bool occupied = false;    // cell occupant != 0xffff (0x004f0af2)
};

struct Pe32WizardStartSelection {
    bool found = false;
    bool usedRelaxedPass = false;
    std::size_t anchorIndex = 0u;
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    std::uint32_t rngDraws = 0u;
};

Pe32WizardStartSelection pe32SelectWizardStartPos(
    const std::vector<Pe32WizardStartAnchor>& anchors,
    std::int32_t requestedMode,
    std::int32_t argOwner,
    const std::vector<Pe32AiGridCell>& activeWizards,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    const std::function<std::uint32_t()>& rngNext);

// ===========================================================================
// PE32 World::DeployBattleWizards Policy Plan (0x00470500, GAP-1K-18)
// ===========================================================================
struct Pe32BattleWizardDeployInput {
    std::int32_t gameMode = 1;           // ds:0x689920 (1=campaign, 2=QB/MP, 4=tutorial)
    std::int32_t demoOrStressMode = 0;   // ds:0x6e1f0c (1=demo duel, >1=10k mana stress)
    std::int32_t configuredQbMana = 100; // ds:0x6c375c
    std::int32_t mapPoPCount = 0;        // 0x4f7670()
    std::int32_t qbPlacesOfPower = 0;    // ds:0x6c3780
    std::string loadedWizardName;        // wizard+0x104
    std::string overrideWizardName = "Cornelius"; // ds:0x5da100
    std::array<bool, 8> armyActive{};
    std::array<std::int32_t, 8> armyControlCode{};
};

struct Pe32BattleWizardDeployPlan {
    bool isDemoAiDuel = false;                 // G06 (0x004706fe)
    std::string demoWizardA;
    std::string demoWizardB;
    std::int32_t effectiveQbMana = 100;        // G08 (0x004708dd)
    std::string effectiveWizardName;           // G04 (0x00470613)
    std::int32_t firstUnassignedArmyIndex = -1; // G05 (0x004706ac)
    std::int32_t activeArmyCount = 0;
    std::int32_t effectivePopCap = 0;          // G07 (0x0047089d)
    bool withinPopCap = false;                 // G07
};

Pe32BattleWizardDeployPlan pe32PlanBattleWizardDeployment(
    const Pe32BattleWizardDeployInput& in);

// ===========================================================================
// PE32 Effect::SpawnScriptedWizard (0x0048F930, EffectType 0x40, GAP-512B-36)
// ===========================================================================
enum class Pe32ScriptedWizardFailure : std::uint8_t {
    None = 0,
    InvalidEventIndex = 1,   // G01 (0x0048f977)
    WizardSlotNotFound = 2,  // G03 (0x0048fa75)
    WizardLoadFailed = 3,    // G04 (0x0048faca)
    OwnerNotFound = 4,       // G05 (0x0048faf9)
    OutOfMapBounds = 5,      // G06 (0x0048fb51)
};

struct Pe32ScriptedWizardInput {
    std::int32_t eventIndex = -1;      // effect+0x58
    std::int32_t scriptEventCount = 0; // [0x6f3a74]
    std::int32_t regionId = 0;         // [0x656620]
    std::string wizardPrefix;          // [0x6dde58]
    std::int32_t targetSubX = 0;       // effect+0x38
    std::int32_t targetSubY = 0;       // effect+0x3c
    std::int32_t targetSubZ = 0;       // effect+0x40
    std::int32_t mapWidthTiles = 0;    // [0x6c5494]
    std::int32_t mapHeightTiles = 0;   // [0x6c5498]
    std::int32_t mapDepthTiles = 0;    // [0x6c549c]
    std::uint32_t creatureCount = 0u;  // [0x6def5c]
};

struct Pe32ScriptedWizardCallbacks {
    std::function<std::optional<std::string>(std::int32_t eventIndex)> resolveEventCharacterName;
    std::function<std::string(std::int32_t slot, std::string_view wzdPath)> readWizardName;
    std::function<bool(std::int32_t slot, std::string_view wzdPath)> loadWizardProfile;
    std::function<std::int32_t(std::string_view characterName)> findOwnerByName;
    std::function<std::int32_t(std::int32_t ownerIndex,
                               std::int32_t tx,
                               std::int32_t ty,
                               std::int32_t tz)> spawnWizard;
    std::function<void(std::int32_t creatureSlot, std::int32_t eventIndex)> applyDeploymentProperties;
};

struct Pe32ScriptedWizardResult {
    bool spawned = false;
    Pe32ScriptedWizardFailure failure = Pe32ScriptedWizardFailure::None;
    std::int32_t matchedWzdSlot = 0;       // 1..9 when matched, 10 if exhausted
    std::string matchedWzdPath;            // formatted "<prefix><regionId><slot>.wzd"
    std::int32_t ownerIndex = -1;
    std::int32_t spawnTileX = 0;
    std::int32_t spawnTileY = 0;
    std::int32_t spawnTileZ = 0;
    std::int32_t spawnedCreatureSlot = -1; // [owner+0xc]
    bool clearedOwnerSecondarySlot = false; // [owner+0x10] = -1 (0x0048fb9f)
    bool appliedDeploymentProperties = false; // G07 (0x0048fba2..0x0048fbc6)
    std::uint32_t slotsProbed = 0u;
};

Pe32ScriptedWizardResult pe32SpawnScriptedWizard(
    const Pe32ScriptedWizardInput& in,
    const Pe32ScriptedWizardCallbacks& cb);

} // namespace mnm::game
