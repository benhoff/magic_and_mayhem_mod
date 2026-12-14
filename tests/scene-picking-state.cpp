#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "reconstruction/rendering/scene_picking_state.h"

namespace {

struct FlatMem {
    uint32_t base = 0x100000u;
    std::vector<uint8_t> data;

    explicit FlatMem(size_t size = 0x40000u) : data(size, 0u) {}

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

    void writeBytes(uint32_t addr, const uint8_t* src, size_t n) {
        if (!inRange(addr, static_cast<uint32_t>(n))) return;
        std::memcpy(&data[addr - base], src, n);
    }

    MnmCreatureDrawMemory view() const {
        MnmCreatureDrawMemory m{};
        m.context = const_cast<FlatMem*>(this);
        m.read = [](void* ctx, MnmDrawU32 addr, void* dst, MnmDrawU32 size) -> int {
            const auto* self = static_cast<const FlatMem*>(ctx);
            if (!self->inRange(addr, size)) return 0;
            std::memcpy(dst, &self->data[addr - self->base], size);
            return 1;
        };
        return m;
    }

    MnmPickWriteMemory writer() {
        MnmPickWriteMemory w{};
        w.context = this;
        w.write = [](void* ctx, MnmDrawU32 addr, const void* src, MnmDrawU32 size) -> int {
            auto* self = static_cast<FlatMem*>(ctx);
            if (!self->inRange(addr, size)) return 0;
            std::memcpy(&self->data[addr - self->base], src, size);
            return 1;
        };
        return w;
    }
};

// Build a valid RLE sprite at `addr` with width w, height h, origin (ox, oy),
// and identical row runs `runs` for every row.
void writeRleSprite(FlatMem& mem, uint32_t addr, int w, int h, int ox, int oy,
                    const std::vector<uint8_t>& runs) {
    mem.write32(addr + 4u, static_cast<uint32_t>(w));
    mem.write32(addr + 8u, static_cast<uint32_t>(h));
    mem.write32(addr + 12u, static_cast<uint32_t>(ox));
    mem.write32(addr + 16u, static_cast<uint32_t>(oy));
    const uint32_t rowDataOff = 0x28u + static_cast<uint32_t>(h) * 8u;
    for (int y = 0; y < h; ++y) {
        mem.write32(addr + 0x28u + static_cast<uint32_t>(y) * 8u, rowDataOff);
    }
    mem.writeBytes(addr + rowDataOff, runs.data(), runs.size());
}

int gFailures = 0;
#define CHECK(cond, msg)                                                 \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, (msg)); \
            ++gFailures;                                                 \
        }                                                                \
    } while (0)

void testRlePointAndRect() {
    FlatMem mem;
    // Sprite 16x10, origin (4, 3): runs = [3 transparent, 4 opaque, 2 transparent, 7 opaque]
    // At sx=100, sy=50 -> left=96, top=47, localX in [0..15]:
    //   0..2 transparent (miss), 3..6 opaque (hit), 7..8 transparent (miss), 9..15 opaque (hit).
    const uint32_t spr = 0x101000u;
    writeRleSprite(mem, spr, 16, 10, 4, 3, {3, 4, 2, 7});
    const auto view = mem.view();

    int hit = -1;
    CHECK(mnm_pick_sprite_point(view, spr, 100, 50, 95, 47, &hit) && hit == 0, "left-1 miss");
    CHECK(mnm_pick_sprite_point(view, spr, 100, 50, 96, 47, &hit) && hit == 0, "localX=0 transparent");
    CHECK(mnm_pick_sprite_point(view, spr, 100, 50, 98, 47, &hit) && hit == 0, "localX=2 transparent");
    CHECK(mnm_pick_sprite_point(view, spr, 100, 50, 99, 47, &hit) && hit == 1, "localX=3 opaque");
    CHECK(mnm_pick_sprite_point(view, spr, 100, 50, 102, 56, &hit) && hit == 1, "localX=6 bottom row opaque");
    CHECK(mnm_pick_sprite_point(view, spr, 100, 50, 103, 50, &hit) && hit == 0, "localX=7 hole transparent");
    CHECK(mnm_pick_sprite_point(view, spr, 100, 50, 104, 50, &hit) && hit == 0, "localX=8 hole transparent");
    CHECK(mnm_pick_sprite_point(view, spr, 100, 50, 105, 50, &hit) && hit == 1, "localX=9 second opaque");
    CHECK(mnm_pick_sprite_point(view, spr, 100, 50, 111, 56, &hit) && hit == 1, "localX=15 opaque");
    CHECK(mnm_pick_sprite_point(view, spr, 100, 50, 112, 56, &hit) && hit == 0, "right edge miss");
    CHECK(mnm_pick_sprite_point(view, spr, 100, 50, 99, 57, &hit) && hit == 0, "bottom edge miss");

    // 0x57ddb0 rect bounds: x0=96, y0=47, x1=112, y1=57
    // x0 < right && x1 >= left && y0 < bottom && y1 >= top
    CHECK(mnm_pick_sprite_rect(view, spr, 100, 50, 112, 57, 120, 65, &hit) && hit == 1,
          "x1==left and y1==top hits (>=)");
    CHECK(mnm_pick_sprite_rect(view, spr, 100, 50, 113, 57, 120, 65, &hit) && hit == 0,
          "x1<left misses");
    CHECK(mnm_pick_sprite_rect(view, spr, 100, 50, 80, 40, 96, 55, &hit) && hit == 0,
          "x0==right misses (<)");
    CHECK(mnm_pick_sprite_rect(view, spr, 100, 50, 80, 40, 97, 47, &hit) && hit == 0,
          "y0==bottom misses (<)");
    CHECK(mnm_pick_sprite_rect(view, spr, 100, 50, 80, 40, 97, 48, &hit) && hit == 1,
          "x0<right and y0<bottom hits");
}

