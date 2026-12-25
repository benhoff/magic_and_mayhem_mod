#include "pe32_spell_mechanics.hpp"
#include "pe32_spell_cast_rules.hpp"
#include "pe32_spell_handlers_internal.hpp"

namespace mnm::game {
using namespace spell_handler_detail;

// ---------------------------------------------------------------------------
// 8. Group 2 Spell & Hazard Mechanics
// ---------------------------------------------------------------------------


std::uint32_t pe32Direction8FromDelta(std::int32_t dx, std::int32_t dy) {
    // Exact 0x004eacc0: atan2(float(dx), -float(dy)), wrapped to [0, 2*pi),
    // scaled by 4/pi (0x5c7138) + 0.5 (0x5c5a88), floored, masked to 0..7.
    constexpr double kTwoPiF32 = 6.2831854820251465;      // 0x005c713c
    constexpr double kFourOverPiF32 = 1.2732394933700562; // 0x005c7138
    double angle = std::atan2(static_cast<double>(dx), static_cast<double>(-dy));
    if (angle < 0.0)
        angle += kTwoPiF32;
    const std::int32_t dir =
        static_cast<std::int32_t>(std::floor(angle * kFourOverPiF32 + 0.5));
    return static_cast<std::uint32_t>(dir & 7);
}

Pe32SlothConeSetup pe32ComputeSlothConeSetup(Pe32TileCoord3 casterTile,
                                             Pe32TileCoord3 effectTile,
                                             Pe32TileCoord3 mapDims,
                                             bool wrapToroidal) {
    Pe32SlothConeSetup out;
    const std::int32_t dx = wrapToroidal ? torusSignedDelta(effectTile.x, casterTile.x, mapDims.x)
                                         : (effectTile.x - casterTile.x);
    const std::int32_t dy = wrapToroidal ? torusSignedDelta(effectTile.y, casterTile.y, mapDims.y)
                                         : (effectTile.y - casterTile.y);
    out.direction = pe32Direction8FromDelta(dx, dy);

    // Exact 0x004931cf..0x004931eb: if effect tile != caster tile, shift cone origin
    // 1 tile backward along 0x005dff1c[dir] so creatures standing on effectTile sit in front.
    out.origin = effectTile;
    if (effectTile.x != casterTile.x || effectTile.y != casterTile.y) {
        const auto [bx, by] = kPe32SlothConeBackwardOffsets[out.direction];
        out.origin.x = wrapToroidal ? wrapAxis(effectTile.x + bx, mapDims.x)
                                    : (effectTile.x + bx);
        out.origin.y = wrapToroidal ? wrapAxis(effectTile.y + by, mapDims.y)
                                    : (effectTile.y + by);
    }
    const auto [fx, fy] = kPe32CompassDir8Offsets[out.direction];
    out.forwardDir = {fx, fy, 0};
    return out;
}

Pe32SlothConeOutcome pe32EvaluateSlothConeTarget(Pe32TileCoord3 coneOrigin,
                                                 Pe32TileCoord3 coneDirTile,
                                                 Pe32TileCoord3 creatureTile,
                                                 Pe32TileCoord3 mapDims,
                                                 std::int32_t rangeFine,
                                                 std::int32_t slothDuration,
                                                 bool wrapToroidal) {
    Pe32SlothConeOutcome out;
    if (rangeFine <= 0)
        return out;
    // Exact 0x0052a162..0x0052a171: skip creature standing on exact cone origin tile.
    if (creatureTile.x == coneOrigin.x && creatureTile.y == coneOrigin.y &&
        creatureTile.z == coneOrigin.z) {
        return out;
    }

    // Exact 0x0052a17b..0x0052a22c: fine-unit displacement (x<<5, y<<5, z<<4) with toroidal XY wrap.
    const std::int32_t spanFx = mapDims.x * 32;
    const std::int32_t spanFy = mapDims.y * 32;
    const std::int32_t vx =
        wrapToroidal && spanFx > 0
            ? torusSignedDelta(creatureTile.x * 32, coneOrigin.x * 32, spanFx)
            : (creatureTile.x - coneOrigin.x) * 32;
    const std::int32_t vy =
        wrapToroidal && spanFy > 0
            ? torusSignedDelta(creatureTile.y * 32, coneOrigin.y * 32, spanFy)
            : (creatureTile.y - coneOrigin.y) * 32;
    const std::int32_t vz = (creatureTile.z - coneOrigin.z) * 16;

    // Exact 0x004e1475..0x004e148d: int(sqrt(vx^2 + vy^2 + vz^2)) < rangeFine.
    const std::int64_t vSq = static_cast<std::int64_t>(vx) * vx +
                             static_cast<std::int64_t>(vy) * vy +
                             static_cast<std::int64_t>(vz) * vz;
    const std::int32_t fineDist =
        static_cast<std::int32_t>(std::sqrt(static_cast<double>(vSq)));
    if (fineDist >= rangeFine)
        return out;

    // Exact 0x0052a231..0x0052a2a0: direction fine vector (dx<<5, dy<<5, dz<<4),
    // dot >= 0 && (dot*dot)*4 >= |v|^2 * |d|^2 (60-degree half-angle cone).
    const std::int64_t dfx = static_cast<std::int64_t>(coneDirTile.x) * 32;
    const std::int64_t dfy = static_cast<std::int64_t>(coneDirTile.y) * 32;
    const std::int64_t dfz = static_cast<std::int64_t>(coneDirTile.z) * 16;
    const std::int64_t dSq = dfx * dfx + dfy * dfy + dfz * dfz;
    if (dSq <= 0)
        return out;

    const std::int64_t dot = static_cast<std::int64_t>(vx) * dfx +
                             static_cast<std::int64_t>(vy) * dfy +
                             static_cast<std::int64_t>(vz) * dfz;
    if (dot < 0)
        return out;
    if ((dot * dot) * 4 < vSq * dSq)
        return out;

    // Exact 0x0052a2a2..0x0052a303: write status77c = slothDuration, clear status778 = 0, dirtyValue = 1.
    out.affected = true;
    out.dirtyValue = true;
    if (slothDuration > 0) {
        out.newStatus77c = static_cast<std::uint32_t>(slothDuration);
        out.clearStatus778 = true;
    } else {
        out.newStatus77c = 0u;
        out.clearStatus778 = false;
    }
    return out;
}

Pe32FirePlacementOutcome pe32ValidateAndDropFirePlacement(Pe32TileCoord3 origin,
                                                          Pe32TileCoord3 mapDims,
                                                          std::int32_t waterLevel,
                                                          const Pe32FirePlacementProbe& probeCell) {
    Pe32FirePlacementOutcome out;
    out.landedCell = origin;
    if (!probeCell || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 0)
        return out;
    if (origin.x < 0 || origin.x >= mapDims.x || origin.y < 0 || origin.y >= mapDims.y)
        return out;
    // Exact 0x0048a782..0x0048a787: unsigned cmp (z + 1), mapZ; reject if z + 1 >= mapZ.
    if (origin.z < 0 || origin.z + 1 >= mapDims.z)
        return out;

    std::int32_t z = origin.z;
    bool droppedOk = true;
    Pe32FirePlacementCellInfo info = probeCell(origin.x, origin.y, z);

    // Exact 0x0048a796..0x0048a7f7: drop through air (tileId == 0 && z > 0) until non-air.
    if (info.tileId == 0u && z > 0) {
        --z;
        while (z >= 0) {
            info = probeCell(origin.x, origin.y, z);
            if (info.tileId != 0u)
                break;
            --z;
        }
        if (z < 0) {
            z = 0;
            droppedOk = false;
            info = probeCell(origin.x, origin.y, 0);
        }
    }
    out.landedCell = {origin.x, origin.y, z};

    // Exact 0x0048a883..0x0048a892: if droppedOk, reject if (cellFlags & 0x30) != 0.
    if (droppedOk && (info.cellFlags & kPe32FirePlacementBlockedFlags) != 0u)
        return out;

    // Exact 0x0048a893..0x0048a8a6: TileDef.burnTime (+0xc4) must be > 0.
    if (info.burnTime == 0u)
        return out;

    // Exact 0x0048a8a7..0x0048a8b7: landed z must be >= waterLevel (no underwater fire).
    if (z < waterLevel)
        return out;

    // Exact 0x0048a8b8..0x0048a8ba: if drop hit bottom without finding a tile, reject.
    if (!droppedOk)
        return out;

    // Exact 0x0048a8bc..0x0048a93a: top-face occlusion check (flags_b0 & 0x20 on both z and z+1).
    if ((info.flagsB0 & kPe32FireTopOcclusionFlag) != 0u && z + 1 < mapDims.z) {
        const auto above = probeCell(origin.x, origin.y, z + 1);
        if (above.tileId != 0u && (above.flagsB0 & kPe32FireTopOcclusionFlag) != 0u)
            return out;
    }

    out.valid = true;
    out.landedBurnTime = info.burnTime;
    return out;
}

std::pair<std::uint32_t, std::uint32_t> pe32TangleVinePerpendicularDirs(std::uint32_t facingDir) {
    // Exact 0x004923c5..0x00492436: (facing - 2) mod 8 and (facing + 2) mod 8.
    const std::uint32_t f = facingDir & 7u;
    return {(f + 6u) & 7u, (f + 2u) & 7u};
}

Pe32TangleVineSpreadOutcome pe32SpreadTangleVineDir(Pe32TileCoord3 origin,
                                                    std::uint32_t dir,
                                                    Pe32TileCoord3 mapDims,
                                                    const Pe32GooeyBlobCellProbe& probeCell,
                                                    bool wrapToroidal) {
    Pe32TangleVineSpreadOutcome out;
    out.dir = dir & 7u;
    if (!probeCell || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 1)
        return out;

    const auto [dx, dy] = kPe32CompassDir8Offsets[out.dir];
    std::int32_t nx = origin.x + dx;
    std::int32_t ny = origin.y + dy;
    if (wrapToroidal) {
        nx = wrapAxis(nx, mapDims.x);
        ny = wrapAxis(ny, mapDims.y);
    } else if (nx < 0 || nx >= mapDims.x || ny < 0 || ny >= mapDims.y) {
        return out;
    }

    // Exact 0x00492940..0x004929eb: scan z+1, z, z-1 requiring 1 <= nz < mapZ.
    for (std::int32_t step = 0; step < 3; ++step) {
        const std::int32_t nz = origin.z + 1 - step;
        if (nz < 1 || nz >= mapDims.z)
            continue;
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
            out.spawned = true;
            out.targetCell = {nx, ny, nz};
            return out;
        }
    }
    return out;
}

