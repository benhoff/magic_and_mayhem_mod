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

namespace {

void appendU8(Bytes& out, std::uint8_t v) {
    out.push_back(v);
}

void appendU16(Bytes& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xffu));
}

void appendU32(Bytes& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xffu));
}

void appendI32(Bytes& out, std::int32_t v) {
    appendU32(out, static_cast<std::uint32_t>(v));
}

void appendZeros(Bytes& out, std::size_t n) {
    out.insert(out.end(), n, std::uint8_t(0u));
}

void appendFixedString(Bytes& out, std::string_view text, std::size_t width) {
    const std::size_t copyLen = std::min(text.size(), width > 0u ? (width - 1u) : 0u);
    for (std::size_t i = 0u; i < copyLen; ++i)
        out.push_back(static_cast<std::uint8_t>(text[i]));
    appendZeros(out, width - copyLen);
}

void writeFixedStringAt(Bytes& buf, std::size_t off, std::size_t width, std::string_view text) {
    std::fill(buf.begin() + static_cast<std::ptrdiff_t>(off),
              buf.begin() + static_cast<std::ptrdiff_t>(off + width),
              std::uint8_t(0u));
    const std::size_t copyLen = std::min(text.size(), width > 0u ? (width - 1u) : 0u);
    for (std::size_t i = 0u; i < copyLen; ++i)
        buf[off + i] = static_cast<std::uint8_t>(text[i]);
}

void putI32At(Bytes& buf, std::size_t off, std::int32_t v) {
    putU32(buf, off, static_cast<std::uint32_t>(v));
}

} // namespace