void testGroundLastHitWinsAndDepthGate() {
    FlatMem mem;
    const uint32_t holeSpr = 0x102000u;
    const uint32_t solidSpr = 0x102400u;
    writeRleSprite(mem, holeSpr, 20, 20, 0, 0, {10, 10});   // x in [0..9] miss, [10..19] hit
    writeRleSprite(mem, solidSpr, 20, 20, 0, 0, {0, 20});   // all opaque
    const auto view = mem.view();

    MnmScenePickState st{};
    CHECK(mnm_pick_begin(&st, 8, 105, 105, 24, 1u, 0, 0, 0, 0), "begin");
    CHECK(st.depthFloor == -512 && st.groundDepth == -512, "depth floor -(width<<6)");

    int hit = 0;
    // First cell hits via firstSprite (body has transparent hole at x=105), depth=300
    CHECK(mnm_pick_test_terrain(view, &st, 2, 3, 0, 100, 100, 300, holeSpr, solidSpr, 0u, &hit) && hit == 1,
          "firstSprite fallback hit");
    CHECK(st.groundX == 2 && st.groundY == 3 && st.groundZ == 0 && st.groundDepth == 300,
          "first ground hit updates xyz and depth");

    // Second cell hits at LOWER depth=200: xyz MUST still overwrite (last hit wins), depth MUST stay 300!
    CHECK(mnm_pick_test_terrain(view, &st, 4, 5, 1, 100, 100, 200, solidSpr, 0u, 0u, &hit) && hit == 1,
          "second lower-depth terrain hit");
    CHECK(st.groundX == 4 && st.groundY == 5 && st.groundZ == 1, "last hit wins xyz");
    CHECK(st.groundDepth == 300, "groundDepth keeps higher depth");
}

