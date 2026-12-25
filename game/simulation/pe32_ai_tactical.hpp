#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace mnm::game {

// PE32 Task Kind 7 Cautious Attack Execution (0x00433CD0..0x0043435F) and
// Brain1 Tactical Spell-Aiming Helpers (0x00414180, 0x00413940, 0x00412630).

// ===========================================================================
// PE32 Task Kind 7 Cautious Attack Execution (0x00433CD0..0x0043435F)
// ===========================================================================
struct Pe32AiKind7Member {
    std::uint32_t slot = 0u;
    std::uint32_t species = 0u;
    bool isWizard = false;
    bool isUndead = false;
    bool isMeleeUnit = true;      // true when FireRange == 0 (or Dragon melee flag)
    bool hasRangedAttack = false; // 0x00505CF0 > 0
    bool isBusy = false;          // non-wizard 0x0051E470 != 0
    bool dirty = false;           // +0x932 != 0
    bool exceedsDanger = false;   // 0x0052A430 != 0
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    std::int32_t combatValue = 0; // +0x91E
};

struct Pe32AiKind7Enemy {
    std::uint32_t slot = 0u;
    std::uint32_t species = 0u;
    bool isWizard = false;
    bool isUndead = false;
    std::int32_t health = 1;      // +0xE4
    std::int32_t combatValue = 0; // +0x91E
    bool targetOwnedByUs = false; // 0x0052A310(enemy)->owner == ourOwner
    bool targetIsWizard = false;
    bool targetIsRanged = false;
};

struct Pe32AiKind7Input {
    std::vector<Pe32AiKind7Member> members;
    std::vector<Pe32AiKind7Enemy> enemies;
    std::int32_t targetCenterX = 0;
    std::int32_t targetCenterY = 0;
    std::int32_t targetCenterZ = 0;
    bool wizardInDanger = false; // 0x0052A3A0(ownerWizard) != 0
};

enum class Pe32AiKind7ActionKind : std::uint8_t {
    none = 0,
    stop = 1,
    attack = 2,
    advance = 3,
};

struct Pe32AiKind7Action {
    std::uint32_t memberSlot = 0u;
    Pe32AiKind7ActionKind kind = Pe32AiKind7ActionKind::none;
    std::uint32_t targetEnemySlot = 0u;
};

struct Pe32AiKind7Result {
    bool continued = false;
    bool abortedByDanger = false;
    bool abortedByWizardDanger = false;
    bool abortedByArrival = false;
    std::int32_t cohesionMidSq = 0;
    std::int32_t wizardStandOffSq = 0;
    std::int32_t meleeHoldSq = 0;
    std::vector<Pe32AiKind7Action> actions;
};

Pe32AiKind7Result pe32AiExecuteKind7CautiousAttack(const Pe32AiKind7Input& input);

// ===========================================================================
// PE32 Brain1 Tactical Spell-Aiming Helpers (0x00414180, 0x00413940, 0x00412630)
// ===========================================================================
struct Pe32AiGridCell {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
};

struct Pe32AiChokepointResult {
    bool found = false;
    Pe32AiGridCell cell{};
    std::int32_t corridorWidth = 0;
};

using Pe32AiStepPassableFn = std::function<bool(
    std::int32_t fromX, std::int32_t fromY, std::int32_t fromZ,
    std::int32_t toX, std::int32_t toY, std::int32_t toZ)>;

Pe32AiChokepointResult pe32AiFindChokepointAlongPath(
    const std::vector<Pe32AiGridCell>& path,
    Pe32AiGridCell anchor,
    std::int32_t minDistFromAnchor,
    std::int32_t maxSearchWidth,
    const Pe32AiStepPassableFn& stepPassable,
    std::int32_t mapWidthTiles = 0,
    std::int32_t mapHeightTiles = 0);

inline constexpr std::int32_t kPe32AiClusterMaxMetric = 100; // 0x64

struct Pe32AiClusterUnit {
    std::uint32_t slot = 0u;
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    bool canFly = false;
    std::int32_t weight = 1;
    std::int32_t region = -1; // Exact 0x00413c6e regional node ID (-1 => line fallback)
};

struct Pe32AiUnitCluster {
    Pe32AiGridCell centroid{};
    std::int32_t spread = 0;
    bool canFly = false;
    std::int32_t totalWeight = 0;
    std::int32_t region = -1;
    std::vector<std::uint32_t> members;
};

using Pe32AiPairReachableFn =
    std::function<bool(Pe32AiGridCell a, Pe32AiGridCell b, bool canFly)>;
using Pe32AiRegionMidpointFn =
    std::function<std::int32_t(std::int32_t regA, std::int32_t regB)>;

std::vector<Pe32AiUnitCluster> pe32AiClusterOwnerUnits(
    const std::vector<Pe32AiClusterUnit>& units,
    const Pe32AiPairReachableFn& pairReachable = {},
    std::int32_t mapWidthTiles = 0,
    std::int32_t mapHeightTiles = 0,
    const Pe32AiRegionMidpointFn& regionMidpoint = {});

// 0x004EACC0 8-way compass direction (0..7) matching 0x005D85D0 / 0x005D8610 tables.
std::int32_t pe32AiCompassDirection8(std::int32_t dx, std::int32_t dy) noexcept;

struct Pe32AiSlothCandidate {
    std::uint32_t slot = 0u;
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    bool alreadySlowed = false; // +0x77C in PE32 (status778 in pure-native)
};

std::vector<std::uint32_t> pe32AiCollectSlothConeTargets(
    Pe32AiGridCell casterPos,
    Pe32AiGridCell aimPos,
    std::int32_t radiusTiles,
    const std::vector<Pe32AiSlothCandidate>& candidates,
    std::int32_t mapWidthTiles = 0,
    std::int32_t mapHeightTiles = 0);

} // namespace mnm::game