PersistenceResult<Bytes> synthesizeSavedWorld(const SavedWorldSynthesisInput& input) {
    return guarded<Bytes>([&] {
        if (input.mapWidth == 0u || input.mapHeight == 0u || input.mapDepth == 0u)
            fail(PersistenceErrorCode::malformedData, 0, "synthesizeSavedWorld requires non-zero map dimensions");
        const std::uint64_t totalCells64 =
            std::uint64_t(input.mapWidth) * std::uint64_t(input.mapHeight) * std::uint64_t(input.mapDepth);
        if (totalCells64 == 0u || totalCells64 > 524288u || input.mapCells.size() != totalCells64)
            fail(PersistenceErrorCode::malformedData, 0, "synthesizeSavedWorld mapCells size mismatch");
        if (input.rawEvents.size() > 190u)
            fail(PersistenceErrorCode::limitExceeded, 0, "synthesizeSavedWorld rawEvents exceeds 190");
        if (input.navigationRegions.size() > 1345u)
            fail(PersistenceErrorCode::limitExceeded, 0, "synthesizeSavedWorld navigationRegions exceeds 1345");

        const std::uint32_t cellCount = static_cast<std::uint32_t>(totalCells64);
        const std::uint32_t layerCells = input.mapWidth * input.mapHeight;
        const std::uint32_t shroudCount = layerCells * ((input.mapDepth + 1u) / 2u);

        Bytes out;
        out.reserve(std::size_t(cellCount) * 12u + std::size_t(shroudCount) + 256u * 1024u);
        auto writer = [&](const void* data, std::size_t n) -> bool {
            const auto* ptr = static_cast<const std::uint8_t*>(data);
            out.insert(out.end(), ptr, ptr + n);
            return true;
        };

        // 1. World header: map-path (256B), globals4 (4*4B), resource-registry (count=0), counter (4B).
        appendFixedString(out, input.mapPath, 256u);
        for (std::uint32_t g : input.globals4)
            appendU32(out, g);
        appendU32(out, 0u); // resource-registry count
        appendU32(out, input.worldTick);

        // 2. Map (0x00501a60): descriptor (0x4c = 19 DWORDs) + cells (N*12B) + lists + arrays + shroud + anims + tail20 + areas.
        appendU32(out, 6u); // version 6
        appendU32(out, input.mapWidth);
        appendU32(out, input.mapHeight);
        appendU32(out, input.mapDepth);
        appendU32(out, layerCells);
        appendU32(out, cellCount);
        appendU32(out, input.waterLevel);
        appendU32(out, input.waterLevel);
        for (unsigned i = 0u; i < 8u; ++i)
            appendU32(out, 0u);
        appendU32(out, 512u);
        appendU32(out, 0xffffffffu);
        appendU32(out, 0xffffffffu);

        for (const auto& cell : input.mapCells) {
            appendU16(out, cell.tileKind);
            appendU16(out, cell.effectHead);
            appendU16(out, cell.creatureId);
            appendU16(out, cell.objectId);
            appendU16(out, cell.links);
            appendU16(out, cell.flags);
        }

        appendU32(out, 20u); // Map+0x50
        // map-list-40-a (16B header + count=0)
        appendZeros(out, 16u);
        appendU32(out, 0u);
        // map-list-40-b (Mana Sprite respawn cells: 16B header + count + N*40B)
        appendZeros(out, 16u);
        appendU32(out, static_cast<std::uint32_t>(input.manaSpriteRespawnCells.size()));
        for (const auto& pt : input.manaSpriteRespawnCells) {
            appendI32(out, pt[0]);
            appendI32(out, pt[1]);
            appendI32(out, pt[2]);
            appendZeros(out, 28u);
        }
        // map-arrays: 75 + 120 + 120 + 28 + 123 = 466 DWORDs.
        const std::size_t popCount = std::min<std::size_t>(input.placesOfPower.size(), 15u);
        for (std::size_t pi = 0u; pi < 15u; ++pi) {
            if (pi < popCount) {
                for (std::int32_t v : input.placesOfPower[pi])
                    appendI32(out, v);
            } else {
                appendZeros(out, 20u);
            }
        }
        if (input.hasMapObservationIntel) {
            for (std::size_t p = 0u; p < 15u; ++p)
                for (std::size_t o = 0u; o < 8u; ++o)
                    appendI32(out, input.mapPopHolders1b0[p][o]);
            for (std::size_t p = 0u; p < 15u; ++p)
                for (std::size_t o = 0u; o < 8u; ++o)
                    appendU32(out, input.mapPopTimers390[p][o]);
        } else {
            for (std::size_t i = 0u; i < 120u; ++i)
                appendU32(out, 0xffffffffu);
            for (std::size_t i = 0u; i < 120u; ++i)
                appendU32(out, input.worldTick);
        }
        appendZeros(out, (28u + 123u) * 4u);

        // map-byte-state (persistent 3D FOW shroud grid).
        appendU32(out, shroudCount);
        if (input.mapShroudGrid.size() == shroudCount) {
            for (std::int8_t sv : input.mapShroudGrid)
                appendU8(out, static_cast<std::uint8_t>(sv));
        } else {
            out.insert(out.end(), shroudCount, static_cast<std::uint8_t>(std::int8_t(-127)));
        }

        // map-animation (count=0).
        appendU32(out, 0u);
        // map tail20: {3, popCount, activeManaSpriteCount, 10, 0}.
        appendU32(out, 3u);
        appendU32(out, static_cast<std::uint32_t>(popCount));
        appendU32(out, input.activeManaSpriteCount);
        appendU32(out, 10u);
        appendU32(out, 0u);

        // map-list-72 (Event areas: 16B header + count + N*72B).
        appendZeros(out, 16u);
        appendU32(out, static_cast<std::uint32_t>(input.mapEventAreas.size()));
        for (const auto& area : input.mapEventAreas) {
            appendI32(out, area.x1);
            appendI32(out, area.y1);
            appendI32(out, area.z1);
            appendI32(out, area.x2);
            appendI32(out, area.y2);
            appendI32(out, area.z2);
            appendFixedString(out, area.name, 48u);
        }

        // 3. map-secondary-state (8B), queued-cell-references (count=0), records-40 (lightning).
        appendU32(out, input.cameraZoom);
        appendU32(out, input.cameraRotation);
        appendU32(out, 0u);
        const std::size_t lightCount = std::min<std::size_t>(input.lightningSegments.size(), 1024u);
        appendU32(out, static_cast<std::uint32_t>(lightCount));
        for (std::size_t li = 0u; li < lightCount; ++li) {
            const auto& seg = input.lightningSegments[li];
            appendI32(out, seg.x0);
            appendI32(out, seg.y0);
            appendI32(out, seg.z0);
            appendI32(out, seg.x1);
            appendI32(out, seg.y1);
            appendI32(out, seg.z1);
            appendI32(out, seg.remainingTicks);
            appendI32(out, seg.style);
            appendI32(out, seg.param20);
            appendI32(out, seg.param24);
        }

        // 4. eight-state-slots (0x004669c0): 8 * (u32 present + optional 0x150 B) + u32 localHumanArmySlot.
        std::array<const SavedWorldStateSlot*, 8> slotPtrs{};
        std::uint32_t humanArmySlot = 0u;
        for (const auto& ss : input.stateSlots) {
            if (ss.slot < 8u) {
                slotPtrs[ss.slot] = &ss;
                if (ss.isHuman)
                    humanArmySlot = ss.slot;
            }
        }
        for (std::uint32_t si = 0u; si < 8u; ++si) {
            if (!slotPtrs[si]) {
                appendU32(out, 0u);
                continue;
            }
            const auto& ss = *slotPtrs[si];
            appendU32(out, 1u);
            Bytes slotBuf(0x150u, 0u);
            putU32(slotBuf, 0x00u, ss.isHuman ? 1u : 0u);
            putU32(slotBuf, 0x04u, 1u);
            putU32(slotBuf, 0x08u, ss.isHuman ? 0u : 0xffffffffu);
            putU32(slotBuf, 0x0cu, ss.isHuman ? 0u : 0xffffffffu);
            putU32(slotBuf, 0x10u, 0xffffffffu);
            for (std::size_t k = 0u; k < 8u; ++k) {
                slotBuf[0x14u + k] = ss.hasDiplomacy ? ss.friendly[k] : (k == si ? 1u : 0u);
                slotBuf[0x1cu + k] = ss.hasDiplomacy ? ss.canView[k] : 0u;
                slotBuf[0x24u + k] = ss.hasDiplomacy ? ss.allianceLocked[k] : 0u;
            }
            writeFixedStringAt(slotBuf, 0x4cu, 32u, ss.name);
            putI32At(slotBuf, 0x14cu, ss.wizardIndex);
            out.insert(out.end(), slotBuf.begin(), slotBuf.end());
        }
        appendU32(out, humanArmySlot);

        // 5. creatures (0x0052bcb0): 125 slots + 28*4 + list(0) + 16*4 scheduler tail.
        appendU32(out, 0u);
        appendU32(out, 200u);
        appendU32(out, 0u); // creature-header-records count
        constexpr std::uint32_t kCreaturePoolSlots = 125u;
        appendU32(out, kCreaturePoolSlots);
        std::unordered_map<std::uint32_t, const SavedWorldCreature*> crById;
        crById.reserve(input.creatures.size());
        for (const auto& cr : input.creatures)
            crById[cr.creatureId] = &cr;
        std::uint32_t maxActiveCreatureHi = 0u;
        for (std::uint32_t cid = 0u; cid < kCreaturePoolSlots; ++cid) {
            bool ok = false;
            if (const auto it = crById.find(cid); it != crById.end() && it->second->active) {
                maxActiveCreatureHi = cid + 1u;
                ok = encodeSavedWorldCreature(*it->second, writer, true);
            } else {
                SavedWorldCreature inactive{};
                inactive.creatureId = cid;
                inactive.active = false;
                ok = encodeSavedWorldCreature(inactive, writer, false);
            }
            if (!ok)
                fail(PersistenceErrorCode::malformedData, out.size(), "encodeSavedWorldCreature failed in synthesizeSavedWorld");
        }
        appendZeros(out, 28u * 4u);
        appendU32(out, 0u); // creature-list count
        // 16 DWORD scheduler tail (CreatureManager+0x224..+0x260).
        const auto sp = input.creatureScheduler.value_or(SavedWorldCreatureSchedulerPatch{});
        appendU32(out, 0u);
        appendU32(out, maxActiveCreatureHi);
        appendU32(out, 53u);
        appendZeros(out, 9u * 4u);
        appendU32(out, sp.cursor.value_or(0u));
        appendU32(out, sp.phase20.value_or(input.worldTick % 20u));
        appendU32(out, sp.visPhase.value_or(input.worldTick % 30u));
        appendU32(out, sp.phase90.value_or(input.worldTick % 90u));

        // 3 trailing world DWORDs between creatures and missiles.
        appendZeros(out, 12u);

        // 6. missiles / EffectManager (0x0049d990): 2000 slots + 12B tail + 4 empty lists.
        constexpr std::uint32_t kEffectPoolSlots = 2000u;
        appendU32(out, kEffectPoolSlots);
        appendU32(out, 0u);
        std::unordered_map<std::uint32_t, const SavedWorldEffect*> effById;
        effById.reserve(input.effects.size());
        for (const auto& ef : input.effects)
            effById[ef.effectId] = &ef;
        std::uint32_t maxActiveEffectHi = 0u;
        for (std::uint32_t eid = 0u; eid < kEffectPoolSlots; ++eid) {
            bool ok = false;
            if (const auto it = effById.find(eid); it != effById.end() && it->second->active) {
                maxActiveEffectHi = eid + 1u;
                ok = encodeSavedWorldEffect(*it->second, writer, true);
            } else {
                SavedWorldEffect inactive{};
                inactive.effectId = eid;
                inactive.active = false;
                ok = encodeSavedWorldEffect(inactive, writer, false);
            }
            if (!ok)
                fail(PersistenceErrorCode::malformedData, out.size(), "encodeSavedWorldEffect failed in synthesizeSavedWorld");
        }
        appendU32(out, 0u);
        appendU32(out, 0xffffffffu);
        appendU32(out, maxActiveEffectHi);
        for (unsigned li = 0u; li < 4u; ++li)
            appendU32(out, 0u);

        // 7. effects / ObjectManager (0x00544ee0): 500 slots + 8B tail ({123, maxActiveObjHi}).
        constexpr std::uint32_t kObjectPoolSlots = 500u;
        appendU32(out, kObjectPoolSlots);
        std::unordered_map<std::uint32_t, const SavedWorldObject*> objById;
        objById.reserve(input.worldObjects.size());
        for (const auto& obj : input.worldObjects)
            objById[obj.objectId] = &obj;
        std::uint32_t maxActiveObjHi = 0u;
        for (std::uint32_t oid = 0u; oid < kObjectPoolSlots; ++oid) {
            bool ok = false;
            if (const auto it = objById.find(oid); it != objById.end() && it->second->active) {
                maxActiveObjHi = oid + 1u;
                ok = encodeSavedWorldObject(*it->second, writer, true);
            } else {
                SavedWorldObject inactive{};
                inactive.objectId = oid;
                inactive.active = false;
                ok = encodeSavedWorldObject(inactive, writer, false);
            }
            if (!ok)
                fail(PersistenceErrorCode::malformedData, out.size(), "encodeSavedWorldObject failed in synthesizeSavedWorld");
        }
        appendU32(out, 123u);
        appendU32(out, maxActiveObjHi);

        // 8. 104-path-slots (104 * 256 B): byte 0 marks player-known spell IDs (0..103).
        {
            Bytes pathSlots(104u * 256u, 0u);
            for (const auto& cr : input.creatures) {
                if (cr.active && cr.creatureId == 0u) {
                    for (std::uint32_t spId : cr.knownSpells) {
                        if (spId < 104u)
                            pathSlots[std::size_t(spId) * 256u] = 1u;
                    }
                    break;
                }
            }
            out.insert(out.end(), pathSlots.begin(), pathSlots.end());
        }

        // 9. optional-records-660 (RegionManager, 0x00542cd0).
        if (!input.navigationRegions.empty()) {
            appendU32(out, 1u);
            appendU32(out, static_cast<std::uint32_t>(input.navigationRegions.size()));
            for (const auto& reg : input.navigationRegions) {
                Bytes rbuf(660u, 0u);
                putI32At(rbuf, 0x000u, reg.state != 0 ? reg.state : 1);
                putI32At(rbuf, 0x004u, reg.x);
                putI32At(rbuf, 0x008u, reg.y);
                putI32At(rbuf, 0x00cu, reg.z);
                for (std::size_t j = 0u; j < 18u; ++j) {
                    const std::size_t coff = 0x010u + j * 0x1cu;
                    putI32At(rbuf, coff + 0x00u, reg.connections[j].cost);
                    putI32At(rbuf, coff + 0x04u, reg.connections[j].destination);
                    for (std::size_t k = 0u; k < 20u; ++k)
                        rbuf[coff + 0x08u + k] = static_cast<std::uint8_t>(reg.connections[j].clearance[k]);
                }
                putU32(rbuf, 0x20cu, reg.parameter);
                putU32(rbuf, 0x210u, reg.traffic);
                out.insert(out.end(), rbuf.begin(), rbuf.end());
            }
            // 0x6878 maintenance tail: initialize queue[1345], stitched map sections[36],
            // and active/working/previous sentinels so RegionManager::Load (0x005431c3)
            // and CollapseManager::Update (0x0046f880) operate identically to a live map load.
            Bytes maint(0x6878u, 0u);
            putI32At(maint, 0x0004u, -1); // working.destination
            for (std::size_t qi = 0u; qi < 1345u; ++qi) {
                const std::size_t qoff = 0x001cu + qi * 12u;
                putI32At(maint, qoff + 0u, -1);
                putI32At(maint, qoff + 4u, -1);
                putI32At(maint, qoff + 8u, -1);
            }
            // RegionManager+0x40bd (maint + 0x3f28): 36 * 0x124-byte stitched map section entries.
            auto writeSection = [&](std::size_t si, const SavedWorldMapSection& sec) {
                if (si >= 36u)
                    return;
                const std::size_t soff = 0x3f28u + si * 0x124u;
                putI32At(maint, soff + 0x000u, sec.x0);
                putI32At(maint, soff + 0x004u, sec.y0);
                putI32At(maint, soff + 0x008u, sec.x1);
                putI32At(maint, soff + 0x00cu, sec.y1);
                putI32At(maint, soff + 0x010u, sec.rotation);
                writeFixedStringAt(maint, soff + 0x014u, 256u, sec.name);
                putI32At(maint, soff + 0x114u, sec.sectionId);
                putI32At(maint, soff + 0x118u, sec.collapseBudget);
                putI32At(maint, soff + 0x11cu, sec.field11c);
                putI32At(maint, soff + 0x120u, sec.field120);
            };
            if (!input.mapSections.empty()) {
                const std::size_t nSec = std::min<std::size_t>(input.mapSections.size(), 36u);
                for (std::size_t si = 0u; si < nSec; ++si)
                    writeSection(si, input.mapSections[si]);
            } else {
                SavedWorldMapSection full{};
                full.x0 = 0;
                full.y0 = 0;
                full.x1 = static_cast<std::int32_t>(input.mapWidth);
                full.y1 = static_cast<std::int32_t>(input.mapHeight);
                full.collapseBudget = 512;
                full.field11c = -1;
                full.field120 = -1;
                writeSection(0u, full);
            }
            putI32At(maint, 0x6840u, -1); // active
            putI32At(maint, 0x6858u, -1); // previous.destination
            out.insert(out.end(), maint.begin(), maint.end());
        } else {
            appendU32(out, 0u);
        }

        // 10. optional-records-6 (Magic Mist, 0x005346f0).
        if (!input.magicMistColumns.empty() || input.magicMistPhase != 0u) {
            appendU32(out, 1u);
            appendU32(out, layerCells);
            Bytes mist(std::size_t(layerCells) * 6u, 0u);
            for (const auto& col : input.magicMistColumns) {
                if (col.life == 0u || col.x >= input.mapWidth || col.y >= input.mapHeight)
                    continue;
                const std::size_t idx = std::size_t(col.y) * std::size_t(input.mapWidth) + std::size_t(col.x);
                const std::size_t moff = idx * 6u;
                putU16(mist, moff + 0u, col.life);
                mist[moff + 2u] = static_cast<std::uint8_t>(col.zMax);
                mist[moff + 3u] = static_cast<std::uint8_t>(col.zMin);
            }
            out.insert(out.end(), mist.begin(), mist.end());
            appendU32(out, input.magicMistPhase);
            appendZeros(out, 12u);
        } else {
            appendU32(out, 0u);
        }

        // 11. 100-conditional-slots (100 * u32 0).
        appendZeros(out, 100u * 4u);

        // 12. records-1148 (EventManager::Save, 0x0056cbe0).
        // Exact Chaos.exe EventManager::Load (0x0056ce57..0x0056ce60): requires
        // 0 <= evTail[1] < eventCount, so eventCount == 0 always returns -1!
        // When rawEvents is empty, emit a single valid=0 no-op record (eventCount = 1).
        appendU32(out, 190u);
        if (input.rawEvents.empty()) {
            appendU32(out, 1u);
            appendZeros(out, 0x47cu);
        } else {
            appendU32(out, static_cast<std::uint32_t>(input.rawEvents.size()));
            for (const auto& ev : input.rawEvents)
                out.insert(out.end(), ev.begin(), ev.end());
        }
        Bytes evTail(0x19cu, 0u);
        if (!input.rawEvents.empty())
            putU32(evTail, 8u, 1u);
        out.insert(out.end(), evTail.begin(), evTail.end());

        // 13. world-controls (20B), three-resource-slots (count=0), tail8 (8B).
        appendU32(out, input.nextManaSpriteRegenTick);
        appendU32(out, 0u);
        appendU32(out, 0u);
        appendU32(out, 0u);
        appendU32(out, 4u);
        appendU32(out, 0u); // three-resource-slots count
        appendU32(out, input.savedMaxManaSprites);
        appendU32(out, input.savedManaSpriteRegenRate);

        return out;
    });
}

