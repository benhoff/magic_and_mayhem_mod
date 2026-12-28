#pragma once

#include "pe32_spatial_types.hpp"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace mnm::game {

// PE32 parabolic ballistic throw solver, arc evaluation, moving-caster velocity lead,
// and coordinate-targeted ranged fire checks (0x004e1db0, 0x00489080, 0x00515350).

inline constexpr float kPe32BallisticGravity = 0.968999981880188f; // 0x005e15f0 (0x3f781062)
inline constexpr float kPe32BallisticPitchScale = 2.5464789867401123f; // 0x005c6264 = 8/pi (0x4022f983)

struct Pe32BallisticArcStep {
    Pe32IntVec3 nextSubPos{};
    std::int32_t pitchFrame = 2; // 0..4 (0=steep up, 2=level, 4=steep down)
    bool outOfZBounds = false;
};

struct Pe32BallisticLaunchSolution {
    bool clear = false;
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
    std::int32_t apexHeight = -1;
};

// Exact Chaos.exe 0x0057b710 / 0x00491b30 / 0x00503456 PE32 effect type & ballistic classification
// for creature & weapon ranged projectiles (SPELL_93..102).
constexpr std::uint32_t pe32CreatureProjectileEffectType(std::uint32_t spellId) noexcept {
    switch (spellId) {
    case 93u:
    case 95u:
    case 98u:
        return 4u; // DIRECTTHROW
    case 94u:
    case 96u:
    case 102u:
        return 5u; // INDIRECTTHROW
    case 97u:
    case 101u:
        return 34u; // 0x22
    case 99u:
        return 2u; // EXPLODINGMISSILE
    case 100u:
        return 46u; // 0x2e
    default:
        return 3u; // BOUNCINGMISSILE fallback
    }
}

constexpr bool pe32IsBallisticCreatureSpell(std::uint32_t spellId) noexcept {
    const std::uint32_t et = pe32CreatureProjectileEffectType(spellId);
    return et == 4u || et == 5u;
}

constexpr std::int32_t pe32DefaultCreatureProjectileRangeTiles(std::uint32_t spellId) noexcept {
    switch (spellId) {
    case 93u: return 11;
    case 94u: return 6;
    case 95u: return 7;
    case 96u: return 6;
    case 97u: return 6;
    case 98u: return 11;
    case 99u: return 16;
    case 100u: return 20;
    case 101u: return 20;
    case 102u: return 20;
    default: return 12;
    }
}

// Exact 0x004e327f..0x004e3380 moving-caster velocity lead (GAP-1K-15, #35 G08):
// When casterAction == 2 (moving), adds ((motionSpeed * 4) / (72 * dist)) * (nextWp - pos)
// to launch velocity (vx, vy, vz).
struct Pe32MovingCasterLeadInput {
    std::int32_t casterAction = 0; // 2 == moving
    std::int32_t motionSpeed = 0;  // [esi+0xb63]
    Pe32IntVec3 casterTile{};      // [esi+0x08/+0x0c/+0x10]
    Pe32IntVec3 nextWaypoint{};    // [esi+0x97f + idx*0x1c]
    std::int32_t mapWidthTiles = 0;
    std::int32_t mapHeightTiles = 0;
};

bool pe32ApplyMovingCasterVelocityLead(float& vx,
                                       float& vy,
                                       float& vz,
                                       const Pe32MovingCasterLeadInput& lead) noexcept;

// Exact Chaos.exe 0x004e2642..0x004e289f creature obstacle probe inside 0x004e1db0.
// Called for each (cx, cy, zCell) column cell along the 2D XY line before terrain checks;
// invokes blockSpan(zStartPx, zHeightPx) for any blocking non-source, non-target occupant.
using Pe32BallisticCreatureProbe = std::function<void(
    std::int32_t cx,
    std::int32_t cy,
    std::int32_t zCell,
    std::int32_t cellGx,
    std::int32_t cellGy,
    bool fineCheck,
    const std::function<void(std::int32_t zStartPx, std::int32_t zHeightPx)>& blockSpan)>;

// Exact Chaos.exe 0x004e289f..0x004e2996 coarse terrain height probe for fineCheck == false:
// returns -1 when cell is empty (kind == 0) or non-blocking (flags & 0x8000),
// otherwise returns TerrainDef[kind].classification_94 (blocking height in pixels).
using Pe32CoarseTerrainHeightProbe = std::function<std::int32_t(
    std::int32_t cx, std::int32_t cy, std::int32_t zCell)>;

