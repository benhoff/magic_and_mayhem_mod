// SM13. Unified guarded state-only scene pass composing SM03–SM12 and comparing
// multi-tick advancing World (0x46afc0) gameplay against original No-CD 40209ca7
// without original draw-queue submission.
#include "scene-spawn.c"
#include "../reconstruction/rendering/scene_guarded_pass.h"

enum GuardedCase {
    gAdvanceMovePick = 0,
    gSightEffectAndBox = 1,
    gOccludeRotateAndWater = 2,
    gArtifactTieAndRaiseDead = 3,
    gCaseCount = 4
};

enum {
    terrainBag = 0x795000,
    terrainHdr = 0x795100,
    terrainTbl = 0x795200,
    terrainSpr = 0x796000,
    artPool = 0x798000,
    artDefTbl = 0x798400,
    artDesc = 0x798600,
    artAsset = 0x798700,
    artBag = 0x798900,
    artHdr = 0x798940,
    artTbl = 0x798980,
    actorBag = 0x799000,
    actorHdr = 0x799100,
    actorTbl = 0x799200,
    actorSpr = 0x79a000,
    waterChan = 0x79b000,
    audioMgr = 0x79b040,
    vpRect = 0x79b080,
    descriptor2 = 0x760100,
    occMask = 0x7f0000,
    rotHelper = 0x689b80
};

static MnmSceneGuardedPass nativePass;
static MnmVisualHistorySlot gpHistory[8];
static MnmDrawU32 gpMarkers[8];
static MnmNativeBarEntry gpBars[8];
static MnmDrawU8 gpOccFlags[32];
static MnmDrawU8 gpOccMask[MNM_TERRAIN_OCC_MASK_BYTES];
static MnmTerrainQueueRow gpTerrainRows[64];

static U originalSwept;
static U lastCursor;
static U lastPlaceMask;
static U activeTick;
static U activeActorGen;
static int allowGuardedOwns;
static U gpAllocs;

static U gpAllocate(U size) {
    assert(gpAllocs < 16 && size <= 64);
    return 0x7e2000u + 64u * gpAllocs++;
}

static short __attribute__((stdcall)) stubGetAsyncKeyState(int vk) {
    (void)vk;
    return 0;
}
static U METHOD inactiveCheck(U self) { (void)self; return 0; }
static U METHOD acceptMove(U self, U x, U y, U z, U a, U b, U c, U* mode, U extra) {
    (void)self; (void)x; (void)y; (void)z; (void)a; (void)b; (void)c; (void)extra;
    *mode = 0;
    return 1;
}
static U METHOD moveRate(U self, U x, U y, U z, U a) {
    (void)self; (void)x; (void)y; (void)z; (void)a;
    return 192;
}
static U METHOD damageStub(U self, U a, U b) { (void)self; (void)a; (void)b; return 0; }
static void METHOD noDamageStub(U self, U a, U b, U c) {
    (void)self; (void)a; (void)b; (void)c;
}
static U METHOD adjustStub(U self, U index, U params, U* x, U* y, U* z) {
    (void)self; (void)index; (void)params; (void)x; (void)y; (void)z;
    return 1;
}

static int gpReadBytes(void* ctx, U p, void* dst, U n) {
    (void)ctx;
    if (p < data || p > end || n > end - p) return 0;
    memcpy(dst, (const void*)p, n);
    return 1;
}
static int gpWriteBytes(void* ctx, U p, const void* src, U n) {
    (void)ctx;
    if (p < data || p > end || n > end - p) return 0;
    memcpy((void*)p, src, n);
    return 1;
}
static int gpOwns(void* ctx, U sceneAddr) {
    (void)ctx;
    return allowGuardedOwns && arm == guarded && sceneAddr == scene &&
           W(pool) == actor && W(0x689498) == effect;
}
static int gpUnlinkEffect(void* ctx, U ep, U cellAddr) {
    (void)ctx;
    ((void (METHOD *)(U, U))0x49bd20)(ep, cellAddr);
    return 1;
}
static int gpCutEffect(void* ctx, U ep, U cellAddr) {
    (void)ctx;
    return ((U (METHOD *)(U, U))0x49a600)(ep, cellAddr) != 0u;
}
static int gpIsLocalActor(void* ctx, U a) {
    (void)ctx;
    return ((U (METHOD *)(U))0x506220)(a) != 0u;
}
static U gpFindCommander(void* ctx, U ownerTbl, U pl) {
    (void)ctx;
    return ((U (METHOD *)(U, U))0x466870)(ownerTbl, pl);
}
static int gpPropagateSight(void* ctx, U a, U fl, U pl, U src) {
    (void)ctx;
    ((void (METHOD *)(U, U, U, U))0x508ca0)(a, fl, pl, src);
    return 1;
}
static int gpRefreshActor(void* ctx, U a) {
    (void)ctx;
    ((void (METHOD *)(U))0x508a10)(a);
    return 1;
}
static int gpRefreshEffect(void* ctx, U e) {
    (void)ctx;
    ((void (METHOD *)(U))0x4945f0)(e);
    return 1;
}
static int gpRefreshRotHelper(void* ctx, U h, U nv) {
    (void)ctx;
    ((void (METHOD *)(U, U))0x556330)(h, nv);
    return 1;
}
static int gpApplyWaterVolume(void* ctx, int nonWaterCount) {
    (void)ctx;
    if (!W(scene + 0x1f9)) return 1;
    // Call real 0x4ff1d0 with nonWaterCount via scene+0x1f5 temporarily, then
    // restore scene+0x1f5 to 0 so PE32 water counter remains native-owned.
    U prev = W(scene + 0x1f5);
    W(scene + 0x1f5) = (U)nonWaterCount;
    ((void (METHOD *)(U))0x4ff1d0)(scene);
    W(scene + 0x1f5) = prev;
    return 1;
}

