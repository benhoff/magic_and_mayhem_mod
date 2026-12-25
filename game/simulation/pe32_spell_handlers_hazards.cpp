#include "pe32_spell_hazards.hpp"
#include "pe32_spell_cast_rules.hpp"
#include "pe32_spell_handlers_internal.hpp"

namespace mnm::game {
using namespace spell_handler_detail;

namespace {

Pe32FireSpreadOutcome pe32EvaluateFireSpreadImpl(
    Pe32TileCoord3 origin,
    Pe32TileCoord3 mapDims,
    const std::function<std::uint32_t()>& nextDirPrng,
    const std::function<std::uint32_t()>& nextRollPrng,
    const Pe32FireCellProbe& probeCell) {
    Pe32FireSpreadOutcome out;
    if (!probeCell || !nextDirPrng || !nextRollPrng ||
        mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 0)
        return out;
    if (origin.x < 0 || origin.x >= mapDims.x || origin.y < 0 || origin.y >= mapDims.y ||
        origin.z < 0 || origin.z >= mapDims.z)
        return out;
    const std::int64_t baseNextZ64 = static_cast<std::int64_t>(origin.z) + 1;
    if (baseNextZ64 < 0 || baseNextZ64 >= mapDims.z)
        return out;
    const std::int32_t baseNextZ = static_cast<std::int32_t>(baseNextZ64);

    // Exact 0x0048a59f: indexes [edx*4 + 0x6cb8c6] == zLayer[origin.z + 1] to test upward
    // fire spread into (origin.x, origin.y, origin.z + 1).
    Pe32TileCoord3 chosen{origin.x, origin.y, baseNextZ};
    Pe32FireSpreadCellInfo chosenInfo = probeCell(origin.x, origin.y, baseNextZ);

    // Exact 0x0048a5bb..0x0048a75a: if cell(x, y, z+1) is air or has flag 0x10,
    // draw dirPrng & 3 for a 4-way cardinal neighbor and scan z+1, z, z-1.
    if (chosenInfo.tileId == 0u || (chosenInfo.flags & kPe32FireBlockedCellFlag) != 0u) {
        out.searchedNeighbor = true;
        const std::uint32_t dirPrng = nextDirPrng();
        const auto [dx, dy] = kPe32FireSpreadCardinalOffsets[dirPrng & 3u];
        const std::int32_t nx = wrapAxis(origin.x + dx, mapDims.x);
        const std::int32_t ny = wrapAxis(origin.y + dy, mapDims.y);
        bool found = false;
        for (std::int32_t step = 0; step < 3; ++step) {
            const std::int32_t nz = origin.z + 1 - step;
            const std::int32_t aboveZ = origin.z + 2 - step;
            if (nz < 0 || nz >= mapDims.z || aboveZ < 0 || aboveZ >= mapDims.z)
                continue;
            const auto info = probeCell(nx, ny, nz);
            if (info.tileId != 0u && (info.flags & kPe32FireBlockedCellFlag) == 0u) {
                chosen = {nx, ny, nz};
                chosenInfo = info;
                found = true;
                break;
            }
        }
        if (!found)
            return out;
    }

    // Exact 0x0048a5cf..0x0048a621: ((rollPrng & 0x7fffffff) % 99 + 1) < TileDef+0xa0.
    const std::uint32_t rollPrng = nextRollPrng();
    out.roll1To99 = prngMod(rollPrng, 99u) + 1u;
    out.tileFlammability = chosenInfo.flammability;
    out.targetCell = chosen;
    out.spread = out.roll1To99 < out.tileFlammability;
    return out;
}

} // namespace

Pe32FireSpreadOutcome pe32EvaluateFireSpreadLazy(Pe32TileCoord3 origin,
                                                 Pe32TileCoord3 mapDims,
                                                 const std::function<std::uint32_t()>& nextPrng,
                                                 const Pe32FireCellProbe& probeCell) {
    return pe32EvaluateFireSpreadImpl(origin, mapDims, nextPrng, nextPrng, probeCell);
}

Pe32FireSpreadOutcome pe32EvaluateFireSpread(Pe32TileCoord3 origin,
                                             Pe32TileCoord3 mapDims,
                                             std::uint32_t dirPrng,
                                             std::uint32_t rollPrng,
                                             const Pe32FireCellProbe& probeCell) {
    return pe32EvaluateFireSpreadImpl(
        origin, mapDims,
        [dirPrng]() { return dirPrng; },
        [rollPrng]() { return rollPrng; },
        probeCell);
}

Pe32GooeyBlobWrapOutcome pe32EvaluateGooeyBlob2x2Wrap(Pe32TileCoord3 creatureRoot,
                                                      std::uint32_t footprintWidth,
                                                      std::uint32_t existingChildCount,
                                                      std::int32_t currentStrength,
                                                      std::int32_t spellStrength,
                                                      Pe32TileCoord3 mapDims,
                                                      bool wrapToroidal,
                                                      bool creatureMoving,
                                                      Pe32TileCoord3 activeRouteStep) {
    Pe32GooeyBlobWrapOutcome out;
    if (footprintWidth != 2u || existingChildCount == kPe32GooeyBlob2x2SiblingCount ||
        mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 0) {
        return out;
    }
    auto mapCoord = [&](std::int64_t v, std::int32_t span) -> std::int32_t {
        if (wrapToroidal)
            return wrapAxis64(v, span);
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(v, 0, static_cast<std::int64_t>(span) - 1));
    };
    // Exact 0x0048adbf (G02) & 0x0048addb (G03): when creature is mid-move (+0x618 != 0),
    // relocate parent blob to the active route destination step (route[+0x977]).
    const Pe32TileCoord3 anchor = creatureMoving ? activeRouteStep : creatureRoot;
    out.expanded = true;
    out.relocatedParent = creatureMoving;
    out.coveredCells[0] = {mapCoord(anchor.x, mapDims.x),
                           mapCoord(anchor.y, mapDims.y),
                           std::clamp<std::int32_t>(anchor.z, 0, mapDims.z - 1)};
    for (std::size_t i = 0; i < kPe32GooeyBlob2x2SiblingOffsets.size(); ++i) {
        const auto [dx, dy] = kPe32GooeyBlob2x2SiblingOffsets[i];
        out.coveredCells[i + 1u] = {mapCoord(static_cast<std::int64_t>(anchor.x) + dx, mapDims.x),
                                    mapCoord(static_cast<std::int64_t>(anchor.y) + dy, mapDims.y),
                                    out.coveredCells[0].z};
    }
    out.childStrength = clampI32(static_cast<std::int64_t>(currentStrength) - static_cast<std::int64_t>(spellStrength));
    return out;
}

