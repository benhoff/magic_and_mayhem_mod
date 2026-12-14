#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "reconstruction/rendering/scene_consumer_retire.h"

namespace {

struct FlatMem {
    uint32_t base = 0x5d8000u;
    std::vector<uint8_t> data;
    std::vector<uint32_t> refreshedActors;
    std::vector<uint32_t> refreshedEffects;

    explicit FlatMem(size_t size = 0x228000u) : data(size, 0u) {}

    bool inRange(uint32_t addr, uint32_t size) const {
        if (addr < base) return false;
        const uint32_t off = addr - base;
        return off <= data.size() && size <= data.size() - off;
    }

    void write32(uint32_t addr, uint32_t v) {
        if (!inRange(addr, 4u)) return;
        std::memcpy(&data[addr - base], &v, 4u);
    }

    uint32_t read32(uint32_t addr) const {
        uint32_t v = 0u;
        if (inRange(addr, 4u)) std::memcpy(&v, &data[addr - base], 4u);
        return v;
    }

    MnmCreatureDrawMemory rwMem() {
        MnmCreatureDrawMemory m{};
        m.context = this;
        m.read = [](void* ctx, MnmDrawU32 addr, void* dst, MnmDrawU32 size) -> int {
            const auto* self = static_cast<const FlatMem*>(ctx);
            if (!self->inRange(addr, size)) return 0;
            std::memcpy(dst, &self->data[addr - self->base], size);
            return 1;
        };
        m.write = [](void* ctx, MnmDrawU32 addr, const void* src, MnmDrawU32 size) -> int {
            auto* self = static_cast<FlatMem*>(ctx);
            if (!self->inRange(addr, size)) return 0;
            std::memcpy(&self->data[addr - self->base], src, size);
            return 1;
        };
        return m;
    }

    MnmConsumerServices services() {
        MnmConsumerServices s{};
        s.mem = rwMem();
        s.refreshActor = [](void* ctx, MnmDrawU32 a) -> int {
            static_cast<FlatMem*>(ctx)->refreshedActors.push_back(a);
            return 1;
        };
        s.refreshEffect = [](void* ctx, MnmDrawU32 e) -> int {
            static_cast<FlatMem*>(ctx)->refreshedEffects.push_back(e);
            return 1;
        };
        s.refreshRotHelper = nullptr;  // exercise built-in 0x556330 update
        return s;
    }
};

int gFailures = 0;
#define CHECK(cond, msg)                                                 \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, (msg)); \
            ++gFailures;                                                 \
        }                                                                \
    } while (0)

void testRowClipAndWaterSink() {
    FlatMem mem;
    const uint32_t spr = 0x700000u;
    mem.write32(spr + 8u, 40u);   // height = 40
    mem.write32(spr + 16u, 10u);  // oy = 10

    MnmSceneConsumerState st{};
    const MnmClipRect vp{10, 20, 630, 460};
    CHECK(mnm_consumer_init(&st, vp), "init viewport");

    // 1. Bottom clip narrowing: rowY=100, h=40, oy=10 -> baseY=130, delta=-5 -> clipBot=125 (<460, >20)
    int adjY = 0;
    MnmClipRect applied{};
    CHECK(mnm_consumer_eval_row_clip(mem.rwMem(), &st, spr, 100, -5, MNM_CONSUMER_NO_CLIP, 4,
                                     &adjY, &applied),
          "bottom clip eval");
    CHECK(adjY == 100, "bottom clip keeps rowY");
    CHECK(applied.left == 14 && applied.top == 20 && applied.right == 638 && applied.bottom == 125,
          "bottom clip narrowed accurately");
    CHECK(st.hasSecondPass == 1 && st.secondPassClip.top == 125 && st.secondPassClip.bottom == 460,
          "second split pass covers [125, 460]");
    CHECK(st.activeClip.bottom == 460 && st.clipNarrowedCount == 2u && st.clipRestoredCount == 1u,
          "viewport bottom clip restored after row");

    // 2. Water sink clip: rowY=200, sinkDelta=12 -> adjY = 200 - 12 + 40 = 228, clipY = 200 - 10 + 40 = 230
    CHECK(mnm_consumer_eval_row_clip(mem.rwMem(), &st, spr, 200, MNM_CONSUMER_NO_CLIP, 12, 0,
                                     &adjY, &applied),
          "water sink eval");
    CHECK(adjY == 228 && applied.bottom == 230, "water sink adjusts Y and bottom clip");
    CHECK(st.activeClip.bottom == 460 && st.waterSinkAdjustedCount == 1u, "restored after water sink");

    // 3. Invalid viewport rejected
    MnmSceneConsumerState bad{};
    CHECK(!mnm_consumer_init(&bad, MnmClipRect{100, 0, 50, 100}), "invalid viewport rejected");
}

