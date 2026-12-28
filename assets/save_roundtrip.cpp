#include "save_roundtrip.hpp"
#include "persistence_internal.hpp"
#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace mnm::assets {
namespace {
using namespace persistence_detail;

void putU16(Bytes& b, std::size_t off, std::uint16_t v) {
    b[off + 0u] = static_cast<std::uint8_t>(v & 0xffu);
    b[off + 1u] = static_cast<std::uint8_t>((v >> 8u) & 0xffu);
}

void putU32(Bytes& b, std::size_t off, std::uint32_t v) {
    b[off + 0u] = static_cast<std::uint8_t>(v & 0xffu);
    b[off + 1u] = static_cast<std::uint8_t>((v >> 8u) & 0xffu);
    b[off + 2u] = static_cast<std::uint8_t>((v >> 16u) & 0xffu);
    b[off + 3u] = static_cast<std::uint8_t>((v >> 24u) & 0xffu);
}

const WorldBlock* findBlock(const SavedWorld& world, const char* name) {
    for (const auto& blk : world.blocks) {
        if (blk.name == name)
            return &blk;
    }
    return nullptr;
}

} // namespace

PersistenceResult<WorldReencodeResult> applySavedWorldLivePatch(
    const SavedWorld& world,
    const SavedWorldLivePatch& patch) {
    return guarded<WorldReencodeResult>([&] {
        if (world.raw.empty())
            fail(PersistenceErrorCode::malformedData, 0, "SavedWorld has empty raw buffer");

        // Start from a mutable copy of world.raw for fixed-size in-place patches
        // before splicing the variable-length re-encoded creatures stream.
        Bytes base = world.raw;

        // 1. Optional world tick (world.counter immediately follows resource-registry block).
        const auto* resRegBlk = findBlock(world, "resource-registry");
        const std::size_t counterOff =
            resRegBlk ? (resRegBlk->offset + resRegBlk->size) : 0u;
        if (patch.worldTick) {
            if (!resRegBlk || counterOff + 4u > base.size())
                fail(PersistenceErrorCode::malformedData, counterOff, "world raw missing resource-registry/counter");
            putU32(base, counterOff, *patch.worldTick);
        }

        // 2. Optional map cells (all 6 u16 fields in 12-byte MapCell stride:
        //    +0 tileKind, +2 effectHead, +4 creatureId, +6 objectId, +8 links, +10 flags).
        if (patch.mapCells && !patch.mapCells->empty()) {
            const auto* cellsBlk = findBlock(world, "cells");
            if (!cellsBlk)
                fail(PersistenceErrorCode::malformedData, 0, "SavedWorld missing cells block");
            const std::size_t expectedBytes = patch.mapCells->size() * 12u;
            if (cellsBlk->size != expectedBytes || cellsBlk->offset + cellsBlk->size > base.size())
                fail(PersistenceErrorCode::malformedData, cellsBlk->offset, "mapCells size mismatch with SavedWorld cells block");
            for (std::size_t i = 0u; i < patch.mapCells->size(); ++i) {
                const std::size_t off = cellsBlk->offset + i * 12u;
                putU16(base, off + 0u, (*patch.mapCells)[i].tileKind);
                putU16(base, off + 2u, (*patch.mapCells)[i].effectHead);
                putU16(base, off + 4u, (*patch.mapCells)[i].creatureId);
                putU16(base, off + 6u, (*patch.mapCells)[i].objectId);
                putU16(base, off + 8u, (*patch.mapCells)[i].links);
                putU16(base, off + 10u, (*patch.mapCells)[i].flags);
            }
        }

        // 3. Optional map shroud grid (u32 count + N bytes in map-byte-state).
        if (patch.mapShroudGrid && !patch.mapShroudGrid->empty()) {
            const auto* shroudBlk = findBlock(world, "map-byte-state");
            if (!shroudBlk || shroudBlk->size < 4u || shroudBlk->offset + shroudBlk->size > base.size())
                fail(PersistenceErrorCode::malformedData, 0, "SavedWorld missing map-byte-state block");
            const auto n = word(base, shroudBlk->offset);
            if (n != patch.mapShroudGrid->size() || shroudBlk->size < 4u + n)
                fail(PersistenceErrorCode::malformedData, shroudBlk->offset, "mapShroudGrid size mismatch");
            for (std::size_t i = 0u; i < n; ++i)
                base[shroudBlk->offset + 4u + i] = static_cast<std::uint8_t>((*patch.mapShroudGrid)[i]);
        }

        // 3b. Optional diplomacy matrix updates in `"eight-state-slots"` (0x00465870).
        if (patch.stateSlots && !patch.stateSlots->empty()) {
            std::optional<std::uint32_t> stateSlotsParentIdx;
            for (std::uint32_t i = 0u; i < world.blocks.size(); ++i) {
                if (world.blocks[i].name == "eight-state-slots") {
                    stateSlotsParentIdx = i;
                    break;
                }
            }
            if (stateSlotsParentIdx) {
                std::vector<const WorldBlock*> slotBlks;
                for (const auto& blk : world.blocks) {
                    if (blk.name == "state-slot" && blk.parent == stateSlotsParentIdx)
                        slotBlks.push_back(&blk);
                }
                for (const auto& ss : *patch.stateSlots) {
                    if (!ss.hasDiplomacy || ss.slot >= slotBlks.size())
                        continue;
                    const auto* blk = slotBlks[ss.slot];
                    if (blk->size < 4u + 0x150u || blk->offset + blk->size > base.size())
                        continue;
                    if (word(base, blk->offset) == 0u)
                        continue;
                    const std::size_t slotOff = blk->offset + 4u;
                    for (std::size_t k = 0u; k < 8u; ++k) {
                        base[slotOff + 0x14u + k] = ss.friendly[k];
                        base[slotOff + 0x1cu + k] = ss.canView[k];
                        base[slotOff + 0x24u + k] = ss.allianceLocked[k];
                    }
                }
            }
        }

        // 3c. Optional Magic Mist columns & phase in `"optional-records-6"` (0x005346f0).
        if (patch.magicMistColumns != nullptr || patch.magicMistPhase.has_value()) {
            const auto* mistBlk = findBlock(world, "optional-records-6");
            if (mistBlk && mistBlk->size >= 8u && mistBlk->offset + mistBlk->size <= base.size() &&
                word(base, mistBlk->offset) != 0u) {
                const auto n = word(base, mistBlk->offset + 4u);
                const std::size_t mistBase = mistBlk->offset + 8u;
                const std::size_t tableBytes = std::size_t(n) * 6u;
                if (mistBase + tableBytes + 16u <= mistBlk->offset + mistBlk->size &&
                    world.mapWidth > 0u && world.mapHeight > 0u &&
                    n == world.mapWidth * world.mapHeight) {
                    if (patch.magicMistColumns != nullptr) {
                        std::fill(base.begin() + static_cast<std::ptrdiff_t>(mistBase),
                                  base.begin() + static_cast<std::ptrdiff_t>(mistBase + tableBytes),
                                  std::uint8_t(0u));
                        for (const auto& col : *patch.magicMistColumns) {
                            if (col.life == 0u || col.x >= world.mapWidth || col.y >= world.mapHeight)
                                continue;
                            const std::size_t idx =
                                std::size_t(col.y) * std::size_t(world.mapWidth) + std::size_t(col.x);
                            const std::size_t moff = mistBase + idx * 6u;
                            putU16(base, moff + 0u, col.life);
                            base[moff + 2u] = static_cast<std::uint8_t>(col.zMax);
                            base[moff + 3u] = static_cast<std::uint8_t>(col.zMin);
                        }
                    }
                    if (patch.magicMistPhase.has_value())
                        putU32(base, mistBase + tableBytes, *patch.magicMistPhase);
                }
            }
        }

        // 4. Optional EVT state updates in records-1148 (+4 skipped, +4 count, then N * 0x47c).
        if (patch.events && !patch.events->empty()) {
            const auto* evBlk = findBlock(world, "records-1148");
            if (!evBlk || evBlk->size < 8u || evBlk->offset + evBlk->size > base.size())
                fail(PersistenceErrorCode::malformedData, 0, "SavedWorld missing records-1148 block");
            const auto n = word(base, evBlk->offset + 4u);
            const std::size_t evBase = evBlk->offset + 8u;
            if (evBase + std::size_t(n) * 0x47cu > evBlk->offset + evBlk->size)
                fail(PersistenceErrorCode::malformedData, evBase, "records-1148 truncated");
            for (const auto& ev : *patch.events) {
                if (ev.eventId == 0u || ev.eventId > n)
                    continue;
                const std::size_t off = evBase + std::size_t(ev.eventId - 1u) * 0x47cu;
                putU32(base, off + 0x00u, ev.valid ? 1u : 0u);
                putU32(base, off + 0x04u, ev.eventType);
                putU32(base, off + 0x08u, ev.state);
                putU32(base, off + 0x0cu, static_cast<std::uint32_t>(ev.remainingActions));
                putU32(base, off + 0x10u, static_cast<std::uint32_t>(ev.prePause));
                putU32(base, off + 0x18u, static_cast<std::uint32_t>(ev.postPause));
                putU32(base, off + 0x24u, static_cast<std::uint32_t>(ev.artefactTriggerCount));
            }
        }

        // 4b. Optional CreatureManager scheduler tail patch (final 16*4 bytes of `"creatures"`).
        std::optional<std::uint32_t> creaturesParentIdx;
        std::optional<std::uint32_t> missilesParentIdx;
        std::optional<std::uint32_t> objectsParentIdx;
        for (std::uint32_t i = 0u; i < world.blocks.size(); ++i) {
            if (!creaturesParentIdx && world.blocks[i].name == "creatures")
                creaturesParentIdx = i;
            else if (!missilesParentIdx && world.blocks[i].name == "missiles")
                missilesParentIdx = i;
            else if (!objectsParentIdx && world.blocks[i].name == "effects")
                objectsParentIdx = i;
        }
        if (!creaturesParentIdx)
            fail(PersistenceErrorCode::malformedData, 0, "SavedWorld missing creatures block");

        if (patch.creatureScheduler) {
            const auto& cBlk = world.blocks[*creaturesParentIdx];
            if (cBlk.size < 64u || cBlk.offset + cBlk.size > base.size())
                fail(PersistenceErrorCode::malformedData, cBlk.offset, "creatures block too small for scheduler tail");
            const std::size_t schedOff = cBlk.offset + cBlk.size - 64u;
            const auto& sp = *patch.creatureScheduler;
            if (sp.clearPendingRoute) {
                putU32(base, schedOff + 12u, 0u); // routeBudget
                putU32(base, schedOff + 28u, 0u); // routeMode
                putU32(base, schedOff + 32u, 0u); // displacementContinuation
            }
            if (sp.cursor)
                putU32(base, schedOff + 48u, *sp.cursor);
            if (sp.phase20)
                putU32(base, schedOff + 52u, *sp.phase20);
            if (sp.visPhase)
                putU32(base, schedOff + 56u, *sp.visPhase);
            if (sp.phase90)
                putU32(base, schedOff + 60u, *sp.phase90);
        }

        // Helper to collect contiguous child blocks for a parent section.
        auto collectChildren = [&](std::uint32_t parentIdx, const char* childName)
            -> std::vector<const WorldBlock*> {
            std::vector<const WorldBlock*> out;
            for (const auto& blk : world.blocks) {
                if (blk.name == childName && blk.parent == parentIdx)
                    out.push_back(&blk);
            }
            return out;
        };
        auto verifySpan = [&](const std::vector<const WorldBlock*>& blocks, const char* label)
            -> std::pair<std::size_t, std::size_t> {
            const std::size_t spanStart = blocks.front()->offset;
            std::size_t expectedOff = spanStart;
            for (const auto* blk : blocks) {
                if (blk->offset != expectedOff || blk->offset + blk->size > base.size() || blk->size < 8u)
                    fail(PersistenceErrorCode::malformedData, blk->offset,
                         std::string("non-contiguous or malformed ") + label + " block");
                expectedOff += blk->size;
            }
            return {spanStart, expectedOff};
        };

        struct SpanSplice {
            std::size_t start = 0u;
            std::size_t end = 0u;
            Bytes replacement;
        };
        std::vector<SpanSplice> splices;

        WorldReencodeResult out{};
        out.report.worldTick = (resRegBlk && counterOff + 4u <= base.size())
                                   ? word(base, counterOff)
                                   : world.counter;
        out.report.origWorldBytes = base.size();

        // 5. Re-encode every `"creature"` slot under `"creatures"`.
        const auto creatureBlocks = collectChildren(*creaturesParentIdx, "creature");
        if (creatureBlocks.empty() && patch.creatures != nullptr)
            fail(PersistenceErrorCode::malformedData, 0, "SavedWorld has no creature blocks");
        if (!creatureBlocks.empty()) {
        const auto [crStart, crEnd] = verifySpan(creatureBlocks, "creature");

        const auto& sourceCreatures = patch.creatures ? *patch.creatures : world.creatures;
        std::unordered_map<std::uint32_t, const SavedWorldCreature*> byId;
        byId.reserve(sourceCreatures.size());
        for (const auto& cr : sourceCreatures)
            byId[cr.creatureId] = &cr;

        out.report.totalSlots = creatureBlocks.size();
        Bytes encodedCreatures;
        encodedCreatures.reserve(crEnd - crStart + 4096u);
        std::uint32_t maxActiveCreatureHi = 0u;

        for (std::size_t slotIdx = 0u; slotIdx < creatureBlocks.size(); ++slotIdx) {
            const auto* blk = creatureBlocks[slotIdx];
            const std::uint32_t cid = word(base, blk->offset);
            const bool origActive = word(base, blk->offset + 4u) != 0u;

            Bytes slotBuf;
            slotBuf.reserve(blk->size);
            auto writer = [&](const void* data, std::size_t n) -> bool {
                const auto* ptr = static_cast<const std::uint8_t*>(data);
                slotBuf.insert(slotBuf.end(), ptr, ptr + n);
                return true;
            };

            bool ok = false;
            bool encActive = false;
            std::uint32_t speciesId = 0u;
            if (const auto it = byId.find(cid); it != byId.end() && it->second->active) {
                encActive = true;
                speciesId = it->second->speciesId;
                ++out.report.activeSlots;
                maxActiveCreatureHi = static_cast<std::uint32_t>(slotIdx + 1u);
                ok = encodeSavedWorldCreature(*it->second, writer, true);
            } else {
                SavedWorldCreature inactive{};
                inactive.creatureId = cid;
                inactive.active = false;
                ok = encodeSavedWorldCreature(inactive, writer, false);
            }
            if (!ok)
                fail(PersistenceErrorCode::malformedData, blk->offset, "encodeSavedWorldCreature failed");

            const std::size_t origLen = blk->size;
            const std::size_t encLen = slotBuf.size();
            const std::size_t minLen = std::min(origLen, encLen);
            std::size_t mismatches = (origLen > encLen) ? (origLen - encLen) : (encLen - origLen);
            std::vector<std::size_t> sampleOffsets;
            for (std::size_t k = 0u; k < minLen; ++k) {
                if (slotBuf[k] != base[blk->offset + k]) {
                    ++mismatches;
                    if (sampleOffsets.size() < 16u)
                        sampleOffsets.push_back(k);
                }
            }
            if (origLen == encLen && mismatches == 0u) {
                ++out.report.exactMatchSlots;
            } else {
                if (origLen != encLen)
                    ++out.report.sizeMismatchSlots;
                else
                    ++out.report.byteMismatchSlots;
                out.report.diffs.push_back(CreatureRoundtripDiff{
                    cid, speciesId, origActive, encActive, origLen, encLen, mismatches,
                    std::move(sampleOffsets)});
            }

            encodedCreatures.insert(encodedCreatures.end(), slotBuf.begin(), slotBuf.end());
        }
        // Exact Chaos.exe CreatureManager+0x228 (DAT_006df180, schedOff + 4): high-water
        // loop bound across active creature slots. Bump it whenever Native activates a
        // creature slot above the template .sav's prior high-water mark!
        {
            const auto& cBlk = world.blocks[*creaturesParentIdx];
            if (cBlk.size >= 64u && cBlk.offset + cBlk.size <= base.size()) {
                const std::size_t hiOff = cBlk.offset + cBlk.size - 64u + 4u;
                const std::uint32_t origHi = word(base, hiOff);
                if (maxActiveCreatureHi > origHi)
                    putU32(base, hiOff, maxActiveCreatureHi);
            }
        }
        splices.push_back({crStart, crEnd, std::move(encodedCreatures)});
        }

        // 6. Optional re-encoding of `"missile"` records under `"missiles"` (EffectManager::Save).
        if ((patch.effects != nullptr || patch.reencodeAllEffects) && missilesParentIdx) {
            const auto missileBlocks = collectChildren(*missilesParentIdx, "missile");
            if (!missileBlocks.empty()) {
                const auto [effStart, effEnd] = verifySpan(missileBlocks, "missile");
                const auto& sourceEffects = patch.effects ? *patch.effects : world.effects;
                std::unordered_map<std::uint32_t, const SavedWorldEffect*> effById;
                effById.reserve(sourceEffects.size());
                for (const auto& ef : sourceEffects)
                    effById[ef.effectId] = &ef;

                out.report.effectTotalSlots = missileBlocks.size();
                Bytes encodedEffects;
                encodedEffects.reserve(effEnd - effStart + 4096u);
                std::uint32_t maxActiveEffectHi = 0u;

                for (std::size_t effIdx = 0u; effIdx < missileBlocks.size(); ++effIdx) {
                    const auto* blk = missileBlocks[effIdx];
                    const std::uint32_t eid = word(base, blk->offset);
                    const bool origActive = word(base, blk->offset + 4u) != 0u;

                    Bytes slotBuf;
                    slotBuf.reserve(blk->size);
                    auto writer = [&](const void* data, std::size_t n) -> bool {
                        const auto* ptr = static_cast<const std::uint8_t*>(data);
                        slotBuf.insert(slotBuf.end(), ptr, ptr + n);
                        return true;
                    };

                    bool ok = false;
                    bool encActive = false;
                    std::uint32_t effectType = 0u;
                    if (const auto it = effById.find(eid); it != effById.end() && it->second->active) {
                        encActive = true;
                        effectType = it->second->effectType;
                        ++out.report.effectActiveSlots;
                        maxActiveEffectHi = static_cast<std::uint32_t>(effIdx + 1u);
                        ok = encodeSavedWorldEffect(*it->second, writer, true);
                    } else {
                        SavedWorldEffect inactive{};
                        inactive.effectId = eid;
                        inactive.active = false;
                        ok = encodeSavedWorldEffect(inactive, writer, false);
                    }
                    if (!ok)
                        fail(PersistenceErrorCode::malformedData, blk->offset, "encodeSavedWorldEffect failed");

                    const std::size_t origLen = blk->size;
                    const std::size_t encLen = slotBuf.size();
                    const std::size_t minLen = std::min(origLen, encLen);
                    std::size_t mismatches = (origLen > encLen) ? (origLen - encLen) : (encLen - origLen);
                    std::vector<std::size_t> sampleOffsets;
                    for (std::size_t k = 0u; k < minLen; ++k) {
                        if (slotBuf[k] != base[blk->offset + k]) {
                            ++mismatches;
                            if (sampleOffsets.size() < 16u)
                                sampleOffsets.push_back(k);
                        }
                    }
                    if (origLen == encLen && mismatches == 0u) {
                        ++out.report.effectExactMatchSlots;
                    } else {
                        if (origLen != encLen)
                            ++out.report.effectSizeMismatchSlots;
                        else
                            ++out.report.effectByteMismatchSlots;
                        if (out.report.effectDiffs.size() < 64u) {
                            out.report.effectDiffs.push_back(EffectRoundtripDiff{
                                eid, effectType, origActive, encActive, origLen, encLen, mismatches,
                                std::move(sampleOffsets)});
                        }
                    }

                    encodedEffects.insert(encodedEffects.end(), slotBuf.begin(), slotBuf.end());
                }
                // Exact Chaos.exe EffectManager+0x444 (DAT_006898dc, effEnd + 8): high-water
                // loop bound across active effect slots.
                if (effEnd + 12u <= base.size()) {
                    const std::uint32_t origEffHi = word(base, effEnd + 8u);
                    if (maxActiveEffectHi > origEffHi)
                        putU32(base, effEnd + 8u, maxActiveEffectHi);
                }
                splices.push_back({effStart, effEnd, std::move(encodedEffects)});
            }
        }

        // 7. Optional re-encoding of `"effect"` records under `"effects"` (ObjectManager::Save).
        if ((patch.worldObjects != nullptr || patch.reencodeAllWorldObjects) && objectsParentIdx) {
            const auto objectBlocks = collectChildren(*objectsParentIdx, "effect");
            if (!objectBlocks.empty()) {
                const auto [objStart, objEnd] = verifySpan(objectBlocks, "effect");
                const auto& sourceObjects = patch.worldObjects ? *patch.worldObjects : world.worldObjects;
                std::unordered_map<std::uint32_t, const SavedWorldObject*> objById;
                objById.reserve(sourceObjects.size());
                for (const auto& ob : sourceObjects)
                    objById[ob.objectId] = &ob;

                out.report.objectTotalSlots = objectBlocks.size();
                Bytes encodedObjects;
                encodedObjects.reserve(objEnd - objStart + 1024u);
                std::uint32_t maxActiveObjHi = 0u;

                for (std::size_t objIdx = 0u; objIdx < objectBlocks.size(); ++objIdx) {
                    const auto* blk = objectBlocks[objIdx];
                    const std::uint32_t oid = word(base, blk->offset);
                    const bool origActive = word(base, blk->offset + 4u) != 0u;

                    Bytes slotBuf;
                    slotBuf.reserve(blk->size);
                    auto writer = [&](const void* data, std::size_t n) -> bool {
                        const auto* ptr = static_cast<const std::uint8_t*>(data);
                        slotBuf.insert(slotBuf.end(), ptr, ptr + n);
                        return true;
                    };

                    bool ok = false;
                    bool encActive = false;
                    std::uint32_t objType = 0u;
                    if (const auto it = objById.find(oid); it != objById.end() && it->second->active) {
                        encActive = true;
                        objType = it->second->objectType;
                        ++out.report.objectActiveSlots;
                        maxActiveObjHi = static_cast<std::uint32_t>(objIdx + 1u);
                        ok = encodeSavedWorldObject(*it->second, writer, true);
                    } else {
                        SavedWorldObject inactive{};
                        inactive.objectId = oid;
                        inactive.active = false;
                        ok = encodeSavedWorldObject(inactive, writer, false);
                    }
                    if (!ok)
                        fail(PersistenceErrorCode::malformedData, blk->offset, "encodeSavedWorldObject failed");

                    const std::size_t origLen = blk->size;
                    const std::size_t encLen = slotBuf.size();
                    const std::size_t minLen = std::min(origLen, encLen);
                    std::size_t mismatches = (origLen > encLen) ? (origLen - encLen) : (encLen - origLen);
                    std::vector<std::size_t> sampleOffsets;
                    for (std::size_t k = 0u; k < minLen; ++k) {
                        if (slotBuf[k] != base[blk->offset + k]) {
                            ++mismatches;
                            if (sampleOffsets.size() < 16u)
                                sampleOffsets.push_back(k);
                        }
                    }
                    if (origLen == encLen && mismatches == 0u) {
                        ++out.report.objectExactMatchSlots;
                    } else {
                        if (origLen != encLen)
                            ++out.report.objectSizeMismatchSlots;
                        else
                            ++out.report.objectByteMismatchSlots;
                        if (out.report.objectDiffs.size() < 64u) {
                            out.report.objectDiffs.push_back(ObjectRoundtripDiff{
                                oid, objType, origActive, encActive, origLen, encLen, mismatches,
                                std::move(sampleOffsets)});
                        }
                    }

                    encodedObjects.insert(encodedObjects.end(), slotBuf.begin(), slotBuf.end());
                }
                if (objEnd + 8u <= base.size()) {
                    const std::uint32_t origObjHi = word(base, objEnd + 4u);
                    if (maxActiveObjHi > origObjHi)
                        putU32(base, objEnd + 4u, maxActiveObjHi);
                }
                splices.push_back({objStart, objEnd, std::move(encodedObjects)});
            }
        }

        // Apply splices in strictly ascending offset order.
        std::sort(splices.begin(), splices.end(),
                  [](const SpanSplice& a, const SpanSplice& b) { return a.start < b.start; });
        std::size_t totalDelta = base.size();
        for (const auto& sp : splices)
            totalDelta = totalDelta - (sp.end - sp.start) + sp.replacement.size();
        out.worldTail.reserve(totalDelta);
        std::size_t cursor = 0u;
        for (const auto& sp : splices) {
            if (sp.start < cursor || sp.end > base.size())
                fail(PersistenceErrorCode::malformedData, sp.start, "overlapping or out-of-range world splice");
            out.worldTail.insert(out.worldTail.end(),
                                 base.begin() + static_cast<std::ptrdiff_t>(cursor),
                                 base.begin() + static_cast<std::ptrdiff_t>(sp.start));
            out.worldTail.insert(out.worldTail.end(), sp.replacement.begin(), sp.replacement.end());
            cursor = sp.end;
        }
        out.worldTail.insert(out.worldTail.end(),
                             base.begin() + static_cast<std::ptrdiff_t>(cursor),
                             base.end());
        out.report.encodedWorldBytes = out.worldTail.size();
        return out;
    });
}

PersistenceResult<WorldReencodeResult> reencodeSavedWorldCreatures(
    const SavedWorld& world,
    const std::vector<SavedWorldCreature>* overrideCreatures) {
    SavedWorldLivePatch patch{};
    patch.creatures = overrideCreatures;
    return applySavedWorldLivePatch(world, patch);
}

} // namespace mnm::assets
