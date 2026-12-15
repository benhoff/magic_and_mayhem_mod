/* Standalone native ASan/UBSan test for the unified guarded state-only scene
 * pass (SM13: reconstruction/rendering/scene_guarded_pass.h). */
#include <cassert>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

#include "../reconstruction/rendering/scene_guarded_pass.h"
#include "../reconstruction/rendering/rim_maintenance_window.h"

namespace {

struct FakePeMemory {
    std::map<uint32_t, uint8_t> bytes;
    int unlinkCalls = 0;
    int sightCalls = 0;
    int actorRefreshCalls = 0;
    int effectRefreshCalls = 0;
    int rotHelperCalls = 0;
    int waterVolumeCalls = 0;
    int lastWaterNonWaterCount = -1;
    int allowReviewedInput = 1;

    uint32_t r32(uint32_t addr) const {
        uint32_t v = 0;
        for (uint32_t i = 0; i < 4; ++i) {
            auto it = bytes.find(addr + i);
            uint8_t b = (it == bytes.end()) ? 0 : it->second;
            v |= uint32_t(b) << (8 * i);
        }
        return v;
    }
    uint16_t r16(uint32_t addr) const {
        uint16_t v = 0;
        for (uint32_t i = 0; i < 2; ++i) {
            auto it = bytes.find(addr + i);
            uint8_t b = (it == bytes.end()) ? 0 : it->second;
            v |= uint16_t(b) << (8 * i);
        }
        return v;
    }
    void w32(uint32_t addr, uint32_t v) {
        for (uint32_t i = 0; i < 4; ++i)
            bytes[addr + i] = uint8_t((v >> (8 * i)) & 0xffu);
    }
    void w16(uint32_t addr, uint16_t v) {
        bytes[addr] = uint8_t(v & 0xffu);
        bytes[addr + 1] = uint8_t((v >> 8) & 0xffu);
    }
    void w8(uint32_t addr, uint8_t v) { bytes[addr] = v; }
};

int fakeRead(void* ctx, MnmDrawU32 addr, void* dst, MnmDrawU32 size) {
    auto* m = static_cast<FakePeMemory*>(ctx);
    auto* out = static_cast<uint8_t*>(dst);
    for (MnmDrawU32 i = 0; i < size; ++i) {
        auto it = m->bytes.find(addr + i);
        out[i] = (it == m->bytes.end()) ? 0 : it->second;
    }
    return 1;
}
int fakeWrite(void* ctx, MnmDrawU32 addr, const void* src, MnmDrawU32 size) {
    auto* m = static_cast<FakePeMemory*>(ctx);
    const auto* in = static_cast<const uint8_t*>(src);
    for (MnmDrawU32 i = 0; i < size; ++i) m->bytes[addr + i] = in[i];
    return 1;
}
int fakeOwns(void* ctx, MnmDrawU32 sceneAddr) {
    auto* m = static_cast<FakePeMemory*>(ctx);
    return m->allowReviewedInput && sceneAddr == 0x689930u;
}
int fakeUnlink(void* ctx, MnmDrawU32 ep, MnmDrawU32 cellAddr) {
    auto* m = static_cast<FakePeMemory*>(ctx);
    m->unlinkCalls++;
    uint16_t next = m->r16(ep + 0x1a0u);
    m->w16(cellAddr + 2u, next);
    m->w16(ep + 0x1a0u, 0xffffu);
    return 1;
}
int fakeIsLocal(void* ctx, MnmDrawU32) {
    (void)ctx;
    return 1;
}
MnmDrawU32 fakeCommander(void* ctx, MnmDrawU32, MnmDrawU32) {
    (void)ctx;
    return 0x720000u;
}
int fakeSight(void* ctx, MnmDrawU32 actorAddr, MnmDrawU32 flag,
              MnmDrawU32 player, MnmDrawU32) {
    auto* m = static_cast<FakePeMemory*>(ctx);
    m->sightCalls++;
    m->w32(actorAddr + 0x24u + player * 4u, flag);
    return 1;
}
int fakeRefreshActor(void* ctx, MnmDrawU32 actorAddr) {
    auto* m = static_cast<FakePeMemory*>(ctx);
    m->actorRefreshCalls++;
    m->w32(actorAddr + 0x60cu, m->r32(MNM_CONSUMER_ADDR_ACTOR_ROT_VIEW));
    return 1;
}
int fakeRefreshEffect(void* ctx, MnmDrawU32) {
    auto* m = static_cast<FakePeMemory*>(ctx);
    m->effectRefreshCalls++;
    return 1;
}
int fakeRefreshRotHelper(void* ctx, MnmDrawU32 helperAddr, MnmDrawU32 newView) {
    auto* m = static_cast<FakePeMemory*>(ctx);
    m->rotHelperCalls++;
    m->w32(helperAddr + 0x8du, 0u);
    m->w32(helperAddr + 0xc5u, newView);
    return 1;
}
int fakeApplyWater(void* ctx, int nonWaterCount) {
    auto* m = static_cast<FakePeMemory*>(ctx);
    m->waterVolumeCalls++;
    m->lastWaterNonWaterCount = nonWaterCount;
    int has = 0, db = 0;
    mnm_consumer_water_volume_db(nonWaterCount, &has, &db);
    if (has) m->w32(MNM_CONSUMER_ADDR_WATER_VOL, static_cast<uint32_t>(db));
    return 1;
}

void writeSolidRleSprite(FakePeMemory& mem, uint32_t spr, int w, int h, int ox, int oy) {
    mem.w32(spr + 0u, 0x100u);
    mem.w32(spr + 4u, uint32_t(w));
    mem.w32(spr + 8u, uint32_t(h));
    mem.w32(spr + 12u, uint32_t(ox));
    mem.w32(spr + 16u, uint32_t(oy));
    const uint32_t rowOff = 0x28u + uint32_t(h) * 8u;
    for (int y = 0; y < h; ++y) mem.w32(spr + 0x28u + uint32_t(y) * 8u, rowOff);
    mem.w8(spr + rowOff, 0u);
    mem.w8(spr + rowOff + 1u, uint8_t(w));
}

MnmGuardedPassServices makeSvc(FakePeMemory& mem) {
    MnmGuardedPassServices svc{};
    svc.mem.context = &mem;
    svc.mem.read = fakeRead;
    svc.mem.write = fakeWrite;
    svc.ownsReviewedInput = fakeOwns;
    svc.unlinkEffect = fakeUnlink;
    svc.cutEffect = nullptr;
    svc.isLocalActor = fakeIsLocal;
    svc.findCommander = fakeCommander;
    svc.propagateSight = fakeSight;
    svc.refreshActor = fakeRefreshActor;
    svc.refreshEffect = fakeRefreshEffect;
    svc.refreshRotHelper = fakeRefreshRotHelper;
    svc.applyWaterVolume = fakeApplyWater;
    return svc;
}

} // namespace

