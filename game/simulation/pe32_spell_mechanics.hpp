#pragma once

#include "pe32_spell_hazards.hpp"
#include "pe32_spell_types.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace mnm::game {

// Group 2 Spell & Hazard Mechanics (250-499 B band):
// Sloth cone (0x0052a150), Fire placement drop (0x0048a770),
// Tangle Vine split/spread (0x00492360, 0x00492890),
// Scythian Bow turret scan (0x00491b30, 0x004919d0),
// Entangle behavior-6 (0x0050cf30), and Ground-surface drop (0x0048a0c0).

// Shared 8-way clockwise tile direction table at 0x005dfdf8 / 0x005dff5c:
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 8>
    kPe32CompassDir8Offsets{{
        {0, -1},
        {1, -1},
        {1, 0},
        {1, 1},
        {0, 1},
        {-1, 1},
        {-1, 0},
        {-1, -1},
    }};

// Exact 0x005dff1c negated 8-way offset table (1-tile step behind Sloth cone origin).
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 8>
    kPe32SlothConeBackwardOffsets{{
        {0, 1},
        {-1, 1},
        {-1, 0},
        {-1, -1},
        {0, -1},
        {1, -1},
        {1, 0},
        {1, 1},
    }};

// Exact 0x004eacc0 atan2(dx, -dy) -> 8-way compass direction [0..7].
std::uint32_t pe32Direction8FromDelta(std::int32_t dx, std::int32_t dy);

// Sloth 60-degree 3D forward cone (0x004930c0..0x00493233 -> 0x0052b230 -> 0x0052a150):
inline constexpr std::int32_t kPe32SlothDefaultRangeFine = 300; // SPELL[68].SpellStrength (0x6b1274)
inline constexpr std::int32_t kPe32SlothDefaultDuration = 500;  // SPELL[68].Duration (0x6bd34d)

struct Pe32SlothConeSetup {
    Pe32TileCoord3 origin{};     // 1 tile behind effectTile along 0x005dff1c[dir] when distinct from caster
    Pe32TileCoord3 forwardDir{}; // (0x005dff5c[dir].x, 0x005dff5c[dir].y, 0)
    std::uint32_t direction = 0;
};

struct Pe32SlothConeOutcome {
    bool affected = false;
    std::uint32_t newStatus77c = 0; // Sloth timer (+0x77c = SPELL[68].Duration when > 0)
    bool clearStatus778 = false;    // Clears Haste (+0x778 = 0) when slothDuration > 0
    bool dirtyValue = false;        // Sets creature+0x92e = 1
};

Pe32SlothConeSetup pe32ComputeSlothConeSetup(Pe32TileCoord3 casterTile,
                                             Pe32TileCoord3 effectTile,
                                             Pe32TileCoord3 mapDims,
                                             bool wrapToroidal = true);

Pe32SlothConeOutcome pe32EvaluateSlothConeTarget(Pe32TileCoord3 coneOrigin,
                                                 Pe32TileCoord3 coneDirTile,
                                                 Pe32TileCoord3 creatureTile,
                                                 Pe32TileCoord3 mapDims,
                                                 std::int32_t rangeFine = kPe32SlothDefaultRangeFine,
                                                 std::int32_t slothDuration = kPe32SlothDefaultDuration,
                                                 bool wrapToroidal = true);

// Fire placement air-drop & burn validation (0x0048a770, InitEffect case 0x0e / SPELL_58):
inline constexpr std::uint16_t kPe32FirePlacementBlockedFlags = 0x30u; // cell+0xa bits 0x10|0x20
inline constexpr std::uint8_t kPe32FireTopOcclusionFlag = 0x20u;       // TileDef+0xb0 bit 5

struct Pe32FirePlacementCellInfo {
    std::uint16_t tileId = 0;
    std::uint16_t cellFlags = 0; // cell+0xa
    std::uint32_t burnTime = 0;  // TileDef+0xc4 (unsigned)
    std::uint8_t flagsB0 = 0;    // TileDef+0xb0 (bit 0x20 = top-face occluder)
};

struct Pe32FirePlacementOutcome {
    bool valid = false;
    Pe32TileCoord3 landedCell{};
    std::uint32_t landedBurnTime = 0;
};

using Pe32FirePlacementProbe =
    std::function<Pe32FirePlacementCellInfo(std::int32_t x, std::int32_t y, std::int32_t z)>;

Pe32FirePlacementOutcome pe32ValidateAndDropFirePlacement(Pe32TileCoord3 origin,
                                                          Pe32TileCoord3 mapDims,
                                                          std::int32_t waterLevel,
                                                          const Pe32FirePlacementProbe& probeCell);

// Tangle Vine perpendicular wall split & directional spread (0x00492360 & 0x00492890, SPELL_35):
inline constexpr std::int32_t kPe32TangleVineDefaultChainLength = 5; // SPELL[35].SpellStrength / Data1

struct Pe32TangleVineSpreadOutcome {
    bool spawned = false;
    Pe32TileCoord3 targetCell{};
    std::uint32_t dir = 0;
};

std::pair<std::uint32_t, std::uint32_t> pe32TangleVinePerpendicularDirs(std::uint32_t facingDir);

Pe32TangleVineSpreadOutcome pe32SpreadTangleVineDir(Pe32TileCoord3 origin,
                                                    std::uint32_t dir,
                                                    Pe32TileCoord3 mapDims,
                                                    const Pe32GooeyBlobCellProbe& probeCell,
                                                    bool wrapToroidal = true);