Pe32GooeyBlobSpreadOutcome pe32EvaluateGooeyBlobSpreadLazy(
    Pe32TileCoord3 origin,
    Pe32TileCoord3 mapDims,
    std::uint32_t remainingTicks,
    std::int32_t parentInitialDuration,
    std::uint32_t spellStrength,
    const std::function<std::uint32_t()>& nextPrng,
    const Pe32GooeyBlobCellProbe& probeCell,
    bool wrapToroidal) {
    Pe32GooeyBlobSpreadOutcome out;
    if (!probeCell || !nextPrng || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 1)
        return out;
    // Exact 0x0048aa8a: unsigned cmp [esi+0x1d2], SPELL[spellId].SpellStrength.
    if (remainingTicks < spellStrength)
        return out;

    std::array<Pe32TileCoord3, 8> candidates{};
    std::uint32_t count = 0u;

    for (const auto& [dx, dy] : kPe32GooeyBlobSpreadOffsets) {
        const std::int64_t nx64 = static_cast<std::int64_t>(origin.x) + dx;
        const std::int64_t ny64 = static_cast<std::int64_t>(origin.y) + dy;
        std::int32_t nx = 0;
        std::int32_t ny = 0;
        if (wrapToroidal) {
            nx = wrapAxis64(nx64, mapDims.x);
            ny = wrapAxis64(ny64, mapDims.y);
        } else if (nx64 < 0 || nx64 >= mapDims.x || ny64 < 0 || ny64 >= mapDims.y) {
            continue;
        } else {
            nx = static_cast<std::int32_t>(nx64);
            ny = static_cast<std::int32_t>(ny64);
        }

        // Exact 0x0048ab0d..0x0048aba7: scan z = origin.z + 1, origin.z, origin.z - 1
        // requiring 1 <= z < mapZ; stop at first matching layer for this (nx, ny).
        for (std::int32_t step = 0; step < 3; ++step) {
            const std::int64_t nz64 = static_cast<std::int64_t>(origin.z) + 1 - step;
            if (nz64 < 1 || nz64 >= mapDims.z)
                continue;
            const std::int32_t nz = static_cast<std::int32_t>(nz64);
            const auto here = probeCell(nx, ny, nz);
            const auto below = probeCell(nx, ny, nz - 1);
            const bool airOverWalkableFullBlock =
                here.tileId == 0u && below.tileId != 0u &&
                below.classification94 == kPe32GooeyBlobFullBlockHeight &&
                (below.flagsB0 & kPe32GooeyBlobWalkableFlag) != 0u;
            const bool walkableNonFullTile =
                here.tileId != 0u &&
                here.classification94 != kPe32GooeyBlobFullBlockHeight &&
                (here.flagsB0 & kPe32GooeyBlobWalkableFlag) != 0u;
            if (airOverWalkableFullBlock || walkableNonFullTile) {
                candidates[count++] = {nx, ny, nz};
                break;
            }
        }
    }

    out.candidateCount = count;
    if (count == 0u)
        return out;

    // Exact 0x0048abfe..0x0048ac17 & 0x0048acec: draw PRNG ONLY when count > 0.
    out.chosenIndex = prngMod(nextPrng(), count);
    out.targetCell = candidates[out.chosenIndex];
    out.childDuration = clampI32(static_cast<std::int64_t>(parentInitialDuration) - static_cast<std::int64_t>(spellStrength));
    out.spread = true;
    return out;
}