void testKind8ClassificationAndTrails() {
    FlatMem mem;
    const uint32_t actor = 0x720000u;
    const uint32_t partRng = 0x730000u;
    const uint32_t partPure = 0x730100u;
    const uint32_t bankHdr = 0x740000u;

    mem.write32(MNM_CONSUMER_BANK_RNG_A, bankHdr);
    mem.write32(bankHdr + 0x0cu, 5u);
    mem.write32(actor + 0x24u + 0u, 30u);  // player 0 sight > 0

    mem.write32(partRng + 0u, MNM_CONSUMER_VTBL_RNG_A);
    mem.write32(partRng + 0x1cu, actor);

    mem.write32(partPure + 0u, 0x5c752cu);  // 0x54a4a0: no RNG

    MnmSceneConsumerState st{};
    CHECK(mnm_consumer_init(&st, MnmClipRect{0, 0, 640, 480}), "init");

    int needsRng = -1;
    MnmDrawU32 bank = 0u;
    CHECK(mnm_consumer_classify_kind8(mem.rwMem(), &st, partRng, 0, &needsRng, &bank), "classify rng");
    CHECK(needsRng == 1 && bank == MNM_CONSUMER_BANK_RNG_A && st.kind8RngDraws == 1u,
          "sighted 0x5c74e4 needs 1 particle RNG draw");

    // Unsighted player 1 -> 0 RNG draws
    CHECK(mnm_consumer_classify_kind8(mem.rwMem(), &st, partRng, 1, &needsRng, &bank), "classify unsighted");
    CHECK(needsRng == 0 && st.kind8RngDraws == 1u, "unsighted skips RNG");

    // Non-RNG vtable -> 0 RNG draws
    CHECK(mnm_consumer_classify_kind8(mem.rwMem(), &st, partPure, 0, &needsRng, &bank), "classify pure");
    CHECK(needsRng == 0 && st.kind8Callbacks == 3u, "pure kind8 skips RNG");

    // Trail Cohen-Sutherland clip check
    int vis = -1;
    CHECK(mnm_consumer_trail_visible(&st, -50, 100, -10, 200, &vis) && vis == 0, "left-clipped trail rejected");
    CHECK(mnm_consumer_trail_visible(&st, -50, 100, 100, 200, &vis) && vis == 1, "crossing trail accepted");
    CHECK(st.trailSegmentsClipped == 1u && st.trailSegmentsAccepted == 1u, "trail counters");
}

