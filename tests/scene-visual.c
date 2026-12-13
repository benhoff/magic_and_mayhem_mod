// SM09. Compare original visual history, attachments, target markers and
// selected health bars against native-owned state outside PE32 memory.
#include "scene-spawn.c"
#include "../reconstruction/rendering/scene_visual_state.h"

enum VisualCase {
    vAfterimageJitter = 0,
    vAfterimageSuppress = 1,
    vTargetActive = 2,
    vTargetInactive = 3,
    vSelectionBars = 4,
    vRepeatReuse = 5,
    vCaseCount = 6
};

enum {
    markerHeader = 0x792000,
    markerTable = 0x792100,
    markerSprites = 0x793000,
    ref7cc = 0x794000,
    asset7cc = 0x794100,
    coll7cc = 0x794300,
    hdr7cc = 0x794320,
    tbl7cc = 0x794340,
    spr7ccBase = 0x794400
};

static Byte table5e4dec[128];
static Byte table5e586c[256];

static MnmVisualHistorySlot nativeHistorySlots[4];
static MnmVisualHistoryStore nativeHistory = { nativeHistorySlots, 4 };
static MnmDrawU32 nativeMarkerCounts[4];
static MnmTargetMarkerStore nativeMarkers = { nativeMarkerCounts, 4, 0 };
static MnmNativeBarEntry nativeBarEntries[8];
static MnmNativeBarQueue nativeBars = { nativeBarEntries, 0, 8 };
static MnmActorVisualOutput nativeOutput;
static U nativeGeneration;
static U repeatPass;

static int readVisualBytes(void* ctx, U p, void* dst, U n) {
    (void)ctx;
    if (p < data || p > end || n > end - p) return 0;
    memcpy(dst, (const void*)p, n);
    return 1;
}
static int refuseVisualWrites(void* ctx, U p, const void* src, U n) {
    (void)ctx; (void)p; (void)src; (void)n;
    // SM09 native visual ownership never writes to PE32 memory.
    return 0;
}

static MnmCreatureDrawMemory visualReadOnlyMemory(void) {
    MnmCreatureDrawMemory m = { 0, readVisualBytes, refuseVisualWrites };
    return m;
}

static void emitNativeWitness(U receiver, U ordinal) {
    // Emit a compact binary native-state witness record on phase 16.
    // Header matches observe() (scenario, visit, phase=16, receiver, ordinal)
    // followed by a fixed 64-word payload.
    U w[5 + 64];
    memset(w, 0, sizeof(w));
    w[0] = scenario;
    w[1] = visit;
    w[2] = 16;
    w[3] = receiver;
    w[4] = ordinal;
    U* p = &w[5];
    p[0] = nativeOutput.historyAdvanced;
    p[1] = nativeOutput.afterimageCount;
    for (U k = 0; k < 3; ++k) {
        p[2 + k * 6 + 0] = nativeOutput.afterimages[k].x;
        p[2 + k * 6 + 1] = nativeOutput.afterimages[k].y;
        p[2 + k * 6 + 2] = nativeOutput.afterimages[k].frame;
        p[2 + k * 6 + 3] = nativeOutput.afterimages[k].hasFrame;
        p[2 + k * 6 + 4] = nativeOutput.afterimages[k].kind;
        p[2 + k * 6 + 5] = (U)nativeOutput.afterimages[k].priorityDelta;
    }
    // Native history ring for slot 0 (9 words at p[20..28]).
    for (U k = 0; k < 3; ++k) {
        p[20 + k * 3 + 0] = nativeHistorySlots[0].entries[k].x;
        p[20 + k * 3 + 1] = nativeHistorySlots[0].entries[k].y;
        p[20 + k * 3 + 2] = nativeHistorySlots[0].entries[k].frame;
    }
    p[29] = (U)nativeOutput.attach1X;
    p[30] = (U)nativeOutput.attach1Y;
    p[31] = (U)nativeOutput.attach2X;
    p[32] = (U)nativeOutput.attach2Y;
    p[33] = nativeOutput.hasSpecial7cc;
    p[34] = nativeOutput.special7ccSprite;
    p[35] = (U)nativeOutput.special7ccX;
    p[36] = (U)nativeOutput.special7ccY;
    p[37] = nativeMarkers.counts[0];
    p[38] = nativeMarkers.inactiveHits;
    p[39] = nativeOutput.targetMarkerCount;
    for (U k = 0; k < 4; ++k) {
        p[40 + k * 3 + 0] = nativeOutput.targetMarkers[k].frame;
        p[40 + k * 3 + 1] = (U)nativeOutput.targetMarkers[k].x;
        p[40 + k * 3 + 2] = (U)nativeOutput.targetMarkers[k].y;
    }
    p[52] = nativeOutput.selectionMarkerCount;
    for (U k = 0; k < 5; ++k) {
        p[53 + k * 2 + 0] = nativeOutput.selectionMarkers[k].frame;
        p[53 + k * 2 + 1] = ((U)(nativeOutput.selectionMarkers[k].x & 0xffff) << 16) |
                            ((U)nativeOutput.selectionMarkers[k].y & 0xffff);
    }
    p[63] = nativeOutput.hasBar ? ((1u << 31) | ((U)(nativeOutput.bar.x & 0x7fff) << 16) |
                                   ((U)nativeOutput.bar.y & 0xffff)) : 0u;
    output((const char*)w, sizeof(w));
}