std::int32_t pe32ScythianBowRangeFine(std::int32_t spell78DamageTiles) {
    if (spell78DamageTiles <= 0)
        return 0;
    return spell78DamageTiles << 5;
}

bool pe32ScythianBowUsesBallisticArc(std::int32_t fineDist, std::int32_t rangeFine) {
    // Exact 0x00491cdd..0x00491d14: flag starts 1, cleared to 0 if fineDist >= (rangeFine >> 1).
    if (rangeFine <= 0)
        return false;
    return fineDist < (rangeFine >> 1);
}

std::int32_t pe32ScoreScythianBowCandidate(std::int32_t tileDist,
                                           std::int32_t targetHp,
                                           std::int32_t targetSpeciesId,
                                           std::uint32_t rawPrng) {
    // Exact 0x00491eff..0x00491f76:
    //   base = max(0, (35 - tileDist) * 20 - targetHp)
    //   + (isWizard ? 100 : 0) + ((rawPrng & 0x7fffffff) % 50)
    std::int32_t score = (35 - tileDist) * 20 - targetHp;
    if (score < 0)
        score = 0;
    if (pe32IsWizardSpecies(targetSpeciesId))
        score += 100;
    score += static_cast<std::int32_t>(prngMod(rawPrng, 50u));
    return score;
}