// Scythian Bow autonomous hovering turret target scan & launch (0x00491b30 & 0x004919d0, SPELL_78):
inline constexpr std::uint32_t kPe32ScythianBowScanIntervalTicks = 30u; // 0x00498c84 (0x1e)
inline constexpr std::int32_t kPe32ScythianBowDefaultRangeTiles = 9;    // SPELL[78].Damage (0x6bef73)
inline constexpr std::uint32_t kPe32ScythianBowArrowSpellId = 98u;      // 0x62 Magic Arrow
inline constexpr std::int32_t kPe32ScythianBowArrowSpeed = 28;          // SPELL[98].Speed (0x6c27bf)
inline constexpr std::uint32_t kPe32SoundScythianBowFire = 0x407u;      // 0x00491b0a (1031)

std::int32_t pe32ScythianBowRangeFine(std::int32_t spell78DamageTiles = kPe32ScythianBowDefaultRangeTiles);
bool pe32ScythianBowUsesBallisticArc(std::int32_t fineDist,
                                     std::int32_t rangeFine = kPe32ScythianBowDefaultRangeTiles << 5);

std::int32_t pe32ScoreScythianBowCandidate(std::int32_t tileDist,
                                           std::int32_t targetHp,
                                           std::int32_t targetSpeciesId,
                                           std::uint32_t rawPrng);

struct Pe32ScythianBowCandidate {
    std::uint32_t slot = 0;
    std::int32_t tileDist = 0;
    std::int32_t fineDist = 0;
    std::int32_t hp = 0;
    std::int32_t speciesId = 0;
    bool active = false;
    bool hostile = false;
    bool visibleToOwner = false;
};

struct Pe32ScythianBowTargetOutcome {
    bool found = false;
    std::uint32_t targetSlot = 0;
    bool ballisticArc = true;
    std::int32_t bestScore = 0;
};

Pe32ScythianBowTargetOutcome pe32SelectScythianBowTarget(
    const std::vector<Pe32ScythianBowCandidate>& candidates,
    std::optional<std::uint32_t> forcedTargetSlot,
    bool preferForcedTarget,
    std::int32_t rangeFine,
    const std::function<std::uint32_t()>& nextPrng,
    const std::function<bool(std::uint32_t slot, bool ballisticArc)>& hasClearShot);

// Entangled behavior-6 transition (0x0050cf30 Creature::EnterEntangledBehavior6):
inline constexpr std::int32_t kPe32EntangleImmuneSpeciesId = 22;       // 0x16 -> skipped at 0x0050cf60
inline constexpr std::uint32_t kPe32EntangledBehavior = 6u;            // 0x0050d048

struct Pe32EntangleCreatureState {
    std::int32_t speciesId = 0;          // +0xa8
    std::uint32_t prevBehavior = 0;      // +0x5f0
    std::uint32_t behavior = 0;          // +0x5ec
    std::uint32_t mode = 0;              // +0xa0 (0=normal, 1=petrified, 2=frozen)
    std::uint32_t health = 0;            // +0xe4
    bool hasLevitateVisual = false;      // +0x798 != 0
    bool speciesCanFly = false;          // type+0x3c != 0
    std::uint32_t wizardEquipMode = 0;   // +0x7cd (3=Ornithopter)
    bool hasMeleeSlot = false;           // +0x664 != 0
    std::uint32_t action = 0;            // +0x5fc (10=0x0a -> target +0x64c, 20=0x14 -> altTarget +0x6a8)
    std::int32_t meleeTargetSlot = -1;   // +0x64c
    std::int32_t alternateTargetSlot = -1; // +0x6a8
};

struct Pe32EntangleOutcome {
    bool resetHermes = false;              // species == 27 -> call 0x0050ab30
    bool applied = false;                  // passed all guards and cleared combat/route locks
    bool clearCombatRouteFlags = false;    // clears marker, blockDE3, block962, block963, readiness
    bool clearMeleeSlot = false;           // clears engaged (+0x664)
    std::optional<std::uint32_t> decrementIncomingTargetSlot; // peer+0x668 decremented clamped >= 0
    bool transitionToBehavior6 = false;    // health > 0 && behavior != 6 -> ChangeBehavior(6)
};

Pe32EntangleOutcome pe32EvaluateEnterEntangledBehavior6(const Pe32EntangleCreatureState& state);

// Effect vertical ground-surface drop (0x0048a0c0 Effect::DropToGroundSurface):
struct Pe32GroundDropCellInfo {
    std::uint16_t tileId = 0;
    std::int32_t classification94 = 0; // TileDef+0x94 (0x10 = full solid block, 0..15 = surface height)
};

struct Pe32GroundDropOutcome {
    bool released = false;       // z >= mapZ after drop/lift -> effect cancelled (0x004943f0)
    Pe32TileCoord3 landedCell{}; // updated (x, y, z)
    std::int32_t fineZ = 0;      // z*16 + (classification94 != 0x10 ? classification94 : 0)
};

using Pe32GroundDropProbe =
    std::function<Pe32GroundDropCellInfo(std::int32_t x, std::int32_t y, std::int32_t z)>;

Pe32GroundDropOutcome pe32DropEffectToGroundSurface(Pe32TileCoord3 origin,
                                                    Pe32TileCoord3 mapDims,
                                                    const Pe32GroundDropProbe& probeCell);

} // namespace mnm::game