Pe32GooeyBlobSpreadOutcome pe32EvaluateGooeyBlobSpread(Pe32TileCoord3 origin,
                                                       Pe32TileCoord3 mapDims,
                                                       std::uint32_t remainingTicks,
                                                       std::int32_t parentInitialDuration,
                                                       std::uint32_t spellStrength,
                                                       std::uint32_t prngWord,
                                                       const Pe32GooeyBlobCellProbe& probeCell,
                                                       bool wrapToroidal) {
    return pe32EvaluateGooeyBlobSpreadLazy(
        origin, mapDims, remainingTicks, parentInitialDuration, spellStrength,
        [prngWord]() { return prngWord; }, probeCell, wrapToroidal);
}

Pe32GraveyardSinkOutcome pe32ComputeGraveyardColumnSink(
    std::int32_t startZ,
    std::int32_t mapZ,
    std::uint16_t tile466ReplacementKind,
    const Pe32GraveyardLayerFlagProbe& hasGraveyardFlag) {
    Pe32GraveyardSinkOutcome out;
    if (!hasGraveyardFlag || mapZ <= 0 || startZ < 0 || startZ >= mapZ)
        return out;

    // Exact 0x0049219a..0x004921cd: walk downward while (TileDef.flags_b0 & 4) != 0.
    std::int32_t depth = 0;
    std::int32_t curZ = startZ;
    while (curZ >= 0 && hasGraveyardFlag(curZ)) {
        ++depth;
        --curZ;
    }
    if (depth == 0)
        return out;

    // Exact 0x004921f8..0x00492203: baseZ = startZ + 1 - depth.
    const std::int32_t baseZ = std::clamp<std::int32_t>(startZ + 1 - depth, 0, mapZ - 1);
    out.collapsed = true;
    out.graveDepth = depth;
    out.baseZ = baseZ;
    out.finalBaseTileId = tile466ReplacementKind;

    // Post-3-step collapse (0x004922e1..0x00492345):
    // Step 1 clears baseZ+2, Step 2 clears baseZ+1, Step 3 replaces baseZ with TileDef[466]+0xa4.
    std::uint32_t n = 0;
    if (baseZ + 2 < mapZ)
        out.finalEdits[n++] = {baseZ + 2, 0u};
    if (baseZ + 1 < mapZ)
        out.finalEdits[n++] = {baseZ + 1, 0u};
    out.finalEdits[n++] = {baseZ, tile466ReplacementKind};
    out.editCount = n;
    return out;
}