static MnmGuardedPassServices makeGuardedServices(void) {
    MnmGuardedPassServices s;
    s.mem.context = 0;
    s.mem.read = gpReadBytes;
    s.mem.write = gpWriteBytes;
    s.ownsReviewedInput = gpOwns;
    s.unlinkEffect = gpUnlinkEffect;
    s.cutEffect = gpCutEffect;
    s.isLocalActor = gpIsLocalActor;
    s.findCommander = gpFindCommander;
    s.propagateSight = gpPropagateSight;
    s.refreshActor = gpRefreshActor;
    s.refreshEffect = gpRefreshEffect;
    s.refreshRotHelper = gpRefreshRotHelper;
    s.applyWaterVolume = gpApplyWaterVolume;
    return s;
}

static void emitGuardedWitness(U receiver, U ordinal) {
    // Fixed 24-word native witness on phase 16.
    U w[5 + 24];
    memset(w, 0, sizeof(w));
    w[0] = scenario;
    w[1] = visit;
    w[2] = 16;
    w[3] = receiver;
    w[4] = ordinal;
    U* p = &w[5];
    p[0] = nativePass.cellsVisited;
    p[1] = nativePass.effectsUnlinked;
    p[2] = nativePass.occupancyRepaired;
    p[3] = nativePass.sightDiscoveries;
    p[4] = nativePass.actorsVisited;
    p[5] = nativePass.artifactsVisited;
    p[6] = nativePass.boxSelectedCount;
    p[7] = nativePass.lastSwept;
    p[8] = nativePass.lastCulled;
    p[9] = nativePass.occlusion.nonWaterCount;
    p[10] = ((U)gpOccFlags[0]) | ((U)gpOccFlags[1] << 8) |
            ((U)gpOccFlags[16] << 16) | ((U)gpOccFlags[17] << 24);
    p[11] = (U)nativePass.pick.hoverKind;
    p[12] = (U)nativePass.pick.groundX;
    p[13] = (U)nativePass.pick.groundY;
    p[14] = (U)nativePass.pick.groundZ;
    p[15] = nativePass.pick.pickedActor;
    p[16] = nativePass.pick.pickedArtifact;
    p[17] = gpHistory[0].hasTick;
    p[18] = gpHistory[0].entries[0].x;
    p[19] = nativePass.bars.count;
    p[20] = (U)nativePass.consumer.rotationApplied;
    p[21] = nativePass.consumer.newView;
    p[22] = (U)nativePass.consumer.hasWaterVolume;
    p[23] = (U)nativePass.consumer.waterVolumeDb;
    output((const char*)w, sizeof(w));
}

// Build a combined sprite (size 0x140) with valid RLE runs for 0x57dcf0/0x57ddb0
// AND optional diagonal occlusion stamp/coverage at +0x100/+0x110 for 0x5013c0.
static void buildComboSprite(U spr, int w, int h, int ox, int oy,
                             const Byte* runs, U runLen,
                             U covWord, U stampWord) {
    memset((void*)spr, 0, 0x140);
    W(spr + 0) = 0x140;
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
    if (covWord || stampWord) {
        W(spr + 32) = 0x100;
        W(spr + 36) = 0x110;
        B(spr + 0x100 + 1) = 2;
        B(spr + 0x100 + 2) = 0;
        B(spr + 0x100 + 3) = 0;
        W(spr + 0x100 + 4) = stampWord;
        W(spr + 0x100 + 8) = stampWord;
        W(spr + 0x110 + 0) = covWord;
        W(spr + 0x110 + 4) = covWord;
    }
}

// Exact original pre/post pass helpers matching 0x4fd280.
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

static void originalBeginOcclusion(void) {
    W(0x5e41b0) = 1;
    W(scene + 0x1f5) = 0;
    if (!W(map + 0x66ca) &&
        W(0x5e4558) == W(0x689969) &&
        W(0x5e455c) == W(0x68996d) &&
        W(0x5e4560) == W(scene + 0x61) &&
        W(0x5e4564) == W(scene + 0x31) &&
        W(0x5e4568) == W(scene + 0x65)) {
        W(0x5e41b0) = 0;
    } else {
        W(map + 0x66ce) = 0;
    }
}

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

static void originalSortAndSweep(void) {
    U q = scene + 0x229;
    ((void (METHOD *)(U))0x4fff60)(q);
    originalSwept = 0;
    if (B(0x5e140c) && (!W(map + 0x66ce) || W(map + 0x66ca))) {
        U maskPtr = W(q + 0x10);
        if (maskPtr) memset((void*)maskPtr, 0, W(0x6e8178));
        ((void (METHOD *)(U))0x5015f0)(q);
        originalSwept = 1;
        W(map + 0x66ce) = (W(q + 8) != W(q + 12)) ? 1u : 0u;
    }
}

static void originalEndOcclusion(void) {
    if (B(0x5e140c)) {
        W(0x5e4558) = W(0x689969);
        W(0x5e455c) = W(0x68996d);
        W(0x5e4560) = W(scene + 0x61);
        W(0x5e4564) = W(scene + 0x31);
        W(0x5e4568) = W(scene + 0x65);
    }
    W(map + 0x66ca) = 0;
}