// Exact 0x004e1db0 / 0x004e2e70 / 0x004e33a0 parabolic throw-arc velocity solver.
Pe32BallisticLaunchSolution pe32SolveBallisticThrowVelocity(
    Pe32IntVec3 startSub,
    Pe32IntVec3 targetSub,
    std::int32_t speed,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32VoxelSolidProbe& isVoxelBlocked = {},
    bool fineCheck = true,
    float gravity = kPe32BallisticGravity,
    const Pe32MovingCasterLeadInput* movingLead = nullptr,
    const Pe32BallisticCreatureProbe& isCreatureBlocking = {},
    const Pe32CoarseTerrainHeightProbe& coarseTerrainHeight = {});

// Exact 0x00489080..0x004891b3 parabolic position & 5-frame pitch angle computation.
Pe32BallisticArcStep pe32EvalBallisticArcStep(Pe32IntVec3 originSub,
                                              float vx,
                                              float vy,
                                              float vz,
                                              std::int32_t flightTick,
                                              std::int32_t mapDepthTiles,
                                              float gravity = kPe32BallisticGravity,
                                              float pitchScale = kPe32BallisticPitchScale);

// ===========================================================================
// PE32 Coordinate-Targeted Creature Ranged / Ballistic Fire Check
// (0x00515350, called by Status 4 0x0050CCD0)
// ===========================================================================
struct Pe32CoordRangedFireInput {
    Pe32IntVec3 shooterFinePos{};   // [esi+0x14/+0x18/+0x1c]
    std::int32_t shooterAimXY = 0;  // [creatureDef+0x198]
    std::int32_t shooterAimZ = 0;   // [creatureDef+0x19c]
    Pe32IntVec3 muzzleOffset{};     // [creatureDef + dir*12 + 0x520/0x524/0x528]
    Pe32IntVec3 targetFinePos{};    // [esp+0x114/+0x118/+0x11c]
    std::int32_t rangeFine = 0;     // FireRange << 5
    std::uint32_t rangedSpellId = 0u; // [esi+0x570]; 93..96 (0x5d..0x60) => ballistic
    std::int32_t projectileSpeed = 28; // SpellDef[spell].Speed (0x6b13bd)
    std::int32_t mapWidthTiles = 0;
    std::int32_t mapHeightTiles = 0;
    std::int32_t mapDepthTiles = 0;
};

// Optional direct-fire 0x004E1740 callback returning PE32 ray status (0 or 5 => clear).
using Pe32DirectRayCheckFn = std::function<std::int32_t(
    Pe32IntVec3 muzzleSub, Pe32IntVec3 targetSub, std::int32_t rangeFine)>;

// Exact 0x00515350 wrapper:
// - Ballistic spells 93..96 (0x5d..0x60): checks 0x004E1400 sub-tile range,
//   then runs 0x004E1DB0 parabolic throw-arc solver.
// - All other spells: runs 0x004E1740 direct-fire ray check (accepts 0 or 5),
//   defaulting to sub-tile range + 3D voxel raycast if directRayCheck is empty.
bool pe32CanCreatureFireAtPoint(
    const Pe32CoordRangedFireInput& input,
    const Pe32VoxelSolidProbe& isVoxelSolid,
    const Pe32DirectRayCheckFn& directRayCheck = {});

// ===========================================================================
// PE32 Ballistic Throw Apex Fallback & Moving-Caster Lead
// (0x004E1DB0, G07 0x004E2B56 & G08 0x004E2C53..0x004E2E19)
// ===========================================================================
struct Pe32BallisticApexCandidate {
    bool blocked = false;
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
    float speedSquared = 0.0f;
};

struct Pe32MovingCasterMotion {
    std::int32_t casterSlot = -1;     // valid iff [0, 125) (0x004e2c53/0x004e2c5c)
    std::uint32_t casterAction = 0u;  // [esi+0x5fc] == 2 (0x004e2c84)
    Pe32IntVec3 casterCell{};         // [esi+0x08/+0x0c/+0x10]
    Pe32IntVec3 waypointCell{};       // route[cursor] ([esi+0x97f..0x987])
    std::uint32_t moveSpeed = 0u;     // [esi+0xb63]
    std::int32_t mapWidthTiles = 0;
    std::int32_t mapHeightTiles = 0;
};

struct Pe32BallisticThrowSolution {
    bool unobstructed = false;
    bool usedBlockedFallback = false;
    bool appliedCasterLead = false;
    std::size_t selectedIndex = 0u;
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
};

// Exact 0x004E2B56..0x004E2E19 apex selection + moving-caster velocity lead.
Pe32BallisticThrowSolution pe32SolveBallisticThrowVelocity(
    const std::vector<Pe32BallisticApexCandidate>& candidates,
    const Pe32MovingCasterMotion& caster = {}) noexcept;

} // namespace mnm::game