// Run the exact 004fd28e..004fd313 original prepare loop (0052a710 -> 0051e260).
static void runOriginalPrepare(void) {
    W(scene + 0x1e5) = 0;
    W(0x6def60) = 0;
    W(0x6def64) = W(0x6def58);
    W(0x6def6c) = 0;
    W(0x6def68) = W(0x6e1f0c) ? 0x491270u : 0x506220u;
    for (;;) {
        U a = ((U (METHOD *)(U))0x52a710)(pool);
        if (!a) break;
        W(a + 0x74) = 0;
        ((void (METHOD *)(U))0x51e260)(a);
    }
}

static void METHOD visualCell(U self) {
    U here = W(scene + 0x79);
    assert(self == scene && inTraversal && cells < 4);
    observe(4, here, cells);
    if (arm == original) {
        ((void (METHOD *)(U))0x4f8960)(self);
    } else if (arm == guarded) {
        if (here == cell) {
            if (scenario == vTargetInactive) {
                // Slot 0 is inactive and absent from the cell map in this case.
                assert(H(here + 4) == 0xffff);
            } else {
                MnmNativeVisualServices vs;
                vs.cell = services;
                vs.memory = visualReadOnlyMemory();
                vs.history = &nativeHistory;
                vs.markers = &nativeMarkers;
                vs.bars = &nativeBars;
                vs.generation = nativeGeneration;
                vs.tick = W(world + 0xfd62);
                vs.allowRepeat = 0;
                vs.lastOutput = &nativeOutput;

                // Challenge refusals before advancing: mismatched generation,
                // non-zero residual and out-of-range view must refuse side-effect free.
                vs.generation = nativeGeneration + 99;
                assert(mnm_visit_native_visual(&vs, self) == MNM_VISIT_REFUSED);
                vs.generation = nativeGeneration;
                U savedResidual = W(actor + 0xb7b);
                W(actor + 0xb7b) = 1;
                assert(mnm_visit_native_visual(&vs, self) == MNM_VISIT_REFUSED);
                W(actor + 0xb7b) = savedResidual;
                U savedView = W(scene + 0x31);
                W(scene + 0x31) = 4;
                assert(mnm_visit_native_visual(&vs, self) == MNM_VISIT_REFUSED);
                W(scene + 0x31) = savedView;

                observe(14, cell, repeatPass);
                assert(mnm_visit_native_visual(&vs, self) == MNM_VISIT_ADVANCED);
                emitNativeWitness(actor, repeatPass);
            }
        } else {
            assert(here == cell + 12 || here == cell + 48 || here == cell + 60);
            assert(!H(here) && H(here + 2) == 0xffff && H(here + 4) == 0xffff &&
                   H(here + 6) == 0xffff && !(H(here + 10) & ~0x41));
        }
    }
    observe(5, here, cells++);
}

