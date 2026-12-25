#pragma once

#include "pe32_spell_types.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace mnm::game {

// Group 1 Spells & World Effects Mechanics, Forced-Move & Blast Micro-Rules,
// and EffectManager Pool / Cast Packet / Gravity / Map Trap Helpers.

// Creature::EnterTornadoAirborneState (0x00521580, called by 0x00492de0 Tornado full vortex):
inline constexpr std::uint32_t kPe32TornadoAirborneBehavior = 15u; // 0x0f (0x0050aa30(0xf))

struct Pe32TornadoAirborneCreatureState {
    std::int32_t speciesId = 0;            // +0xa8 (27 = Hermes -> tail-call 0x0050ab30)
    std::uint32_t prevBehavior = 0;        // +0x5f0 (8 = dead/dying -> skip)
    bool hasMeleeSlot = false;             // +0x664 != 0
    std::uint32_t action = 0;              // +0x5fc (10=0x0a -> +0x64c, 20=0x14 -> +0x6a8)
    std::int32_t meleeTargetSlot = -1;     // +0x64c
    std::int32_t alternateTargetSlot = -1; // +0x6a8
};

struct Pe32TornadoAirborneOutcome {
    bool resetHermes = false;              // species == 27 -> tail-call 0x0050ab30
    bool applied = false;                  // prevBehavior != 8
    bool clearMovementCombatFlags = false; // clears +0xb8b, +0xde3, +0x962, +0x963, +0x723, +0x722, +0x164
    bool clearMeleeSlot = false;           // clears +0x664 when engaged && action in {10, 20}
    std::optional<std::uint32_t> decrementIncomingTargetSlot; // peer+0x668 decremented clamped >= 0
    bool transitionToBehavior15 = false;   // calls 0x0050aa30(0x0f)
};

std::int32_t pe32TornadoVortexOctagonalDistance(Pe32TileCoord3 vortexTile,
                                                Pe32TileCoord3 creatureTile,
                                                Pe32TileCoord3 mapDims,
                                                bool wrapToroidal = true);

Pe32TornadoAirborneOutcome pe32EvaluateEnterTornadoAirborneState(
    const Pe32TornadoAirborneCreatureState& state);

// Spell-vs-EffectType 0x1a (26) counter-interaction (0x00493e20):
inline constexpr std::uint32_t kPe32EffectTypeGooeyBlobActive = 0x1au; // 26
inline constexpr std::int32_t kPe32LightningGooeyCounterDamage = 90;   // [0x006bde8d] = SPELL[72].Damage

struct Pe32CellEffectNode {
    std::uint32_t effectType = 0;         // effect+0x28
    std::int32_t remainingLifetime = 0;   // effect+0x1d2
    std::uint16_t nextEffectId = 0xffffu; // effect+0x1a0
};

struct Pe32CounterEffect1AOutcome {
    bool hit = false;
    Pe32TileCoord3 checkedCell{};
    std::uint16_t matchedEffectId = 0xffffu;
    std::int32_t newRemainingLifetime = 0; // remainingLifetime - counterDelta
    bool resetAnimation = false;           // calls 0x00464cb0 on effect+0x160
};

using Pe32CellEffectHeadProbe = std::function<std::uint16_t(Pe32TileCoord3 cell)>;
using Pe32EffectNodeLookup =
    std::function<std::optional<Pe32CellEffectNode>(std::uint16_t effectId)>;

Pe32CounterEffect1AOutcome pe32EvaluateSpellCounterEffect1A(
    Pe32TileCoord3 origin,
    Pe32TileCoord3 mapDims,
    std::uint16_t originTileId,
    std::int32_t originClass94,
    const Pe32CellEffectHeadProbe& cellEffectHead,
    const Pe32EffectNodeLookup& lookupEffectNode,
    std::int32_t counterDelta = kPe32LightningGooeyCounterDamage);

// WorldObject::ConvertToFallingEffect3D (0x00543f30):
inline constexpr std::uint32_t kPe32EffectTypeFallingWorldObject = 0x3du; // 61

struct Pe32WorldObjectFallSource {
    Pe32TileCoord3 cell{};          // +0x08, +0x0c, +0x10
    std::int32_t objectTypeId = 0;  // +0x2a
    std::int32_t payload6a = 0;     // +0x6a
    std::int32_t payload6e = 0;     // +0x6e
    std::int32_t payload72 = 0;     // +0x72
    std::int32_t payload76 = 0;     // +0x76
};

