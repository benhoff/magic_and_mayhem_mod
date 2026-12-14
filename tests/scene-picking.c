// SM11. Compare original ground picking, hover resolution, box-selection marks
// and downstream 0x4a3c70 cursor consumption against native-owned state outside
// PE32 memory without original draw-queue submission.
#include "scene-spawn.c"
#include "../reconstruction/rendering/scene_terrain_occlusion.h"
#include "../reconstruction/rendering/scene_picking_state.h"

enum PickCase {
    pGroundRle = 0,
    pCreatureExactProx = 1,
    pArtifactAndTie = 2,
    pDeadRaiseSpell = 3,
    pBoxSelect = 4,
    pDownstreamConsumer = 5,
    pCaseCount = 6
};

enum {
    terrainBag = 0x795000,
    terrainHdr = 0x795100,
    terrainTbl = 0x795200,
    terrainSpr = 0x796000,
    artPool = 0x798000,
    artDefTbl = 0x798400,
    artDesc = 0x798600,
    artDesc2 = 0x798640,
    artAsset = 0x798700,
    artBag = 0x798900,
    artHdr = 0x798940,
    artTbl = 0x798980,
    actorBag = 0x799000,
    actorHdr = 0x799100,
    actorTbl = 0x799200,
    actorSpr = 0x79a000,
    descriptor2 = 0x760100,
    occMask = 0x7f0000
};

static MnmScenePickState nativePick;
static U nativeBoxMask;
static U lastConsumerCursor;

static short __attribute__((stdcall)) stubGetAsyncKeyState(int vk) {
    (void)vk;
    return 0;
}

static int readPickBytes(void* ctx, U p, void* dst, U n) {
    (void)ctx;
    if (p < data || p > end || n > end - p) return 0;
    memcpy(dst, (const void*)p, n);
    return 1;
}
static int refusePickWrites(void* ctx, U p, const void* src, U n) {
    (void)ctx; (void)p; (void)src; (void)n;
    return 0;
}
static int writePickBytes(void* ctx, U p, const void* src, U n) {
    (void)ctx;
    if (p < data || p > end || n > end - p) return 0;
    memcpy((void*)p, src, n);
    return 1;
}
static MnmCreatureDrawMemory pickReadOnly(void) {
    MnmCreatureDrawMemory m = { 0, readPickBytes, refusePickWrites };
    return m;
}
static MnmPickWriteMemory pickWriter(void) {
    MnmPickWriteMemory w = { 0, writePickBytes };
    return w;
}

static void emitPickWitness(U receiver, U ordinal) {
    // Fixed 24-word native witness on phase 16.
    U w[5 + 24];
    memset(w, 0, sizeof(w));
    w[0] = scenario;
    w[1] = visit;
    w[2] = 16;
    w[3] = receiver;
    w[4] = ordinal;
    U* p = &w[5];
    p[0] = (U)nativePick.depthFloor;
    p[1] = (U)nativePick.groundDepth;
    p[2] = (U)nativePick.actorDepth;
    p[3] = (U)nativePick.artifactDepth;
    p[4] = (U)nativePick.groundX;
    p[5] = (U)nativePick.groundY;
    p[6] = (U)nativePick.groundZ;
    p[7] = nativePick.pickedActor;
    p[8] = nativePick.pickedArtifact;
    p[9] = (U)nativePick.hoverKind;
    p[10] = (U)nativePick.proxActive;
    p[11] = (U)nativePick.proxDx;
    p[12] = (U)nativePick.proxDy;
    p[13] = (U)nativePick.actorHoverShadeDelta;
    p[14] = nativePick.actorHoverPalette;
    p[15] = nativeBoxMask;
    p[16] = (U)nativePick.mouseX;
    p[17] = (U)nativePick.mouseY;
    p[18] = nativePick.mode;
    output((const char*)w, sizeof(w));
}

// Build an RLE sprite with width=w, height=h, origin=(ox, oy), and identical
// run bytes `runs[0..runLen-1]` on every scanline (0x57dcf0/0x57ddb0 format).
static void buildRleSprite(U spr, int w, int h, int ox, int oy,
                           const Byte* runs, U runLen) {
    memset((void*)spr, 0, 0x100);
    W(spr + 0) = 0x100;
    W(spr + 4) = (U)w;
    W(spr + 8) = (U)h;
    W(spr + 12) = (U)ox;
    W(spr + 16) = (U)oy;
    U rowOff = 0x28u + (U)h * 8u;
    assert(rowOff + runLen <= 0x100u);
    for (int y = 0; y < h; ++y) {
        W(spr + 0x28u + (U)y * 8u) = rowOff;
    }
    memcpy((void*)(spr + rowOff), runs, runLen);
}