static void METHOD visualTraverse(U self) {
    assert(self == scene && !inTraversal);
    // Step 1: Scene prepare (target markers + hover clear).
    if (arm == pristine || arm == original) {
        runOriginalPrepare();
    } else if (arm == guarded) {
        mnm_native_bars_reset(&nativeBars);
        assert(mnm_target_markers_prepare_pool(
            visualReadOnlyMemory(), pool, W(0x644520), W(0x6e1f0c), &nativeMarkers));
    }
    observe(20, self, repeatPass);

    // Step 2: Camera traversal (original 004f83f0 -> 004f8960 or guarded visit).
    inTraversal = 1;
    ((void (METHOD *)(U, U))0x4f83f0)(self, viewport);
    inTraversal = 0;
    assert(cells == (arm == pristine ? 0u : 4u));
    // Observe published queue rows + bar state BEFORE retirement.
    observe(6, self, cells);

    // Step 3: Queue retirement + post-draw target marker finish (0052ab80).
    if (arm == pristine || arm == original) {
        U rows = W(scene + 0x231);
        W(scene + 0x22d) = queue;
        W(scene + 0x231) = 0;
        if (rows) memset((void*)queue, 0, rows * 36);
        W(scene + 0x1e5) = 0;
        memset((void*)(scene + 0xf5), 0, 16);
        ((void (METHOD *)(U))0x52ab80)(pool);
    } else if (arm == guarded) {
        if (scenario == vTargetInactive) {
            memset(&nativeOutput, 0, sizeof(nativeOutput));
            emitNativeWitness(actor, repeatPass);
        }
        assert(mnm_target_markers_finish(&nativeMarkers));
        mnm_native_bars_reset(&nativeBars);
    }
    observe(21, self, repeatPass);
}

static void setupSpriteBank(U coll, U hdr, U tbl, U sprBase, U count, U height) {
    W(coll + 0) = hdr;
    W(coll + 8) = tbl;
    W(coll + 12) = sprBase;
    W(hdr + 12) = count - 1;
    for (U f = 0; f < count; ++f) {
        U off = f * 0x40;
        W(tbl + f * 4) = off;
        W(sprBase + off + 4) = 0;      // width 0 => 57dcf0 hit test returns 0
        W(sprBase + off + 8) = height; // height for 520540
    }
}

static void setupType7Corners(void) {
    // Populate distinct non-zero corner offsets across all 3 orientation tables
    // (+0x78, +0x98, +0xb8) so 00505aa0 verifies every direction/view branch.
    for (U k = 0; k < 4; ++k) {
        W(definition + 0x78 + k * 8) = (U)(10 + (int)k * 3);
        W(definition + 0x7c + k * 8) = (U)(-20 - (int)k * 2);
        W(definition + 0x98 + k * 8) = (U)(30 + (int)k * 4);
        W(definition + 0x9c + k * 8) = (U)(-40 - (int)k * 3);
        W(definition + 0xb8 + k * 8) = (U)(50 + (int)k * 5);
        W(definition + 0xbc + k * 8) = (U)(-60 - (int)k * 4);
    }
}

static U visualAllocs;
static U visualAllocate(U size) {
    static const U sizes[] = { 16, 12, 48 };
    assert(visualAllocs < 12 && size == sizes[visualAllocs % 3]);
    return 0x7e2000 + 64 * visualAllocs++;
}

static void initActorSlot(U slot) {
    U a = actor + slot * 0xe4b;
    memset((void*)a, 0, 0xe4b);
    ((void (METHOD *)(U, U))0x5060a0)(a, slot);
    W(a + 0) = slot;
    W(a + 4) = 1;
    W(a + 0xa8) = 7;
    W(a + 0xac) = definition;
    W(a + 0xb4) = descriptor;
    W(a + 0xcc) = asset;
    W(a + 0xcf7) = style;
    W(a + 0xe4) = 50;
    W(a + 0x174) = player;
    W(a + 0x24 + player * 4) = 30;
    W(a + 0x5ec) = 1;
    W(a + 0x600) = (U)neutral;
    W(a + 0x8e9) = ~0u;
    for (U k = 0; k < 9; ++k) W(a + 0x754 + k * 4) = ~0u;
}