Pe32ScythianBowTargetOutcome pe32SelectScythianBowTarget(
    const std::vector<Pe32ScythianBowCandidate>& candidates,
    std::optional<std::uint32_t> forcedTargetSlot,
    bool preferForcedTarget,
    std::int32_t rangeFine,
    const std::function<std::uint32_t()>& nextPrng,
    const std::function<bool(std::uint32_t slot, bool ballisticArc)>& hasClearShot) {
    Pe32ScythianBowTargetOutcome out;
    if (rangeFine <= 0 || !hasClearShot)
        return out;

    // Exact 0x00491bb1..0x00491da4: check existing / wizard-forced target first.
    if (forcedTargetSlot.has_value()) {
        for (const auto& cand : candidates) {
            if (cand.slot != *forcedTargetSlot)
                continue;
            const bool eligible = cand.active && cand.hp > 0 && cand.visibleToOwner &&
                                  (cand.hostile || preferForcedTarget) &&
                                  cand.fineDist < rangeFine;
            if (eligible) {
                const bool arc = pe32ScythianBowUsesBallisticArc(cand.fineDist, rangeFine);
                if (hasClearShot(cand.slot, arc)) {
                    out.found = true;
                    out.targetSlot = cand.slot;
                    out.ballisticArc = arc;
                    return out;
                }
            }
            break;
        }
    }

    // Exact 0x00491dc6..0x00492030: iterate creatures, score with R250 % 50, verify trajectory.
    std::int32_t bestScore = 0;
    for (const auto& cand : candidates) {
        if (!cand.active || cand.hp <= 0 || !cand.hostile || !cand.visibleToOwner)
            continue;
        if (cand.fineDist >= rangeFine)
            continue;
        const bool arc = pe32ScythianBowUsesBallisticArc(cand.fineDist, rangeFine);
        const std::uint32_t rawPrng = nextPrng ? nextPrng() : 0u;
        const std::int32_t score =
            pe32ScoreScythianBowCandidate(cand.tileDist, cand.hp, cand.speciesId, rawPrng);
        if (score <= bestScore)
            continue;
        if (!hasClearShot(cand.slot, arc))
            continue;
        bestScore = score;
        out.found = true;
        out.targetSlot = cand.slot;
        out.ballisticArc = arc;
        out.bestScore = bestScore;
    }
    return out;
}