struct Pe32FallingWorldObjectEffectParams {
    bool spawned = false;
    bool destroySourceObject = false; // Calls 0x00543c60 only when effect pool allocation succeeds
    std::uint32_t effectType = kPe32EffectTypeFallingWorldObject;
    Pe32WorldSubcellPoint startSubcell{}; // (x*32+16, y*32+16, z*16)
    Pe32WorldSubcellPoint endSubcell{};   // (x*32+16, y*32+16, z*16)
    std::int32_t casterId = -1;
    std::int32_t targetId = -1;
    std::int32_t objectTypeId = 0;        // param+0x20 <- wobj+0x2a
    std::int32_t param28 = 1;             // param+0x28 = 1
    std::int32_t param30 = 4;             // param+0x30 = 4 (overwrites initial 7 at 0x543ff6)
    std::int32_t payload6a = 0;           // param+0x34 <- wobj+0x6a
    std::int32_t payload6e = 0;           // param+0x38 <- wobj+0x6e
    std::int32_t payload72 = 0;           // param+0x3c <- wobj+0x72
    std::int32_t payload76 = 0;           // param+0x40 <- wobj+0x76
};

Pe32FallingWorldObjectEffectParams pe32ConvertWorldObjectToFallingEffect3D(
    const Pe32WorldObjectFallSource& source,
    bool effectSlotAllocated);

// Vertical multi-tile effect sway (0x00493010):
inline constexpr std::array<std::int32_t, 10> kPe32VerticalSwayAmplitudes{{
    -1, 3, 4, 5, 6, 7, 8, 9, 10, 12,
}};
inline constexpr std::array<std::int32_t, 8> kPe32VerticalSwayPhaseSigns{{
    -1, -1, 1, 1, 1, 1, -1, -1,
}};

struct Pe32VerticalSwayChild {
    std::int32_t z = 0;    // child+0x10
    std::int32_t subX = 0; // child+0x14
    std::int32_t subY = 0; // child+0x18
};

std::int32_t pe32AdvanceVerticalSwayPhase(std::int32_t currentPhase);
std::int32_t pe32ComputeVerticalSwayDelta(std::int32_t dz, std::int32_t swayPhase);
std::int32_t pe32StepVerticalMultiTileSway(std::int32_t currentPhase,
                                           std::int32_t swayAxis,
                                           std::int32_t parentZ,
                                           std::vector<Pe32VerticalSwayChild>& children);

// Effect::LinkToMapCell (0x004882b0), UnlinkFromMapCell (0x00488330), StepUpOneZCell (0x004937c0):
inline constexpr std::uint16_t kPe32MapCellEffectListEmpty = 0xffffu;
inline constexpr std::uint16_t kPe32MapCellBlockEffectLinkFlag = 0x4000u; // cell+0xb bit 0x40
inline constexpr std::uint16_t kPe32MapCellClearOnLinkBit = 0x0080u;      // cell+0x8 &= ~0x80

struct Pe32EffectMapCellLinkState {
    std::uint16_t effectHead = kPe32MapCellEffectListEmpty; // cell+0x2
    std::uint16_t links8 = 0u;                              // cell+0x8 (bit 0x80 cleared on link)
    std::uint16_t flagsA = 0u;                              // cell+0xa (bit 0x4000 blocks linking)
};

struct Pe32EffectLinkNode {
    std::uint16_t nextEffectId = kPe32MapCellEffectListEmpty; // effect+0x1a0
};

bool pe32LinkEffectToMapCell(Pe32EffectMapCellLinkState& cell,
                             std::uint16_t effectId,
                             std::vector<Pe32EffectLinkNode>& pool);

bool pe32UnlinkEffectFromMapCell(Pe32EffectMapCellLinkState& cell,
                                 std::uint16_t effectId,
                                 std::vector<Pe32EffectLinkNode>& pool);

struct Pe32StepUpOneZOutcome {
    bool stepped = false;
    bool linkedNewCell = false;
    Pe32TileCoord3 newCell{};
    std::int32_t newSubZ = 0;   // newCell.z * 16 (newZ << 4)
    std::uint16_t newTileId = 0;
};

Pe32StepUpOneZOutcome pe32StepEffectUpOneZCell(Pe32TileCoord3 currentCell,
                                               std::int32_t mapZ,
                                               std::uint16_t effectId,
                                               Pe32EffectMapCellLinkState& oldCellLink,
                                               Pe32EffectMapCellLinkState& newCellLink,
                                               std::uint16_t newCellTileId,
                                               std::vector<Pe32EffectLinkNode>& pool);

// Spell Forced-Move & Delayed Blast Micro-Rules (0x00522970, 0x005229d0, 0x00522a20, 0x0049f650):
inline constexpr std::uint32_t kPe32SpeciesSpyingEye = 22u;     // 0x16 (CREATURE_22)
inline constexpr std::uint32_t kPe32SoundBlastExplode = 0x3f5u; // 1013 (Explode)

struct Pe32ForcedMoveState {
    std::uint32_t blockDE3 = 0u;     // Creature + 0xde3 (forced-move active flag)
    std::uint8_t block962 = 0u;      // Creature + 0x962 (flagged forced-move latch)
    std::int32_t block963 = 0;       // Creature + 0x963 (timed forced-move countdown ticks)
    std::uint32_t readiness6ac = 0u; // Creature + 0x6ac (forced-move readiness flag)