static void originalRetireAndFinish(void) {
    // 0x4fd5af..0x4fd5c1: retire queue
    U rows = W(scene + 0x231);
    W(scene + 0x231) = 0;
    W(scene + 0x22d) = W(scene + 0x229);
    if (rows) memset((void*)W(scene + 0x229), 0, rows * 36u);
    // 0x4fd5c1..0x4fd5f4: cache update before deferred rotation
    originalEndOcclusion();
    // 0x4fd5fa..0x4fd603: clear active actor+0x6e4
    ((void (METHOD *)(U))0x52ab80)(pool);
    // 0x4fd604..0x4fd774: deferred CW or CCW rotation
    if (W(scene + 0x221)) {
        U nv = (W(scene + 0x31) + 1u) & 3u;
        W(scene + 0x31) = nv;
        W(scene + 0x23d) = nv;
        W(scene + 0x35) = 0;
        W(scene + 0x99) = 3;
        W(0x6e9850) = nv;
        U cap = W(0x6df180);
        for (U i = 0; i < cap; ++i) {
            U a = W(pool) + i * 0xe4bu;
            if (W(a + 4)) ((void (METHOD *)(U))0x508a10)(a);
        }
        W(0x5fed78) = nv;
        U ecap = W(0x6898dc);
        for (U i = 0; i < ecap; ++i) {
            U e = W(0x689498) + i * 0x22eu;
            if (W(e + 4)) ((void (METHOD *)(U))0x4945f0)(e);
        }
        ((void (METHOD *)(U, U))0x556330)(rotHelper, nv);
        W(scene + 0x221) = 0;
    } else if (W(scene + 0x225)) {
        U nv = (W(scene + 0x31) + 3u) & 3u;
        W(scene + 0x31) = nv;
        W(scene + 0x23d) = nv;
        W(scene + 0x35) = 0;
        W(scene + 0x99) = 3;
        W(0x6e9850) = nv;
        U cap = W(0x6df180);
        for (U i = 0; i < cap; ++i) {
            U a = W(pool) + i * 0xe4bu;
            if (W(a + 4)) ((void (METHOD *)(U))0x508a10)(a);
        }
        W(0x5fed78) = nv;
        U ecap = W(0x6898dc);
        for (U i = 0; i < ecap; ++i) {
            U e = W(0x689498) + i * 0x22eu;
            if (W(e + 4)) ((void (METHOD *)(U))0x4945f0)(e);
        }
        ((void (METHOD *)(U, U))0x556330)(rotHelper, nv);
        W(scene + 0x225) = 0;
    }
    // 0x4fd255: ambient water audio when enabled
    if (W(scene + 0x75) && W(scene + 0x1f9)) {
        ((void (METHOD *)(U))0x4ff1d0)(scene);
    }
}

static void METHOD guardedCell(U self) {
    U here = W(scene + 0x79);
    assert(self == scene && inTraversal);
    if (arm == original) {
        ((void (METHOD *)(U))0x4f8960)(self);
    } else if (arm == guarded) {
        U totalCells = W(map + 4) * W(map + 8) * W(map + 12);
        assert(here >= cell && here < cell + totalCells * 12u && (here - cell) % 12u == 0u);
        U idx = (here - cell) / 12u;
        U cx = W(scene + 0x7d);
        U cy = W(scene + 0x81);
        U cz = W(scene + 0x85);
        U lightOff = W(0x6cb942 + cy * 4u) + W(0x6cb8c2 + (cz >> 1) * 4u) + cx;
        int light = (int)(signed char)B(W(0x6c5c5c) + lightOff);

        MnmGuardedCellVisitParams cp;
        memset(&cp, 0, sizeof(cp));
        cp.cellAddr = here;
        cp.cellIndex = idx;
        cp.cellX = cx;
        cp.cellY = cy;
        cp.level = cz;
        cp.anchorX = (int)W(scene + 0x89);
        cp.anchorY = (int)W(scene + 0x8d);
        cp.terrainCatalog = W(0x65660c);
        cp.terrainBag = W(scene + 0x2d);
        cp.basePriority = (int)W(scene + 0x9d);
        cp.light = light;
        cp.layerRamp = (int)W(scene + 0xb1);
        cp.shadeQuantum = (int)W(0x5e41ac);
        cp.palette = H(scene + 0xa9);
        cp.concealMode = W(scene + 0x6d);
        cp.concealPlayer = W(scene + 0x65);
        cp.actorPoolAddr = pool;
        cp.effectPoolAddr = 0x689498u;
        cp.artPoolAddr = 0x6b1248u;
        cp.artDefTable = artDefTbl;
        cp.artBag = 0u;
        cp.actorBag = actorBag;
        cp.artView = W(0x6e9850);
        cp.wrap = 0;
        cp.generation = activeActorGen;
        cp.allowRepeat = 0;
        cp.suppress6899c9 = W(0x6899c9);
        cp.ownerTableAddr = MNM_PICK_ADDR_PLAYER_TABLE;
        cp.typeTableAddr = 0x6a5f80u;
        cp.table5e586cAddr = 0x5e586cu;

        MnmGuardedPassServices svc = makeGuardedServices();
        assert(mnm_guarded_pass_visit_cell(svc, &nativePass, &cp) == MNM_VISIT_ADVANCED);
    }
    cells++;
}