Pe32GraveyardCollapseStepOutcome pe32StepGraveyardColumnCollapse(
    Pe32GraveyardCollapseStepState& state,
    std::int32_t startZ,
    std::int32_t mapZ,
    std::uint16_t tile466ReplacementKind,
    const Pe32GraveyardLayerFlagProbe& hasGraveyardFlag,
    const Pe32GraveyardTileReadFn& readTileId) {
    Pe32GraveyardCollapseStepOutcome out{};
    if (mapZ <= 0 || startZ < 0 || startZ >= mapZ) {
        out.finished = true;
        return out;
    }

    // Exact Chaos.exe 0x004920a4 (G01): firstStepFlag != 0 discovers baseZ, links, and blasts 0xff.
    if (state.firstStep) {
        state.firstStep = false;
        out.ranFirstStep = true;
        std::int32_t depth = 0;
        std::int32_t curZ = startZ;
        // Exact 0x004921a2 (G03): walk downward while (TileDef.flags_b0 & 4) != 0.
        while (curZ >= 0 && hasGraveyardFlag && hasGraveyardFlag(curZ)) {
            ++depth;
            --curZ;
        }
        out.graveDepth = depth;
        if (depth <= 0) {
            state.baseZ = startZ;
            out.shouldLinkBaseCell = true;
            out.shouldBlastBaseCell0xFF = true;
            out.finished = true;
            state.stepCounter = 0u;
            return out;
        }
        state.baseZ = std::clamp<std::int32_t>(startZ + 1 - depth, 0, mapZ - 1);
        out.shouldLinkBaseCell = true;
        out.shouldBlastBaseCell0xFF = true;
    }

    const std::int32_t baseZ = std::clamp<std::int32_t>(state.baseZ, 0, mapZ - 1);
    const std::uint32_t step = state.stepCounter;
    if (step == 0u || step > 3u) {
        // Exact 0x004922df (G06 taken): counter outside {1,2,3} returns without modifying cells.
        out.finished = true;
        return out;
    }
    state.stepCounter = step - 1u;

    if (step == 3u) {
        // Exact 0x004922df fallthrough (G06 F): copy cell(baseZ+2) down into baseZ+1 and clear baseZ+2.
        if (baseZ + 2 < mapZ) {
            const std::uint16_t upper = readTileId ? readTileId(baseZ + 2) : 0u;
            out.edits[out.editCount++] = {baseZ + 1, upper};
            out.edits[out.editCount++] = {baseZ + 2, 0u};
        }
    } else if (step == 2u) {
        // Exact 0x004922dc (G05 T): copy cell(baseZ+1) down into baseZ and clear baseZ+1.
        if (baseZ + 1 < mapZ) {
            const std::uint16_t mid = readTileId ? readTileId(baseZ + 1) : 0u;
            out.edits[out.editCount++] = {baseZ, mid};
            out.edits[out.editCount++] = {baseZ + 1, 0u};
        }
    } else {
        // Exact 0x004922d9 (G04 T): morph baseZ to TileDef[466].replacement (+0xa4) and finish.
        out.edits[out.editCount++] = {baseZ, tile466ReplacementKind};
        out.finished = true;
    }
    return out;
}