    bool operator==(const Pe32ForcedMoveState& o) const noexcept {
        return blockDE3 == o.blockDE3 && block962 == o.block962 &&
               block963 == o.block963 && readiness6ac == o.readiness6ac;
    }
    bool operator!=(const Pe32ForcedMoveState& o) const noexcept { return !(*this == o); }
};

bool pe32ApplyTimedForcedMove(Pe32ForcedMoveState& state,
                              std::uint32_t speciesId,
                              std::int32_t durationTicks) noexcept;

bool pe32ApplyFlaggedForcedMove(Pe32ForcedMoveState& state) noexcept;

void pe32SetForcedMoveFlag(Pe32ForcedMoveState& state, std::uint32_t value) noexcept;

struct Pe32BlastTriggerState {
    bool active = false;         // Blast + 0x00
    Pe32TileCoord3 position{};   // Blast + 0x04 / +0x08 / +0x0c
    std::int32_t countdown = 0;  // Blast + 0x14
};

struct Pe32BlastCountdownTickResult {
    bool detonated = false;
    bool invokeRadialBlast = false;   // 0x0049f6e0
    bool invokeTerrainDamage = false; // 0x004a02e0
    std::uint32_t soundId = 0u;       // 0x3f5 (1013) on detonation
    Pe32TileCoord3 soundPos{};
    std::int32_t remainingCountdown = 0;
};

Pe32BlastCountdownTickResult pe32TickBlastCountdown(Pe32BlastTriggerState& state) noexcept;

// EffectManager Iterators, Cast Packet, Gravity, Blast Init, Map Trap Flag & Owner-Known Reset:
inline constexpr std::size_t kPe32EffectLowReservedSlots = 125u;   // 0x7d (0x0049cec0 / 0x0049d010)
inline constexpr std::size_t kPe32EffectRecordStrideBytes = 0x22eu; // 558 B
inline constexpr std::size_t kPe32SpellDefTableCount = 104u;       // (0x6c3750 - 0x6b1268) / 0x2d1
inline constexpr std::size_t kPe32SpellDefOwnerKnownMatrixDwords = 64u; // 0x40 = 8x8 matrix
inline constexpr std::size_t kPe32CastPacketSizeBytes = 22u;       // 0x00491280

struct Pe32EffectPoolSlotMeta {
    bool active = false;        // Effect + 0x04 != 0 (0x0049e250 / 0x00491270)
    std::uint32_t effectType = 0u; // Effect + 0x28 (0x0049e400)
    std::uint16_t nextCellEffectId = kPe32MapCellEffectListEmpty; // Effect + 0x1a0 (0x0049e3f0)
    bool reservedFlag20e = false;  // Effect + 0x20e != 0 (0x0049cec0 / 0x0049d020)
    std::int32_t gravityArmed222 = 0; // Effect + 0x222 (0x0049a8b0)
    std::int32_t fallSpeed226 = 0;    // Effect + 0x226 (0x0049a8b0)
};

std::optional<std::size_t> pe32EffectPoolAllocFreeLow125(
    const std::vector<Pe32EffectPoolSlotMeta>& pool) noexcept;

std::optional<std::size_t> pe32EffectPoolNextActiveOfType(
    const std::vector<Pe32EffectPoolSlotMeta>& pool,
    std::size_t activeBound444,
    std::uint32_t filterType,
    std::size_t& cursor440) noexcept;

std::optional<std::size_t> pe32EffectPoolNextFreeFromCursor(
    const std::vector<Pe32EffectPoolSlotMeta>& pool,
    std::size_t& cursor440) noexcept;

void pe32SetEffectGravityArmed222(Pe32EffectPoolSlotMeta& slot,
                                  std::int32_t value) noexcept;

std::array<std::uint8_t, kPe32CastPacketSizeBytes> pe32BuildCastPacket22B(
    std::uint32_t field00,
    std::uint32_t field08,
    std::uint32_t field0c,
    std::uint32_t field3c,
    std::uint32_t field44) noexcept;

struct Pe32BlastTriggerFullState {
    Pe32BlastTriggerState core{};
    std::int32_t damage = 0; // Blast + 0x10
    std::int32_t radius = 0; // Blast + 0x18
};

Pe32BlastTriggerFullState pe32InitBlastTrigger(std::int32_t x,
                                               std::int32_t y,
                                               std::int32_t z,
                                               bool active,
                                               std::int32_t damage,
                                               std::int32_t countdown,
                                               std::int32_t radius) noexcept;

struct Pe32MapTrapListNode {
    std::int32_t trapId = 0;       // node + 0x08
    std::int32_t triggered2c = 0;  // node + 0x2c
};

bool pe32MapMarkTrapNodeTriggered(std::vector<Pe32MapTrapListNode>& traps,
                                  std::int32_t trapId) noexcept;

void pe32ClearSpellDefOwnerKnownAll(
    std::array<std::array<std::uint32_t, kPe32SpellDefOwnerKnownMatrixDwords>,
               kPe32SpellDefTableCount>& ownerKnownTable) noexcept;

} // namespace mnm::game