static void prepareVisualBase(void) {
    prepare();
    memcpy((void*)0x5e4dec, table5e4dec, sizeof(table5e4dec));
    memcpy((void*)0x5e586c, table5e586c, sizeof(table5e586c));
    W(particle + 8 + 4 * 249) = 0x80000103u;
    W(scene + 0x235) = 24;
    W(pool + 4) = 4;
    W(pool + 0x228) = 1;
    W(asset + 0x110) = asset + 0x200;
    setupSpriteBank(asset + 0x200, asset + 0x300, asset + 0x400, asset + 0x500, 12, 0);
    // Point type-7 afterimage collection (0x6de0e8 + 36*7) to the same sprites.
    setupSpriteBank(0x6de0e8 + 36 * 7, asset + 0x300, asset + 0x400, asset + 0x500, 12, 0);
    // Marker sprite collection at 0x6593e0 (48 frames).
    setupSpriteBank(0x6593e0, markerHeader, markerTable, markerSprites, 48, 0);
    // Special 0x7cc attachment collection.
    setupSpriteBank(coll7cc, hdr7cc, tbl7cc, spr7ccBase, 4, 22);
    W(asset7cc + 0x110) = coll7cc;
    W(ref7cc + 4) = 2;
    W(ref7cc + 8) = 4;
    W(ref7cc + 12) = (U)(-3);

    W(army) = 1;
    W(army + 12) = ~0u;
    W(definition) = 7;
    W(definition + 8) = W(definition + 12) = 1;
    W(definition + 24) = 50;
    W(definition + 0x74) = ~0u;
    setupType7Corners();
    W(asset + 4) = W(script + 4) = 0x7e3000;
    W(asset + 8) = descriptor;
    W(script + 8) = 0x7e3100;
    W(0x7e3100) = 6;

    // Initialize actor 0 baseline via real 005060a0 so 00509e50 maintenance runs.
    visualAllocs = 0;
    memset((void*)actor, 0, 3 * 0xe4b);
    initActorSlot(0);
    W(descriptor + 4) = 1;
    W(descriptor + 8) = 91;
    W(descriptor + 12) = 80;
    W(descriptor + 0x1c) = 7;
    W(descriptor + 0x20) = (U)(-5);
    W(descriptor + 0x24) = 13;
    W(descriptor + 0x28) = (U)(-9);
    W(style) = 3;
    W(style + 120) = W(style + 240) = W(style + 360) = ~0u;
    H(cell + 2) = 0xffff;
    H(cell + 4) = 0;
    H(cell + 6) = 0xffff;
    H(cell + 10) = 0x41;

    mnm_visual_history_init(&nativeHistory);
    assert(mnm_target_markers_begin(&nativeMarkers));
    mnm_native_bars_reset(&nativeBars);
    nativeGeneration = 1;
    assert(mnm_visual_history_bind(&nativeHistory, 0, nativeGeneration));
    repeatPass = 0;
}

