// Native controls for SM09 native-owned visual history, attachments and target markers.
#include "../reconstruction/rendering/scene_visual_state.h"
#ifdef NDEBUG
#error These controls require assertions
#endif
#include <array>
#include <cassert>
#include <cstring>
#include <vector>

namespace {
using U = MnmDrawU32;

struct Mem {
    std::vector<unsigned char> data = std::vector<unsigned char>(0x700000);
    void w8(U p, U v) { data.at(p) = static_cast<unsigned char>(v); }
    void w32(U p, U v) {
        w8(p, v); w8(p + 1, v >> 8); w8(p + 2, v >> 16); w8(p + 3, v >> 24);
    }
    MnmCreatureDrawMemory view() {
        return {this,
            [](void* ctx, U p, void* out, U n) {
                auto& b = static_cast<Mem*>(ctx)->data;
                if (p > b.size() || n > b.size() - p) return 0;
                std::memcpy(out, b.data() + p, n);
                return 1;
            },
            [](void* ctx, U p, const void* in, U n) {
                auto& b = static_cast<Mem*>(ctx)->data;
                if (p > b.size() || n > b.size() - p) return 0;
                std::memcpy(b.data() + p, in, n);
                return 1;
            }};
    }
};

void testHistoryLifecycle() {
    MnmVisualHistorySlot slots[4];
    MnmVisualHistoryStore store{slots, 4};
    mnm_visual_history_init(&store);

    U advanced = 99;
    // Unbound slot refuses.
    assert(!mnm_visual_history_record(&store, 0, 1, 10, 91, 80, 5, 0, &advanced));
    assert(!advanced);

    // Bind generation 1, record tick 10.
    assert(mnm_visual_history_bind(&store, 0, 1));
    assert(mnm_visual_history_record(&store, 0, 1, 10, 91, 80, 5, 0, &advanced));
    assert(advanced == 1);
    assert(slots[0].entries[0].x == 91 && slots[0].entries[0].y == 80 && slots[0].entries[0].frame == 5);
    assert(slots[0].entries[1].x == 0xffffffffu);

    // Repeat presentation on the same tick does not double-rotate when allowRepeat==0.
    assert(mnm_visual_history_record(&store, 0, 1, 10, 99, 88, 6, 0, &advanced));
    assert(advanced == 0);
    assert(slots[0].entries[0].x == 91 && slots[0].entries[1].x == 0xffffffffu);

    // Next tick advances ring.
    assert(mnm_visual_history_record(&store, 0, 1, 11, 100, 82, 6, 0, &advanced));
    assert(advanced == 1);
    assert(slots[0].entries[0].x == 100 && slots[0].entries[1].x == 91 && slots[0].entries[2].x == 0xffffffffu);

    // Mismatched generation refuses without mutating state.
    assert(!mnm_visual_history_record(&store, 0, 2, 12, 120, 90, 7, 0, &advanced));
    assert(slots[0].entries[0].x == 100);

    // Afterimage extraction: haste off -> 0; suppressed -> 0; active -> 2 rows (kinds 5, 4).
    MnmAfterimageAttachment rows[3];
    U count = 99;
    assert(mnm_visual_history_afterimages(&store, 0, 1, 7, 0, 0, 0, rows, &count) && count == 0);
    assert(mnm_visual_history_afterimages(&store, 0, 1, 7, 0, 1, 1, rows, &count) && count == 0);
    assert(mnm_visual_history_afterimages(&store, 0, 1, 7, 0, 1, 0, rows, &count) && count == 2);
    assert(rows[0].x == 100 && rows[0].y == 82 && rows[0].frame == 6 && rows[0].kind == 5 && rows[0].priorityDelta == 6);
    assert(rows[1].x == 91 && rows[1].y == 80 && rows[1].frame == 5 && rows[1].kind == 4 && rows[1].priorityDelta == 7);

    // Type 13 or flag8c forces kind 3 for all afterimages.
    assert(mnm_visual_history_afterimages(&store, 0, 1, 13, 0, 1, 0, rows, &count) && count == 2);
    assert(rows[0].kind == 3 && rows[1].kind == 3);
    assert(mnm_visual_history_afterimages(&store, 0, 1, 7, 1, 1, 0, rows, &count) && count == 2);
    assert(rows[0].kind == 3 && rows[1].kind == 3);

    // Release and rebind generation 2 clears prior history cleanly.
    assert(mnm_visual_history_release(&store, 0));
    assert(!mnm_visual_history_afterimages(&store, 0, 1, 7, 0, 1, 0, rows, &count));
    assert(mnm_visual_history_bind(&store, 0, 2));
    assert(mnm_visual_history_afterimages(&store, 0, 2, 7, 0, 1, 0, rows, &count) && count == 0);
}

void testTargetMarkers() {
    Mem mem;
    const U pool = 0x10000, def = 0x20000, env = 0x30000;
    const U a0 = pool, a1 = pool + 0xe4b, a2 = pool + 2 * 0xe4b;
    mem.w32(env, pool);
    mem.w32(env + 4, 4);
    mem.w32(env + 0x228, 3);

    // Slot 0: active living target.
    mem.w32(a0 + 4, 1);
    mem.w32(a0 + 0xe4, 50);
    mem.w32(a0 + 0x174, 1);
    // Slot 1: local selected attacker targeting slot 0 via action 3.
    mem.w32(a1 + 4, 1);
    mem.w32(a1 + 0x174, 2);
    mem.w32(a1 + 0x5ec, 3);
    mem.w32(a1 + 0x68, 1);
    mem.w32(a1 + 0x64c, 0);
    // Slot 2: local selected attacker targeting inactive slot 3 (active==0, live==50) via action 11 subtype 5.
    mem.w32(a2 + 4, 1);
    mem.w32(a2 + 0x174, 2);
    mem.w32(a2 + 0x5ec, 11);
    mem.w32(a2 + 0x684, 5);
    mem.w32(a2 + 0x68, 1);
    mem.w32(a2 + 0x64c, 3);
    const U a3 = pool + 3 * 0xe4b;
    mem.w32(a3 + 4, 0);
    mem.w32(a3 + 0xe4, 50);

    U counts[4] = {};
    MnmTargetMarkerStore store{counts, 4, 0};
    assert(mnm_target_markers_prepare_pool(mem.view(), env, 2, 0, &store));
    assert(counts[0] == 1 && counts[1] == 0 && counts[2] == 0 && counts[3] == 1);
    assert(store.inactiveHits == 1);

    // Foreign-owner attacker is skipped when allOwners6e1f0c == 0, included when == 1.
    mem.w32(a1 + 0x174, 3);
    assert(mnm_target_markers_prepare_pool(mem.view(), env, 2, 0, &store));
    assert(counts[0] == 0 && counts[3] == 1);
    assert(mnm_target_markers_prepare_pool(mem.view(), env, 2, 1, &store));
    assert(counts[0] == 1 && counts[3] == 1);
    mem.w32(a1 + 0x174, 2);

    // Verify PE32 +0x6e4 was never written.
    for (U i = 0; i < 4; ++i) {
        U v = 99;
        assert(mnm_draw_read32(mem.view(), pool + i * 0xe4b, 0x6e4, &v) && v == 0);
    }

    // Type 18 + +108 suppression vs flag723 + def+34.
    mem.w32(a1 + 0x5ec, 1);
    mem.w8(a1 + 0x723, 1);
    mem.w32(a1 + 0xa8, 18);
    mem.w32(a1 + 0x108, 1);
    mem.w32(a1 + 0xac, def);
    mem.w32(def + 0x34, 1);
    assert(mnm_target_markers_prepare_pool(mem.view(), env, 2, 0, &store));
    assert(counts[0] == 0); // suppressed by type 18 && +108
    mem.w32(a1 + 0x108, 0);
    assert(mnm_target_markers_prepare_pool(mem.view(), env, 2, 0, &store));
    assert(counts[0] == 1); // enabled by flag723 && def+34

    // Out-of-range target index refuses cleanly.
    mem.w32(a1 + 0x64c, 99);
    assert(!mnm_target_markers_prepare_pool(mem.view(), env, 2, 0, &store));

    assert(mnm_target_markers_finish(&store));
    assert(counts[0] == 0 && counts[3] == 0 && store.inactiveHits == 0);
}

void testCornersAndAttachments() {
    Mem mem;
    const U typeBase = 0x40000;
    // Populate distinct values in the three corner tables (+78, +98, +b8).
    for (U k = 0; k < 4; ++k) {
        mem.w32(typeBase + 0x78 + k * 8, 10 + k);
        mem.w32(typeBase + 0x7c + k * 8, 20 + k);
        mem.w32(typeBase + 0x98 + k * 8, 30 + k);
        mem.w32(typeBase + 0x9c + k * 8, 40 + k);
        mem.w32(typeBase + 0xb8 + k * 8, 50 + k);
        mem.w32(typeBase + 0xbc + k * 8, 60 + k);
    }
    // Exact 0x5e4dec table from No-CD 40209ca7.
    const U expected[8][4] = {
        {1,1,1,1}, {0,2,0,2}, {1,1,1,1}, {2,0,2,0},
        {1,1,1,1}, {0,2,0,2}, {1,1,1,1}, {2,0,2,0},
    };
    for (U dir = 0; dir < 8; ++dir) {
        for (U view = 0; view < 4; ++view) {
            for (U k = 0; k < 4; ++k) {
                int cx = -1, cy = -1;
                assert(mnm_corner_offset(mem.view(), typeBase, view, dir, k, &cx, &cy));
                const U tab = expected[dir][view];
                const int wantX = tab == 0 ? 10 + (int)k : (tab == 1 ? 50 + (int)k : 30 + (int)k);
                const int wantY = tab == 0 ? 20 + (int)k : (tab == 1 ? 60 + (int)k : 40 + (int)k);
                assert(cx == wantX && cy == wantY);
            }
        }
    }
    int dummyX = 0, dummyY = 0;
    assert(!mnm_corner_offset(mem.view(), typeBase, 4, 0, 0, &dummyX, &dummyY));
    assert(!mnm_corner_offset(mem.view(), typeBase, 0, 8, 0, &dummyX, &dummyY));
    assert(!mnm_corner_offset(mem.view(), typeBase, 0, 0, 4, &dummyX, &dummyY));

    // Attachment points 1 & 2 for 2x2 creature across all 4 art views.
    const U actor = 0x50000, desc = 0x52000, def = 0x53000;
    mem.w32(actor + 0xb4, desc);
    mem.w32(actor + 0xac, def);
    mem.w32(def + 8, 2);
    mem.w32(desc + 0x1c, 7);  mem.w32(desc + 0x20, static_cast<U>(-5));
    mem.w32(desc + 0x24, 13); mem.w32(desc + 0x28, static_cast<U>(-9));
    const int dx[4] = {0, 32, 0, -32}, dy[4] = {0, -16, -32, -16};
    for (U v = 0; v < 4; ++v) {
        int x = 0, y = 0;
        assert(mnm_attachment_point(mem.view(), actor, v, 0, &x, &y));
        assert(x == 7 + dx[v] && y == -5 + dy[v]);
        assert(mnm_attachment_point(mem.view(), actor, v, 1, &x, &y));
        assert(x == 13 + dx[v] && y == -9 + dy[v]);
    }
    assert(!mnm_attachment_point(mem.view(), actor, 4, 0, &dummyX, &dummyY));

    // Special 0x7cc attachment (00520540).
    const U ref = 0x54000, asset = 0x55000, coll = 0x56000, hdr = 0x57000, tbl = 0x58000;
    const U sprBase = 0x59000, spr = 0x59100, tab5e586c = 0x5a000;
    mem.w32(actor + 0xa8, 7);
    mem.w32(actor + 0x7a0, ref);
    mem.w32(actor + 0x7b8, asset);
    mem.w32(ref + 4, 2);
    mem.w32(ref + 8, 4);
    mem.w32(ref + 12, static_cast<U>(-3));
    mem.w32(asset + 0x110, coll);
    mem.w32(coll, hdr);
    mem.w32(coll + 8, tbl);
    mem.w32(coll + 12, sprBase);
    mem.w32(hdr + 12, 5);
    mem.w32(tbl + 8, 0x100);
    mem.w32(spr + 8, 22);
    mem.w32(tab5e586c + 7 * 8, 10);
    mem.w32(tab5e586c + 7 * 8 + 4, 20);
    U outSpr = 0; int ox = 0, oy = 0;
    assert(mnm_special_attachment_7cc(mem.view(), actor, tab5e586c, &outSpr, &ox, &oy));
    assert(outSpr == spr && ox == 14 && oy == 20 + 11 - 3);
}
} // namespace

int main() {
    testHistoryLifecycle();
    testTargetMarkers();
    testCornersAndAttachments();
    return 0;
}
