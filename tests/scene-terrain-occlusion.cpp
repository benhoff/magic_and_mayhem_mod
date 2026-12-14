// Native controls for SM10 native-owned terrain flags, reverse visibility and occlusion.
#include "../reconstruction/rendering/scene_terrain_occlusion.h"
#ifdef NDEBUG
#error These controls require assertions
#endif
#include <cassert>
#include <cstring>
#include <vector>

namespace {
using U = MnmDrawU32;
using B = MnmDrawU8;

struct Mem {
    std::vector<B> bytes = std::vector<B>(0x7a0000);
    void w8(U p, U v) { bytes.at(p) = static_cast<B>(v); }
    void w16(U p, U v) { w8(p, v); w8(p + 1, v >> 8); }
    void w32(U p, U v) { w16(p, v); w16(p + 2, v >> 16); }
    U r16(U p) const { return bytes.at(p) | (U(bytes.at(p + 1)) << 8); }
    MnmCreatureDrawMemory readOnly() {
        return {this,
            [](void* ctx, U p, void* out, U n) {
                const auto& b = static_cast<Mem*>(ctx)->bytes;
                if (p > b.size() || n > b.size() - p) return 0;
                std::memcpy(out, b.data() + p, n);
                return 1;
            },
            [](void*, U, const void*, U) { return 0; }};
    }
};

void buildSprite(Mem& mem, U spr, U covWord, U stampWord) {
    mem.w32(spr + 0, 128);  // size
    mem.w32(spr + 12, 0);   // ox
    mem.w32(spr + 16, 0);   // oy
    mem.w32(spr + 32, 48);  // stamp offset
    mem.w32(spr + 36, 72);  // coverage offset
    mem.w8(spr + 48 + 1, 2); // height = 2 rows
    mem.w8(spr + 48 + 2, 0); // dx
    mem.w8(spr + 48 + 3, 0); // dy
    mem.w32(spr + 48 + 4, stampWord);
    mem.w32(spr + 48 + 8, stampWord);
    mem.w32(spr + 72 + 0, covWord);
    mem.w32(spr + 72 + 4, covWord);
}

void testCacheAndAbsentLayers() {
    Mem mem;
    const U cat = 0x10000, bag = 0x20000, hdr = 0x20100, tbl = 0x20200, sprBase = 0x21000;
    const U cell0 = 0x30000, cell1 = cell0 + 12;
    mem.w32(bag + 0, hdr); mem.w32(bag + 8, tbl); mem.w32(bag + 12, sprBase);
    mem.w32(hdr + 12, 10);
    for (U f = 0; f < 10; ++f) {
        mem.w32(tbl + f * 4, f * 0x80);
        buildSprite(mem, sprBase + f * 0x80, 0xffff0000u, 0xffff0000u);
    }
    // Def 1: body=1, first=0, second=0 (both absent)
    mem.w32(cat + 1 * 356 + 0x84, 1);
    // Def 2: body=2, first=3, second=0 (only second absent)
    mem.w32(cat + 2 * 356 + 0x84, 2);
    mem.w32(cat + 2 * 356 + 0xd0, 3);
    // Cell 0 & Cell 1 with gameplay bits (+8&0x80 empty, +10&0x01 occupied).
    mem.w16(cell0 + 0, 1); mem.w16(cell0 + 4, 0xffff); mem.w16(cell0 + 6, 0xffff);
    mem.w16(cell0 + 8, 0x0080); mem.w16(cell0 + 10, 0x0001);
    mem.w16(cell1 + 0, 2); mem.w16(cell1 + 4, 0xffff); mem.w16(cell1 + 6, 0xffff);
    mem.w16(cell1 + 8, 0x0080); mem.w16(cell1 + 10, 0x0001);

    B flags[8] = {};
    B mask[MNM_TERRAIN_OCC_MASK_BYTES] = {};
    MnmTerrainOcclusionState st{};
    assert(mnm_terrain_occ_init(&st, flags, 8, mask, sizeof(mask)));
    assert(mnm_terrain_occ_begin_frame(&st, 0, 0, 4, 0, 1));
    assert(st.forceVisible == 1 && st.visibilityComplete == 0);

    MnmTerrainQueueRow rows[4];
    U count = 0; int admitted = 0;
    assert(mnm_terrain_occ_visit_cell(mem.readOnly(), &st, cell0, 0, 0, 0, 0, 0, 4, 0, 1,
        cat, bag, 100, 100, 0, 0, 0, 1, 0, 0, 0, 0, rows, &count, &admitted));
    assert(count == 1 && admitted == 1);
    assert(flags[0] == (MNM_TERRAIN_OCC_FIRST | MNM_TERRAIN_OCC_SECOND));
    // PE32 cell+8/+10 untouched!
    assert(mem.r16(cell0 + 8) == 0x0080 && mem.r16(cell0 + 10) == 0x0001);

    assert(mnm_terrain_occ_visit_cell(mem.readOnly(), &st, cell1, 1, 1, 0, 0, 0, 4, 0, 1,
        cat, bag, 120, 100, 0, 0, 0, 1, 0, 0, 0, 0, rows, &count, &admitted));
    assert(count == 2 && flags[1] == MNM_TERRAIN_OCC_SECOND);
    assert(mem.r16(cell1 + 8) == 0x0080 && mem.r16(cell1 + 10) == 0x0001);

    // End frame commits cache; identical next frame sets forceVisible = 0.
    assert(mnm_terrain_occ_end_frame(&st, 0, 0, 4, 0, 1, 1));
    assert(mnm_terrain_occ_begin_frame(&st, 0, 0, 4, 0, 1));
    assert(st.forceVisible == 0);
    // Changing any of the 5 cached fields or setting mapDirty forces visible = 1.
    assert(mnm_terrain_occ_begin_frame(&st, 1, 0, 4, 0, 1) && st.forceVisible == 1);
    mnm_terrain_occ_mark_dirty(&st);
    assert(mnm_terrain_occ_begin_frame(&st, 0, 0, 4, 0, 1) && st.forceVisible == 1);
}

void testSweepExclusionCapacityAndTall() {
    Mem mem;
    const U cat = 0x10000, bag = 0x20000, hdr = 0x20100, tbl = 0x20200, sprBase = 0x21000;
    const U cell0 = 0x30000, cell1 = cell0 + 12;
    mem.w32(bag + 0, hdr); mem.w32(bag + 8, tbl); mem.w32(bag + 12, sprBase);
    mem.w32(hdr + 12, 10);
    for (U f = 0; f < 10; ++f) {
        mem.w32(tbl + f * 4, f * 0x80);
        buildSprite(mem, sprBase + f * 0x80, 0xffff0000u, 0xffff0000u);
    }
    mem.w32(cat + 1 * 356 + 0x84, 1);
    mem.w32(cat + 1 * 356 + 0xd0, 2);
    mem.w32(cat + 1 * 356 + 0xe0, 3);
    mem.w16(cell0 + 0, 1);
    mem.w16(cell1 + 0, 1);

    B flags[4] = {};
    B mask[MNM_TERRAIN_OCC_MASK_BYTES] = {};
    MnmTerrainOcclusionState st{};
    assert(mnm_terrain_occ_init(&st, flags, 4, mask, sizeof(mask)));

    // 4 sorted rows at same screen XY (200, 150):
    // row 0: back cell0 body (MUST be excluded by 005015f0!)
    // row 1: back cell1 body (culled -> sets BODY on cell1)
    // row 2: back cell1 first (culled -> sets FIRST on cell1)
    // row 3: front opaque kind=33 (stamps mask, not covered itself)
    MnmTerrainQueueRow q[4] = {
        {10, sprBase + 1 * 0x80, 200, 150, 0, 0, 33, 0, cell0},
        {20, sprBase + 1 * 0x80, 200, 150, 0, 0, 33, 1, cell1},
        {20, sprBase + 2 * 0x80, 200, 150, 0, 0, 33, 1, cell1},
        {50, sprBase + 1 * 0x80, 200, 150, 0, 0, 33, 0xffffffffu, 0},
    };
    U swept = 0, culled = 0;
    // Exact capacity match (count == capacity == 4) leaves visibilityComplete == 0!
    assert(mnm_terrain_occ_sweep(mem.readOnly(), &st, q, 4, 4, 0, 1, cat, bag, 1, &swept, &culled));
    assert(swept == 1 && culled == 2 && st.visibilityComplete == 0);
    assert(q[0].kind == 33u && flags[0] == 0u); // row 0 excluded!
    assert(q[1].kind == 0xfffffffeu && q[2].kind == 0xfffffffeu);
    assert(flags[1] == (MNM_TERRAIN_OCC_BODY | MNM_TERRAIN_OCC_FIRST));

    // Translucent front row (kind=31) does NOT stamp mask, so row 2 (first) is
    // uncovered and clears FIRST, while opaque row 2 still stamps and covers row 1!
    q[1].kind = 33u; q[2].kind = 33u; q[3].kind = 31u;
    assert(mnm_terrain_occ_sweep(mem.readOnly(), &st, q, 4, 8, 0, 1, cat, bag, 1, &swept, &culled));
    assert(swept == 1 && culled == 1 && st.visibilityComplete == 1);
    assert(q[2].kind == 33u && q[1].kind == 0xfffffffeu);
    assert(flags[1] == MNM_TERRAIN_OCC_BODY);
    // Mark dirty and make row 2 translucent too -> both rows un-occlude (flags[1] == 0).
    mnm_terrain_occ_mark_dirty(&st);
    q[1].kind = 33u; q[2].kind = 31u; q[3].kind = 31u;
    assert(mnm_terrain_occ_sweep(mem.readOnly(), &st, q, 4, 8, 0, 1, cat, bag, 1, &swept, &culled));
    assert(swept == 1 && culled == 0 && st.visibilityComplete == 1);
    assert(flags[1] == 0u);
    // Subsequent sweep skipped when visibilityComplete == 1 && !mapDirty.
    st.mapDirty = 0u;
    assert(mnm_terrain_occ_sweep(mem.readOnly(), &st, q, 4, 8, 0, 1, cat, bag, 1, &swept, &culled));
    assert(swept == 0);
}
} // namespace

int main() {
    testCacheAndAbsentLayers();
    testSweepExclusionCapacityAndTall();
    return 0;
}