// Clear actor+0x74 on active actors via exact 0x52a710 iterator (0x4fcfb8..0x4fd015).
static void clearActorBoxMarks(void) {
    W(0x6def60) = 0;
    W(0x6def64) = W(0x6def58);
    W(0x6def6c) = 0;
    W(0x6def68) = 0x506220u;
    for (;;) {
        U a = ((U (METHOD *)(U))0x52a710)(pool);
        if (!a) break;
        W(a + 0x74) = 0;
    }
}

// Exact 0x4fd31a..0x4fd336 + 0x4fcf8a..0x4fcfb4 original pre-pass pick init.
static void originalBeginPick(void) {
    int mapW = (int)W(W(scene + 0x25) + 4);
    int floorDepth = -(mapW << 6);
    W(scene + 0x1e9) = (U)floorDepth;
    W(scene + 0x1ed) = (U)floorDepth;
    W(scene + 0x1f1) = (U)floorDepth;
    W(0x656600) = 0;
    W(0x657d40) = 0;
    W(0x6dbea4) = 0;
    W(0x6a4fd8) = 0;
    W(0x6c5488) = ~0u;
    W(0x6c5484) = ~0u;
    W(0x6cbb64) = ~0u;
    W(0x6c3750) = 0;
}

// Exact 0x4fd160..0x4fd1c0 original hover resolution.
static void originalResolveHover(void) {
    int actorDepth = (int)W(scene + 0x1e9);
    int groundDepth = (int)W(scene + 0x1ed);
    int artDepth = (int)W(scene + 0x1f1);
    W(0x6a5134) = 0;
    if (artDepth < actorDepth && actorDepth > groundDepth && W(0x656600) != 0) {
        W(0x6a5134) = 2;
    } else if (artDepth > actorDepth && artDepth > groundDepth && W(0x6dbea4) != 0) {
        W(0x6a5134) = 3;
    } else if ((int)W(0x6c5488) != -1) {
        W(0x6a5134) = 1;
    }
}

// Exact 0x4fd35e..0x4fd3c4 original post-resolution creature hover highlight.
static void originalApplyHoverHighlight(void) {
    if (W(0x6a5134) == 2 && W(0x6903e8) != 3) {
        U slot = W(0x657d40);
        U qbase = W(scene + 0x229);
        U row = qbase + slot * 36u;
        int sh = (int)(short)H(row + 0x10) + 32;
        if (sh >= 127) sh = 127;
        else if (sh <= -127) sh = -127;
        H(row + 0x10) = (Half)sh;
        U a = W(0x656600);
        if (a && W(a + 0x174) != W(0x644520)) {
            H(row + 0x12) = 2;
        }
    }
}

static U resolveBagSprite(U bag, U idx) {
    U hdr = W(bag + 0);
    if (idx > W(hdr + 12)) idx = 0;
    return W(bag + 12) + W(W(bag + 8) + idx * 4u);
}