static void runVisualCase(void) {
    prepareVisualBase();
    if (scenario == vAfterimageJitter) {
        W(actor + 0x778) = 20;
        W(actor + 0x798) = 10;
        for (visit = 0; visit < 4; ++visit) {
            W(descriptor + 4) = 1 + visit;
            W(descriptor + 8) = 91 + 10 * visit;
            W(descriptor + 12) = 80 - 4 * visit;
            cells = 0;
            observe(1, world, arm);
            advance(world);
            observe(7, world, arm);
        }
        // Downstream particle constructor control (00545e90) on final RNG state.
        visit = 3;
        U pObj = 0x7e9000;
        memset((void*)pObj, 0, 0x80);
        W(0x5eb480) = W(0x5eb484) = W(0x5eb488) = 128;
        U constructed = ((U (METHOD *)(U, U, U, U))0x545e90)(pObj, 20, 30, 40);
        assert(constructed == pObj);
        observe(22, pObj, 0);
        return;
    }

    if (scenario == vAfterimageSuppress) {
        W(actor + 0x778) = 20;
        W(actor + 0x798) = 0;
        for (visit = 0; visit < 3; ++visit) {
            W(descriptor + 4) = 2 + visit;
            W(descriptor + 8) = 70 + 8 * visit;
            W(descriptor + 12) = 60 + 4 * visit;
            W(0x6899c9) = (visit == 1) ? 1u : 0u;
            W(actor + 0x8c) = (visit == 2) ? 10u : 0u;
            cells = 0;
            observe(1, world, arm);
            advance(world);
            observe(7, world, arm);
        }
        return;
    }

    if (scenario == vTargetActive) {
        W(pool + 0x228) = 3;
        // Slot 1: local selected attacker targeting slot 0 (action 3).
        initActorSlot(1);
        U a1 = actor + 0xe4b;
        W(a1 + 0x5ec) = 3;
        W(a1 + 0x68) = 1;
        W(a1 + 0x64c) = 0;
        // Slot 2: foreign selected attacker targeting slot 0 (action 3).
        initActorSlot(2);
        U a2 = actor + 2 * 0xe4b;
        W(a2 + 0x174) = 3;
        W(a2 + 0x5ec) = 3;
        W(a2 + 0x68) = 1;
        W(a2 + 0x64c) = 0;

        static const U dirs[3] = { 0, 1, 3 };
        for (visit = 0; visit < 3; ++visit) {
            W(actor + 0x608) = dirs[visit];
            W(0x6e1f0c) = (visit == 2) ? 1u : 0u;
            cells = 0;
            observe(1, world, arm);
            advance(world);
            observe(7, world, arm);
        }
        return;
    }

    if (scenario == vTargetInactive) {
        W(pool + 0x228) = 2;
        // Slot 0: INACTIVE (+4==0) with living health (+e4==50), absent from cell.
        W(actor + 4) = 0;
        W(actor + 0xe4) = 50;
        H(cell + 4) = 0xffff;
        H(cell + 10) = 0x40;
        // Slot 1: local selected attacker targeting slot 0 via action 11 subtype 5.
        initActorSlot(1);
        U a1 = actor + 0xe4b;
        W(a1 + 0x5ec) = 11;
        W(a1 + 0x684) = 5;
        W(a1 + 0x68) = 1;
        W(a1 + 0x64c) = 0;
        for (visit = 0; visit < 3; ++visit) {
            cells = 0;
            observe(1, world, arm);
            advance(world);
            observe(7, world, arm);
        }
        return;
    }

    if (scenario == vSelectionBars) {
        W(definition + 8) = 2; // 2x2 creature exercises artView adjustment & base=8
        W(actor + 0x68) = 1;
        W(actor + 0x8e9) = 3; // task icon = 3 + 16 = 19
        B(actor + 0x7cc) = 1;
        W(actor + 0x7a0) = ref7cc;
        W(actor + 0x7b8) = asset7cc;
        static const U artViews[2] = { 1, 3 };
        static const U dirs[2] = { 1, 3 };
        for (visit = 0; visit < 2; ++visit) {
            W(0x6e9850) = artViews[visit];
            W(actor + 0x608) = dirs[visit];
            W(actor + 0x74) = 1; // verify prepare clears hover flag
            cells = 0;
            observe(1, world, arm);
            advance(world);
            observe(7, world, arm);
        }
        return;
    }

    if (scenario == vRepeatReuse) {
        // Real spawn lifecycle (005060a0 -> 0048f690 -> World + repeat -> release -> respawn).
        H(cell + 4) = 0xffff;
        H(cell + 10) = 0x40;
        W(pool + 0x228) = 0;
        memset((void*)actor, 0, 0xe4b);
        visualAllocs = 0;
        ((void (METHOD *)(U, U))0x5060a0)(actor, 0);
        assert(visualAllocs == 3);
        W(request + 8) = 0;
        W(request + 0x44) = W(request + 0x48) = ~0u;
        assert(spawn(request) == 1);
        W(actor + 0x600) = (U)neutral;
        W(actor + 0x5ec) = 1;
        W(actor + 0xcf7) = style;
        W(actor + 0xcc) = asset;
        W(actor + 0xb4) = descriptor;
        W(actor + 0x778) = 20;
        W(actor + 0x8e9) = ~0u;
        W(descriptor + 4) = 3;
        W(descriptor + 8) = 91;
        W(descriptor + 12) = 80;

        // World 0: normal draw, then an immediate repeat presentation on the SAME tick!
        visit = 0;
        cells = 0;
        observe(1, world, arm);
        advance(world);
        observe(7, world, arm);

        repeatPass = 1;
        cells = 0;
        visualTraverse(scene);
        repeatPass = 0;

        // World 1: next advancing tick.
        visit = 1;
        W(descriptor + 4) = 4;
        W(descriptor + 8) = 105;
        W(descriptor + 12) = 76;
        cells = 0;
        observe(1, world, arm);
        advance(world);
        observe(7, world, arm);

        // Release slot 0, reset, and respawn generation 2 in slot 0.
        ((void (METHOD *)(U))0x506d30)(actor);
        assert(mnm_visual_history_release(&nativeHistory, 0));
        visualAllocs = 0;
        ((void (METHOD *)(U, U))0x5060a0)(actor, 0);
        assert(visualAllocs == 3);
        W(request + 8) = 0;
        W(request + 0x48) = ~0u;
        assert(spawn(request) == 1);
        nativeGeneration = 2;
        assert(mnm_visual_history_bind(&nativeHistory, 0, nativeGeneration));
        W(actor + 0x600) = (U)neutral;
        W(actor + 0x5ec) = 1;
        W(actor + 0xcf7) = style;
        W(actor + 0xcc) = asset;
        W(actor + 0xb4) = descriptor;
        W(actor + 0x778) = 20;
        W(actor + 0x8e9) = ~0u;
        W(descriptor + 4) = 5;
        W(descriptor + 8) = 120;
        W(descriptor + 12) = 68;
        observe(23, actor, nativeGeneration);

        // World 2: generation 2 must see only its own history, zero gen-1 bleed.
        visit = 2;
        cells = 0;
        observe(1, world, arm);
        advance(world);
        observe(7, world, arm);
    }
}

