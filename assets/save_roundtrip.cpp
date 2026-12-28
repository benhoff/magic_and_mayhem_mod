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

        // 2. Optional map cells (tileKind @ +0, links @ +8, flags @ +10 in 12-byte stride).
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
            }
        }

        // 5. Collect all `"creature"` blocks under `"creatures"` and re-encode every slot
        //    from scratch using Native's `encodeSavedWorldCreature`.
        std::optional<std::uint32_t> creaturesParentIdx;
        for (std::uint32_t i = 0u; i < world.blocks.size(); ++i) {
            if (world.blocks[i].name == "creatures") {
                creaturesParentIdx = i;
                break;
            }
        }
        if (!creaturesParentIdx)
            fail(PersistenceErrorCode::malformedData, 0, "SavedWorld missing creatures block");

        std::vector<const WorldBlock*> creatureBlocks;
        for (const auto& blk : world.blocks) {
            if (blk.name == "creature" && blk.parent == creaturesParentIdx)
                creatureBlocks.push_back(&blk);
        }
        if (creatureBlocks.empty())
            fail(PersistenceErrorCode::malformedData, 0, "SavedWorld has no creature blocks");

        // Verify contiguous span in world.raw.
        const std::size_t spanStart = creatureBlocks.front()->offset;
        std::size_t expectedOff = spanStart;
        for (const auto* blk : creatureBlocks) {
            if (blk->offset != expectedOff || blk->offset + blk->size > base.size() || blk->size < 8u)
                fail(PersistenceErrorCode::malformedData, blk->offset, "non-contiguous or malformed creature block");
            expectedOff += blk->size;
        }
        const std::size_t spanEnd = expectedOff;

        const auto& sourceCreatures = patch.creatures ? *patch.creatures : world.creatures;
        std::unordered_map<std::uint32_t, const SavedWorldCreature*> byId;
        byId.reserve(sourceCreatures.size());
        for (const auto& cr : sourceCreatures)
            byId[cr.creatureId] = &cr;

        WorldReencodeResult out{};
        out.report.worldTick = (resRegBlk && counterOff + 4u <= base.size())
                                   ? word(base, counterOff)
                                   : world.counter;
        out.report.totalSlots = creatureBlocks.size();
        out.report.origWorldBytes = base.size();

        Bytes encodedCreatures;
        encodedCreatures.reserve(spanEnd - spanStart + 4096u);

        for (const auto* blk : creatureBlocks) {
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
                ok = encodeSavedWorldCreature(*it->second, writer, true);
            } else {
                SavedWorldCreature inactive{};
                inactive.creatureId = cid;
                inactive.active = false;
                ok = encodeSavedWorldCreature(inactive, writer, false);
            }
            if (!ok)
                fail(PersistenceErrorCode::malformedData, blk->offset, "encodeSavedWorldCreature failed");

            // Compare slotBuf against original creature bytes.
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

        out.worldTail.reserve(base.size() - (spanEnd - spanStart) + encodedCreatures.size());
        out.worldTail.insert(out.worldTail.end(), base.begin(), base.begin() + static_cast<std::ptrdiff_t>(spanStart));
        out.worldTail.insert(out.worldTail.end(), encodedCreatures.begin(), encodedCreatures.end());
        out.worldTail.insert(out.worldTail.end(), base.begin() + static_cast<std::ptrdiff_t>(spanEnd), base.end());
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