void testArtifactProximityGroundDepthAndTieBreak() {
    FlatMem mem;
    const uint32_t spr = 0x103000u;
    // w=20, h=20, ox=0, oy=0 -> center = (sx + 10, sy + 5)
    writeRleSprite(mem, spr, 20, 20, 0, 0, {0, 20});
    const auto view = mem.view();

    // Boundary check: distance 29 hits (<30), distance 30 misses (not <30)
    MnmScenePickState st{};
    int hit = 0;
    CHECK(mnm_pick_begin(&st, 4, 139, 105, 24, 1u, 0, 0, 0, 0), "begin dist=29");
    CHECK(mnm_pick_test_artifact(view, &st, 0x200100u, spr, 100, 100, 150, 1, &hit) && hit == 1,
          "artifact dist=29 hits");
    CHECK(st.pickedArtifact == 0x200100u && st.artifactDepth == 150, "artifact updates depth");

    CHECK(mnm_pick_begin(&st, 4, 140, 105, 24, 1u, 0, 0, 0, 0), "begin dist=30");
    CHECK(mnm_pick_test_artifact(view, &st, 0x200100u, spr, 100, 100, 150, 1, &hit) && hit == 0,
          "artifact dist=30 misses");

    // Tie-break check: actorDepth == artifactDepth > groundDepth -> hoverKind falls back to GROUND (1)
    CHECK(mnm_pick_begin(&st, 4, 110, 105, 24, 1u, 0, 0, 0, 0), "begin tie");
    CHECK(mnm_pick_test_terrain(view, &st, 1, 1, 0, 100, 100, 100, spr, 0u, 0u, &hit) && hit == 1, "ground");
    CHECK(mnm_pick_test_artifact(view, &st, 0x200100u, spr, 100, 100, 250, 1, &hit) && hit == 1, "artifact 250");
    int picked = 0, boxSel = 0;
    CHECK(mnm_pick_test_actor(view, &st, 0x200200u, spr, 100, 100, 250, 1, &picked, &boxSel) && picked == 1, "actor 250");
    CHECK(mnm_pick_resolve_hover(&st, 0, 1), "resolve tie");
    CHECK(st.hoverKind == MNM_PICK_HOVER_GROUND, "equal actorDepth==artifactDepth falls back to ground");
    CHECK(st.actorHoverShadeDelta == 0 && st.actorHoverPalette == 0u, "no hover highlight on tie fallback");

    // Creature strictly ahead -> hoverKind=2, enemy highlight palette=2, shade=+32
    CHECK(mnm_pick_test_actor(view, &st, 0x200200u, spr, 100, 100, 260, 1, &picked, &boxSel) && picked == 1, "actor 260");
    CHECK(mnm_pick_resolve_hover(&st, 0, 1), "resolve enemy actor");
    CHECK(st.hoverKind == MNM_PICK_HOVER_CREATURE, "creature wins");
    CHECK(st.actorHoverShadeDelta == 32 && st.actorHoverPalette == 2u, "enemy hover highlight");

    // Friendly actor -> palette=0, shade=+32
    CHECK(mnm_pick_resolve_hover(&st, 1, 1), "resolve friendly actor");
    CHECK(st.actorHoverShadeDelta == 32 && st.actorHoverPalette == 0u, "friendly hover highlight");

    // Artifact strictly ahead -> hoverKind=3
    CHECK(mnm_pick_test_artifact(view, &st, 0x200100u, spr, 100, 100, 270, 1, &hit) && hit == 1, "artifact 270");
    CHECK(mnm_pick_resolve_hover(&st, 0, 1), "resolve artifact");
    CHECK(st.hoverKind == MNM_PICK_HOVER_ARTIFACT, "artifact wins");
}

void testCreatureExactDisablesProxRaiseDeadAndBoxSelect() {
    FlatMem mem;
    const uint32_t spr = 0x104000u;
    writeRleSprite(mem, spr, 20, 20, 0, 0, {0, 20}); // center (sx+10, sy+5)
    const uint32_t playerTable = 0x108000u;
    const uint32_t poolBasePtr = 0x109000u;
    const uint32_t poolCountPtr = 0x109004u;
    const uint32_t poolBase = 0x110000u;
    const uint32_t wizardAddr = poolBase; // slot 0
    const uint32_t deadAddr = poolBase + MNM_PICK_ACTOR_STRIDE; // slot 1

    mem.write32(poolBasePtr, poolBase);
    mem.write32(poolCountPtr, 4u);
    mem.write32(playerTable + 0u, 1u); // player 0 active
    mem.write32(playerTable + 0x0cu, 0u); // wizard slot 0
    mem.write32(deadAddr + 0xe4u, 0u); // dead
    mem.write32(wizardAddr + 0x5e8u, 2u); // selected spell slot 2
    mem.write32(wizardAddr + 0x570u + 2u * 4u, 17u); // not Raise Dead

    const auto view = mem.view();
    int eligible = -1;
    CHECK(mnm_pick_actor_eligible(view, deadAddr, 0, playerTable, poolBasePtr, poolCountPtr, &eligible) && eligible == 0,
          "dead actor ineligible without Raise Dead");

    mem.write32(wizardAddr + 0x570u + 2u * 4u, MNM_PICK_SPELL_RAISE_DEAD);
    CHECK(mnm_pick_actor_eligible(view, deadAddr, 0, playerTable, poolBasePtr, poolCountPtr, &eligible) && eligible == 1,
          "dead actor eligible with Raise Dead (spell 52)");

    // Exact hit disables proximity so a closer non-exact actor later cannot overwrite it
    MnmScenePickState st{};
    int picked = 0, boxSel = 0;
    CHECK(mnm_pick_begin(&st, 4, 105, 105, 30, 1u, 0, 0, 0, 0), "begin exact vs prox");
    CHECK(mnm_pick_test_actor(view, &st, 0x200001u, spr, 100, 100, 150, 1, &picked, &boxSel) && picked == 1,
          "exact actor hit");
    CHECK(st.proxActive == 0, "exact hit disables proximity");
    // Off-pixel actor very close (center at 105, 105? No, put at 112, 105 so mouse 105,105 misses sprite but dist=17<30)
    CHECK(mnm_pick_test_actor(view, &st, 0x200002u, spr, 112, 100, 200, 1, &picked, &boxSel) && picked == 0,
          "proximity disabled after exact hit");
    CHECK(st.pickedActor == 0x200001u, "exact actor preserved");

    // Proximity picks closer of two off-pixel actors
    CHECK(mnm_pick_begin(&st, 4, 100, 100, 30, 1u, 0, 0, 0, 0), "begin prox race");
    CHECK(mnm_pick_test_actor(view, &st, 0x200010u, spr, 110, 100, 150, 1, &picked, &boxSel) && picked == 1,
          "far prox actor picked (dx=20,dy=5)");
    CHECK(mnm_pick_test_actor(view, &st, 0x200020u, spr, 102, 100, 140, 1, &picked, &boxSel) && picked == 1,
          "closer prox actor replaces far prox actor (dx=12,dy=5)");
    CHECK(st.pickedActor == 0x200020u && st.actorDepth == 140, "closer prox actor wins");

    // Box select marks boxSelected=1 and leaves pickedActor=0
    CHECK(mnm_pick_begin(&st, 4, 105, 105, 30, MNM_PICK_MODE_BOX_SELECT, 95, 95, 110, 110), "begin box");
    CHECK(mnm_pick_test_actor(view, &st, 0x200030u, spr, 100, 100, 150, 1, &picked, &boxSel) &&
              picked == 1 && boxSel == 1,
          "box overlap marks boxSelected");
    CHECK(st.pickedActor == 0u && st.actorDepth == st.depthFloor, "box mode does not set pickedActor");
}