static void guardedVisitCell(U here) {
    MnmCreatureDrawMemory mem = pickReadOnly();
    U cellX = W(scene + 0x7d);
    U cellY = W(scene + 0x81);
    U level = W(scene + 0x85);
    U view = W(scene + 0x31);
    int ax = (int)W(scene + 0x89);
    int ay = (int)W(scene + 0x8d);
    int basePrio = (int)W(scene + 0x9d);
    U defId = H(here + 0);
    U flags8 = H(here + 8);
    U flags10 = H(here + 10);
    U cat = W(0x65660c);

    // Guard refusal checks on first visited cell (phase 14).
    if (cells == 0) {
        int dh = 0, dp = 0, db = 0;
        MnmScenePickState bad;
        assert(!mnm_pick_begin(&bad, -1, 0, 0, 10, 1u, 0, 0, 0, 0));
        assert(!mnm_pick_sprite_point(mem, 0u, ax, ay, 0, 0, &dh));
        assert(!mnm_pick_sprite_rect(mem, 0x900000u, ax, ay, 0, 0, 10, 10, &dh));
        assert(!mnm_pick_test_actor(mem, &nativePick, 0u, terrainSpr, ax, ay, 0, 1, &dp, &db));
        observe(14, here, 0);
    }

    // 1. Terrain ground picking (exact 0x4f8ae0..0x4f8d48).
    U def = cat + defId * 356u;
    U bodyIdx = W(def + 0x84u + 4u * view);
    U firstIdx = W(def + 0xd0u + 4u * view);
    U secondIdx = W(def + 0xe0u + 4u * view);
    int hasTerrainTile = 0;
    if (bodyIdx && !(flags10 & 0x0040u)) {
        hasTerrainTile = 1;
        U tbag = W(scene + 0x2d);
        U bodySpr = resolveBagSprite(tbag, bodyIdx);
        U firstSpr = (firstIdx && !(flags8 & 0x0004u)) ? resolveBagSprite(tbag, firstIdx) : 0u;
        U secondSpr = (secondIdx && !(flags8 & 0x8000u)) ? resolveBagSprite(tbag, secondIdx) : 0u;
        int bodyDepth = 0;
        assert(mnm_terrain_occ_depth(
            mem, view, (cellX << 5) + 16u, (cellY << 5) + 16u, level << 4,
            basePrio, &bodyDepth));
        int hit = 0;
        assert(mnm_pick_test_terrain(
            mem, &nativePick, (int)cellX, (int)cellY, (int)level,
            ax, ay, bodyDepth, bodySpr, firstSpr, secondSpr, &hit));
    }

    // 2. Artifact picking (exact 0x4f9637..0x4f99d7).
    U artId = H(here + 6);
    if (artId != 0xffffu && hasTerrainTile) {
        U artCount = W(0x6b124c);
        U artBase = W(0x6b1248);
        int isFirst = 1;
        while (artId != 0xffffu && artId < artCount) {
            U ap = artBase + artId * 0x7eu;
            U desc = W(ap + 0x32);
            if (desc) {
                U aAsset = W(ap + 0x4a);
                U aBag = W(aAsset + 0x110);
                U aSpr = resolveBagSprite(aBag, W(desc + 4));
                int sx = ax + (int)W(desc + 8);
                int sy = ay + (int)W(desc + 12);
                int depth = 0;
                assert(mnm_terrain_occ_depth(
                    mem, view,
                    (W(ap + 8) << 5) + 16u,
                    (W(ap + 12) << 5) + 16u,
                    W(ap + 16) << 4,
                    basePrio + 2, &depth));
                int ahit = 0;
                assert(mnm_pick_test_artifact(
                    mem, &nativePick, ap, aSpr, sx, sy, depth, isFirst, &ahit));
            }
            isFirst = 0;
            U nextId = H(ap + 0x28);
            if (nextId != 0xffffu && nextId < artCount) {
                U nextAp = artBase + nextId * 0x7eu;
                if (!W(nextAp + 4)) nextId = 0xffffu;
            }
            artId = nextId;
        }
    }

    // 3. Creature picking & box-selection (exact 0x4fa340..0x4fa9c2).
    U aid = H(here + 4);
    if (aid != 0xffffu && aid < W(pool + 4)) {
        U a = W(pool) + aid * 0xe4bu;
        if (W(a + 4)) {
            int eligible = 0;
            assert(mnm_pick_actor_eligible(
                mem, a, (int)W(0x644520),
                MNM_PICK_ADDR_PLAYER_TABLE,
                MNM_PICK_ADDR_ACTOR_POOL_BASE,
                MNM_PICK_ADDR_ACTOR_POOL_COUNT,
                &eligible));
            U desc = W(a + 0xb4);
            U aBag = W(W(a + 0xcc) + 0x110);
            U bodySpr = resolveBagSprite(aBag, W(desc + 4));
            int bx = ax + (int)W(desc + 8);
            int by = ay + (int)W(desc + 12);
            int bodyDepth = 0;
            assert(mnm_terrain_occ_depth(
                mem, view,
                (W(a + 8) << 5) + 16u,
                (W(a + 12) << 5) + 16u,
                W(a + 16) << 4,
                basePrio + 6, &bodyDepth));
            int picked = 0, boxSel = 0;
            assert(mnm_pick_test_actor(
                mem, &nativePick, a, bodySpr, bx, by, bodyDepth,
                eligible, &picked, &boxSel));
            if (boxSel) {
                W(a + 0x74) = 1;
                nativeBoxMask |= (1u << aid);
            }
        }
    }
}

static void METHOD pickCell(U self) {
    U here = W(scene + 0x79);
    assert(self == scene && inTraversal && cells < 4);
    observe(4, here, cells);
    if (arm == original) {
        ((void (METHOD *)(U))0x4f8960)(self);
    } else if (arm == guarded) {
        guardedVisitCell(here);
    }
    observe(5, here, cells++);
}