int main() {
    FakePeMemory mem;
    const uint32_t scene = 0x689930u;
    const uint32_t map = 0x6c5490u;
    const uint32_t mapCells = 0x700000u;
    const uint32_t actorPool = 0x6def58u;
    const uint32_t actorBase = 0x720000u;
    const uint32_t effectPool = 0x689498u;
    const uint32_t effectBase = 0x730000u;
    const uint32_t terrainCat = 0x740000u;
    const uint32_t terrainBag = 0x745000u;
    const uint32_t terrainHdr = 0x745100u;
    const uint32_t terrainTbl = 0x745200u;
    const uint32_t terrainSpr = 0x746000u;
    const uint32_t actorBag = 0x747000u;
    const uint32_t actorHdr = 0x747100u;
    const uint32_t actorTbl = 0x747200u;
    const uint32_t actorSpr = 0x748000u;
    const uint32_t desc = 0x760000u;
    const uint32_t defn = 0x6a5f80u;
    const uint32_t rotHelper = 0x689b80u;
    const uint32_t queueBase = 0x750000u;

    /* Height table 0x6e818c: z=0 -> 0, z=16 -> 16 */
    mem.w32(0x6e818cu, 0u);
    mem.w32(0x6e818cu + 16u * 4u, 16u);

    /* Scene queue empty */
    mem.w32(scene + 0x229u, queueBase);
    mem.w32(scene + 0x22du, queueBase);
    mem.w32(scene + 0x231u, 0u);
    mem.w32(scene + 0x31u, 0u);
    mem.w32(scene + 0x221u, 1u); /* deferred CW rotation */

    /* Map 4x4x2 */
    mem.w32(map + 4u, 4u);
    mem.w32(map + 8u, 4u);
    mem.w32(map + 12u, 2u);
    mem.w32(map + 0x4cu, mapCells);
    for (uint32_t i = 0; i < 32u; ++i) {
        const uint32_t c = mapCells + i * 12u;
        mem.w16(c + 0u, 1u);
        mem.w16(c + 2u, 0xffffu);
        mem.w16(c + 4u, 0xffffu);
        mem.w16(c + 6u, 0xffffu);
        mem.w16(c + 8u, 0u);
        mem.w16(c + 10u, 0u);
    }

    /* Terrain def 1 -> bodyIdx 1 -> terrainSpr; catalog+0x1e8 waterFrameIdx=1 */
    mem.w32(terrainCat + 1u * 356u + 0x84u, 1u);
    mem.w32(terrainCat + 0x1e8u, 1u);
    mem.w32(terrainBag + 0u, terrainHdr);
    mem.w32(terrainBag + 8u, terrainTbl);
    mem.w32(terrainBag + 12u, terrainSpr);
    mem.w32(terrainHdr + 12u, 4u);
    mem.w32(terrainTbl + 4u, 0u);
    writeSolidRleSprite(mem, terrainSpr, 40, 30, 20, 15);

    /* Actor 0 at cell (1,1,1) with missing occupancy bit 0, unsighted, living, selected */
    mem.w32(actorPool + 0u, actorBase);
    mem.w32(actorPool + 4u, 4u);
    mem.w32(actorPool + 0x228u, 1u);
    mem.w32(MNM_CONSUMER_ADDR_ACTOR_CAP, 1u);
    mem.w32(actorBase + 4u, 1u);
    mem.w32(actorBase + 8u, 1u);
    mem.w32(actorBase + 12u, 1u);
    mem.w32(actorBase + 16u, 1u);
    mem.w32(actorBase + 20u, 32u);
    mem.w32(actorBase + 24u, 32u);
    mem.w32(actorBase + 28u, 16u);
    mem.w32(actorBase + 0x68u, 1u); /* selected */
    mem.w32(actorBase + 0xa8u, 0u); /* actorType */
    mem.w32(actorBase + 0xacu, defn);
    mem.w32(actorBase + 0xb4u, desc);
    mem.w32(actorBase + 0xe4u, 50u);
    mem.w32(actorBase + 0x174u, 0u);
    mem.w32(actorBase + 0x5ecu, 1u);
    mem.w32(actorBase + 0x74u, 1u); /* stale box mark -> cleared at begin_frame */
    mem.w32(actorBase + 0x6e4u, 2u); /* active marker -> cleared at finish_frame */
    mem.w32(actorBase + 0x8e9u, 0xffffffffu);
    mem.w32(defn + 8u, 1u);
    mem.w32(desc + 4u, 0u);
    mem.w32(desc + 8u, 0u);
    mem.w32(desc + 12u, 0u);

    mem.w32(actorBag + 0u, actorHdr);
    mem.w32(actorBag + 8u, actorTbl);
    mem.w32(actorBag + 12u, actorSpr);
    mem.w32(actorHdr + 12u, 4u);
    mem.w32(actorTbl + 0u, 0u);
    writeSolidRleSprite(mem, actorSpr, 24, 32, 12, 24);

    /* Cell (1,1,1) = index 21 has actor 0 and stale effect 0 */
    const uint32_t cell21 = mapCells + 21u * 12u;
    mem.w16(cell21 + 2u, 0u);
    mem.w16(cell21 + 4u, 0u);
    mem.w32(effectPool + 0u, effectBase);
    mem.w32(effectPool + 4u, 2u);
    mem.w32(MNM_CONSUMER_ADDR_EFFECT_CAP, 0u);
    mem.w32(effectBase + 4u, 0u); /* inactive -> stale -> must unlink */
    mem.w16(effectBase + 0x1a0u, 0xffffu);

    /* Native stores */
    MnmSceneGuardedPass pass{};
    MnmVisualHistorySlot hSlots[4]{};
    MnmDrawU32 mCounts[4]{};
    MnmNativeBarEntry bEntries[4]{};
    MnmDrawU8 occFlags[32]{};
    std::vector<MnmDrawU8> occMask(MNM_TERRAIN_OCC_MASK_BYTES, 0u);
    MnmTerrainQueueRow tRows[32]{};
    MnmClipRect vp{0, 0, 640, 480};

    /* 1. Init refusals (side-effect free) */
    assert(!mnm_guarded_pass_init(nullptr, hSlots, 4, mCounts, 4, bEntries, 4,
                                  occFlags, 32, occMask.data(), MNM_TERRAIN_OCC_MASK_BYTES,
                                  tRows, 32, vp));
    assert(!mnm_guarded_pass_init(&pass, hSlots, 4, mCounts, 4, bEntries, 4,
                                  occFlags, 32, occMask.data(), 100u,
                                  tRows, 32, vp));
    assert(mnm_guarded_pass_init(&pass, hSlots, 4, mCounts, 4, bEntries, 4,
                                 occFlags, 32, occMask.data(), MNM_TERRAIN_OCC_MASK_BYTES,
                                 tRows, 32, vp));
    assert(mnm_visual_history_bind(&pass.history, 0u, 1u));

    auto svc = makeSvc(mem);
    /* 2. Refusal on unowned input / invalid view leaves memory untouched */
    const auto snapshotBeforeRefusal = mem.bytes;
    mem.allowReviewedInput = 0;
    assert(mnm_guarded_pass_begin_frame(svc, &pass, scene, map, actorPool,
                                        1u, 0u, 0u, 2u, 0u, 0u,
                                        200, 120, 40, 0u, 0, 0, 0, 0,
                                        1, 1, 1u, 0u, 1) == MNM_VISIT_REFUSED);
    mem.allowReviewedInput = 1;
    assert(mnm_guarded_pass_begin_frame(svc, &pass, scene, map, actorPool,
                                        1u, 0u, 0u, 2u, 4u, 0u,
                                        200, 120, 40, 0u, 0, 0, 0, 0,
                                        1, 1, 1u, 0u, 1) == MNM_VISIT_REFUSED);
    assert(mem.bytes == snapshotBeforeRefusal);

    /* 3. Begin frame -> clears actor+0x74, preserves PE32 queue/slot globals */
    assert(mnm_guarded_pass_begin_frame(svc, &pass, scene, map, actorPool,
                                        1u, 0u, 0u, 2u, 0u, 0u,
                                        200, 110, 40, 0u, 0, 0, 0, 0,
                                        1, 1, 1u, 0u, 1) == MNM_VISIT_ADVANCED);
    assert(mem.r32(actorBase + 0x74u) == 0u);

    /* 4. Visit cell 21 -> terrain pick, effect unlink, occupancy repair, sight,
     *    native history/bars, creature pick, waterLayer nonWaterCount */
    MnmGuardedCellVisitParams cp{};
    cp.cellAddr = cell21;
    cp.cellIndex = 21u;
    cp.cellX = 1u;
    cp.cellY = 1u;
    cp.level = 1u;
    cp.anchorX = 200;
    cp.anchorY = 120;
    cp.terrainCatalog = terrainCat;
    cp.terrainBag = terrainBag;
    cp.basePriority = 100;
    cp.light = 0;
    cp.layerRamp = 0;
    cp.shadeQuantum = 1;
    cp.palette = 0u;
    cp.concealMode = 0u;
    cp.concealPlayer = 1u;
    cp.actorPoolAddr = actorPool;
    cp.effectPoolAddr = effectPool;
    cp.actorBag = actorBag;
    cp.artView = 0u;
    cp.wrap = 0;
    cp.generation = 1u;
    cp.allowRepeat = 0;

    assert(mnm_guarded_pass_visit_cell(svc, &pass, &cp) == MNM_VISIT_ADVANCED);
    assert(mem.unlinkCalls == 1);
    assert(mem.r16(cell21 + 2u) == 0xffffu);
    assert((mem.r16(cell21 + 10u) & 1u) == 1u);
    assert(mem.sightCalls == 1);
    assert(mem.r32(actorBase + 0x24u) == 1u);
    assert(pass.occupancyRepaired == 1u);
    assert(pass.sightDiscoveries == 1u);
    assert(pass.bars.count == 1u);
    assert(pass.history.slots[0].hasTick == 1u);
    /* PE32 actor visual history (+0x754) untouched! */
    assert(mem.r32(actorBase + 0x754u) == 0u);

    /* 5. Finish frame -> sweep, hover commit (ONLY 6 globals), retire, CW rotation, water audio */
    assert(mnm_guarded_pass_finish_frame(svc, &pass, scene, actorPool, effectPool,
                                         rotHelper, 0u, 0u, 0, terrainCat, terrainBag) ==
           MNM_VISIT_ADVANCED);
    assert(pass.lastSwept == 1u);
    assert(pass.pick.hoverKind == MNM_PICK_HOVER_CREATURE);
    assert(mem.r32(MNM_PICK_ADDR_HOVER_KIND) == MNM_PICK_HOVER_CREATURE);
    assert(mem.r32(MNM_PICK_ADDR_ACTOR) == actorBase);
    assert(mem.r32(MNM_PICK_ADDR_GROUND_X) == 1u);
    assert(mem.r32(MNM_PICK_ADDR_GROUND_Y) == 1u);
    assert(mem.r32(MNM_PICK_ADDR_GROUND_Z) == 1u);
    /* Queue-slot globals & PE32 draw queue untouched! */
    assert(mem.r32(MNM_PICK_ADDR_ACTOR_SLOT) == 0u);
    assert(mem.r32(MNM_PICK_ADDR_GROUND_SLOT) == 0u);
    assert(mem.r32(scene + 0x231u) == 0u);
    /* Active marker cleared, deferred CW rotation applied, water audio computed */
    assert(mem.r32(actorBase + 0x6e4u) == 0u);
    assert(mem.r32(scene + 0x31u) == 1u);
    assert(mem.r32(scene + 0x221u) == 0u);
    assert(mem.r32(actorBase + 0x60cu) == 1u);
    assert(mem.r32(rotHelper + 0xc5u) == 1u);
    assert(mem.waterVolumeCalls == 1);
    assert(mem.lastWaterNonWaterCount == 1);
    assert(pass.consumer.hasWaterVolume == 1);

    /* Double finish refuses side-effect free */
    assert(mnm_guarded_pass_finish_frame(svc, &pass, scene, actorPool, effectPool,
                                         rotHelper, 0u, 0u, 0, terrainCat, terrainBag) ==
           MNM_VISIT_REFUSED);

    /* 6. Direct state-only maintenance pass (host-pick PE32 traversal bypass):
     *    verifies mnm_rim_window_init_direct + mnm_rim_maintain_window without
     *    PE32 0x4f83f0..0x4fc930 traversal or wp_visited_bits. */
    {
        const unsigned mapW = 16u, mapH = 16u, mapL = 3u;
        const unsigned totalCells = mapW * mapH * mapL;
        std::vector<unsigned char> cells(totalCells * 12u, 0u);
        for (unsigned i = 0; i < totalCells; ++i) {
            unsigned char* c = cells.data() + i * 12u;
            c[0] = 1u; c[1] = 0u;           /* def 1 (open water) */
            c[2] = 0xffu; c[3] = 0xffu;     /* effHead = none */
            c[4] = 0xffu; c[5] = 0xffu;     /* actorId = none */
            c[6] = 0xffu; c[7] = 0xffu;     /* artHead = none */
        }

        /* Terrain catalog: def 1 open (0xa8=0), def 2 blocks water (0xa8=0x20) */
        std::vector<unsigned char> catalog(4u * 356u, 0u);
        catalog[2u * 356u + 0xa8u] = 0x20u;
        /* Mark one cell on waterLayer=1 as water-blocking (def 2) and one gated (flags10=0x4000) */
        const unsigned blockIdx = (1u * mapH + 8u) * mapW + 8u;
        cells[blockIdx * 12u + 0u] = 2u;
        const unsigned gatedIdx = (1u * mapH + 8u) * mapW + 9u;
        cells[gatedIdx * 12u + 11u] = 0x40u; /* flags10 |= 0x4000 */

        /* Actor 0 at (7, 7, 1): behavior=1, unsighted, missing bit-0, jitter-enabled */
        std::vector<unsigned char> actors(2u * 0xe4bu, 0u);
        auto w32 = [](unsigned char* base, unsigned off, uint32_t v) {
            base[off + 0] = static_cast<unsigned char>(v & 0xffu);
            base[off + 1] = static_cast<unsigned char>((v >> 8) & 0xffu);
            base[off + 2] = static_cast<unsigned char>((v >> 16) & 0xffu);
            base[off + 3] = static_cast<unsigned char>((v >> 24) & 0xffu);
        };
        auto w16 = [](unsigned char* base, unsigned off, uint16_t v) {
            base[off + 0] = static_cast<unsigned char>(v & 0xffu);
            base[off + 1] = static_cast<unsigned char>((v >> 8) & 0xffu);
        };
        unsigned char* a0 = actors.data();
        w32(a0, 4u, 1u);       /* active */
        w32(a0, 8u, 7u);       /* ax0 */
        w32(a0, 12u, 7u);      /* ay0 */
        w32(a0, 16u, 1u);      /* az0 */
        w32(a0, 0x5ecu, 1u);   /* behavior = 1 -> repairs bit 0 */
        w32(a0, 0x798u, 1u);   /* particle jitter enabled */
        w32(a0, 0xa0u, 0u);    /* != 1 */
        w32(a0, 0x7cdu, 0u);   /* != 3 */

        /* Effect 0 (stale, inactive) chained to Effect 1 (active, triggers cut) on cell (7,7,1) */
        std::vector<unsigned char> effects(2u * 0x22eu, 0u);
        unsigned char* e0 = effects.data();
        w32(e0, 4u, 0u);       /* inactive -> stale unlink */
        w16(e0, 0x1a0u, 1u);   /* next = 1 */
        unsigned char* e1 = effects.data() + 0x22eu;
        w32(e1, 4u, 1u);       /* active */
        w32(e1, 8u, 7u);
        w32(e1, 12u, 7u);
        w32(e1, 16u, 1u);
        w16(e1, 0x1a0u, 0xffffu);

        const unsigned entIdx = (1u * mapH + 7u) * mapW + 7u;
        w16(cells.data() + entIdx * 12u, 2u, 0u); /* effHead = 0 */
        w16(cells.data() + entIdx * 12u, 4u, 0u); /* actorId = 0 */

        struct DirectCtx {
            int unlinks = 0, cuts = 0, sights = 0, rngs = 0;
            unsigned char* effects = nullptr;
        } dctx;
        dctx.effects = effects.data();

        MnmDirectMaintCallbacks dcb{};
        dcb.ctx = &dctx;
        dcb.unlinkEffect = [](void* c, unsigned char* ep, unsigned char* cell) {
            auto* d = static_cast<DirectCtx*>(c);
            d->unlinks++;
            cell[2] = ep[0x1a0];
            cell[3] = ep[0x1a1];
        };
        dcb.cutEffect = [](void* c, unsigned char*, unsigned char*) -> int {
            auto* d = static_cast<DirectCtx*>(c);
            d->cuts++;
            return 1;
        };
        dcb.isLocalActor = [](void*, unsigned char*) -> int { return 1; };
        dcb.findCommander = [](void*, unsigned) -> unsigned { return 0x720000u; };
        dcb.propagateSight = [](void* c, unsigned char* a, unsigned flag, unsigned lp, unsigned) {
            auto* d = static_cast<DirectCtx*>(c);
            d->sights++;
            const unsigned off = 0x24u + lp * 4u;
            a[off + 0] = static_cast<unsigned char>(flag & 0xffu);
            a[off + 1] = static_cast<unsigned char>((flag >> 8) & 0xffu);
            a[off + 2] = static_cast<unsigned char>((flag >> 16) & 0xffu);
            a[off + 3] = static_cast<unsigned char>((flag >> 24) & 0xffu);
        };
        dcb.drawParticleRng = [](void* c) {
            static_cast<DirectCtx*>(c)->rngs++;
        };

        /* Direct window must activate even when native <= PE32 (800x480). */
        MnmRimCamera cam{};
        cam.width = mapW; cam.height = mapH; cam.layers = mapL;
        cam.view = 0u; cam.cutLevel = mapL; cam.mode = 1u;
        cam.column = 7; cam.row = 7;
        cam.nativeWidth = 800u; cam.nativeHeight = 480u;
        cam.pe32Width = 800u; cam.pe32Height = 480u;

        MnmRimWindow rimOnly{}, directWin{};
        assert(!mnm_rim_window_init(&cam, &rimOnly));
        assert(mnm_rim_window_init_direct(&cam, &directWin) && directWin.active);

        /* Run 1: Host-provided water count (catalog == nullptr, visitedBits == nullptr). */
        MnmDirectMaintParams dp{};
        dp.cells = cells.data();
        dp.totalCells = totalCells;
        dp.catalog = nullptr;
        dp.definitions = 0u;
        dp.waterEnabled = 1u;
        dp.waterLayer = 1u;
        dp.useHostWaterCount = 1;
        dp.hostNonWaterCount = 42u;
        dp.concealMode = 0u;
        dp.concealPlayer = 0u;
        dp.localPlayer = 0u;
        dp.actorBase = actors.data();
        dp.actorCap = 2u;
        dp.effectBase = effects.data();
        dp.effectCap = 2u;
        dp.visitedBits = nullptr;
        dp.runJitterRng = 1;

        MnmDirectMaintStats st{};
        assert(mnm_rim_maintain_window(&directWin, &dp, &dcb, &st));
        assert(st.cellsVisited > 0u);
        assert(st.entityCells == 1u);
        assert(st.effectsUnlinked == 1u && dctx.unlinks == 1);
        assert(st.effectsCut == 1u && dctx.cuts == 1);
        assert(st.occupancyRepaired == 1u && (cells[entIdx * 12u + 10u] & 1u) == 1u);
        assert(st.sightDiscoveries == 1u && dctx.sights == 1);
        assert(st.jitterRngDraws == 1u && dctx.rngs == 1);
        assert(st.nonWaterCount == 42u);
        /* Stale effect 0 was unlinked so head now points to effect 1. */
        assert(mnm_rim_r16(cells.data() + entIdx * 12u + 2u) == 1u);

        /* Run 2: Fallback water count on waterLayer=1 excludes blockIdx (def 2) and gatedIdx. */
        dp.useHostWaterCount = 0;
        dp.catalog = catalog.data();
        dp.definitions = 4u;
        MnmDirectMaintStats st2{};
        assert(mnm_rim_maintain_window(&directWin, &dp, &dcb, &st2));
        /* Every visible cell on layer 1 except blockIdx & gatedIdx is open water. */
        assert(st2.nonWaterCount > 0u && st2.nonWaterCount < mapW * mapH);
        assert(st2.effectsUnlinked == 0u && st2.effectsCut == 1u);
        assert(st2.occupancyRepaired == 0u && st2.sightDiscoveries == 0u);
        assert(st2.jitterRngDraws == 1u);

        /* Run 3: Water disabled yields nonWaterCount == 0 even with host count set. */
        dp.useHostWaterCount = 1;
        dp.waterEnabled = 0u;
        MnmDirectMaintStats st3{};
        assert(mnm_rim_maintain_window(&directWin, &dp, &dcb, &st3));
        assert(st3.nonWaterCount == 0u);
    }
    return 0;
}