static void METHOD guardedTraverse(U self) {
    assert(self == scene && !inTraversal);
    if (arm == pristine || arm == original) {
        clearActorBoxMarks();
        originalBeginPick();
        originalBeginOcclusion();
    } else if (arm == guarded) {
        MnmGuardedPassServices svc = makeGuardedServices();
        // Side-effect-free guard refusals before entering frame (phase 14).
        allowGuardedOwns = 0;
        assert(mnm_guarded_pass_begin_frame(
                   svc, &nativePass, scene, map, pool,
                   activeTick, W(0x689969), W(0x68996d),
                   W(scene + 0x61), W(scene + 0x31), W(0x644520),
                   (int)W(scene + 0x91), (int)W(scene + 0x95), (int)W(scene + 0xc1),
                   W(0x6903e8), (int)W(0x690438), (int)W(0x69043c),
                   (int)W(0x690440), (int)W(0x690444),
                   B(0x5e140c) != 0, W(scene + 0x75) != 0,
                   W(W(scene + 0x21) + 0x7f0), W(0x5e1404), 1) == MNM_VISIT_REFUSED);
        allowGuardedOwns = 1;
        // Invalid view >= 4 refuses side-effect free.
        assert(mnm_guarded_pass_begin_frame(
                   svc, &nativePass, scene, map, pool,
                   activeTick, W(0x689969), W(0x68996d),
                   W(scene + 0x61), 4u, W(0x644520),
                   (int)W(scene + 0x91), (int)W(scene + 0x95), (int)W(scene + 0xc1),
                   W(0x6903e8), (int)W(0x690438), (int)W(0x69043c),
                   (int)W(0x690440), (int)W(0x690444),
                   B(0x5e140c) != 0, W(scene + 0x75) != 0,
                   W(W(scene + 0x21) + 0x7f0), W(0x5e1404), 1) == MNM_VISIT_REFUSED);
        // Finish before begin refuses side-effect free.
        assert(mnm_guarded_pass_finish_frame(
                   svc, &nativePass, scene, pool, 0x689498u, rotHelper,
                   W(0x689969), W(0x68996d), W(0x6de6d5) != 0,
                   W(0x65660c), W(scene + 0x2d)) == MNM_VISIT_REFUSED);
        observe(14, self, 0);

        assert(mnm_guarded_pass_begin_frame(
                   svc, &nativePass, scene, map, pool,
                   activeTick, W(0x689969), W(0x68996d),
                   W(scene + 0x61), W(scene + 0x31), W(0x644520),
                   (int)W(scene + 0x91), (int)W(scene + 0x95), (int)W(scene + 0xc1),
                   W(0x6903e8), (int)W(0x690438), (int)W(0x69043c),
                   (int)W(0x690440), (int)W(0x690444),
                   B(0x5e140c) != 0, W(scene + 0x75) != 0,
                   W(W(scene + 0x21) + 0x7f0), W(0x5e1404), 1) == MNM_VISIT_ADVANCED);
    }

    inTraversal = 1;
    ((void (METHOD *)(U, U))0x4f83f0)(self, viewport);
    inTraversal = 0;
    U expectedCells = W(0x6c549c) * 4u;
    assert(cells == (arm == pristine ? 0u : expectedCells));

    if (arm == pristine || arm == original) {
        originalResolveHover();
        originalSortAndSweep();
        originalRetireAndFinish();
    } else if (arm == guarded) {
        // Out-of-bounds cell index refusal while frame is active.
        MnmGuardedCellVisitParams badCp;
        memset(&badCp, 0, sizeof(badCp));
        badCp.cellAddr = cell;
        badCp.cellIndex = 99u;
        MnmGuardedPassServices svc = makeGuardedServices();
        assert(mnm_guarded_pass_visit_cell(svc, &nativePass, &badCp) == MNM_VISIT_REFUSED);

        assert(mnm_guarded_pass_finish_frame(
                   svc, &nativePass, scene, pool, 0x689498u, rotHelper,
                   W(0x689969), W(0x68996d), W(0x6de6d5) != 0,
                   W(0x65660c), W(scene + 0x2d)) == MNM_VISIT_ADVANCED);
        emitGuardedWitness(self, (U)nativePass.pick.hoverKind);
    }
    observe(6, self, W(0x6a5134));
}

static U probePlacementMask(U z) {
    U mask = 0;
    for (U x = 0; x < 2; ++x) {
        U ok = ((U (METHOD *)(U, U, U, U, U, U, U))0x4f13f0)(map, x, 0, z, 1, 1, 0xfffe);
        if (ok) mask |= (1u << x);
    }
    return mask;
}

static U probeCursor(void) {
    W(0x5e1740) = 0x16;
    return ((U (*)(void))0x4a3c70)();
}

static void initGuardedActor(U slot, U x, U y, U z, U owner, U hp, U descAddr, U sightVal) {
    U a = actor + slot * 0xe4bu;
    memset((void*)a, 0, 0xe4b);
    ((void (METHOD *)(U, U))0x5060a0)(a, slot);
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
    W(a + 0xc8) = descAddr;
    W(a + 0xcc) = asset;
    W(a + 0xcf7) = style;
    W(a + 0xe4) = hp;
    W(a + 0x174) = owner;
    W(a + 0x24 + 0 * 4) = sightVal;
    W(a + 0x24 + 1 * 4) = 30;
    W(a + 0x24 + 2 * 4) = 30;
    W(a + 0x5ec) = 1;
    W(a + 0x600) = (U)neutral;
    W(a + 0x608) = 0;
    W(a + 0x60c) = 0;
    W(a + 0x750) = 1;
    W(a + 0xcff) = 100;
    W(a + 0x8e9) = ~0u;
    W(a + 0x5e8) = ~0u;
    for (U k = 0; k < 9; ++k) W(a + 0x754 + k * 4) = ~0u;
}