static void METHOD pickTraverse(U self) {
    assert(self == scene && !inTraversal);
    if (arm == pristine || arm == original || arm == omitted) {
        originalBeginPick();
    } else if (arm == guarded) {
        nativeBoxMask = 0;
        assert(mnm_pick_begin(
            &nativePick,
            (int)W(W(scene + 0x25) + 4),
            (int)W(scene + 0x91),
            (int)W(scene + 0x95),
            (int)W(scene + 0xc1),
            W(0x6903e8),
            (int)W(0x690438),
            (int)W(0x69043c),
            (int)W(0x690440),
            (int)W(0x690444)));
    }
    observe(20, self, 0);

    inTraversal = 1;
    ((void (METHOD *)(U, U))0x4f83f0)(self, viewport);
    inTraversal = 0;
    assert(cells == (arm == pristine ? 0u : 4u));
    observe(6, self, cells);

    if (arm == pristine || arm == original || arm == omitted) {
        originalResolveHover();
        if (arm != omitted) originalApplyHoverHighlight();
    } else if (arm == guarded) {
        int pickedOwner = -1;
        if (nativePick.pickedActor) pickedOwner = (int)W(nativePick.pickedActor + 0x174);
        assert(mnm_pick_resolve_hover(&nativePick, (int)W(0x644520), pickedOwner));
        assert(mnm_pick_commit_interaction_outputs(pickWriter(), &nativePick));
    }
    // Observe resolved hover + unretired queue rows (to verify hover highlight!).
    observe(21, self, W(0x6a5134));
    if (arm == guarded) {
        emitPickWitness(self, (U)nativePick.hoverKind);
    }

    if (arm == pristine || arm == original) {
        U rows = W(scene + 0x231);
        W(scene + 0x22d) = queue;
        W(scene + 0x231) = 0;
        if (rows) memset((void*)queue, 0, rows * 36);
    }
    observe(22, self, 0);
}

static void initPickActor(U slot, U x, U y, U z, U owner, U hp, U descAddr) {
    U a = actor + slot * 0xe4bu;
    memset((void*)a, 0, 0xe4b);
    W(a + 0) = slot;
    W(a + 4) = 1;
    W(a + 8) = x;
    W(a + 12) = y;
    W(a + 16) = z;
    W(a + 20) = x << 5;
    W(a + 24) = y << 5;
    W(a + 28) = z << 4;
    W(a + 0xa8) = 7;
    W(a + 0xac) = definition;
    W(a + 0xb4) = descAddr;
    W(a + 0xcc) = asset;
    W(a + 0xcf7) = style;
    W(a + 0xe4) = hp;
    W(a + 0x174) = owner;
    W(a + 0x24 + 0 * 4) = 30;
    W(a + 0x24 + 1 * 4) = 30;
    W(a + 0x24 + 2 * 4) = 30;
    W(a + 0x5ec) = 1;
    W(a + 0x600) = (U)neutral;
    W(a + 0x8e9) = ~0u;
    W(a + 0x5e8) = ~0u;
    for (U k = 0; k < 9; ++k) W(a + 0x754 + k * 4) = ~0u;
}

static void initPickArtifact(U slot, U x, U y, U z, U descAddr, U artType, U nextIdx) {
    U ap = artPool + slot * 0x7eu;
    memset((void*)ap, 0, 0x7e);
    W(ap + 0) = slot;
    W(ap + 4) = 1;
    W(ap + 8) = x;
    W(ap + 12) = y;
    W(ap + 16) = z;
    W(ap + 0x24) = 0x6b1248;
    H(ap + 0x28) = (Half)nextIdx;
    W(ap + 0x2a) = artType;
    W(ap + 0x32) = descAddr;
    W(ap + 0x4a) = artAsset;
    W(ap + 0x5e) = 2; // queue kind
}