Pe32EntangleOutcome pe32EvaluateEnterEntangledBehavior6(const Pe32EntangleCreatureState& state) {
    Pe32EntangleOutcome out;
    // Exact 0x0050cf37..0x0050cf42: species 27 (Hermes) resets via 0x0050ab30 and returns.
    if (state.speciesId == kPe32EntangleHermesSpeciesId) {
        out.resetHermes = true;
        return out;
    }
    // Exact 0x0050cf43..0x0050cf68: reject prevBehavior==8, mode!=0, species==22.
    if (state.prevBehavior == 8u || state.mode != 0u ||
        state.speciesId == kPe32EntangleImmuneSpeciesId) {
        return out;
    }
    // Exact 0x0050cf69..0x0050cf88: reject levitating non-flier unless equipped with Ornithopter (3).
    if (state.hasLevitateVisual && !state.speciesCanFly && state.wizardEquipMode != 3u)
        return out;

    // Exact 0x0050cf89..0x0050cfaf: clear marker, blockDE3, block962, block963, readiness.
    out.applied = true;
    out.clearCombatRouteFlags = true;

    // Exact 0x0050cfb5..0x0050d036: release melee slot and decrement opponent incoming (+0x668).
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

    // Exact 0x0050d037..0x0050d04f: if alive and behavior != 6, transition to behavior 6.
    if (state.health > 0u && state.behavior != kPe32EntangledBehavior)
        out.transitionToBehavior6 = true;
    return out;
}

Pe32GroundDropOutcome pe32DropEffectToGroundSurface(Pe32TileCoord3 origin,
                                                    Pe32TileCoord3 mapDims,
                                                    const Pe32GroundDropProbe& probeCell) {
    Pe32GroundDropOutcome out;
    out.landedCell = origin;
    if (!probeCell || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 0) {
        out.released = true;
        return out;
    }
    if (origin.x < 0 || origin.x >= mapDims.x || origin.y < 0 || origin.y >= mapDims.y ||
        origin.z < 0 || origin.z >= mapDims.z) {
        out.released = true;
        return out;
    }

    std::int32_t z = origin.z;
    Pe32GroundDropCellInfo info = probeCell(origin.x, origin.y, z);
    // Exact 0x0048a0d5..0x0048a0f3: drop downward while air (tileId == 0) && z > 0.
    while (info.tileId == 0u && z > 0) {
        --z;
        info = probeCell(origin.x, origin.y, z);
    }

    // Exact 0x0048a0f5..0x0048a119: lift z by +1 if landed tile is a full-height solid block (0x10).
    if (info.classification94 == 0x10)
        ++z;

    // Exact 0x0048a11a..0x0048a12d: unsigned cmp z, mapZ; if z >= mapZ, release effect (0x004943f0).
    if (z < 0 || z >= mapDims.z) {
        out.released = true;
        out.landedCell = {origin.x, origin.y, z};
        return out;
    }

    // Exact 0x0048a1a1..0x0048a1de: fineZ = z * 16 + (class94 != 0x10 ? class94 : 0).
    const auto finalInfo = probeCell(origin.x, origin.y, z);
    std::int32_t fineZ = z * 16;
    if (finalInfo.classification94 != 0x10)
        fineZ += finalInfo.classification94;

    out.released = false;
    out.landedCell = {origin.x, origin.y, z};
    out.fineZ = fineZ;
    return out;
}


} // namespace mnm::game