void testCommitWritesOnlyInteractionGlobals() {
    FlatMem mem(0x600000u);
    mem.base = 0x600000u;
    // Plant sentinel values in queue-slot globals 0x6c3750 and 0x657d40
    mem.write32(MNM_PICK_ADDR_GROUND_SLOT, 0xdeadbeefu);
    mem.write32(MNM_PICK_ADDR_ACTOR_SLOT, 0xcafebabeu);

    MnmScenePickState st{};
    CHECK(mnm_pick_begin(&st, 4, 10, 10, 24, 1u, 0, 0, 0, 0), "begin commit");
    st.groundX = 3;
    st.groundY = 4;
    st.groundZ = 1;
    st.pickedActor = 0x00654321u;
    st.pickedArtifact = 0x00612345u;
    st.hoverKind = MNM_PICK_HOVER_CREATURE;

    CHECK(mnm_pick_commit_interaction_outputs(mem.writer(), &st), "commit");
    CHECK(mem.read32(MNM_PICK_ADDR_GROUND_X) == 3u, "groundX written");
    CHECK(mem.read32(MNM_PICK_ADDR_GROUND_Y) == 4u, "groundY written");
    CHECK(mem.read32(MNM_PICK_ADDR_GROUND_Z) == 1u, "groundZ written");
    CHECK(mem.read32(MNM_PICK_ADDR_ACTOR) == 0x00654321u, "pickedActor written");
    CHECK(mem.read32(MNM_PICK_ADDR_ARTIFACT) == 0x00612345u, "pickedArtifact written");
    CHECK(mem.read32(MNM_PICK_ADDR_HOVER_KIND) == 2u, "hoverKind written");
    CHECK(mem.read32(MNM_PICK_ADDR_GROUND_SLOT) == 0xdeadbeefu, "ground queue slot untouched");
    CHECK(mem.read32(MNM_PICK_ADDR_ACTOR_SLOT) == 0xcafebabeu, "actor queue slot untouched");
}

}  // namespace

int main() {
    testRlePointAndRect();
    testGroundLastHitWinsAndDepthGate();
    testArtifactProximityGroundDepthAndTieBreak();
    testCreatureExactDisablesProxRaiseDeadAndBoxSelect();
    testCommitWritesOnlyInteractionGlobals();
    if (gFailures != 0) {
        std::fprintf(stderr, "FAILED: %d checks\n", gFailures);
        return 1;
    }
    std::printf("PASS: scene-picking-state native controls\n");
    return 0;
}