static void preparePickBase(void) {
    prepare();
    // Authentic Chaos.exe 0x6e818c height table: floor(z * 82 / 100) for z < 500.
    for (U z = 0; z < 500; ++z) {
        W(0x6e818c + z * 4) = (z * 82u) / 100u;
    }
    W(scene + 0x25) = map;
    W(scene + 0x2d) = terrainBag;
    W(scene + 0x235) = 24;
    W(scene + 0x239) = occMask;
    W(scene + 0x23d) = 0;
    W(scene + 0x61) = 4;
    W(scene + 0x65) = 1;
    W(scene + 0x6d) = 1; // draw/pick creatures enabled (0x4f9b6c)
    W(scene + 0x11) = 200;
    W(scene + 0x15) = 120;
    W(scene + 0xc1) = 40; // proximity radius
    W(viewport + 0) = 0;
    W(viewport + 4) = 0;
    W(viewport + 8) = 500;
    W(viewport + 12) = 400;
    B(0x5e140c) = 0; // reverse visibility tested in SM10; keep off for SM11 picking isolation
    W(0x5e1404) = 0; // fog disabled so all cells & artifacts visible
    W(0x5e41ac) = 1; // shade quantum = 1
    W(0x5e41b0) = 1; // forceVisible = 1
    W(0x644520) = 0; // localPlayer = 0
    W(0x6903e8) = 1; // normal gameplay mode
    W(0x5e1740) = 0x16; // in-game state for 0x4a3c70
    W(0x6c5494) = 4; // map width
    W(0x6c5498) = 4; // map height
    W(0x6c549c) = 1; // map levels (4x4x1 -> 4 visited cells)
    W(0x6cb942 + 4) = 4;
    W(0x6cb942 + 8) = 8;
    W(0x6cb942 + 12) = 12;
    W(pool + 4) = 4;
    W(pool + 0x228) = 1;

    // Terrain sprite bag (frames 0..7 at terrainSpr + f * 0x100).
    W(terrainBag + 0) = terrainHdr;
    W(terrainBag + 8) = terrainTbl;
    W(terrainBag + 12) = terrainSpr;
    W(terrainHdr + 12) = 7;
    for (U f = 0; f < 8; ++f) W(terrainTbl + f * 4) = f * 0x100u;

    static const Byte solidRuns[] = { 0, 32 };
    static const Byte holeRuns[] = { 12, 8, 4, 8 };
    static const Byte patchRuns[] = { 0, 12, 20 };
    static const Byte secondRuns[] = { 20, 4, 8 };

    // 1: solid 32x24 at (0,0)
    buildRleSprite(terrainSpr + 1 * 0x100, 32, 24, 0, 0, solidRuns, sizeof(solidRuns));
    // 2: hole32 32x24 at (0,0) — transparent [0..11] and [20..23]
    buildRleSprite(terrainSpr + 2 * 0x100, 32, 24, 0, 0, holeRuns, sizeof(holeRuns));
    // 3: patch32 32x24 at (0,0) — opaque [0..11]
    buildRleSprite(terrainSpr + 3 * 0x100, 32, 24, 0, 0, patchRuns, sizeof(patchRuns));
    // 4: shifted solid for cell 0 (anchor 200,120 -> ox=-32,oy=-16 lands on 232,136!)
    buildRleSprite(terrainSpr + 4 * 0x100, 32, 24, -32, -16, solidRuns, sizeof(solidRuns));
    // 5: shifted solid for cell 4 (anchor 168,136 -> ox=-64,oy=0 lands on 232,136!)
    buildRleSprite(terrainSpr + 5 * 0x100, 32, 24, -64, 0, solidRuns, sizeof(solidRuns));
    // 6: secondSprite opaque [20..23]
    buildRleSprite(terrainSpr + 6 * 0x100, 32, 24, 0, 0, secondRuns, sizeof(secondRuns));

    U cat = W(0x65660c);
    memset((void*)cat, 0, 8 * 356);
    W(cat + 1 * 356 + 0x84) = 1; // Def 1: solid
    W(cat + 2 * 356 + 0x84) = 2; // Def 2: hole + patch firstSprite
    W(cat + 2 * 356 + 0xd0) = 3;
    W(cat + 3 * 356 + 0x84) = 4; // Def 3: cell0 shifted onto cell1
    W(cat + 4 * 356 + 0x84) = 5; // Def 4: cell4 shifted onto cell1

    // Actor sprite bag (at actorBag -> actorSpr).
    W(asset + 0x110) = actorBag;
    W(actorBag + 0) = actorHdr;
    W(actorBag + 8) = actorTbl;
    W(actorBag + 12) = actorSpr;
    W(actorHdr + 12) = 3;
    for (U f = 0; f < 4; ++f) W(actorTbl + f * 4) = f * 0x100u;
    buildRleSprite(actorSpr + 1 * 0x100, 32, 24, 0, 0, solidRuns, sizeof(solidRuns));
    buildRleSprite(actorSpr + 2 * 0x100, 32, 24, 0, 0, holeRuns, sizeof(holeRuns));
    // Point marker collection (0x6593e0) and type-7 afterimage collection (0x6de0e8+36*7)
    // to valid sprite banks so living/selected actors never dereference NULL.
    W(0x6593e0 + 0) = actorHdr;
    W(0x6593e0 + 8) = actorTbl;
    W(0x6593e0 + 12) = actorSpr;
    W(0x6de0e8 + 36 * 7 + 0) = actorHdr;
    W(0x6de0e8 + 36 * 7 + 8) = actorTbl;
    W(0x6de0e8 + 36 * 7 + 12) = actorSpr;

    // Artifact sprite bag & pool (at 0x6b1248).
    W(0x6b1248) = artPool;
    W(0x6b124c) = 4;
    W(0x6b1250) = artDefTbl;
    W(0x6b1254) = 8;
    W(artAsset + 0x110) = artBag;
    W(artBag + 0) = artHdr;
    W(artBag + 8) = artTbl;
    W(artBag + 12) = terrainSpr;
    W(artHdr + 12) = 7;
    for (U f = 0; f < 8; ++f) W(artTbl + f * 4) = f * 0x100u;
    W(artDesc + 4) = 1; W(artDesc + 8) = 0; W(artDesc + 12) = 0;
    W(artDesc2 + 4) = 1; W(artDesc2 + 8) = 60; W(artDesc2 + 12) = 0;

    // Actor descriptor defaults (screen offset 0,0 -> lands at cell anchor).
    W(descriptor + 4) = 1; W(descriptor + 8) = 0; W(descriptor + 12) = 0;
    W(descriptor2 + 4) = 1; W(descriptor2 + 8) = 0; W(descriptor2 + 12) = (U)(-32);
    W(definition) = 7;
    W(definition + 8) = W(definition + 12) = 1;
    W(definition + 24) = 50;
    W(definition + 0x74) = ~0u;
    W(style) = 3;
    W(style + 120) = W(style + 240) = W(style + 360) = ~0u;

    // Clear cells cleanly and pre-set occupied bit on used cells so occupancy
    // maintenance (SM07) does not inject unrelated bit noise into SM11.
    for (U i = 0; i < 16; ++i) {
        U c = cell + i * 12;
        H(c + 0) = 0;
        H(c + 2) = H(c + 4) = H(c + 6) = 0xffff;
        H(c + 8) = 0;
        H(c + 10) = 1; // pre-occupied
    }
    memset((void*)actor, 0, 4 * 0xe4b);
    memset((void*)artPool, 0, 4 * 0x7e);
    memset((void*)artDefTbl, 0, 8 * 0x20);
}