void visualStart(void) {
    assert(mmap((void*)base, end - base, PROT_READ | PROT_WRITE | PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)base);
    receive((Byte*)base, data - base);
    receive(table5e4dec, sizeof(table5e4dec));
    receive(table5e586c, sizeof(table5e586c));
    static U thread[1024];
    struct { U index, address, limit, flags; } segment = { ~0u, (U)thread, 0xfffff, 0x51 };
    int status;
    __asm__ volatile("int $0x80" : "=a"(status) : "0"(243), "b"(&segment) : "memory");
    assert(!status);
    unsigned short selector = (segment.index << 3) | 3;
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
    install();
    probe(0x46bbd3, (U)traverse, (U)visualTraverse);
    probe(0x46b735, (U)neutral, 0x509e50);
    probe(0x46b805, (U)neutral, 0x4970e0);
    probe(0x506120, 0x597850, (U)visualAllocate);
    probe(0x50615c, 0x597850, (U)visualAllocate);
    probe(0x50617a, 0x597850, (U)visualAllocate);
    isolate();
    output("SM09", 4);
    for (arm = pristine; arm <= omitted; ++arm) {
        if (arm == original) {
            probe(0x4f8741, 0x4f8960, (U)visualCell);
            probe(0x4f87ce, 0x4f8960, (U)visualCell);
        }
        for (scenario = 0; scenario < vCaseCount; ++scenario) runVisualCase();
    }
    finish(0);
}