PersistenceResult<SavedGame> synthesizeSavedGame(const SavedGameSynthesisInput& input) {
    return guarded<SavedGame>([&] {
        auto worldRes = synthesizeSavedWorld(input.world);
        if (const auto* e = std::get_if<PersistenceError>(&worldRes))
            fail(e->code, e->offset, e->detail);

        SavedGame save{};
        save.version = 20u;
        save.accountingValue = 0u;

        // paths (0x200): [0..255] = realmConfigPath, [256..511] = realmName.
        save.paths.assign(0x200u, 0u);
        const std::string realmCfgPath =
            input.realmConfigPath.empty()
                ? ("realms\\" + input.realmName + "\\" + input.realmName + ".CFG")
                : input.realmConfigPath;
        writeFixedStringAt(save.paths, 0u, 256u, realmCfgPath);
        writeFixedStringAt(save.paths, 256u, 256u, input.realmName);

        // 80 wizards (0x00594290).
        const std::size_t playerIdx =
            (input.playerWizardIndex >= 0 && input.playerWizardIndex < 80)
                ? static_cast<std::size_t>(input.playerWizardIndex)
                : 0u;
        for (std::size_t wi = 0u; wi < 80u; ++wi) {
            auto& w = save.wizards[wi];
            w.prefix.assign(0x14au, 0u);
            for (std::size_t s = 0u; s < 25u; ++s)
                putU32(w.prefix, 0x8cu + s * 4u, 0xffffffffu);
            w.records.assign(1000u, 0u);
            w.listHeader = {0u, 0u};
            if (wi == playerIdx) {
                putU32(w.prefix, 0x00u, 1u); // active
                putU32(w.prefix, 0x04u, 1u); // kind
                putU32(w.prefix, 0x08u, 0u); // secondary
                writeFixedStringAt(w.prefix, 0x0cu, 16u, input.playerName);
                putI32At(w.prefix, 0x3cu, input.playerMaxMana);
                putI32At(w.prefix, 0x40u, input.playerMaxHealth);
                putI32At(w.prefix, 0x44u, input.playerControlLimit);
                putI32At(w.prefix, 0x48u, input.playerMagicResistance);
                putI32At(w.prefix, 0x4cu, input.playerIntelligence);
                putU32(w.prefix, 0x58u, input.playerExperience);
                for (std::size_t ai = 0u; ai < 9u; ++ai)
                    putI32At(w.prefix, 0x60u + ai * 4u, input.playerAiWeights[ai]);
                std::size_t invSlot = 0u;
                for (std::uint32_t ing : input.playerIngredients) {
                    if (invSlot >= 25u)
                        break;
                    if (ing < 21u) {
                        putU32(w.prefix, 0x8cu + invSlot * 4u, ing);
                        ++invSlot;
                    }
                }
                for (std::size_t ti = 0u; ti < 3u; ++ti)
                    putU32(w.prefix, 0xf0u + ti * 4u, std::min<std::uint32_t>(input.playerTalismans[ti], 7u));
                putU32(w.prefix, 0xfcu, 1u); // realmRank
                writeFixedStringAt(w.prefix, 0x104u, 0x46u, input.playerAnimationFile);

                std::vector<std::uint32_t> uniqSpells;
                for (std::uint32_t sp : input.playerUnlockedSpells) {
                    if (sp <= 103u &&
                        std::find(uniqSpells.begin(), uniqSpells.end(), sp) == uniqSpells.end()) {
                        uniqSpells.push_back(sp);
                    }
                }
                const std::uint32_t activeSpells = static_cast<std::uint32_t>(uniqSpells.size());
                w.listHeader = {activeSpells, activeSpells};
                w.list.assign(std::max<std::size_t>(30u, uniqSpells.size()), 0u);
                for (std::size_t si = 0u; si < uniqSpells.size(); ++si)
                    w.list[si] = uniqSpells[si];
                w.extension = Bytes(0x57cu, 0u);
            }
        }

        // RealmState (0x13dc).
        Bytes realmRaw(0x13dcu, 0u);
        std::string rName = input.realmName;
        std::string rNext = input.nextRealmPath;
        std::int32_t rPlayer = input.playerWizardIndex;
        std::int32_t rWizCount = input.wizardCount;
        std::int32_t rLast = input.lastRegion;
        if (input.realmConfig) {
            const auto& rc = *input.realmConfig;
            if (!rc.name.empty())
                rName = rc.name;
            rNext = rc.nextRealm;
            rPlayer = rc.playerWizard;
            rWizCount = static_cast<std::int32_t>(std::min<std::size_t>(rc.wizards.size(), 80u));
            rLast = rc.lastRegion;
        } else if (rNext.empty()) {
            if (rName == "Celtic")
                rNext = "realms\\greek\\greek.cfg";
            else if (rName == "Greek")
                rNext = "realms\\medieval\\medieval.cfg";
        }
        writeFixedStringAt(realmRaw, 0x000u, 256u, rName);
        putI32At(realmRaw, 0x100u, rPlayer);
        putI32At(realmRaw, 0x104u, rWizCount);
        putI32At(realmRaw, 0x108u, rLast);
        writeFixedStringAt(realmRaw, 0x10cu, 256u, rNext);
        for (std::size_t i = 0u; i < 80u; ++i) {
            writeFixedStringAt(realmRaw, 0x84cu + i * 16u, 16u,
                               (i == playerIdx) ? input.playerName : "< wizard name >");
            if (input.realmConfig && i < input.realmConfig->wizards.size()) {
                const auto& rw = input.realmConfig->wizards[i];
                putI32At(realmRaw, 0xd4cu + i * 4u, 1);
                putI32At(realmRaw, 0xe8cu + i * 4u, rw.icon);
                putI32At(realmRaw, 0xfccu + i * 4u, rw.location);
                putI32At(realmRaw, 0x110cu + i * 4u, rw.location);
                putI32At(realmRaw, 0x124cu + i * 4u, rw.flag);
            } else if (static_cast<std::int32_t>(i) < rWizCount) {
                putI32At(realmRaw, 0xd4cu + i * 4u, 1);
            }
        }
        for (std::size_t ri = 0u; ri < 20u; ++ri) {
            std::int32_t owner = -1;
            if (input.realmConfig && ri < input.realmConfig->regionOwners.size() &&
                input.realmConfig->regionOwners[ri].has_value()) {
                owner = *input.realmConfig->regionOwners[ri];
            }
            putI32At(realmRaw, 0x138cu + ri * 4u, owner);
        }
        auto realmDecoded = decodeRealmState(realmRaw);
        if (const auto* e = std::get_if<PersistenceError>(&realmDecoded))
            fail(e->code, e->offset, e->detail);
        save.realm = std::move(std::get<RealmState>(realmDecoded));

        // Controller (0x16c): 3 zero counts + 88 empty (-1) slots.
        save.controller.assign(0x16cu, 0u);
        for (std::size_t i = 3u; i < 0x16cu / 4u; ++i)
            putI32At(save.controller, i * 4u, -1);

        // Globals (0x18).
        save.globals.assign(0x18u, 0u);
        putU32(save.globals, 0x10u, input.gameMode);
        putU32(save.globals, 0x14u, input.difficulty);

        // ScriptState (0x3268 = 200*0x40 + 60 flags + 44 region flags).
        save.scriptState.assign(0x3268u, 0u);
        std::size_t nextCharSlot = 0u;
        for (const auto& sc : input.scriptCharacters) {
            const std::size_t slot = (sc.slot < 200u) ? sc.slot : nextCharSlot;
            if (slot >= 200u)
                continue;
            const std::size_t off = slot * 0x40u;
            putU32(save.scriptState, off + 0x00u, 1u);
            writeFixedStringAt(save.scriptState, off + 0x04u, 32u, sc.name);
            putI32At(save.scriptState, off + 0x24u, sc.campaignStatus);
            putI32At(save.scriptState, off + 0x28u, sc.creatureId);
            nextCharSlot = std::max(nextCharSlot, slot + 1u);
        }
        for (std::uint32_t fl : input.activeFlags) {
            if (fl < 60u)
                save.scriptState[0x3200u + fl] = 1u;
        }
        for (std::uint32_t rf : input.completedRegionFlags) {
            if (rf < 44u)
                save.scriptState[0x323cu + rf] = 1u;
        }

        save.counters = {0u, 0u};
        save.worldMarker = 0x17u;
        Bytes wglobs(0x18u, 0u);
        putU32(wglobs, 0x00u, input.battleRegionId);
        putU32(wglobs, 0x04u, input.battlePrngSeed);
        putU32(wglobs, 0x0cu, 1u);
        putU32(wglobs, 0x10u, 1u);
        save.worldGlobals = std::move(wglobs);
        save.worldTail = std::move(std::get<Bytes>(worldRes));

        return save;
    });
}

} // namespace mnm::assets