static void setupPickCase(U c) {
    preparePickBase();
    if (c == pGroundRle) {
        // Cell 0 (depth 32) shifted onto (232,136), Cell 1 (depth 64) hole+patch,
        // Cell 4 (depth 64) shifted onto (232,136) ONLY on turn 0.
        H(cell + 0 * 12 + 0) = 3;
        H(cell + 1 * 12 + 0) = 2;
        H(cell + 4 * 12 + 0) = 4;
    } else if (c == pCreatureExactProx) {
        H(cell + 0 * 12 + 0) = 1;
        H(cell + 5 * 12 + 0) = 1;
        W(pool + 0x228) = 2;
        initPickActor(0, 0, 0, 0, 0, 50, descriptor); // friendly owner=0 on cell 0 (200,120)
        initPickActor(1, 1, 1, 0, 1, 50, descriptor); // enemy owner=1 on cell 5 (200,152)
        H(cell + 0 * 12 + 4) = 0;
        H(cell + 5 * 12 + 4) = 1;
    } else if (c == pArtifactAndTie) {
        H(cell + 0 * 12 + 0) = 1;
        H(cell + 1 * 12 + 0) = 1;
        // Turn 0: Artifact 0 on cell 1 (1,0,0), depth=66; secondary Artifact 1 chained via next=1
        // with artDesc2 shifted +60px right (screen [292..324)x[136..160)).
        initPickArtifact(0, 1, 0, 0, artDesc, 1, 1);
        initPickArtifact(1, 1, 0, 0, artDesc2, 1, 0xffff);
        H(cell + 1 * 12 + 6) = 0;
    } else if (c == pDeadRaiseSpell) {
        H(cell + 1 * 12 + 0) = 1;
        W(pool + 0x228) = 2;
        // Local player 0 wizard is actor 0 (not on map, active=1); dead actor 1 on cell 1.
        initPickActor(0, 0, 0, 0, 0, 50, descriptor);
        initPickActor(1, 1, 0, 0, 1, 0, descriptor); // hp=0 (dead!)
        W(0x643a80 + 0 * 0x154 + 0) = 1; // player 0 active
        W(0x643a80 + 0 * 0x154 + 0x0c) = 0; // wizard slot 0
        W(actor + 0x5e8) = 1; // selected spell slot 1
        W(actor + 0x570 + 1 * 4) = 10; // turn 0: spell 10 != 52
        H(cell + 1 * 12 + 4) = 1;
    } else if (c == pBoxSelect) {
        H(cell + 0 * 12 + 0) = 1;
        H(cell + 5 * 12 + 0) = 1;
        W(pool + 0x228) = 2;
        initPickActor(0, 0, 0, 0, 0, 50, descriptor); // cell 0 -> [200..232)x[120..144)
        initPickActor(1, 1, 1, 0, 0, 50, descriptor); // cell 5 -> [200..232)x[152..176)
        H(cell + 0 * 12 + 4) = 0;
        H(cell + 5 * 12 + 4) = 1;
        W(actor + 1 * 0xe4b + 0x74) = 1; // stale box mark MUST be cleared before pass
        W(0x6903e8) = 3; // box drag mode
        W(0x690438) = 195; W(0x69043c) = 115;
        W(0x690440) = 240; W(0x690444) = 145;
    } else if (c == pDownstreamConsumer) {
        H(cell + 0 * 12 + 0) = 1;
        H(cell + 1 * 12 + 0) = 1;
        initPickActor(0, 0, 0, 0, 0, 50, descriptor); // friendly living actor on cell 0
        W(actor + 0x68) = 1; // selected for Turn 3 artifact pickup cursor
        H(cell + 0 * 12 + 4) = 0;
        initPickArtifact(0, 1, 0, 0, artDesc, 1, 0xffff); // artifact on cell 1
        H(cell + 1 * 12 + 6) = 0;
        // Player 0 diplomacy table: friendly to owner 0 (byte at 0x643a80 + 0x18 + 0 == 0).
        W(0x643a80 + 0) = 1;
        B(0x643a80 + 0x18 + 0) = 0;
        // Artifact pickup consumer metadata (0x4a3d22..0x4a3e24):
        W(0x6e984c) = 1;
        W(artDefTbl + 1 * 0x20 + 0x14) = 1; // pickupFlag = 1
        // Carrier capability bit 0x2 on kind=7 at 0x6a6500 + 7 * 0x5c9:
        B(0x6a6500 + 7 * 0x5c9) = 0x02;
    }
    memset(previous, 0, sizeof(previous));
}

