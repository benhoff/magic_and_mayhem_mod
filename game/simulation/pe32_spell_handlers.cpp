#include "pe32_spell_handlers.hpp"
#include <algorithm>
#include <cmath>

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
    // Exact Chaos.exe 0x0048bfbd..0x0048c01e: compute hyperbolic chancePct and
    // evaluate the MR roll BEFORE checking wizard species {0, 24, 25, 26}.
    out.chancePct = doMRCheck ? pe32CheckResistChancePct(spellStrength, targetMagicResist) : 100u;
    const bool mrPassed = pe32CheckSpellResist(rawPrng, spellStrength, targetMagicResist,
                                               doMRCheck, false, false);
    if (!mrPassed) {
        out.succeeded = false;
        out.rejectedWizardSpecies = false;
        out.hostilityBoost = 0;
        return out;
    }
    if (pe32IsWizardSpecies(targetSpecies)) {
        out.succeeded = false;
        out.rejectedWizardSpecies = true;
        out.hostilityBoost = 0;
        return out;
    }
    out.succeeded = true;
    out.hostilityBoost = 100;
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
    // Exact Chaos.exe 0x0048d53b..0x0048d59d: compute hyperbolic chancePct (Damage=75)
    // and evaluate the MR roll BEFORE checking wizard species {0, 24, 25, 26}.
    out.chancePct =
        doMRCheck ? pe32CheckResistChancePct(spellDamageAsStrength, targetMagicResist) : 100u;
    const bool mrPassed = pe32CheckSpellResist(rawPrng, spellDamageAsStrength, targetMagicResist,
                                               doMRCheck, false, false);
    if (!mrPassed) {
        out.banished = false;
        out.rejectedWizardSpecies = false;
        return out;
    }
    if (pe32IsWizardSpecies(targetSpecies)) {
        out.banished = false;
        out.rejectedWizardSpecies = true;
        return out;
    }
    out.banished = true;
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
    if (origin.x < 0 || origin.x >= mapDims.x || origin.y < 0 || origin.y >= mapDims.y)
        return out;
    const std::int32_t baseNextZ = origin.z + 1;
    if (baseNextZ < 0 || baseNextZ >= mapDims.z || origin.z < 0 || origin.z >= mapDims.z)
        return out;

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
    auto mapCoord = [&](std::int32_t v, std::int32_t span) -> std::int32_t {
        if (wrapToroidal)
            return wrapAxis(v, span);
        return std::clamp<std::int32_t>(v, 0, span - 1);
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
        out.coveredCells[i + 1u] = {mapCoord(anchor.x + dx, mapDims.x),
                                    mapCoord(anchor.y + dy, mapDims.y),
                                    out.coveredCells[0].z};
    }
    out.childStrength = currentStrength - spellStrength;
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

    // Exact 0x0048abfe..0x0048ac17 & 0x0048acec: draw PRNG ONLY when count > 0.
    out.chosenIndex = prngMod(nextPrng(), count);
    out.targetCell = candidates[out.chosenIndex];
    out.childDuration = parentInitialDuration - static_cast<std::int32_t>(spellStrength);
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

// ---------------------------------------------------------------------------
// 8. Group 2 Spell & Hazard Mechanics
// ---------------------------------------------------------------------------

namespace {

std::int32_t torusSignedDelta(std::int32_t dst, std::int32_t src, std::int32_t span) {
    if (span <= 0)
        return dst - src;
    std::int32_t d = (dst - src) % span;
    if (d > span / 2)
        d -= span;
    else if (d < -span / 2)
        d += span;
    return d;
}

} // namespace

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

// ---------------------------------------------------------------------------
// 9. Group 1 Spells & World Effects Mechanics
// ---------------------------------------------------------------------------