static void prepareGuardedBase(U levels) {
    prepare();
    for (U z = 0; z < 500; ++z) W(0x6e818c + z * 4) = (z * 82u) / 100u;

    W(scene + 0x21) = map;
    W(scene + 0x25) = map;
    W(scene + 0x2d) = terrainBag;
    W(scene + 0x235) = 48;
    W(scene + 0x239) = occMask;
    W(scene + 0x31) = 0;
    W(scene + 0x23d) = 0;
    W(scene + 0x61) = levels;
    W(scene + 0x65) = 1;
    W(scene + 0x6d) = 1; // draw & pick creatures enabled
    W(scene + 0x75) = 0; // water off unless scenario enables it
    W(scene + 0x11) = 200;
    W(scene + 0x15) = 120;
    W(scene + 0xc1) = 40;
    W(scene + 0x1f5) = 0;
    W(scene + 0x1f9) = 0;
    W(scene + 0x221) = 0;
    W(scene + 0x225) = 0;

    W(viewport + 0) = 0;
    W(viewport + 4) = 0;
    W(viewport + 8) = 500;
    W(viewport + 12) = 400;

    B(0x5e140c) = 0;
    W(0x5e1404) = 0;
    W(0x5e41ac) = 1;
    W(0x5e41b0) = 1;
    W(0x644520) = 0;
    W(0x6903e8) = 1;
    W(0x5e1740) = 0x16;
    W(0x6e9850) = 0;
    W(0x5fed78) = 0;
    W(0x6de6d5) = 0;
    W(0x6db8d2) = 0;
    W(0x6e8178) = MNM_TERRAIN_OCC_MASK_BYTES;
    W(0x6e8188) = 0;
    W(0x6c5494) = 4;
    W(0x6c5498) = 4;
    W(0x6c549c) = levels;
    W(map + 0x7f0) = 0;
    W(map + 0x66ca) = 0;
    W(map + 0x66ce) = 0;
    W(0x6cb942 + 0) = 0;
    W(0x6cb942 + 4) = 4;
    W(0x6cb942 + 8) = 8;
    W(0x6cb942 + 12) = 12;
    W(0x6cb8c2 + 0) = 0;
    W(0x6cb8c2 + 4) = 16;

    // Clear occlusion cache globals
    W(0x5e4558) = ~0u;
    W(0x5e455c) = ~0u;
    W(0x5e4560) = ~0u;
    W(0x5e4564) = ~0u;
    W(0x5e4568) = ~0u;

    // Clear map cells across all levels
    for (U i = 0; i < levels * 16u; ++i) {
        U c = cell + i * 12u;
        H(c + 0) = 1; // Def 1: solid terrain
        H(c + 2) = 0xffff;
        H(c + 4) = 0xffff;
        H(c + 6) = 0xffff;
        H(c + 8) = 0;
        H(c + 10) = 0;
    }

    // Terrain sprite bag (frames 0..4 at terrainSpr + f * 0x140)
    W(terrainBag + 0) = terrainHdr;
    W(terrainBag + 8) = terrainTbl;
    W(terrainBag + 12) = terrainSpr;
    W(terrainHdr + 12) = 4;
    for (U f = 0; f < 5; ++f) W(terrainTbl + f * 4) = f * 0x140u;

    static const Byte solidRuns[] = { 0, 32 };
    // Frame 1: solid pickable tile without occlusion mask
    buildComboSprite(terrainSpr + 1 * 0x140, 32, 24, 0, 0, solidRuns, sizeof(solidRuns), 0, 0);
    // Frame 2: solid pickable tile WITH opaque occlusion stamp + coverage
    buildComboSprite(terrainSpr + 2 * 0x140, 32, 24, 0, 0, solidRuns, sizeof(solidRuns), 0xf0000000u, 0xf0000000u);
    // Frame 3: water overlay sprite
    buildComboSprite(terrainSpr + 3 * 0x140, 32, 24, 0, 0, solidRuns, sizeof(solidRuns), 0, 0);

    U cat = W(0x65660c);
    memset((void*)cat, 0, 6 * 356);
    for (U d = 0; d < 6; ++d) W(cat + d * 356 + 0xc8) = ~0u; // non-crushable terrain
    W(cat + 0x1e8) = 3; // water overlay frame index
    // Def 1: solid non-water terrain across all 4 views
    for (U v = 0; v < 4; ++v) W(cat + 1 * 356 + 0x84 + v * 4) = 1;
    // Def 2: opaque occluder non-water terrain across all 4 views
    for (U v = 0; v < 4; ++v) W(cat + 2 * 356 + 0x84 + v * 4) = 2;
    // Def 3: water terrain (def+0xa8 & 0x20) across all 4 views
    for (U v = 0; v < 4; ++v) W(cat + 3 * 356 + 0x84 + v * 4) = 2;
    B(cat + 3 * 356 + 0xa8) = 0x20;

    // Actor sprite bag, animation table, discovery buffer, style & definition
    W(0x6f2a94) = animations;
    W(0x65b250) = 1;
    W(0x65b250 + 0x936) = discovery;
    W(style) = 3;
    W(style + 120) = W(style + 240) = W(style + 360) = ~0u;
    W(definition) = 7;
    W(definition + 8) = 1;
    W(definition + 12) = 1;
    W(definition + 24) = 50;
    W(definition + 0x74) = ~0u;
    W(asset + 4) = W(script + 4) = 0x7e3000;
    W(asset + 8) = descriptor;
    W(script + 8) = 0x7e3100;
    W(0x7e3100) = 6;
    W(asset + 0x110) = actorBag;
    W(0x7e3000 + 0) = 0;
    W(0x7e3000 + 4) = 0;
    W(0x7e3000 + 8) = 0;
    W(0x7e3000 + 12) = 0;
    W(actorBag + 0) = actorHdr;
    W(actorBag + 8) = actorTbl;
    W(actorBag + 12) = actorSpr;
    W(actorHdr + 12) = 3;
    for (U f = 0; f < 4; ++f) W(actorTbl + f * 4) = f * 0x140u;
    buildComboSprite(actorSpr + 1 * 0x140, 32, 24, 0, 0, solidRuns, sizeof(solidRuns), 0, 0);
    W(0x6593e0 + 0) = actorHdr;
    W(0x6593e0 + 8) = actorTbl;
    W(0x6593e0 + 12) = actorSpr;
    W(0x6de0e8 + 36 * 7 + 0) = actorHdr;
    W(0x6de0e8 + 36 * 7 + 8) = actorTbl;
    W(0x6de0e8 + 36 * 7 + 12) = actorSpr;

    W(descriptor + 4) = 1; W(descriptor + 8) = 0; W(descriptor + 12) = 0;
    W(descriptor2 + 4) = 1; W(descriptor2 + 8) = 0; W(descriptor2 + 12) = 0;

    // Artifact pool & bag
    W(0x6b1248) = artPool;
    W(0x6b124c) = 4;
    W(0x6b1250) = artDefTbl;
    W(0x6b1254) = 8;
    W(artAsset + 0x110) = artBag;
    W(artBag + 0) = artHdr;
    W(artBag + 8) = artTbl;
    W(artBag + 12) = terrainSpr;
    W(artHdr + 12) = 4;
    for (U f = 0; f < 5; ++f) W(artTbl + f * 4) = f * 0x140u;
    W(artDesc + 4) = 1; W(artDesc + 8) = 0; W(artDesc + 12) = 0;

    // Actor / effect pools
    W(pool + 0) = actor;
    W(pool + 4) = 4;
    W(pool + 0x228) = 1;
    W(0x6df180) = 1;
    W(0x689498) = effect;
    W(0x68949c) = 2;
    W(0x6898dc) = 0;
    W(rotHelper + 0x8d) = 0;
    W(rotHelper + 0xc5) = 0;

    // Player 0 active with commander slot 0 (overridden in scenario 3 to slot 1)
    memset((void*)0x643a80u, 0, 0x154 * 4);
    W(0x643a80u + 0) = 1;
    W(0x643a80u + 0x0c) = 0;

    // Water channel & audio manager (audioMgr+0x1c = 0 skips DirectSound COM after writing 0x6e8188)
    memset((void*)waterChan, 0, 0x40);
    memset((void*)audioMgr, 0, 0x40);
    W(0x6f437c) = audioMgr;

    // Reset native guarded pass
    gpAllocs = 0;
    MnmClipRect vp = {0, 0, 640, 480};
    assert(mnm_guarded_pass_init(&nativePass, gpHistory, 8, gpMarkers, 8,
                                 gpBars, 8, gpOccFlags, 32, gpOccMask,
                                 MNM_TERRAIN_OCC_MASK_BYTES, gpTerrainRows, 64, vp));
    activeActorGen = 1;
    assert(mnm_visual_history_bind(&nativePass.history, 0u, activeActorGen));
}