static void configurePickTurn(U c, U t) {
    if (c == pGroundRle) {
        if (t == 0) {
            W(scene + 0x91) = 235; W(scene + 0x95) = 145; // localX=3 (hole in body, opaque in first, overlapped by cell 4)
        } else {
            // Turn 1: remove cell 0 & cell 4 overlaps so mouse at (253,145) (localX=21)
            // falls straight through hole32's transparent gap [20..23]!
            H(cell + 0 * 12 + 0) = 0;
            H(cell + 4 * 12 + 0) = 0;
            W(scene + 0x91) = 253; W(scene + 0x95) = 145;
        }
    } else if (c == pCreatureExactProx) {
        if (t == 0) {
            // Exact pixel hit on enemy Actor 1 at (200,152) [200..232)x[152..176).
            W(scene + 0x91) = 210; W(scene + 0x95) = 160;
        } else {
            // Off all pixels at (195, 130): Actor 0 center=(216,126) d^2=457 < Actor 1 center=(216,158) d^2=1225.
            W(scene + 0x91) = 195; W(scene + 0x95) = 130;
        }
    } else if (c == pArtifactAndTie) {
        if (t == 0) {
            // Off terrain [232..264), distance 22 < 30 from Artifact 0 center (248, 142)!
            W(scene + 0x91) = 270; W(scene + 0x95) = 142;
        } else if (t == 1) {
            // Secondary artifact RLE hit (!isFirstInCell): distance 52 >= 30 misses art0,
            // hits art1's RLE box [292..324)x[136..160) via 0x57dcf0!
            W(scene + 0x91) = 300; W(scene + 0x95) = 142;
        } else {
            // Exact actorDepth == artifactDepth == 230 > groundDepth (32) tie-break!
            // Artifact 0 on cell 0 with (0,0,15): 16+16 + 0x6e818c[240](196) + 2 = 230.
            // Actor 0 on cell 5 with (3,3,0) and descriptor2(0,-32) so sprite lands at (200,120):
            // 112+112 + 0 + 6 = 230!
            H(cell + 1 * 12 + 6) = 0xffff;
            initPickArtifact(0, 0, 0, 15, artDesc, 1, 0xffff);
            H(cell + 0 * 12 + 6) = 0;
            initPickActor(0, 3, 3, 0, 1, 50, descriptor2);
            H(cell + 5 * 12 + 4) = 0;
            W(scene + 0x91) = 216; W(scene + 0x95) = 126;
        }
    } else if (c == pDeadRaiseSpell) {
        W(scene + 0x91) = 242; W(scene + 0x95) = 145;
        if (t == 1) {
            W(actor + 0x570 + 1 * 4) = 52; // Raise Dead (0x34)
        }
    } else if (c == pBoxSelect) {
        W(scene + 0x91) = 210; W(scene + 0x95) = 130;
    } else if (c == pDownstreamConsumer) {
        W(0x6903e8) = 1;
        if (t == 0) {
            // Hover friendly creature Actor 0 on cell 0 (200,120) -> 0x4a3c70 returns 0
            W(scene + 0x91) = 210; W(scene + 0x95) = 130;
        } else if (t == 1) {
            // Remove artifact on cell 1 temporarily so mouse hits pure ground -> 0x4a3c70 returns 1
            H(cell + 1 * 12 + 6) = 0xffff;
            W(scene + 0x91) = 250; W(scene + 0x95) = 150;
            W(scene + 0xc1) = 5; // keep proximity tight so Actor 0 at (216,126) is out of range
        } else if (t == 2) {
            // Box drag mode=3 over in-bounds ground -> 0x4a3c70 returns 0xe (14)
            H(cell + 1 * 12 + 6) = 0xffff;
            W(0x6903e8) = 3;
            W(0x690438) = 195; W(0x69043c) = 115;
            W(0x690440) = 240; W(0x690444) = 145;
            W(scene + 0x91) = 250; W(scene + 0x95) = 150;
        } else {
            // Turn 3: hover Artifact 0 on cell 1 over in-bounds ground (1,0,0) -> hoverKind=3 -> 0x4a3c70 returns 0x11 (17)
            H(cell + 1 * 12 + 6) = 0;
            W(scene + 0xc1) = 5;
            W(scene + 0x91) = 250; W(scene + 0x95) = 142;
        }
    }
}

