#include "pe32_spell_parity.hpp"
#include "pe32_spell_cast_rules.hpp"
#include "pe32_spell_handlers_internal.hpp"

namespace mnm::game {
using namespace spell_handler_detail;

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
        const std::int64_t nz64 = static_cast<std::int64_t>(origin.z) + d.z;
        if (nz64 < 0 || nz64 >= mapDims.z)
            continue;
        const std::int64_t nx64 = static_cast<std::int64_t>(origin.x) + d.x;
        const std::int64_t ny64 = static_cast<std::int64_t>(origin.y) + d.y;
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
        cells.push_back({nx, ny, static_cast<std::int32_t>(nz64)});
    }
    return cells;
}

bool pe32Explosion45Mode0CreatureHeightMatches(std::int32_t creatureZ,
                                               std::uint32_t creatureDefHeight,
                                               std::int32_t effectZ) {
    // Exact 0x0049897d..0x00498992: creature.z + (CreatureDef+0xc >> 1) == effect.z.
    return (static_cast<std::int64_t>(creatureZ) + static_cast<std::int64_t>(creatureDefHeight >> 1u)) ==
           static_cast<std::int64_t>(effectZ);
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
    const std::int64_t rem =
        static_cast<std::int64_t>(blobRemainingLifetime) - static_cast<std::int64_t>(blastDamage);
    // Exact 0x00498a54..0x00498a8b: if rem <= 10, subtract extra 10 and skip anim reset.
    if (rem <= 10) {
        out.newRemainingLifetime = clampI32(rem - 10);
        out.resetAnimation = false;
    } else {
        out.newRemainingLifetime = clampI32(rem);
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
                    out.retaliationAttackerId = clampI32(static_cast<std::int64_t>(casterId) + 1);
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
    const std::int64_t curZ64 = currentZ;
    const std::int64_t prevZ64 = static_cast<std::int64_t>(prevFineZ >> 4u);
    const std::int64_t wl64 = waterLevel;
    bool stillActive = true;

    // Exact 0x00499da0..0x00499df1: only checked when currentZ >= waterLevel - 2.
    if (curZ64 >= wl64 - 2) {
        if (curZ64 < wl64 && prevZ64 >= wl64 &&
            effectType == kPe32EffectTypeFireActive) {
            out.extinguishedFire = true;
            stillActive = false;
        }
        if (curZ64 < wl64 - 1 && prevZ64 >= wl64 - 1) {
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