static void runAdvanceMovePick(void) {
    prepareGuardedBase(1);
    W(pool + 0x228) = 0;
    W(0x6df180) = 0;
    memset((void*)actor, 0, 0xe4b);
    ((void (METHOD *)(U, U))0x5060a0)(actor, 0);
    W(0x643a80u + 0) = 1;
    W(0x643a80u + 12) = W(request + 0x44) = W(request + 0x48) = ~0u;
    W(request + 8) = 1;
    W(request + 12) = 0;
    W(request + 16) = 0;
    assert(spawn(request) == 1);
    W(0x6df180) = 1;
    W(actor + 0x600) = (U)neutral;
    W(actor + 0x5ec) = 1;
    W(actor + 0xcf7) = style;
    W(actor + 0xcc) = asset;
    W(actor + 0xb4) = descriptor;
    W(actor + 0xc8) = descriptor;
    W(actor + 0x174) = 0;
    W(actor + 0x24 + 0) = 30;
    W(actor + 0x750) = 1;
    W(actor + 0xcff) = 100;
    W(actor + 0x8e9) = ~0u;
    W(actor + 0x5e8) = ~0u;
    for (U k = 0; k < 9; ++k) W(actor + 0x754 + k * 4) = ~0u;

    // Reserve westbound step to (0, 0, 0) via real 0x50fae0 + 0x510010 (SM07/SM08)
    ((void (METHOD *)(U, U, U, U))0x50fae0)(actor, 0, 0, 0);
    W(actor + 0xb8b) = 1;
    W(actor + 0x688) = 0;
    W(actor + 0x977) = 1;
    W(actor + 0x97b) = 2;
    U dest = actor + 0x97f + 28;
    memset((void*)dest, 0, 28);
    W(dest + 12) = 6;
    W(actor + 0x97f) = 3;
    ((void (METHOD *)(U))0x510010)(actor);
    W(actor + 0x5ec) = 1; // keep selector 1 so bit-0 repair triggers on tick 0!
    W(actor + 0x600) = (U)neutral;
    W(actor + 0x604) = 0;

    // Deliberately drop occupancy bit 0 on (1,0,0) before tick 0!
    H(cell + 12 + 10) &= ~1u;

    for (visit = 0; visit < 3; ++visit) {
        activeTick = visit + 1;
        if (visit == 0) {
            // Aim at cell (1,0,0) anchor (232, 136) where actor sits -> creature hover
            W(scene + 0x91) = 240;
            W(scene + 0x95) = 144;
        } else if (visit == 1) {
            // Complete westbound step to (0,0,0); aim mouse at ground (1,0,0)
            ((void (METHOD *)(U))0x512460)(actor);
            W(actor + 20) = 0; W(actor + 24) = 0; W(actor + 28) = 0;
            W(scene + 0x91) = 240;
            W(scene + 0x95) = 144;
        } else {
            // Release actor cleanly before tick 2
            ((void (METHOD *)(U))0x506d30)(actor);
            W(scene + 0x91) = 240;
            W(scene + 0x95) = 144;
        }
        cells = 0;
        W(0x6e1f00) = 0;
        B(world + 0x100b2) = 0;
        observe(1, world, arm);
        advance(world);
        lastPlaceMask = probePlacementMask(0);
        lastCursor = probeCursor();
        observe(7, world, (lastPlaceMask << 16) | (lastCursor & 0xffffu));
    }
}