std::int32_t pe32TornadoVortexOctagonalDistance(Pe32TileCoord3 vortexTile,
                                                Pe32TileCoord3 creatureTile,
                                                Pe32TileCoord3 mapDims,
                                                bool wrapToroidal) {
    // Exact 0x00492e3a..0x00492eb0: |dx|, |dy| with toroidal wrap,
    // dist = max(|dx|, |dy|) + abs(|dx| - |dy|) / 2.
    const std::int32_t dx = std::abs(
        wrapToroidal ? torusSignedDelta(creatureTile.x, vortexTile.x, mapDims.x)
                     : (creatureTile.x - vortexTile.x));
    const std::int32_t dy = std::abs(
        wrapToroidal ? torusSignedDelta(creatureTile.y, vortexTile.y, mapDims.y)
                     : (creatureTile.y - vortexTile.y));
    const std::int32_t major = std::max(dx, dy);
    const std::int32_t diff = std::abs(dx - dy);
    return major + (diff / 2);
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
        source.cell.x * 32 + 16,
        source.cell.y * 32 + 16,
        source.cell.z * 16,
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
    const std::int32_t next = currentPhase + 1;
    return next > 7 ? 0 : next;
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
        const std::int32_t dz = child.z - parentZ;
        const std::int32_t delta = pe32ComputeVerticalSwayDelta(dz, phase);
        if (swayAxis == 0)
            child.subX += delta;
        else
            child.subY += delta;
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

// ---------------------------------------------------------------------------
// 12. Slice 1A EffectType 0..88 Switch-Arm Parity Rules
// ---------------------------------------------------------------------------

Pe32TotemOfLifePoisonCureOutcome pe32EvaluateTotemOfLifePoisonCure(
    bool targetPoisoned,
    std::uint32_t rawPrng,
    std::int32_t targetMagicResist,
    std::int32_t pestilenceStrength) {
    Pe32TotemOfLifePoisonCureOutcome out;
    // Exact 0x00498b73..0x00498b7c: skip if target->poisoned (+0x114) == 0.
    if (!targetPoisoned)
        return out;

    out.checked = true;
    // Exact 0x00498b7d..0x00498b9d: roll = (R250(0x006e1ac8) & 0x7fffffff) % 100.
    out.rollPct = prngMod(rawPrng, 100u);
    // Exact 0x00498bc8..0x00498be2: threshold = (100 * SPELL[65].Strength) / (Strength + MR).
    out.resistThresholdPct = pe32CheckResistChancePct(pestilenceStrength, targetMagicResist);
    // Exact 0x00498be3..0x00498be7: cmp edi, eax; jbe skip; call 0x00516150 (strict >).
    out.cured = (out.rollPct > out.resistThresholdPct);
    return out;
}

std::vector<Pe32TileCoord3> pe32Blast3DNeighborhoodCells(Pe32TileCoord3 origin,
                                                         Pe32TileCoord3 mapDims,
                                                         bool wrapToroidal) {
    std::vector<Pe32TileCoord3> cells;
    if (mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 0)
        return cells;

    cells.reserve(27u);
    if (origin.z >= 0 && origin.z < mapDims.z) {
        const std::int32_t ox = wrapToroidal ? wrapAxis(origin.x, mapDims.x) : origin.x;
        const std::int32_t oy = wrapToroidal ? wrapAxis(origin.y, mapDims.y) : origin.y;
        if (ox >= 0 && ox < mapDims.x && oy >= 0 && oy < mapDims.y)
            cells.push_back({ox, oy, origin.z});
    }

    for (const auto& d : kPe32Blast3DNeighborOffsets) {
        const std::int32_t nz = origin.z + d.z;
        if (nz < 0 || nz >= mapDims.z)
            continue;
        std::int32_t nx = origin.x + d.x;
        std::int32_t ny = origin.y + d.y;
        if (wrapToroidal) {
            nx = wrapAxis(nx, mapDims.x);
            ny = wrapAxis(ny, mapDims.y);
        } else if (nx < 0 || nx >= mapDims.x || ny < 0 || ny >= mapDims.y) {
            continue;
        }
        cells.push_back({nx, ny, nz});
    }
    return cells;
}

bool pe32Explosion45Mode0CreatureHeightMatches(std::int32_t creatureZ,
                                               std::uint32_t creatureDefHeight,
                                               std::int32_t effectZ) {
    // Exact 0x0049897d..0x00498992: creature.z + (CreatureDef+0xc >> 1) == effect.z.
    return (creatureZ + static_cast<std::int32_t>(creatureDefHeight >> 1u)) == effectZ;
}

Pe32Explosion45BlobDrainOutcome pe32EvaluateExplosion45GooeyBlobDrain(
    std::uint16_t cellFlagsA,
    std::uint32_t headEffectType,
    std::int32_t blobRemainingLifetime,
    std::int32_t blastDamage) {
    Pe32Explosion45BlobDrainOutcome out;
    // Exact 0x004989ea..0x004989f9: (flags & 0x30) != 0 && (flags & 0x10) == 0.
    if ((cellFlagsA & 0x30u) == 0u || (cellFlagsA & 0x10u) != 0u)
        return out;
    if (headEffectType != kPe32EffectTypeGooeyBlobActive)
        return out;

    out.hitBlob = true;
    std::int32_t rem = blobRemainingLifetime - blastDamage;
    // Exact 0x00498a54..0x00498a8b: if rem <= 10, subtract extra 10 and skip anim reset.
    if (rem <= 10) {
        out.newRemainingLifetime = rem - 10;
        out.resetAnimation = false;
    } else {
        out.newRemainingLifetime = rem;
        out.resetAnimation = true;
    }
    return out;
}

Pe32Explosion45Outcome pe32EvaluateExplosion45Tick(
    Pe32Explosion45Mode mode,
    Pe32TileCoord3 origin,
    Pe32TileCoord3 mapDims,
    std::uint16_t centerTileId,
    std::uint16_t centerCellFlagsA,
    std::uint32_t centerHeadEffectType,
    std::int32_t centerBlobLifetime,
    std::int32_t blastDamage,
    std::int32_t casterId,
    const Pe32Explosion45CellProbe& probeCell,
    bool wrapToroidal) {
    Pe32Explosion45Outcome out;
    if (mode == Pe32Explosion45Mode::spellDispatch) {
        out.dispatchSpell = true;
        return out;
    }

    const auto cells = pe32Blast3DNeighborhoodCells(origin, mapDims, wrapToroidal);

    if (mode == Pe32Explosion45Mode::igniteAndFire) {
        // Exact 0x00498779..0x00498892: ignite creatures whose pos == origin, transition to ET 14.
        if (probeCell) {
            for (const auto& cell : cells) {
                const auto occ = probeCell(cell);
                if (occ.hasCreature && occ.creaturePos == origin)
                    out.ignitedCreatureSlots.push_back(occ.creatureSlot);
            }
        }
        out.transitionToFire14 = true;
        return out;
    }

    // Mode 0 (0x00498897..0x00498a97): burn center terrain, damage first matching creature, drain blob.
    if (centerTileId != 0u)
        out.burnCenterTerrain = true;

    if (probeCell) {
        for (const auto& cell : cells) {
            const auto occ = probeCell(cell);
            if (!occ.hasCreature)
                continue;
            if (occ.creaturePos.x == origin.x && occ.creaturePos.y == origin.y &&
                pe32Explosion45Mode0CreatureHeightMatches(
                    occ.creaturePos.z, occ.creatureDefHeight, origin.z)) {
                out.damagedCreatureSlot = occ.creatureSlot;
                if (casterId >= 0) {
                    out.retaliationTimer = kPe32ExplosionRetaliationTimer;
                    out.retaliationAttackerId = casterId + 1;
                }
                break;
            }
        }
    }

    out.blobDrain = pe32EvaluateExplosion45GooeyBlobDrain(
        centerCellFlagsA, centerHeadEffectType, centerBlobLifetime, blastDamage);
    out.destroyEffect = true;
    return out;
}

Pe32ThrownArtifactOutcome pe32EvaluateThrownArtifactTick(std::int32_t flightStepResult,
                                                         bool hitCreatureValid,
                                                         bool dropCellFound) {
    Pe32ThrownArtifactOutcome out;
    // Exact 0x0049908a..0x004990a7: res in {1, 2, 3} -> hit terrain/bound; res == 0 -> hit creature.
    if (flightStepResult == 0) {
        out.impact = Pe32ThrownArtifactImpactKind::hitCreature;
        out.applyCreatureImpact = true;
        out.destroyEffect = true;
        if (hitCreatureValid && dropCellFound) {
            out.spawnDroppedArtifact = true;
            out.droppedObjectType = kPe32ThrownArtifactObjectType;
        }
        return out;
    }
    if (flightStepResult == 1 || flightStepResult == 2 || flightStepResult == 3) {
        out.impact = Pe32ThrownArtifactImpactKind::hitTerrainOrBound;
        out.destroyEffect = true;
        if (dropCellFound) {
            out.spawnDroppedArtifact = true;
            out.droppedObjectType = kPe32ThrownArtifactObjectType;
        }
        return out;
    }

    // Still in flight (0x004991d0..0x0049923e): play/update looping sound 0x2c6.
    out.impact = Pe32ThrownArtifactImpactKind::inFlight;
    out.updateOrPlayLoopSound = true;
    out.loopSoundId = kPe32SoundThrownArtifactLoop;
    return out;
}

Pe32FallingLandingOutcome pe32EvaluateFallingEffectWaterlineAndLanding(
    bool hasGravity,
    bool active,
    std::uint32_t effectType,
    std::int32_t currentZ,
    std::uint32_t prevFineZ,
    std::int32_t waterLevel,
    std::uint32_t gravityStepResult) {
    Pe32FallingLandingOutcome out;
    // Exact 0x00499d75..0x00499d8d: requires hasGravity (+0x222) != 0 && active (+0x4) != 0.
    if (!hasGravity || !active)
        return out;

    out.ranGravity = true;
    const std::int32_t prevZ = static_cast<std::int32_t>(prevFineZ >> 4u);
    bool stillActive = true;

    // Exact 0x00499da0..0x00499df1: only checked when currentZ >= waterLevel - 2.
    if (currentZ >= waterLevel - 2) {
        if (currentZ < waterLevel && prevZ >= waterLevel &&
            effectType == kPe32EffectTypeFireActive) {
            out.extinguishedFire = true;
            stillActive = false;
        }
        if (currentZ < waterLevel - 1 && prevZ >= waterLevel - 1) {
            out.playSplashSound = true;
            out.splashSoundId = kPe32SoundWaterSplash;
        }
    }

    if (!stillActive)
        return out;

    // Exact 0x00499dfc..0x00499e23 (jump table 0x0049a028):
    switch (gravityStepResult) {
    case 0u:
        out.landingDispatch = Pe32FallingLandingDispatch::surfaceLanding49a240;
        break;
    case 1u:
        out.landingDispatch = Pe32FallingLandingDispatch::impactLanding49a0b0;
        break;
    case 2u:
    case 4u:
        out.landingDispatch = Pe32FallingLandingDispatch::cleanup4995ae;
        break;
    default:
        out.landingDispatch = Pe32FallingLandingDispatch::none;
        break;
    }
    return out;
}

Pe32Effect64Outcome pe32EvaluateEffect64CastFailure(bool prepSucceeded,
                                                    bool castSucceeded,
                                                    bool casterValid,
                                                    std::uint32_t flag5c,
                                                    std::int32_t casterSpeciesId,
                                                    std::int32_t spellManaCost) {
    Pe32Effect64Outcome out;
    if (!prepSucceeded)
        return out;
    if (castSucceeded) {
        out.succeeded = true;
        return out;
    }
    // Exact 0x00495ad0..0x00495b58: play 0x3f3, refund wizard mana unless flag5c == 4, destroy.
    out.playFailSound = true;
    out.soundId = kPe32SoundSpellFail;
    out.destroyEffect = true;
    if (casterValid && flag5c != 4u && pe32IsWizardSpecies(casterSpeciesId))
        out.manaRefundFp8 = pe32ManaRefundFp8(spellManaCost);
    return out;
}

std::uint32_t pe32RollEffect10AnimAdvanceSteps(std::uint32_t rawPrng) {
    // Exact 0x00494fd9..0x00494ff6: (rawPrng & 0x7fffffff) % 8.
    return (rawPrng & 0x7fffffffu) & 7u;
}

Pe32Effect71Variant pe32RollEffect71VisualVariant(std::uint32_t rawPrng) {
    // Exact 0x004969ee..0x00496a83: variant = (rawPrng & 0x7fffffff) % 3.
    const std::uint32_t v = prngMod(rawPrng, 3u);
    static constexpr std::array<std::uint32_t, 3> kBaseIndices{{0x14u, 0x15u, 0x0du}};
    return {v, kBaseIndices[v] << 4u};
}

// ============================================================================
// 13. Slice 1E Totem Placement Validator (0x004906f0) & Warmup Pillar Growth
//     (0x0048fdd0)
// ============================================================================

Pe32TotemPillarSpec pe32TotemPillarSpec(std::uint32_t spellId) noexcept {
    switch (spellId) {
    case 91u: return {true, 0x14du, 6, 6}; // Totem of Fear
    case 69u: return {true, 0x153u, 6, 8}; // Totem of Life
    case 70u: return {true, 0x159u, 7, 8}; // Guardian
    case 92u: return {true, 0x160u, 7, 7}; // Lorelei
    case 65u: return {true, 0x167u, 7, 7}; // Pestilence
    default:  return {};
    }
}

bool pe32IsTotemTile(std::uint16_t tileId) noexcept {
    return tileId >= kPe32TotemTileMin && tileId <= kPe32TotemTileMax;
}

bool pe32IsTotemBaseTile(std::uint16_t tileId) noexcept {
    return tileId == 0x14du || tileId == 0x153u || tileId == 0x159u ||
           tileId == 0x160u || tileId == 0x167u;
}

bool pe32CanPlaceTotem(Pe32TileCoord3 pos,
                       Pe32TileCoord3 mapDims,
                       bool canPlace1x1,
                       const Pe32TileIdProbe& tileIdAt,
                       bool wrapToroidal) {
    // Exact 0x00491664..0x00491676: Map::CanPlace(x, y, z, {1, 1, 0, 0}) == 0 -> reject.
    if (!canPlace1x1 || !tileIdAt || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 0)
        return false;
    if (pos.x < 0 || pos.x >= mapDims.x || pos.y < 0 || pos.y >= mapDims.y ||
        pos.z < 0 || pos.z >= mapDims.z) {
        return false;
    }

    // Exact 0x00491677..0x00491710: inspect cell(x, y, z) (stepping to z-1 when base cell is air).
    // Permit air (0), non-totem tiles, and the 5 totem base tiles {0x14d, 0x153, 0x159, 0x160, 0x167};
    // reject any upper totem slice in [0x14d..0x16e].
    std::uint16_t supportTile = tileIdAt(pos.x, pos.y, pos.z);
    if (supportTile == 0u && pos.z > 0)
        supportTile = tileIdAt(pos.x, pos.y, pos.z - 1);
    if (pe32IsTotemTile(supportTile) && !pe32IsTotemBaseTile(supportTile))
        return false;

    // Exact 0x00491711..0x004917f1: scan all 8 surrounding XY columns (table 0x005dfdb8)
    // across dz in [-8..+7] (skipping tz <= 0 or tz >= mapZ) and reject any adjacent totem tile.
    static constexpr std::array<std::pair<std::int32_t, std::int32_t>, 8> kNeighbors8{{
        {-1, -1}, {0, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {0, 1}, {1, 1},
    }};
    for (std::int32_t dz = -8; dz < 8; ++dz) {
        const std::int32_t tz = pos.z + dz;
        if (tz <= 0 || tz >= mapDims.z)
            continue;
        for (const auto& [dx, dy] : kNeighbors8) {
            std::int32_t nx = pos.x + dx;
            std::int32_t ny = pos.y + dy;
            if (wrapToroidal) {
                nx = wrapAxis(nx, mapDims.x);
                ny = wrapAxis(ny, mapDims.y);
            } else if (nx < 0 || nx >= mapDims.x || ny < 0 || ny >= mapDims.y) {
                continue;
            }
            if (pe32IsTotemTile(tileIdAt(nx, ny, tz)))
                return false;
        }
    }
    return true;
}

Pe32TotemPlacementCheck pe32ValidateTotemPlacement(
    std::uint32_t spellId,
    std::int32_t baseZ,
    std::int32_t mapZ,
    bool baseCellHasCreature,
    std::uint16_t baseTerrainKind,
    std::uint16_t cellBelowTerrainKind,
    const std::function<bool(std::int32_t z)>& isClearAirAtZ) {
    Pe32TotemPlacementCheck out{};
    const auto spec = pe32TotemPillarSpec(spellId);
    if (!spec.valid || baseCellHasCreature)
        return out;
    // Exact 0x00490709..0x00490756: rejects air at z <= 0 and requires cellBelow in map bounds (baseZ >= 1).
    if (baseZ <= 0 && baseTerrainKind == 0u)
        return out;
    if (baseZ < 1 || baseZ >= mapZ)
        return out;

    std::int32_t headroom = spec.placementHeadroom;
    // Exact 0x004907a8..0x004907fa: existing totem tile [0x14d..0x16e] below sets initialSlice=1 and decrements headroom.
    if (cellBelowTerrainKind >= kPe32TotemTileMin && cellBelowTerrainKind <= kPe32TotemTileMax) {
        out.stackedOnExistingTotem = true;
        out.initialSlice = 1;
        --headroom;
    } else {
        out.stackedOnExistingTotem = false;
        out.initialSlice = 0;
    }
    out.checkedHeadroom = headroom;

    // Exact 0x00490804..0x00490852: checks `headroom` cells above baseZ (z = baseZ+1 .. baseZ+headroom).
    for (std::int32_t i = 0; i < headroom; ++i) {
        const std::int32_t z = baseZ + 1 + i;
        if (z >= mapZ)
            return out;
        if (!isClearAirAtZ || !isClearAirAtZ(z))
            return out;
    }
    out.valid = true;
    return out;
}

Pe32TotemWarmupSliceResult pe32StepTotemWarmupSlice(
    std::uint32_t spellId,
    std::int32_t sliceIndex,
    bool cellHasItem,
    bool cellHasCreature,
    bool cellHasFireOrBlob) noexcept {
    Pe32TotemWarmupSliceResult out{};
    const auto spec = pe32TotemPillarSpec(spellId);
    // Exact 0x0048fde4 (item check), 0x0048fe84 (spell switch), 0x0048fefb (creature check).
    if (!spec.valid || cellHasItem || cellHasCreature || sliceIndex < 0 || sliceIndex >= spec.pillarHeight) {
        out.aborted = true;
        return out;
    }
    if (sliceIndex == 1) {
        out.playRiseSound = true;
        out.soundId = kPe32SoundTotemRise;
    }
    out.cancelFireAndBlob = cellHasFireOrBlob;
    out.writtenTileId = static_cast<std::uint16_t>(spec.baseTileId + static_cast<std::uint16_t>(sliceIndex));
    out.nextSlice = sliceIndex + 1;
    out.completed = (out.nextSlice >= spec.pillarHeight);
    return out;
}

Pe32TotemWarmupRelinkResult pe32StepTotemWarmupSliceWithRelink(
    std::uint32_t spellId,
    std::int32_t sliceIndex,
    Pe32TileCoord3 currentCell,
    std::int32_t mapZ,
    bool cellHasItem,
    bool cellHasCreature,
    bool cellHasFireOrBlob,
    std::uint16_t effectId,
    Pe32EffectMapCellLinkState& currentCellLink,
    Pe32EffectMapCellLinkState& nextCellLink,
    std::uint16_t nextCellTileId,
    std::vector<Pe32EffectLinkNode>& pool) {
    Pe32TotemWarmupRelinkResult out{};
    out.slice = pe32StepTotemWarmupSlice(
        spellId, sliceIndex, cellHasItem, cellHasCreature, cellHasFireOrBlob);
    if (!out.slice.aborted && !out.slice.completed) {
        // Exact 0x00490174: move totem effect entity + cell chain upward onto z+1.
        out.relink = pe32StepEffectUpOneZCell(
            currentCell, mapZ, effectId, currentCellLink, nextCellLink, nextCellTileId, pool);
    }
    return out;
}

// ---------------------------------------------------------------------------
// 14. Wave 5 & Upper-Band Effect Helpers
// ---------------------------------------------------------------------------

Pe32TornadoSpinupTickResult pe32SpinupTornadoTick(
    Pe32TornadoSpinupState& state,
    Pe32TileCoord3 mapDims,
    const std::function<std::optional<std::int32_t>()>& allocateChildSlot) {
    Pe32TornadoSpinupTickResult out{};
    if (mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 0)
        return out;

    // Exact 0x00492b96..0x00492bc7: if level == 0, check z + 1 < mapZ -> level = 1,
    // else cap maxQuads = spawnedCount and return immediately.
    if (state.level == 0) {
        if (static_cast<std::uint32_t>(state.originTile.z + 1) >=
            static_cast<std::uint32_t>(mapDims.z)) {
            state.maxQuads = state.spawnedCount;
            out.cappedByCeilingOrPool = true;
            return out;
        }
        state.level = 1;
    }

    // Exact 0x00492bdb..0x00492dc2: up to 4 quad spawns per tick.
    const std::uint32_t rot = state.cameraRotation <= 3u ? state.cameraRotation : 0u;
    for (int iter = 0; iter < 4; ++iter) {
        const auto slotOpt = allocateChildSlot ? allocateChildSlot() : std::nullopt;
        if (!slotOpt.has_value()) {
            state.maxQuads = state.spawnedCount;
            out.cappedByCeilingOrPool = true;
            return out;
        }

        const std::int32_t q = state.quadIndex & 3;
        const auto [dx, dy] = kPe32TornadoSpinupQuadOffsets[static_cast<std::size_t>(q)];
        const std::int32_t tx = wrapAxis(state.originTile.x + dx, mapDims.x);
        const std::int32_t ty = wrapAxis(state.originTile.y + dy, mapDims.y);

        std::int32_t subX = (tx << 5) + 16;
        std::int32_t subY = (ty << 5) + 16;
        if (dx == 1)
            --subX; // 0x00492cf8..0x00492d02
        if (dy == -1)
            ++subY; // 0x00492d06..0x00492d10

        const std::int32_t zOffset = (state.level == 0) ? (state.groundClass94 + 1) : 0;
        const std::int32_t subZ = ((state.originTile.z + state.level) << 4) + zOffset;
        const std::int32_t spriteIdx =
            2 + static_cast<std::int32_t>((static_cast<std::uint32_t>(state.spawnedCount) + rot) & 3u);

        out.spawns.push_back({{subX, subY, subZ}, spriteIdx, *slotOpt, q, state.level});

        ++state.spawnedCount;
        ++state.quadIndex;
        if (state.quadIndex > 3) {
            state.quadIndex = 0;
            ++state.level;
            if (static_cast<std::uint32_t>(state.originTile.z + state.level) >=
                static_cast<std::uint32_t>(mapDims.z)) {
                state.maxQuads = state.spawnedCount;
                out.cappedByCeilingOrPool = true;
            }
        }
        if (state.spawnedCount == state.maxQuads)
            state.quadIndex = 0;
    }
    return out;
}

bool pe32RecordAuraSpellJournalDiscovery(Pe32SpellJournalState& journal,
                                         std::uint32_t spellId,
                                         bool isLocalPlayerTarget) noexcept {
    // Exact 0x00490e1f (1-2KB #21 G08): record player spell-encounter discovery
    // and enqueue notification popup capped at 20 (0x14).
    if (!isLocalPlayerTarget || spellId >= journal.discoveredSpells.size())
        return false;
    if (journal.discoveredSpells[spellId] != 0u)
        return false;
    journal.discoveredSpells[spellId] = 1u;
    if (journal.popupQueue.size() < kPe32SpellJournalPopupCap) {
        journal.popupQueue.push_back(spellId);
        return true;
    }
    return false;
}

std::array<std::int32_t, 2> pe32ResolveExplosionTaskCreditPair(
    std::int32_t creatureId,
    const std::function<Pe32TaskCreditNode(std::int32_t)>& lookupNode) {
    // Exact 0x00520411 (1-2KB #64 G07): walk creature +0x678 parent chain to
    // resolve the 2-slot brain/task credit pair [selfTask, parentTask].
    std::array<std::int32_t, 2> pair{-1, -1};
    if (!lookupNode || creatureId < 0)
        return pair;
    std::int32_t cur = creatureId;
    for (std::size_t depth = 0u; depth < 8u && cur >= 0; ++depth) {
        const auto node = lookupNode(cur);
        if (node.taskSlot >= 0) {
            if (pair[0] < 0)
                pair[0] = node.taskSlot;
            else if (pair[1] < 0 && node.taskSlot != pair[0]) {
                pair[1] = node.taskSlot;
                break;
            }
        }
        if (node.parentCreatureId == cur)
            break;
        cur = node.parentCreatureId;
    }
    return pair;
}

Pe32GuardianScanBatch pe32ComputeGuardianScanBatch(
    std::uint32_t cursor,
    std::int32_t spellData1,
    std::uint32_t poolCap) noexcept {
    Pe32GuardianScanBatch out;
    const std::uint32_t cap = poolCap > 0u ? poolCap : kPe32GuardianScanPoolCap;
    const std::uint32_t start = (cursor < cap) ? cursor : 0u;
    const std::uint32_t pct =
        spellData1 > 0 ? static_cast<std::uint32_t>(spellData1) : 100u;
    const std::uint32_t step = std::max<std::uint32_t>(1u, (pct * cap) / 100u);
    const std::uint32_t rawEnd = start + step;
    out.startSlot = start;
    // Exact 0x00490f8a (G03): cmp edx, 0x7d; jb keep_end; else clamp to 125 and wrap cursor to 0.
    if (rawEnd < cap) {
        out.endSlot = rawEnd;
        out.nextCursor = rawEnd;
        out.wrapped = false;
    } else {
        out.endSlot = cap;
        out.nextCursor = 0u;
        out.wrapped = true;
    }
    return out;
}

std::uint32_t pe32SyrinxCharmParticleCount(bool visibleToLocalPlayer,
                                           std::uint32_t creatureWidth,
                                           std::uint32_t creatureHeight) noexcept {
    // Exact 0x00467a2f..0x00467b26 (G08): skip when not visible to local player [0x644520];
    // otherwise spawn (width * (height + 1) + 1) * 6 charm particles (type 0x19).
    if (!visibleToLocalPlayer)
        return 0u;
    const std::uint32_t w = std::max<std::uint32_t>(1u, creatureWidth);
    const std::uint32_t h = std::max<std::uint32_t>(1u, creatureHeight);
    return (w * (h + 1u) + 1u) * 6u;
}

} // namespace mnm::game
