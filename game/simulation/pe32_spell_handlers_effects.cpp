#include "pe32_spell_effects.hpp"
#include "pe32_spell_handlers_internal.hpp"

namespace mnm::game {
using namespace spell_handler_detail;

// ---------------------------------------------------------------------------
// 9. Group 1 Spells & World Effects Mechanics
// ---------------------------------------------------------------------------

std::int32_t pe32TornadoVortexOctagonalDistance(Pe32TileCoord3 vortexTile,
                                                Pe32TileCoord3 creatureTile,
                                                Pe32TileCoord3 mapDims,
                                                bool wrapToroidal) {
    // Exact 0x00492e3a..0x00492eb0: |dx|, |dy| with toroidal wrap,
    // dist = max(|dx|, |dy|) + abs(|dx| - |dy|) / 2.
    const std::int64_t dx = absI64(
        wrapToroidal ? static_cast<std::int64_t>(torusSignedDelta(creatureTile.x, vortexTile.x, mapDims.x))
                     : (static_cast<std::int64_t>(creatureTile.x) - static_cast<std::int64_t>(vortexTile.x)));
    const std::int64_t dy = absI64(
        wrapToroidal ? static_cast<std::int64_t>(torusSignedDelta(creatureTile.y, vortexTile.y, mapDims.y))
                     : (static_cast<std::int64_t>(creatureTile.y) - static_cast<std::int64_t>(vortexTile.y)));
    const std::int64_t major = std::max(dx, dy);
    const std::int64_t diff = absI64(dx - dy);
    return clampI32(major + (diff / 2));
}

Pe32TornadoAirborneOutcome pe32EvaluateEnterTornadoAirborneState(
    const Pe32TornadoAirborneCreatureState& state) {
    Pe32TornadoAirborneOutcome out;
    // Exact 0x00521580..0x0052158d: species 27 (Hermes) tail-jumps to 0x0050ab30.
    if (state.speciesId == kPe32EntangleHermesSpeciesId) {
        out.resetHermes = true;
        return out;
    }
    // Exact 0x0052158e..0x0052159a: skip dead/dying (prevBehavior +0x5f0 == 8).
    if (state.prevBehavior == 8u)
        return out;

    // Exact 0x0052159b..0x005215cf: clears +0xb8b, +0xde3, +0x962, +0x963, +0x723, +0x722, +0x164.
    out.applied = true;
    out.clearMovementCombatFlags = true;

    // Exact 0x005215d0..0x00521664: when engaged (+0x664 != 0), decrement melee (0x0a -> +0x64c)
    // or ranged/alt (0x14 -> +0x6a8) target attacker count (+0x668, clamped >= 0).
    if (state.hasMeleeSlot) {
        if (state.action == 10u && state.meleeTargetSlot >= 0) {
            out.clearMeleeSlot = true;
            out.decrementIncomingTargetSlot = static_cast<std::uint32_t>(state.meleeTargetSlot);
        } else if (state.action == 20u && state.alternateTargetSlot >= 0) {
            out.clearMeleeSlot = true;
            out.decrementIncomingTargetSlot =
                static_cast<std::uint32_t>(state.alternateTargetSlot);
        }
    }

    // Exact 0x00521616 / 0x00521665: call 0x0050aa30(0x0f).
    out.transitionToBehavior15 = true;
    return out;
}

Pe32CounterEffect1AOutcome pe32EvaluateSpellCounterEffect1A(
    Pe32TileCoord3 origin,
    Pe32TileCoord3 mapDims,
    std::uint16_t originTileId,
    std::int32_t originClass94,
    const Pe32CellEffectHeadProbe& cellEffectHead,
    const Pe32EffectNodeLookup& lookupEffectNode,
    std::int32_t counterDelta) {
    Pe32CounterEffect1AOutcome out;
    out.checkedCell = origin;
    if (!cellEffectHead || !lookupEffectNode)
        return out;

    Pe32TileCoord3 target = origin;
    // Exact 0x00493e45..0x00493e8c: if origin is a non-air full solid block (class94 == 0x10),
    // advance to z + 1 and bounds-check against [0, mapDims).
    if (originClass94 == 0x10 && originTileId != 0u) {
        ++target.z;
        if (target.x < 0 || target.x >= mapDims.x ||
            target.y < 0 || target.y >= mapDims.y ||
            target.z < 0 || target.z >= mapDims.z) {
            return out;
        }
    }
    out.checkedCell = target;

    // Exact 0x00493e8d..0x00493ee5: read cell+0x2 head; reject head == 0 or empty/out-of-range.
    std::uint16_t cur = cellEffectHead(target);
    if (cur == 0u || cur == kPe32MapCellEffectListEmpty)
        return out;

    for (std::uint32_t guard = 0u; guard < 1024u; ++guard) {
        const auto nodeOpt = lookupEffectNode(cur);
        if (!nodeOpt.has_value())
            return out;
        const auto& node = *nodeOpt;
        if (node.effectType == kPe32EffectTypeGooeyBlobActive) {
            // Exact 0x00493ee6..0x00493f18: subtract [0x006bde8d] from +0x1d2, reset anim 0x464cb0.
            out.hit = true;
            out.matchedEffectId = cur;
            out.newRemainingLifetime = node.remainingLifetime - counterDelta;
            out.resetAnimation = true;
            return out;
        }
        cur = node.nextEffectId;
        if (cur == kPe32MapCellEffectListEmpty)
            return out;
    }
    return out;
}

Pe32FallingWorldObjectEffectParams pe32ConvertWorldObjectToFallingEffect3D(
    const Pe32WorldObjectFallSource& source,
    bool effectSlotAllocated) {
    Pe32FallingWorldObjectEffectParams out;
    // Exact 0x00543f5e..0x00543f95: if pool allocation (0x0049cdb0) returns null, abort without destroy.
    if (!effectSlotAllocated)
        return out;

    const Pe32WorldSubcellPoint sub{
        clampI32(static_cast<std::int64_t>(source.cell.x) * 32 + 16),
        clampI32(static_cast<std::int64_t>(source.cell.y) * 32 + 16),
        clampI32(static_cast<std::int64_t>(source.cell.z) * 16),
    };
    out.spawned = true;
    out.destroySourceObject = true;
    out.effectType = kPe32EffectTypeFallingWorldObject;
    out.startSubcell = sub;
    out.endSubcell = sub;
    out.casterId = -1;
    out.targetId = -1;
    out.objectTypeId = source.objectTypeId;
    out.param28 = 1;
    out.param30 = 4;
    out.payload6a = source.payload6a;
    out.payload6e = source.payload6e;
    out.payload72 = source.payload72;
    out.payload76 = source.payload76;
    return out;
}

std::int32_t pe32AdvanceVerticalSwayPhase(std::int32_t currentPhase) {
    // Exact 0x00493011..0x0049302e: phase = currentPhase + 1; if (phase > 7) phase = 0.
    const std::int64_t next = static_cast<std::int64_t>(currentPhase) + 1;
    return next > 7 ? 0 : static_cast<std::int32_t>(next);
}

std::int32_t pe32ComputeVerticalSwayDelta(std::int32_t dz, std::int32_t swayPhase) {
    if (dz < 0 || static_cast<std::size_t>(dz) >= kPe32VerticalSwayAmplitudes.size())
        return 0;
    if (swayPhase < 0 || static_cast<std::size_t>(swayPhase) >= kPe32VerticalSwayPhaseSigns.size())
        return 0;
    return kPe32VerticalSwayAmplitudes[static_cast<std::size_t>(dz)] *
           kPe32VerticalSwayPhaseSigns[static_cast<std::size_t>(swayPhase)];
}

std::int32_t pe32StepVerticalMultiTileSway(std::int32_t currentPhase,
                                           std::int32_t swayAxis,
                                           std::int32_t parentZ,
                                           std::vector<Pe32VerticalSwayChild>& children) {
    const std::int32_t phase = pe32AdvanceVerticalSwayPhase(currentPhase);
    for (auto& child : children) {
        const std::int64_t dz64 = static_cast<std::int64_t>(child.z) - static_cast<std::int64_t>(parentZ);
        const std::int32_t delta =
            (dz64 >= 0 && dz64 < static_cast<std::int64_t>(kPe32VerticalSwayAmplitudes.size()))
                ? pe32ComputeVerticalSwayDelta(static_cast<std::int32_t>(dz64), phase)
                : 0;
        if (swayAxis == 0)
            child.subX = clampI32(static_cast<std::int64_t>(child.subX) + delta);
        else
            child.subY = clampI32(static_cast<std::int64_t>(child.subY) + delta);
    }
    return phase;
}

bool pe32LinkEffectToMapCell(Pe32EffectMapCellLinkState& cell,
                             std::uint16_t effectId,
                             std::vector<Pe32EffectLinkNode>& pool) {
    // Exact 0x004882b5..0x004882ba: test byte [cell+0xb], 0x40 (flagsA & 0x4000).
    if ((cell.flagsA & kPe32MapCellBlockEffectLinkFlag) != 0u)
        return false;
    if (effectId == kPe32MapCellEffectListEmpty || effectId >= pool.size())
        return false;

    // Exact 0x004882bb..0x004882d5: empty cell head fast-path.
    if (cell.effectHead == kPe32MapCellEffectListEmpty) {
        cell.links8 = static_cast<std::uint16_t>(cell.links8 & ~kPe32MapCellClearOnLinkBit);
        cell.effectHead = effectId;
        return true;
    }

    // Exact 0x004882d6..0x00488325: walk linked list to tail and append effectId.
    std::uint16_t cur = cell.effectHead;
    for (std::size_t guard = 0u; guard < pool.size(); ++guard) {
        if (cur >= pool.size())
            return false;
        if (cur == effectId) {
            // Already linked; clear cell+0x8 bit 0x80 and keep list acyclic.
            cell.links8 = static_cast<std::uint16_t>(cell.links8 & ~kPe32MapCellClearOnLinkBit);
            return true;
        }
        const std::uint16_t next = pool[cur].nextEffectId;
        if (next == kPe32MapCellEffectListEmpty) {
            pool[cur].nextEffectId = effectId;
            pool[effectId].nextEffectId = kPe32MapCellEffectListEmpty;
            cell.links8 = static_cast<std::uint16_t>(cell.links8 & ~kPe32MapCellClearOnLinkBit);
            return true;
        }
        cur = next;
    }
    return false;
}

bool pe32UnlinkEffectFromMapCell(Pe32EffectMapCellLinkState& cell,
                                 std::uint16_t effectId,
                                 std::vector<Pe32EffectLinkNode>& pool) {
    if (cell.effectHead == kPe32MapCellEffectListEmpty || effectId >= pool.size())
        return false;
    if (cell.effectHead == effectId) {
        cell.effectHead = pool[effectId].nextEffectId;
        pool[effectId].nextEffectId = kPe32MapCellEffectListEmpty;
        return true;
    }
    std::uint16_t prev = cell.effectHead;
    for (std::size_t guard = 0u; guard < pool.size() && prev < pool.size(); ++guard) {
        const std::uint16_t next = pool[prev].nextEffectId;
        if (next == kPe32MapCellEffectListEmpty)
            return false;
        if (next == effectId) {
            pool[prev].nextEffectId = pool[effectId].nextEffectId;
            pool[effectId].nextEffectId = kPe32MapCellEffectListEmpty;
            return true;
        }
        prev = next;
    }
    return false;
}

Pe32StepUpOneZOutcome pe32StepEffectUpOneZCell(Pe32TileCoord3 currentCell,
                                               std::int32_t mapZ,
                                               std::uint16_t effectId,
                                               Pe32EffectMapCellLinkState& oldCellLink,
                                               Pe32EffectMapCellLinkState& newCellLink,
                                               std::uint16_t newCellTileId,
                                               std::vector<Pe32EffectLinkNode>& pool) {
    Pe32StepUpOneZOutcome out;
    out.newCell = currentCell;
    out.newSubZ = currentCell.z * 16;
    // Exact 0x004937ca..0x004937d5: unsigned compare (z + 1) >= mapZ -> return early.
    if (mapZ <= 0 || currentCell.z < 0 ||
        static_cast<std::uint32_t>(currentCell.z + 1) >= static_cast<std::uint32_t>(mapZ)) {
        return out;
    }

    (void)pe32UnlinkEffectFromMapCell(oldCellLink, effectId, pool);
    const std::int32_t nextZ = currentCell.z + 1;
    out.stepped = true;
    out.newCell = {currentCell.x, currentCell.y, nextZ};
    out.newSubZ = nextZ * 16;
    out.newTileId = newCellTileId;
    out.linkedNewCell = pe32LinkEffectToMapCell(newCellLink, effectId, pool);
    return out;
}

bool pe32ApplyTimedForcedMove(Pe32ForcedMoveState& state,
                              std::uint32_t speciesId,
                              std::int32_t durationTicks) noexcept {
    // Exact 0x00522973..0x0052298f: reject Spying Eye (species 22 / 0x16) or +0xde3 != 0.
    if (speciesId == kPe32SpeciesSpyingEye || state.blockDE3 != 0u)
        return false;
    // Exact 0x0052299e..0x005229c3: store countdown at +0x963, set +0xde3 = 1, +0x6ac = 1.
    state.block963 = durationTicks;
    state.blockDE3 = 1u;
    state.readiness6ac = 1u;
    return true;
}

bool pe32ApplyFlaggedForcedMove(Pe32ForcedMoveState& state) noexcept {
    // Exact 0x005229d3..0x005229df: reject when +0xde3 != 0.
    if (state.blockDE3 != 0u)
        return false;
    // Exact 0x005229f4..0x00522a14: set byte [+0x962] = 1, +0xde3 = 1, +0x6ac = 1.
    state.block962 = 1u;
    state.blockDE3 = 1u;
    state.readiness6ac = 1u;
    return true;
}

void pe32SetForcedMoveFlag(Pe32ForcedMoveState& state, std::uint32_t value) noexcept {
    // Exact 0x00522a28..0x00522a49: write +0xde3; non-zero sets +0x6ac = 1, zero clears +0x962/+0x963.
    state.blockDE3 = value;
    if (value != 0u) {
        state.readiness6ac = 1u;
    } else {
        state.block962 = 0u;
        state.block963 = 0;
    }
}

Pe32BlastCountdownTickResult pe32TickBlastCountdown(Pe32BlastTriggerState& state) noexcept {
    Pe32BlastCountdownTickResult out;
    out.remainingCountdown = state.countdown;
    // Exact 0x0049f653..0x0049f658: countdown <= 0 returns immediately without action.
    if (state.countdown <= 0)
        return out;
    // Exact 0x0049f65a..0x0049f660: decrement; detonate only when reaching 0.
    --state.countdown;
    out.remainingCountdown = state.countdown;
    if (state.countdown != 0)
        return out;
    // Exact 0x0049f662..0x0049f695: 0x0049f6e0 + 0x004a02e0 + sound 0x3f5 (1013) + active = 0.
    out.detonated = true;
    out.invokeRadialBlast = true;
    out.invokeTerrainDamage = true;
    out.soundId = kPe32SoundBlastExplode;
    out.soundPos = state.position;
    state.active = false;
    return out;
}

std::optional<std::size_t> pe32EffectPoolAllocFreeLow125(
    const std::vector<Pe32EffectPoolSlotMeta>& pool) noexcept {
    // Exact 0x0049cec0..0x0049cee2: scan slots 0..124 for active == 0 && flag20e == 0.
    const std::size_t limit = std::min(pool.size(), kPe32EffectLowReservedSlots);
    for (std::size_t idx = 0u; idx < limit; ++idx) {
        if (!pool[idx].active && !pool[idx].reservedFlag20e)
            return idx;
    }
    return std::nullopt;
}

std::optional<std::size_t> pe32EffectPoolNextActiveOfType(
    const std::vector<Pe32EffectPoolSlotMeta>& pool,
    std::size_t activeBound444,
    std::uint32_t filterType,
    std::size_t& cursor440) noexcept {
    // Exact 0x0049cfb0..0x0049d002: advance cursor < activeBound444 matching active && type.
    const std::size_t limit = std::min(activeBound444, pool.size());
    while (cursor440 < limit) {
        const std::size_t idx = cursor440++;
        if (pool[idx].active && pool[idx].effectType == filterType)
            return idx;
    }
    return std::nullopt;
}

std::optional<std::size_t> pe32EffectPoolNextFreeFromCursor(
    const std::vector<Pe32EffectPoolSlotMeta>& pool,
    std::size_t& cursor440) noexcept {
    // Exact 0x0049d020..0x0049d06a: advance cursor < capacity for active == 0 && flag20e == 0.
    while (cursor440 < pool.size()) {
        const std::size_t idx = cursor440++;
        if (!pool[idx].active && !pool[idx].reservedFlag20e)
            return idx;
    }
    return std::nullopt;
}

void pe32SetEffectGravityArmed222(Pe32EffectPoolSlotMeta& slot,
                                  std::int32_t value) noexcept {
    // Exact 0x0049a8b0..0x0049a8ce: update +0x222 and reset fallSpeed +0x226 = 0 on change.
    if (slot.gravityArmed222 != value) {
        slot.gravityArmed222 = value;
        slot.fallSpeed226 = 0;
    }
}

std::array<std::uint8_t, kPe32CastPacketSizeBytes> pe32BuildCastPacket22B(
    std::uint32_t field00,
    std::uint32_t field08,
    std::uint32_t field0c,
    std::uint32_t field3c,
    std::uint32_t field44) noexcept {
    // Exact 0x00491280..0x004912c9: 22-byte packed layout:
    //   +0x00: [this+0x0c], +0x04: [this+0x08], +0x08: [this+0x3c],
    //   +0x0c: [this+0x44], +0x10: 0u8, +0x11: [this+0x00], +0x15: 0u8.
    std::array<std::uint8_t, kPe32CastPacketSizeBytes> out{};
    auto putU32 = [&](std::size_t off, std::uint32_t v) {
        out[off + 0u] = static_cast<std::uint8_t>(v & 0xffu);
        out[off + 1u] = static_cast<std::uint8_t>((v >> 8u) & 0xffu);
        out[off + 2u] = static_cast<std::uint8_t>((v >> 16u) & 0xffu);
        out[off + 3u] = static_cast<std::uint8_t>((v >> 24u) & 0xffu);
    };
    putU32(0x00u, field0c);
    putU32(0x04u, field08);
    putU32(0x08u, field3c);
    putU32(0x0cu, field44);
    out[0x10u] = 0u;
    putU32(0x11u, field00);
    out[0x15u] = 0u;
    return out;
}

Pe32BlastTriggerFullState pe32InitBlastTrigger(std::int32_t x,
                                               std::int32_t y,
                                               std::int32_t z,
                                               bool active,
                                               std::int32_t damage,
                                               std::int32_t countdown,
                                               std::int32_t radius) noexcept {
    // Exact 0x0049f610..0x0049f640: populate 7-dword BlastTrigger record.
    Pe32BlastTriggerFullState out{};
    out.core.active = active;
    out.core.position = {x, y, z};
    out.core.countdown = countdown;
    out.damage = damage;
    out.radius = radius;
    return out;
}

bool pe32MapMarkTrapNodeTriggered(std::vector<Pe32MapTrapListNode>& traps,
                                  std::int32_t trapId) noexcept {
    // Exact 0x004f3010..0x004f3035: first node with +0x08 == trapId gets +0x2c = 1.
    for (auto& node : traps) {
        if (node.trapId == trapId) {
            node.triggered2c = 1;
            return true;
        }
    }
    return false;
}

void pe32ClearSpellDefOwnerKnownAll(
    std::array<std::array<std::uint32_t, kPe32SpellDefOwnerKnownMatrixDwords>,
               kPe32SpellDefTableCount>& ownerKnownTable) noexcept {
    // Exact 0x0057b640..0x0057b664: zero 0x40 dwords across all 104 SpellDef records.
    for (auto& row : ownerKnownTable)
        row.fill(0u);
}


} // namespace mnm::game