static void runSightEffectAndBox(void) {
    prepareGuardedBase(1);
    // Actor 0 at (1,0,0), initially UNSIGHTED (sight == 0), active target marker (+0x6e4 = 3),
    // stale box mark (+0x74 = 1).
    initGuardedActor(0, 1, 0, 0, 0, 50, descriptor, 0);
    W(actor + 0x6e4) = 3;
    W(actor + 0x74) = 1;
    H(cell + 12 + 4) = 0;
    H(cell + 12 + 10) = 1;

    // Stale inactive effect 0 linked at cell (0,0,0) -> must unlink via 0x49bd20!
    memset((void*)effect, 0, 0x22e);
    W(effect + 0) = 0;
    W(effect + 4) = 0; // inactive -> stale
    W(effect + 0x24) = 0x689498;
    H(effect + 0x1a0) = 0xffff;
    H(cell + 2) = 0;

    for (visit = 0; visit < 2; ++visit) {
        activeTick = visit + 1;
        if (visit == 0) {
            W(0x6903e8) = 1; // normal mode
            W(scene + 0x91) = 240;
            W(scene + 0x95) = 144;
        } else {
            W(actor + 0x74) = 0; // fresh drag baseline across all arms
            W(0x6903e8) = 3; // mode 3: box select covering actor at (232,136)+(32x24)
            W(0x690438) = 225;
            W(0x69043c) = 130;
            W(0x690440) = 270;
            W(0x690444) = 170;
            W(scene + 0x91) = 240; // in-bounds ground so 0x4a3c70 returns 14!
            W(scene + 0x95) = 144;
        }
        cells = 0;
        W(0x6e1f00) = 0;
        B(world + 0x100b2) = 0;
        observe(1, world, arm);
        advance(world);
        lastPlaceMask = probePlacementMask(0);
        lastCursor = probeCursor();
        observe(7, world, (lastPlaceMask << 16) | (lastCursor & 0xffffu));
    }
}

static void runOccludeRotateAndWater(void) {
    prepareGuardedBase(2);
    B(0x5e140c) = 1; // enable reverse visibility occlusion sweep
    W(scene + 0x75) = 1; // enable water layer
    W(map + 0x7f0) = 1; // water layer = level 1
    W(scene + 0x1f9) = waterChan; // ambient water audio enabled!

    // Level 1 cells: use Def 2 (opaque occluder non-water) on all 4 visited cells
    // -> 4 non-water cells initially, occlusion sweeps cleanly.
    for (U y = 0; y < 2; ++y) {
        for (U x = 0; x < 2; ++x) {
            H(cell + (16u + y * 4u + x) * 12u + 0) = 2;
        }
    }

    // Active actor 0 at (0,0,1) so deferred rotation refreshes actor+0x60c via 0x508a10!
    initGuardedActor(0, 0, 0, 1, 0, 50, descriptor, 30);
    H(cell + 16 * 12 + 4) = 0;
    H(cell + 16 * 12 + 10) = 1;

    W(scene + 0x91) = 208;
    W(scene + 0x95) = 128;

    for (visit = 0; visit < 3; ++visit) {
        activeTick = visit + 1;
        if (visit == 0) {
            // Queue deferred CW rotation (0 -> 1)
            W(scene + 0x221) = 1;
            W(scene + 0x225) = 0;
        } else if (visit == 1) {
            // No rotation queued; steady view 1
            W(scene + 0x221) = 0;
            W(scene + 0x225) = 0;
        } else {
            // Dirty terrain edit: convert cell (1,0,1) to water Def 3 (nonWaterCount drops 4 -> 3)
            // and queue deferred CCW rotation (1 -> 0)!
            H(cell + (16u + 1u) * 12u + 0) = 3;
            W(map + 0x66ca) = 1;
            if (arm == guarded) mnm_terrain_occ_mark_dirty(&nativePass.occlusion);
            W(scene + 0x221) = 0;
            W(scene + 0x225) = 1;
        }
        cells = 0;
        W(0x6e1f00) = 0;
        B(world + 0x100b2) = 0;
        observe(1, world, arm);
        advance(world);
        lastPlaceMask = probePlacementMask(1);
        lastCursor = probeCursor();
        observe(7, world, (lastPlaceMask << 16) | (lastCursor & 0xffffu));
    }
}