static void runPickTurn(U c, U t) {
    visit = t;
    configurePickTurn(c, t);
    observe(1, world, arm);
    observe(2, pool, 0);
    clearActorBoxMarks();
    observe(3, pool, 0);
    cells = 0;
    pickTraverse(scene);
    observe(7, world, arm);
    if (c == pDownstreamConsumer) {
        lastConsumerCursor = ((U (*)(void))0x4a3c70)();
        observe(23, 0x4a3c70, lastConsumerCursor);
    }
}

void pickStart(void) {
    assert(mmap((void*)base, end - base, PROT_READ | PROT_WRITE | PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)base);
    receive((Byte*)base, data - base);
    static U thread[1024];
    struct { U index, address, limit, flags; } segment = { ~0u, (U)thread, 0xfffff, 0x51 };
    int status;
    __asm__ volatile("int $0x80" : "=a"(status) : "0"(243), "b"(&segment) : "memory");
    assert(!status);
    unsigned short selector = (segment.index << 3) | 3;
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
    install();
    // Install neutral GetAsyncKeyState stub at IAT 0x5c5290 for 0x4a3c70.
    W(0x5c5290) = (U)stubGetAsyncKeyState;
    output("SM11", 4);
    static const U turnCounts[pCaseCount] = { 2, 2, 3, 2, 1, 4 };
    for (arm = pristine; arm <= omitted; ++arm) {
        if (arm == original) {
            probe(0x4f8741, 0x4f8960, (U)pickCell);
            probe(0x4f87ce, 0x4f8960, (U)pickCell);
        }
        for (scenario = 0; scenario < pCaseCount; ++scenario) {
            setupPickCase(scenario);
            for (U t = 0; t < turnCounts[scenario]; ++t) {
                runPickTurn(scenario, t);
            }
        }
    }
    finish(0);
}