void testRetireMarkersRotationAndWaterAudio() {
    FlatMem mem;
    const uint32_t scene = 0x689930u;
    const uint32_t pool = 0x6def58u;
    const uint32_t effects = 0x689498u;
    const uint32_t rotHelper = 0x689b80u;
    const uint32_t queue = 0x750000u;
    const uint32_t actors = 0x720000u;
    const uint32_t effBase = 0x730000u;

    mem.write32(scene + 0x229u, queue);
    mem.write32(scene + 0x22du, queue + 3u * 36u);
    mem.write32(scene + 0x231u, 3u);
    mem.write32(scene + 0x235u, 24u);
    mem.write32(scene + 0x31u, 1u);
    mem.write32(scene + 0x221u, 1u);  // pending CW rotation
    mem.write32(scene + 0x225u, 1u);  // also pending CCW -> CW takes priority!

    mem.write32(pool + 0u, actors);
    mem.write32(pool + 0x228u, 2u);
    mem.write32(MNM_CONSUMER_ADDR_ACTOR_CAP, 2u);
    // Actor 0 active with marker count=4; Actor 1 inactive with marker count=7 (MUST stay untouched!)
    mem.write32(actors + 4u, 1u);
    mem.write32(actors + 0x6e4u, 4u);
    mem.write32(actors + MNM_CONSUMER_ACTOR_STRIDE + 4u, 0u);
    mem.write32(actors + MNM_CONSUMER_ACTOR_STRIDE + 0x6e4u, 7u);

    mem.write32(effects + 0u, effBase);
    mem.write32(MNM_CONSUMER_ADDR_EFFECT_CAP, 2u);
    mem.write32(effBase + 4u, 1u);
    mem.write32(effBase + MNM_CONSUMER_EFFECT_STRIDE + 4u, 0u);
    mem.write32(rotHelper + 0x8du, 9u);

    MnmSceneConsumerState st{};
    CHECK(mnm_consumer_init(&st, MnmClipRect{0, 0, 640, 480}), "init retire");
    CHECK(mnm_consumer_retire_and_finish(mem.services(), &st, scene, pool, effects, rotHelper,
                                         1, 1, 50),
          "retire_and_finish");

    CHECK(mem.read32(scene + 0x231u) == 0u && mem.read32(scene + 0x22du) == queue &&
              mem.read32(scene + 0x235u) == 24u,
          "queue retired cleanly preserving capacity");
    CHECK(mem.read32(actors + 0x6e4u) == 0u &&
              mem.read32(actors + MNM_CONSUMER_ACTOR_STRIDE + 0x6e4u) == 7u,
          "active marker cleared, inactive marker preserved");
    CHECK(st.rotationApplied == MNM_CONSUMER_ROT_CW && st.newView == 2u, "CW priority applied");
    CHECK(mem.read32(scene + 0x31u) == 2u && mem.read32(scene + 0x23du) == 2u &&
              mem.read32(scene + 0x35u) == 0u && mem.read32(scene + 0x99u) == 3u,
          "scene rotation fields updated");
    CHECK(mem.read32(scene + 0x221u) == 0u && mem.read32(scene + 0x225u) == 1u,
          "CW flag cleared, CCW flag preserved for next frame");
    CHECK(mem.read32(MNM_CONSUMER_ADDR_ACTOR_ROT_VIEW) == 2u &&
              mem.read32(MNM_CONSUMER_ADDR_EFFECT_ROT_VIEW) == 2u,
          "rotation view globals updated");
    CHECK(mem.refreshedActors.size() == 1u && mem.refreshedActors[0] == actors &&
              mem.refreshedEffects.size() == 1u && mem.refreshedEffects[0] == effBase,
          "only active actor and effect refreshed");
    CHECK(mem.read32(rotHelper + 0x8du) == 0u && mem.read32(rotHelper + 0xc5u) == 2u,
          "rotHelper 0x556330 updated");
    CHECK(st.hasWaterVolume == 1 && st.waterVolumeDb == -2834, "water volume count=50 -> -2834");

    // Verify water volume boundary at 99 (-1200) and 100 (-1666)
    int hv = 0, db = 0;
    CHECK(mnm_consumer_water_volume_db(99, &hv, &db) && hv == 1 && db == -1200, "water 99 -> -1200");
    CHECK(mnm_consumer_water_volume_db(100, &hv, &db) && hv == 1 && db == -1666, "water 100 -> -1666");
    CHECK(mnm_consumer_water_volume_db(0, &hv, &db) && hv == 0 && db == 0, "water 0 -> inactive");
}

}  // namespace

int main() {
    testRowClipAndWaterSink();
    testKind8ClassificationAndTrails();
    testRetireMarkersRotationAndWaterAudio();
    if (gFailures != 0) {
        std::fprintf(stderr, "FAILED: %d checks\n", gFailures);
        return 1;
    }
    std::printf("PASS: scene-consumer-retire native controls\n");
    return 0;
}
