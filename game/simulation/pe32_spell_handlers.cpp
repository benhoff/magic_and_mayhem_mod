#include "pe32_spell_handlers.hpp"
#include <algorithm>

namespace mnm::game {
namespace {

std::uint32_t prngMod(std::uint32_t rawPrng, std::uint32_t modulus) {
    return (rawPrng & 0x7fffffffu) % modulus;
}

} // namespace

bool pe32IsWizardSpecies(std::int32_t speciesId) {
    return speciesId == 0 || speciesId == 24 || speciesId == 25 || speciesId == 26;
}

std::uint32_t pe32ManaRefundFp8(std::int32_t manaCost) {
    if (manaCost <= 0)
        return 0u;
    const std::uint32_t clamped = static_cast<std::uint32_t>(std::min<std::int32_t>(manaCost, 0x00ffffff));
    return clamped << 8u;
}

std::uint32_t pe32CheckResistChancePct(std::int32_t strength, std::int32_t resist) {
    if (strength <= 0)
        return 0u;
    if (resist <= 0)
        return 100u;
    const std::uint64_t s = static_cast<std::uint64_t>(strength);
    const std::uint64_t r = static_cast<std::uint64_t>(resist);
    return static_cast<std::uint32_t>((100ull * s) / (s + r));
}

bool pe32CheckSpellResist(std::uint32_t rawPrng,
                          std::int32_t strength,
                          std::int32_t resist,
                          bool doMRCheck,
                          bool doITCheck,
                          bool doBRCheck) {
    if (!doMRCheck && !doITCheck && !doBRCheck)
        return true;
    const std::uint32_t chancePct = pe32CheckResistChancePct(strength, resist);
    const std::uint32_t roll = prngMod(rawPrng, 100u);
    return roll < chancePct;
}

std::uint32_t pe32EarthbindDurationFrames(std::int32_t spellDuration,
                                          std::int32_t targetMagicResist) {
    if (spellDuration <= 0)
        return 0u;
    const std::uint32_t num = static_cast<std::uint32_t>(spellDuration);
    const std::uint32_t denom =
        targetMagicResist > 0 ? static_cast<std::uint32_t>(targetMagicResist) : 1u;
    return num / denom;
}

Pe32LevitateOutcome pe32EvaluateLevitateCast(const Pe32LevitateTargetState& target,
                                             std::int32_t manaCost,
                                             bool isWizardCaster) {
    Pe32LevitateOutcome out;
    if (!target.alive || target.alreadyLevitatingOrAirborne || target.immobileOrLocked) {
        out.applied = false;
        out.spawnVisual = false;
        out.soundId = kPe32SoundSpellFail;
        out.manaRefundFp8 = isWizardCaster ? pe32ManaRefundFp8(manaCost) : 0u;
        return out;
    }
    out.applied = true;
    out.spawnVisual = !target.hasVisualAttachment;
    out.soundId = kPe32SoundLevitate;
    out.manaRefundFp8 = 0u;
    return out;
}

Pe32SubversionOutcome pe32EvaluateSubversionCast(std::uint32_t rawPrng,
                                                 std::int32_t spellStrength,
                                                 std::int32_t targetSpecies,
                                                 std::int32_t targetMagicResist,
                                                 bool doMRCheck) {
    Pe32SubversionOutcome out;
    if (pe32IsWizardSpecies(targetSpecies)) {
        out.succeeded = false;
        out.rejectedWizardSpecies = true;
        return out;
    }
    out.chancePct = doMRCheck ? pe32CheckResistChancePct(spellStrength, targetMagicResist) : 100u;
    out.succeeded = pe32CheckSpellResist(rawPrng, spellStrength, targetMagicResist,
                                         doMRCheck, false, false);
    out.hostilityBoost = out.succeeded ? 100 : 0;
    return out;
}

Pe32LureOutcome pe32EvaluateLureCast(bool targetValidAndAlive,
                                     std::int32_t spellDuration,
                                     std::int32_t manaCost,
                                     bool isWizardCaster) {
    Pe32LureOutcome out;
    if (!targetValidAndAlive) {
        out.applied = false;
        out.soundId = kPe32SoundSpellFail;
        out.manaRefundFp8 = isWizardCaster ? pe32ManaRefundFp8(manaCost) : 0u;
        return out;
    }
    out.applied = true;
    out.lureTimerFrames = spellDuration > 0 ? static_cast<std::uint32_t>(spellDuration) : 0u;
    out.hostilityBoost = 100;
    out.soundId = kPe32SoundLure;
    out.manaRefundFp8 = 0u;
    return out;
}

Pe32BraveryResistOutcome pe32EvaluateTerrorResist(std::uint32_t rawPrng,
                                                  std::int32_t spellStrength,
                                                  std::int32_t targetBravery,
                                                  bool doBRCheck) {
    Pe32BraveryResistOutcome out;
    out.chancePct = doBRCheck ? pe32CheckResistChancePct(spellStrength, targetBravery) : 100u;
    out.feared = pe32CheckSpellResist(rawPrng, spellStrength, targetBravery,
                                      false, false, doBRCheck);
    return out;
}

std::uint32_t pe32RollRaiseDeadSpecies(std::uint32_t rawPrng) {
    switch (prngMod(rawPrng, 3u)) {
    case 0u:
        return kPe32SpeciesSkeleton;
    case 1u:
        return kPe32SpeciesZombie;
    default:
        return kPe32SpeciesWraith;
    }
}

Pe32SpecialSummonOutcome pe32EvaluateRaiseDeadCast(std::uint32_t rawPrng,
                                                   bool spawnSucceeded,
                                                   std::int32_t manaCost,
                                                   bool isWizardCaster) {
    Pe32SpecialSummonOutcome out;
    out.speciesId = pe32RollRaiseDeadSpecies(rawPrng);
    out.isIllusion = false;
    if (!spawnSucceeded) {
        out.spawned = false;
        out.soundId = kPe32SoundSpellFail;
        out.manaRefundFp8 = isWizardCaster ? pe32ManaRefundFp8(manaCost) : 0u;
        return out;
    }
    out.spawned = true;
    return out;
}

Pe32SpecialSummonOutcome pe32EvaluateIllusionCast(bool targetValidAndAlive,
                                                  std::uint32_t targetSpecies,
                                                  bool placementSucceeded,
                                                  std::int32_t manaCost,
                                                  bool isWizardCaster) {
    Pe32SpecialSummonOutcome out;
    out.isIllusion = true;
    out.speciesId = targetSpecies;
    if (!targetValidAndAlive || !placementSucceeded) {
        out.spawned = false;
        out.soundId = kPe32SoundSpellFail;
        out.manaRefundFp8 = isWizardCaster ? pe32ManaRefundFp8(manaCost) : 0u;
        return out;
    }
    out.spawned = true;
    return out;
}

Pe32BuryTargetOutcome pe32EvaluateBuryTarget(std::uint32_t rawPrng,
                                             std::int32_t runtimeStrength,
                                             std::int32_t targetSpecies,
                                             std::int32_t targetMagicResist,
                                             bool doMRCheck) {
    Pe32BuryTargetOutcome out;
    if (pe32IsWizardSpecies(targetSpecies)) {
        out.buried = false;
        out.rejectedWizardSpecies = true;
        return out;
    }
    out.chancePct = doMRCheck ? pe32CheckResistChancePct(runtimeStrength, targetMagicResist) : 100u;
    out.buried = pe32CheckSpellResist(rawPrng, runtimeStrength, targetMagicResist,
                                      doMRCheck, false, false);
    out.soundId = out.buried ? kPe32SoundBury : 0u;
    return out;
}

Pe32JudgementOutcome pe32EvaluateJudgementTarget(std::uint32_t rawPrng,
                                                 std::int32_t spellDamageAsStrength,
                                                 std::int32_t targetSpecies,
                                                 std::int32_t targetMagicResist,
                                                 bool doMRCheck) {
    Pe32JudgementOutcome out;
    if (pe32IsWizardSpecies(targetSpecies)) {
        out.banished = false;
        out.rejectedWizardSpecies = true;
        return out;
    }
    out.chancePct =
        doMRCheck ? pe32CheckResistChancePct(spellDamageAsStrength, targetMagicResist) : 100u;
    out.banished = pe32CheckSpellResist(rawPrng, spellDamageAsStrength, targetMagicResist,
                                        doMRCheck, false, false);
    return out;
}

std::int32_t pe32ResolveFireTileDamage(std::int32_t speciesFireDamage,
                                       bool targetFireImmune,
                                       std::int32_t spellFallbackDamage) {
    if (targetFireImmune)
        return 0;
    if (speciesFireDamage > 0)
        return speciesFireDamage;
    return std::max<std::int32_t>(0, spellFallbackDamage);
}

bool pe32ShouldSpawnMeteor(std::uint32_t rawPrng, std::int32_t spellStrength) {
    if (spellStrength <= 0)
        return false;
    return prngMod(rawPrng, 100u) < static_cast<std::uint32_t>(spellStrength);
}

Pe32TornadoPhase pe32TornadoPhaseForElapsed(std::uint32_t elapsedTicks) {
    return elapsedTicks < kPe32TornadoPhaseThreshold ? Pe32TornadoPhase::initialSpinup
                                                     : Pe32TornadoPhase::fullVortex;
}

std::uint32_t pe32RollTornadoDirection(std::uint32_t rawPrng) {
    return prngMod(rawPrng, 2u);
}

Pe32TotemHandlerKind pe32ClassifyTotemHandler(std::uint32_t spellId) {
    switch (spellId) {
    case 70u:
        return Pe32TotemHandlerKind::guardian;
    case 69u:
        return Pe32TotemHandlerKind::totemOfLife;
    case 65u:
    case 91u:
    case 92u:
        return Pe32TotemHandlerKind::sharedAura;
    default:
        return Pe32TotemHandlerKind::none;
    }
}

Pe32WorldSubcellPoint pe32SnapTotemTileCenter(std::int32_t tileX,
                                              std::int32_t tileY,
                                              std::int32_t tileZ) {
    return {tileX * 32 + 16, tileY * 32 + 16, tileZ * 16};
}

Pe32WizardEquipMode pe32WizardEquipModeForSpell(std::uint32_t spellId) {
    switch (spellId) {
    case 83u:
        return Pe32WizardEquipMode::excalibur;
    case 78u:
        return Pe32WizardEquipMode::scythianBow;
    case 84u:
        return Pe32WizardEquipMode::ornithopter;
    default:
        return Pe32WizardEquipMode::none;
    }
}

Pe32WizardEquipOutcome pe32EvaluateWizardEquip(Pe32WizardEquipMode requestedMode,
                                               bool targetEligibleAndAlive,
                                               bool targetIsFlyingSpecies,
                                               Pe32WizardEquipMode currentMode,
                                               std::int32_t manaCost,
                                               bool isWizardCaster) {
    Pe32WizardEquipOutcome out;
    out.resultingMode = currentMode;

    const bool rejected =
        requestedMode == Pe32WizardEquipMode::none || !targetEligibleAndAlive ||
        (requestedMode == Pe32WizardEquipMode::ornithopter && targetIsFlyingSpecies) ||
        (currentMode == requestedMode);
    if (rejected) {
        out.equipped = false;
        out.soundId = kPe32SoundSpellFail;
        out.manaRefundFp8 = isWizardCaster ? pe32ManaRefundFp8(manaCost) : 0u;
        return out;
    }

    out.equipped = true;
    out.resultingMode = requestedMode;
    out.manaRefundFp8 = 0u;
    switch (requestedMode) {
    case Pe32WizardEquipMode::excalibur:
        out.soundId = kPe32SoundExcalibur;
        break;
    case Pe32WizardEquipMode::scythianBow:
        out.soundId = kPe32SoundScythianBow;
        out.transitionState = kPe32StateScythianBow;
        break;
    case Pe32WizardEquipMode::ornithopter:
    case Pe32WizardEquipMode::none:
        break;
    }
    return out;
}

Pe32LucifersFarewellOutcome pe32EvaluateLucifersFarewellArm(bool targetValidAndAlive,
                                                            bool alreadyArmed,
                                                            std::int32_t targetHp,
                                                            std::uint32_t currentTick,
                                                            std::int32_t spellDuration,
                                                            std::int32_t manaCost,
                                                            bool isWizardCaster,
                                                            bool alreadyPlayedArmSound) {
    Pe32LucifersFarewellOutcome out;
    if (!targetValidAndAlive || alreadyArmed || targetHp <= 0) {
        out.armed = false;
        out.soundId = kPe32SoundSpellFail;
        out.manaRefundFp8 = isWizardCaster ? pe32ManaRefundFp8(manaCost) : 0u;
        return out;
    }
    out.armed = true;
    out.armedPayloadHp = targetHp;
    const std::uint32_t dur = spellDuration > 0 ? static_cast<std::uint32_t>(spellDuration) : 0u;
    out.detonateTick = currentTick + dur;
    out.soundId = alreadyPlayedArmSound ? 0u : kPe32SoundLucifersFarewell;
    out.manaRefundFp8 = 0u;
    return out;
}

Pe32Spell102Outcome pe32ResolveSpell102(bool hasValidTarget, std::int32_t spellDamage) {
    Pe32Spell102Outcome out;
    if (hasValidTarget) {
        out.branch = Pe32Spell102Branch::targetedCreature;
        out.areaDamage = 0;
    } else {
        out.branch = Pe32Spell102Branch::areaDamageTail;
        out.areaDamage = std::max<std::int32_t>(0, spellDamage);
    }
    return out;
}

namespace {

std::int32_t wrapAxis(std::int32_t v, std::int32_t span) {
    if (span <= 0)
        return 0;
    std::int32_t r = v % span;
    return r < 0 ? r + span : r;
}

} // namespace

Pe32FireSpreadOutcome pe32EvaluateFireSpread(Pe32TileCoord3 origin,
                                             Pe32TileCoord3 mapDims,
                                             std::uint32_t dirPrng,
                                             std::uint32_t rollPrng,
                                             const Pe32FireCellProbe& probeCell) {
    Pe32FireSpreadOutcome out;
    if (!probeCell || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 0)
        return out;
    if (origin.x < 0 || origin.x >= mapDims.x || origin.y < 0 || origin.y >= mapDims.y)
        return out;
    const std::int32_t baseNextZ = origin.z + 1;
    if (baseNextZ < 0 || baseNextZ >= mapDims.z || origin.z < 0 || origin.z >= mapDims.z)
        return out;

    Pe32TileCoord3 chosen{origin.x, origin.y, baseNextZ};
    Pe32FireSpreadCellInfo chosenInfo = probeCell(origin.x, origin.y, origin.z);

    // Exact 0x0048a586..0x0048a5f6: if current tile is air or has flag 0x10,
    // pick a 4-way cardinal neighbor (dirPrng & 3) and scan z+1, z, z-1.
    if (chosenInfo.tileId == 0u || (chosenInfo.flags & kPe32FireBlockedCellFlag) != 0u) {
        out.searchedNeighbor = true;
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

    // Exact 0x0048a600..0x0048a623: ((rollPrng & 0x7fffffff) % 99 + 1) < TileDef+0xa0.
    out.roll1To99 = prngMod(rollPrng, 99u) + 1u;
    out.tileFlammability = chosenInfo.flammability;
    out.targetCell = chosen;
    out.spread = out.roll1To99 < out.tileFlammability;
    return out;
}

Pe32GooeyBlobWrapOutcome pe32EvaluateGooeyBlob2x2Wrap(Pe32TileCoord3 creatureRoot,
                                                      std::uint32_t footprintWidth,
                                                      std::uint32_t existingChildCount,
                                                      std::int32_t currentStrength,
                                                      std::int32_t spellStrength,
                                                      Pe32TileCoord3 mapDims,
                                                      bool wrapToroidal) {
    Pe32GooeyBlobWrapOutcome out;
    if (footprintWidth != 2u || existingChildCount == kPe32GooeyBlob2x2SiblingCount ||
        mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 0) {
        return out;
    }
    auto mapCoord = [&](std::int32_t v, std::int32_t span) -> std::int32_t {
        if (wrapToroidal)
            return wrapAxis(v, span);
        return std::clamp<std::int32_t>(v, 0, span - 1);
    };
    out.expanded = true;
    out.coveredCells[0] = {mapCoord(creatureRoot.x, mapDims.x),
                           mapCoord(creatureRoot.y, mapDims.y),
                           std::clamp<std::int32_t>(creatureRoot.z, 0, mapDims.z - 1)};
    for (std::size_t i = 0; i < kPe32GooeyBlob2x2SiblingOffsets.size(); ++i) {
        const auto [dx, dy] = kPe32GooeyBlob2x2SiblingOffsets[i];
        out.coveredCells[i + 1u] = {mapCoord(creatureRoot.x + dx, mapDims.x),
                                    mapCoord(creatureRoot.y + dy, mapDims.y),
                                    out.coveredCells[0].z};
    }
    out.childStrength = currentStrength - spellStrength;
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
    Pe32GooeyBlobSpreadOutcome out;
    if (!probeCell || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 1)
        return out;
    // Exact 0x0048aa8a: unsigned cmp [esi+0x1d2], SPELL[spellId].SpellStrength.
    if (remainingTicks < spellStrength)
        return out;

    std::array<Pe32TileCoord3, 8> candidates{};
    std::uint32_t count = 0u;

    for (const auto& [dx, dy] : kPe32GooeyBlobSpreadOffsets) {
        std::int32_t nx = origin.x + dx;
        std::int32_t ny = origin.y + dy;
        if (wrapToroidal) {
            nx = wrapAxis(nx, mapDims.x);
            ny = wrapAxis(ny, mapDims.y);
        } else if (nx < 0 || nx >= mapDims.x || ny < 0 || ny >= mapDims.y) {
            continue;
        }

        // Exact 0x0048ab0d..0x0048aba7: scan z = origin.z + 1, origin.z, origin.z - 1
        // requiring 1 <= z < mapZ; stop at first matching layer for this (nx, ny).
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
                candidates[count++] = {nx, ny, nz};
                break;
            }
        }
    }