Pe32GroundSnapOutcome pe32SnapToNearestValidGroundCell25(Pe32TileCoord3 origin,
                                                         Pe32TileCoord3 mapDims,
                                                         const Pe32GroundSnapProbe& probeCell,
                                                         bool wrapToroidal) {
    Pe32GroundSnapOutcome out;
    if (!probeCell || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 1)
        return out;

    for (std::size_t idx = 0; idx < kPe32Spiral5x5Offsets.size(); ++idx) {
        const auto [dx, dy] = kPe32Spiral5x5Offsets[idx];
        const std::int64_t nx64 = static_cast<std::int64_t>(origin.x) + dx;
        const std::int64_t ny64 = static_cast<std::int64_t>(origin.y) + dy;
        std::int32_t nx = 0;
        std::int32_t ny = 0;
        if (wrapToroidal) {
            nx = wrapAxis64(nx64, mapDims.x);
            ny = wrapAxis64(ny64, mapDims.y);
        } else if (nx64 < 0 || nx64 >= mapDims.x || ny64 < 0 || ny64 >= mapDims.y) {
            continue;
        } else {
            nx = static_cast<std::int32_t>(nx64);
            ny = static_cast<std::int32_t>(ny64);
        }
        // Exact 0x0049355d..0x00493663: scan z+1, z, z-1 requiring 1 <= nz < mapZ.
        for (std::int32_t step = 0; step < 3; ++step) {
            const std::int64_t nz64 = static_cast<std::int64_t>(origin.z) + 1 - step;
            if (nz64 < 1 || nz64 >= mapDims.z)
                continue;
            const std::int32_t nz = static_cast<std::int32_t>(nz64);
            const auto cell = probeCell(nx, ny, nz);
            if (cell.creatureOccupant != 0xffffu || cell.itemOccupant != 0xffffu)
                continue;
            if ((cell.flagsB0 & kPe32GroundSnapPlaceableFlag) == 0u)
                continue;
            bool validSurface = false;
            if (cell.tileId == 0u) {
                const auto below = probeCell(nx, ny, nz - 1);
                if (below.tileId != 0u && below.classification94 == 0x10)
                    validSurface = true;
            } else if (cell.classification94 == 1) {
                validSurface = true;
            }
            if (validSurface) {
                out.found = true;
                out.snappedCell = {nx, ny, nz};
                out.spiralIndex = static_cast<std::uint32_t>(idx);
                return out;
            }
        }
    }
    return out;
}

std::int32_t pe32ResolveJudgementOwnerArmy(std::int32_t ownerArmy,
                                           std::uint32_t flag54,
                                           std::int32_t wanderingArmyId) {
    if (ownerArmy == -1 && flag54 == kPe32JudgementOwnerFallbackFlag && wanderingArmyId >= 0)
        return wanderingArmyId;
    return ownerArmy;
}

Pe32WorldSubcellPoint pe32JudgementBoltOriginSubcell(std::int32_t tileX,
                                                     std::int32_t tileY,
                                                     std::int32_t tileZ,
                                                     std::int32_t mapZ) {
    const std::int64_t maxSky = std::max<std::int64_t>(0, static_cast<std::int64_t>(mapZ) * 16);
    const std::int64_t skyZ64 = std::min<std::int64_t>((static_cast<std::int64_t>(tileZ) + 4) * 16, maxSky);
    return {
        clampI32(static_cast<std::int64_t>(tileX) * 32 + 16),
        clampI32(static_cast<std::int64_t>(tileY) * 32 + 16),
        clampI32(skyZ64),
    };
}

bool pe32IsJudgementAreaTargetEligible(bool alive,
                                       bool allied,
                                       std::int32_t speciesId,
                                       bool withinRange3D) {
    return alive && !allied && !pe32IsWizardSpecies(speciesId) && withinRange3D;
}