static void runArtifactTieAndRaiseDead(void) {
    prepareGuardedBase(1);
    // Slot 0: DEAD actor at (1,0,0) (hp == 0)
    initGuardedActor(0, 1, 0, 0, 0, 0, descriptor, 30);
    // Slot 1: Living selected wizard at (3,3,0) outside camera window, owning Raise Dead + artifact pickup
    initGuardedActor(1, 3, 3, 0, 0, 50, descriptor2, 30);
    W(actor + 0xe4bu + 0x68) = 1; // selected so 0x4a3c70 returns 17 (pickup artifact)
    W(0x6e984c) = 1;
    W(artDefTbl + 1 * 0x20 + 0x14) = 1; // pickupFlag = 1
    B(0x6a6500 + 7 * 0x5c9) = 0x02;     // carrier capability bit 0x2
    W(pool + 0x228) = 2;
    W(0x6df180) = 2;
    W(0x643a80u + 0x0c) = 1; // local player's wizard is slot 1

    H(cell + 12 + 4) = 0;
    H(cell + 12 + 10) = 1;

    // Active artifact 0 at cell (0,0,0)
    U ap = artPool;
    memset((void*)ap, 0, 0x7e);
    W(ap + 0) = 0;
    W(ap + 4) = 1;
    W(ap + 8) = 0;
    W(ap + 12) = 0;
    W(ap + 16) = 0;
    W(ap + 0x24) = 0x6b1248;
    H(ap + 0x28) = 0xffff;
    W(ap + 0x2a) = 1;
    W(ap + 0x32) = artDesc;
    W(ap + 0x4a) = artAsset;
    W(ap + 0x5e) = 2;
    H(cell + 6) = 0;

    U wiz = actor + 0xe4bu;
    for (visit = 0; visit < 2; ++visit) {
        activeTick = visit + 1;
        if (visit == 0) {
            // Wizard spell 0 (not Raise Dead); mouse within 30px of artifact at (200,120)
            W(wiz + 0x5e8) = 0;
            W(wiz + 0x570) = 0;
            W(scene + 0x91) = 210;
            W(scene + 0x95) = 124;
        } else {
            // Wizard selects spell 52 (Raise Dead); mouse over dead actor at (232,136)
            W(wiz + 0x5e8) = 0;
            W(wiz + 0x570) = 52;
            W(scene + 0x91) = 240;
            W(scene + 0x95) = 144;
        }
        cells = 0;
        W(0x6e1f00) = 0;
        B(world + 0x100b2) = 0;
        observe(1, world, arm);
        advance(world);
        lastPlaceMask = probePlacementMask(0);
        lastCursor = probeCursor();
        observe(7, world, (lastPlaceMask << 16) | (lastCursor & 0xffffu));
    }
}

void guardedPassStart(void) {
    assert(mmap((void*)base, end - base, PROT_READ | PROT_WRITE | PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)base);
    receive((Byte*)base, data - base);
    static U thread[1024];
    struct { U index, address, limit, flags; } segment = {~0u, (U)thread, 0xfffff, 0x51};
    int status;
    __asm__ volatile("int $0x80" : "=a"(status) : "0"(243), "b"(&segment) : "memory");
    assert(!status);
    unsigned short selector = (segment.index << 3) | 3;
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));

    install();
    // Re-enable real actor/effect World maintenance and movement isolation probes
    probe(0x46b735, (U)neutral, 0x509e50);
    probe(0x46b805, (U)neutral, 0x4970e0);
    probe(0x506120, 0x597850, (U)gpAllocate);
    probe(0x50615c, 0x597850, (U)gpAllocate);
    probe(0x50617a, 0x597850, (U)gpAllocate);
    isolate();
    probe(0x510ebf, 0x516ee0, (U)inactiveCheck);
    probe(0x51120e, 0x514360, (U)acceptMove);
    probe(0x5110ab, 0x505840, (U)moveRate);
    probe(0x511168, 0x505840, (U)moveRate);
    probe(0x51153a, 0x505840, (U)moveRate);
    probe(0x5115bd, 0x464cb0, (U)two);
    probe(0x5101d8, 0x50ed80, (U)inactiveCheck);
    probe(0x510274, 0x513c20, (U)damageStub);
    probe(0x510285, 0x514860, (U)noDamageStub);
    probe(0x510352, 0x4f5230, (U)adjustStub);

    // Replace traverse with our unified guarded/original scene pass
    probe(0x46bbd3, (U)traverse, (U)guardedTraverse);
    // Stub IAT GetAsyncKeyState at 0x5c5290 for real 0x4a3c70 cursor query
    W(0x5c5290) = (U)stubGetAsyncKeyState;

    output("SM13", 4);
    for (arm = pristine; arm <= omitted; ++arm) {
        if (arm == original) {
            probe(0x4f8741, 0x4f8960, (U)guardedCell);
            probe(0x4f87ce, 0x4f8960, (U)guardedCell);
        }
        for (scenario = 0; scenario < gCaseCount; ++scenario) {
            if (scenario == gAdvanceMovePick) runAdvanceMovePick();
            else if (scenario == gSightEffectAndBox) runSightEffectAndBox();
            else if (scenario == gOccludeRotateAndWater) runOccludeRotateAndWater();
            else if (scenario == gArtifactTieAndRaiseDead) runArtifactTieAndRaiseDead();
        }
    }
    finish(0);
}