    out.candidateCount = count;
    if (count == 0u)
        return out;

    // Exact 0x0048abfe..0x0048ac17 & 0x0048acec: (R250 & 0x7fffffff) % count,
    // child duration (+0x50) = parentInitialDuration - SpellStrength.
    out.chosenIndex = prngMod(prngWord, count);
    out.targetCell = candidates[out.chosenIndex];
    out.childDuration = parentInitialDuration - static_cast<std::int32_t>(spellStrength);
    out.spread = true;
    return out;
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

Pe32GroundSnapOutcome pe32SnapToNearestValidGroundCell25(Pe32TileCoord3 origin,
                                                         Pe32TileCoord3 mapDims,
                                                         const Pe32GroundSnapProbe& probeCell,
                                                         bool wrapToroidal) {
    Pe32GroundSnapOutcome out;
    if (!probeCell || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 1)
        return out;

    for (std::size_t idx = 0; idx < kPe32Spiral5x5Offsets.size(); ++idx) {
        const auto [dx, dy] = kPe32Spiral5x5Offsets[idx];
        std::int32_t nx = origin.x + dx;
        std::int32_t ny = origin.y + dy;
        if (wrapToroidal) {
            nx = wrapAxis(nx, mapDims.x);
            ny = wrapAxis(ny, mapDims.y);
        } else if (nx < 0 || nx >= mapDims.x || ny < 0 || ny >= mapDims.y) {
            continue;
        }
        // Exact 0x0049355d..0x00493663: scan z+1, z, z-1 requiring 1 <= nz < mapZ.
        for (std::int32_t step = 0; step < 3; ++step) {
            const std::int32_t nz = origin.z + 1 - step;
            if (nz < 1 || nz >= mapDims.z)
                continue;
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
    const std::int32_t skyZ = std::min<std::int32_t>((tileZ + 4) * 16, std::max<std::int32_t>(0, mapZ * 16));
    return {tileX * 32 + 16, tileY * 32 + 16, skyZ};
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
    const std::int32_t n = static_cast<std::int32_t>(
        prngMod(rawPrng, static_cast<std::uint32_t>(table.totalSpanSum + 1)));
    return pe32EffectCircleGetNthCell(table, n);
}

} // namespace mnm::game