Pe32EffectCircleSpanTable pe32BuildEffectCircleSpanTable(std::int32_t radius) {
    Pe32EffectCircleSpanTable table;
    if (radius < 0)
        radius = 0;
    table.radius = radius;
    // Exact 0x00484168..0x00484196: minY = -1 - radius, row count = radius - minY + 1 = 2*radius + 2.
    table.minY = -1 - radius;
    const std::size_t rowCount = static_cast<std::size_t>(radius - table.minY + 1);
    table.rows.assign(rowCount, Pe32CircleRowSpan{});

    auto plot = [&](std::int32_t px, std::int32_t py) {
        const std::int32_t rowIdx = py - table.minY;
        if (rowIdx < 0 || static_cast<std::size_t>(rowIdx) >= table.rows.size())
            return;
        auto& span = table.rows[static_cast<std::size_t>(rowIdx)];
        if (px > span.maxX)
            span.maxX = px;
        if (px < span.minX)
            span.minX = px;
    };

    // Exact 0x0048418e..0x00484286: 4 cardinal endpoints (0, +r), (0, -r), (+r, 0), (-r, 0).
    plot(0, radius);
    plot(0, -radius);
    plot(radius, 0);
    plot(-radius, 0);

    // Exact 0x0048428c..0x0048443c integer midpoint-circle octant scan.
    if (radius > 0) {
        std::int32_t x = 0;
        std::int32_t y = radius;
        std::int32_t d = 0;
        std::int32_t dX = 1;
        std::int32_t dY = 2 * radius - 1;
        while (x < y) {
            ++x;
            d += dX;
            dX += 2;
            if (2 * d > dY) {
                --y;
                d -= dY;
                dY -= 2;
            }
            if (x > y)
                break;
            plot(x, y);
            plot(-x, y);
            plot(x, -y);
            plot(-x, -y);
            if (x < y) {
                plot(y, x);
                plot(-y, x);
                plot(y, -x);
                plot(-y, -x);
            }
        }
    }

    std::int32_t spanSum = 0;
    std::int32_t cellCount = 0;
    for (const auto& span : table.rows) {
        if (!span.empty()) {
            spanSum += (span.maxX - span.minX);
            cellCount += (span.maxX - span.minX + 1);
        }
    }
    table.totalSpanSum = spanSum;
    table.totalCells = cellCount;
    return table;
}

std::pair<std::int32_t, std::int32_t>
pe32EffectCircleGetNthCell(const Pe32EffectCircleSpanTable& table, std::int32_t n) {
    if (table.rows.empty())
        return {0, 0};
    if (n < 0)
        n = 0;
    std::size_t rowIdx = 0;
    while (rowIdx < table.rows.size() && table.rows[rowIdx].empty())
        ++rowIdx;
    if (rowIdx >= table.rows.size())
        return {0, 0};

    // Exact 0x004840e0..0x0048413e row-span walk.
    while (rowIdx < table.rows.size()) {
        const auto& span = table.rows[rowIdx];
        const std::int32_t spanLen = span.maxX - span.minX;
        if (n <= spanLen) {
            return {span.minX + n, table.minY + static_cast<std::int32_t>(rowIdx)};
        }
        n -= spanLen;
        ++rowIdx;
        while (rowIdx < table.rows.size() && table.rows[rowIdx].empty())
            ++rowIdx;
    }
    // Clamp gracefully if caller passed n > totalSpanSum.
    for (std::size_t i = table.rows.size(); i > 0; --i) {
        const auto& span = table.rows[i - 1];
        if (!span.empty())
            return {span.maxX, table.minY + static_cast<std::int32_t>(i - 1)};
    }
    return {0, 0};
}

std::pair<std::int32_t, std::int32_t>
pe32SampleEffectCircleOffset(std::int32_t radius, std::uint32_t rawPrng) {
    const auto table = pe32BuildEffectCircleSpanTable(radius);
    if (table.totalSpanSum <= 0)
        return {0, 0};
    // Exact Chaos.exe 0x00483f80 + 0x00484150 + 0x0048de58/0x0048e07e -> 0x0048eb40:
    // Each row initializes to (minX=0x7fffffff, maxX=0x80000000), so its first plot
    // adds (minX - maxX) = -1 (mod 2^32) to [esi+4], yielding pe32Hi = totalSpanSum - nonEmptyRows
    // (e.g. 86 - 11 = 75 for radius 5). Storm Lightning (0x0048de58) and Meteor Shower
    // (0x0048e07e) call 0x0048eb40(hi=pe32Hi, lo=1) -> 1 + ((raw & 0x7fffffff) % (pe32Hi - 1)).
    std::int32_t nonEmptyRows = 0;
    for (const auto& span : table.rows) {
        if (!span.empty())
            ++nonEmptyRows;
    }
    const std::int32_t pe32Hi = table.totalSpanSum - nonEmptyRows;
    if (pe32Hi <= 1)
        return pe32EffectCircleGetNthCell(table, 0);
    const std::int32_t n = 1 + static_cast<std::int32_t>(
        prngMod(rawPrng, static_cast<std::uint32_t>(pe32Hi - 1)));
    return pe32EffectCircleGetNthCell(table, n);
}


} // namespace mnm::game
