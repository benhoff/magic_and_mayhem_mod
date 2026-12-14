// SM10. Compare original terrain absent-layer flags, reverse visibility (5015f0)
// and occlusion cache/mask against native-owned state outside PE32 memory.
#include "scene-spawn.c"
#include "../reconstruction/rendering/scene_terrain_occlusion.h"

enum TerrainCase {
    tAbsentLayers = 0,
    tOccludeSkip = 1,
    tUnoccludeTall = 2,
    tCapacityBoundary = 3,
    tCutConceal = 4,
    tGameplayBits = 5,
    tCaseCount = 6
};

enum {
    terrainBag = 0x795000,
    terrainHdr = 0x795100,
    terrainTbl = 0x795200,
    terrainSpr = 0x796000,
    occMask = 0x7f0000
};

static MnmDrawU8 nativeCellFlags[16];
static MnmDrawU8 nativeOccMask[MNM_TERRAIN_OCC_MASK_BYTES];
static MnmTerrainOcclusionState nativeOcc;
static MnmTerrainQueueRow nativeQueue[24];
static U nativeQueueCount;
static U nativeSwept, nativeCulled;
static U originalSwept;

static int readTerrainBytes(void* ctx, U p, void* dst, U n) {
    (void)ctx;
    if (p < data || p > end || n > end - p) return 0;
    memcpy(dst, (const void*)p, n);
    return 1;
}
static int refuseTerrainWrites(void* ctx, U p, const void* src, U n) {
    (void)ctx; (void)p; (void)src; (void)n;
    return 0;
}
static MnmCreatureDrawMemory terrainReadOnly(void) {
    MnmCreatureDrawMemory m = { 0, readTerrainBytes, refuseTerrainWrites };
    return m;
}

static void emitTerrainWitness(U receiver, U ordinal) {
    // Fixed 96-word native witness on phase 16.
    // [0..7] metadata + packed cellFlags[0..15]
    // [8..91] up to 14 rows * 6 words (depth, sprite, x, y, kind, cellIndex)
    // [92..95] reserved/cache
    U w[5 + 96];
    memset(w, 0, sizeof(w));
    w[0] = scenario;
    w[1] = visit;
    w[2] = 16;
    w[3] = receiver;
    w[4] = ordinal;
    U* p = &w[5];
    p[0] = nativeOcc.forceVisible;
    p[1] = nativeOcc.mapDirty;
    p[2] = nativeOcc.visibilityComplete;
    p[3] = nativeSwept;
    p[4] = nativeCulled;
    p[5] = nativeOcc.nonWaterCount;
    p[6] = nativeQueueCount;
    p[7] = nativeOcc.hasCache;
    for (U g = 0; g < 4; ++g) {
        p[8 + g] = ((U)nativeCellFlags[g * 4 + 0]) |
                   ((U)nativeCellFlags[g * 4 + 1] << 8) |
                   ((U)nativeCellFlags[g * 4 + 2] << 16) |
                   ((U)nativeCellFlags[g * 4 + 3] << 24);
    }
    U rows = nativeQueueCount < 14 ? nativeQueueCount : 14;
    for (U i = 0; i < rows; ++i) {
        U b = 12 + i * 6;
        p[b + 0] = (U)nativeQueue[i].depth;
        p[b + 1] = nativeQueue[i].sprite;
        p[b + 2] = (U)nativeQueue[i].x;
        p[b + 3] = (U)nativeQueue[i].y;
        p[b + 4] = nativeQueue[i].kind;
        p[b + 5] = nativeQueue[i].cellIndex;
    }
    output((const char*)w, sizeof(w));
}

// Exact 004fd091..004fd0fc view/dirty cache check.
static void originalBeginOcclusion(void) {
    W(0x5e41b0) = 1;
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

// Exact 004fd3cc..004fd42e sort + reverse visibility + map+66ce update.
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

// Exact 004fd5c1..004fd5fa cache update + 004fd24f dirty clear.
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

static void METHOD terrainCell(U self) {
    U here = W(scene + 0x79);
    assert(self == scene && inTraversal && cells < 4);
    observe(4, here, cells);
    if (arm == original) {
        ((void (METHOD *)(U))0x4f8960)(self);
    } else if (arm == guarded) {
        assert(here >= cell && here < cell + 16 * 12 && (here - cell) % 12 == 0);
        U idx = (here - cell) / 12;
        U lightOff = W(0x6cb942 + W(scene + 0x81) * 4) +
                     W(0x6cb8c2 + (W(scene + 0x85) >> 1) * 4) + W(scene + 0x7d);
        int light = (int)(signed char)B(W(0x6c5c5c) + lightOff);

        // Guard refusal check on first visited cell: invalid view >= 4 refuses side-effect free.
        if (cells == 0) {
            MnmTerrainQueueRow dummy[4];
            U dc = 0; int da = 0;
            assert(!mnm_terrain_occ_visit_cell(
                terrainReadOnly(), &nativeOcc, here, idx,
                W(scene + 0x7d), W(scene + 0x81), W(scene + 0x85),
                4u, W(scene + 0x61), W(scene + 0x6d), W(scene + 0x65),
                W(0x65660c), W(scene + 0x2d),
                (int)W(scene + 0x89), (int)W(scene + 0x8d), (int)W(scene + 0x9d),
                light, (int)W(scene + 0xb1), (int)W(0x5e41ac), H(scene + 0xa9),
                W(scene + 0x75), W(W(scene + 0x21) + 0x7f0), W(0x5e1404),
                dummy, &dc, &da));
            // Out-of-range cell index also refuses cleanly.
            assert(!mnm_terrain_occ_visit_cell(
                terrainReadOnly(), &nativeOcc, here, 99u,
                W(scene + 0x7d), W(scene + 0x81), W(scene + 0x85),
                W(scene + 0x31), W(scene + 0x61), W(scene + 0x6d), W(scene + 0x65),
                W(0x65660c), W(scene + 0x2d),
                (int)W(scene + 0x89), (int)W(scene + 0x8d), (int)W(scene + 0x9d),
                light, (int)W(scene + 0xb1), (int)W(0x5e41ac), H(scene + 0xa9),
                W(scene + 0x75), W(W(scene + 0x21) + 0x7f0), W(0x5e1404),
                dummy, &dc, &da));
            observe(14, here, 0);
        }

        MnmTerrainQueueRow emitted[4];
        U emittedCount = 0;
        int admitted = 1;
        assert(mnm_terrain_occ_visit_cell(
            terrainReadOnly(), &nativeOcc, here, idx,
            W(scene + 0x7d), W(scene + 0x81), W(scene + 0x85),
            W(scene + 0x31), W(scene + 0x61), W(scene + 0x6d), W(scene + 0x65),
            W(0x65660c), W(scene + 0x2d),
            (int)W(scene + 0x89), (int)W(scene + 0x8d), (int)W(scene + 0x9d),
            light, (int)W(scene + 0xb1), (int)W(0x5e41ac), H(scene + 0xa9),
            W(scene + 0x75), W(W(scene + 0x21) + 0x7f0), W(0x5e1404),
            emitted, &emittedCount, &admitted));
        U cap = W(scene + 0x235);
        for (U i = 0; i < emittedCount; ++i) {
            if (nativeQueueCount < cap && nativeQueueCount < 24)
                nativeQueue[nativeQueueCount++] = emitted[i];
        }

        // Preserve gameplay-required effect unlink and creature occupancy in
        // tGameplayBits while leaving PE32 terrain occlusion bits untouched!
        if (scenario == tGameplayBits) {
            U eid = H(here + 2);
            while (eid != 0xffffu) {
                U ep = effect + eid * 0x22e;
                if (!W(ep + 4) || W(ep + 8) != W(scene + 0x7d) ||
                    W(ep + 12) != W(scene + 0x81) || W(ep + 16) != W(scene + 0x85)) {
                    ((void (METHOD *)(U, U))0x49bd20)(ep, here);
                }
                eid = H(ep + 0x1a0);
            }
            U aid = H(here + 4);
            if (aid != 0xffffu) {
                U a = actor + aid * 0xe4b;
                U occCell = cell + (W(0x6cb942 + W(a + 12) * 4) +
                                    W(0x6cb8c2 + W(a + 16) * 4) + W(a + 8)) * 12;
                if (!(H(occCell + 10) & 1u) && W(a + 0x5ec) == 1u)
                    H(occCell + 10) |= 1u;
            }
        }
    }
    observe(5, here, cells++);
}

static void METHOD terrainTraverse(U self) {
    assert(self == scene && !inTraversal);
    W(scene + 0x1f5) = 0;
    if (arm == pristine || arm == original) {
        originalBeginOcclusion();
    } else if (arm == guarded) {
        nativeQueueCount = 0;
        nativeSwept = 0;
        nativeCulled = 0;
        assert(mnm_terrain_occ_begin_frame(
            &nativeOcc, W(0x689969), W(0x68996d),
            W(scene + 0x61), W(scene + 0x31), W(scene + 0x65)));
    }
    observe(20, self, 0);

    inTraversal = 1;
    ((void (METHOD *)(U, U))0x4f83f0)(self, viewport);
    inTraversal = 0;
    assert(cells == (arm == pristine ? 0u : 4u));
    observe(6, self, cells);

    if (arm == pristine || arm == original) {
        originalSortAndSweep();
    } else if (arm == guarded) {
        mnm_terrain_occ_sort_rows(nativeQueue, nativeQueueCount);
        assert(mnm_terrain_occ_sweep(
            terrainReadOnly(), &nativeOcc, nativeQueue, nativeQueueCount,
            W(scene + 0x235), W(scene + 0x31), W(0x6de6d5) != 0u,
            W(0x65660c), W(scene + 0x2d), B(0x5e140c) != 0u,
            &nativeSwept, &nativeCulled));
    }
    // Observe sorted & swept queue rows + occlusion flags BEFORE retirement.
    observe(21, self, arm == guarded ? nativeSwept : originalSwept);

    if (arm == pristine || arm == original) {
        U rows = W(scene + 0x231);
        W(scene + 0x22d) = queue;
        W(scene + 0x231) = 0;
        if (rows) memset((void*)queue, 0, rows * 36);
        originalEndOcclusion();
    } else if (arm == guarded) {
        emitTerrainWitness(self, nativeSwept);
        assert(mnm_terrain_occ_end_frame(
            &nativeOcc, W(0x689969), W(0x68996d),
            W(scene + 0x61), W(scene + 0x31), W(scene + 0x65),
            B(0x5e140c) != 0u));
    }
    observe(22, self, 0);
}

static void buildTerrainSprite(U spr, int ox, int oy, U covWord, U stampWord) {
    memset((void*)spr, 0, 0x80);
    W(spr + 0) = 0x80;    // total record size
    W(spr + 4) = 0;       // width = 0 => 57dcf0 hit returns 0 (picking is SM11)
    W(spr + 8) = 0;
    W(spr + 12) = (U)ox;
    W(spr + 16) = (U)oy;
    W(spr + 32) = 48;     // stamp offset
    W(spr + 36) = 72;     // coverage offset
    B(spr + 48 + 1) = 2;  // height = 2 rows
    B(spr + 48 + 2) = 0;
    B(spr + 48 + 3) = 0;
    W(spr + 48 + 4) = stampWord;
    W(spr + 48 + 8) = stampWord;
    W(spr + 72 + 0) = covWord;
    W(spr + 72 + 4) = covWord;
}

static void prepareTerrainBase(void) {
    prepare();
    W(scene + 0x2d) = terrainBag;
    W(scene + 0x235) = 24;
    W(scene + 0x239) = occMask;
    W(scene + 0x23d) = 0; // view clock 0
    W(scene + 0x61) = 4;  // cutLevel = 4 (so level 0 < cutLevel - 1)
    W(scene + 0x65) = 1;  // concealPlayer = 1
    W(scene + 0x6d) = 0;  // concealMode = 0
    W(scene + 0x11) = 200;
    W(scene + 0x15) = 120;
    W(viewport + 0) = 0;
    W(viewport + 4) = 0;
    W(viewport + 8) = 500;
    W(viewport + 12) = 400;
    W(0x6e8178) = MNM_TERRAIN_OCC_MASK_BYTES;
    W(0x6e817c) = MNM_TERRAIN_OCC_MASK_PITCH;
    B(0x5e140c) = 1; // enable reverse visibility pass
    W(0x6de6d5) = 0; // 640x480 default (tall = 0)
    W(0x6cb942 + 4) = 4; // row stride 4 on 4x4 map!
    W(0x6cb942 + 8) = 8;
    W(0x6cb942 + 12) = 12;

    // Terrain sprite bag: 16 frames at terrainSpr + f*0x80.
    W(terrainBag + 0) = terrainHdr;
    W(terrainBag + 8) = terrainTbl;
    W(terrainBag + 12) = terrainSpr;
    W(terrainHdr + 12) = 15;
    for (U f = 0; f < 16; ++f) {
        W(terrainTbl + f * 4) = f * 0x80;
        buildTerrainSprite(terrainSpr + f * 0x80, 0, 0, 0x0ff00000u, 0x0ff00000u);
    }
    // Cell anchors from 4f83f0 on (scene+11=200, scene+15=120):
    //   cell 0 (0,0): (200, 120), depth 32
    //   cell 1 (1,0): (232, 136), depth 64
    //   cell 4 (0,1): (168, 136), depth 64
    //   cell 5 (1,1): (200, 152), depth 96
    // Sprite 1..3: back target tile on cell 1 (ox=0, oy=0, cov=0x0ff00000).
    buildTerrainSprite(terrainSpr + 1 * 0x80, 0, 0, 0x0ff00000u, 0x00000000u);
    buildTerrainSprite(terrainSpr + 2 * 0x80, 0, 0, 0x0ff00000u, 0x00000000u);
    buildTerrainSprite(terrainSpr + 3 * 0x80, 0, 0, 0x0ff00000u, 0x00000000u);
    // Sprite 4: front occluder on cell 5 (anchor (200,152) -> shift (-32, 16) via ox=-32, oy=16
    // so x-ox=232, y-oy=136 lands DIRECTLY on cell 1's (232,136) mask bits!).
    buildTerrainSprite(terrainSpr + 4 * 0x80, -32, 16, 0xffff0000u, 0xffff0000u);
    // Sprite 5: background tile on cell 0 (row 0 in sorted queue, ALSO covered if tested,
    // using ox=-32, oy=-16 so x-ox=232, y-oy=136 lands on the SAME mask bits to prove row-0 exclusion!).
    buildTerrainSprite(terrainSpr + 5 * 0x80, -32, -16, 0x0ff00000u, 0x00000000u);
    // Sprite 6: non-overlapping tile on cell 4 (anchor (168,136), ox=0, oy=0).
    buildTerrainSprite(terrainSpr + 6 * 0x80, 0, 0, 0x0ff00000u, 0x0ff00000u);
    // Sprite 7: water overlay frame (terrainCatalog + 0x1e8).
    buildTerrainSprite(terrainSpr + 7 * 0x80, 0, 0, 0x00000000u, 0x00000000u);

    U cat = W(0x65660c);
    memset((void*)cat, 0, 8 * 356);
    W(cat + 0x1e8) = 7;
    // Def 1: body=1, first=0, second=0 (both absent)
    W(cat + 1 * 356 + 0x84) = 1;
    // Def 2: body=1, first=2, second=0 (only second absent)
    W(cat + 2 * 356 + 0x84) = 1;
    W(cat + 2 * 356 + 0xd0) = 2;
    // Def 3: body=1, first=2, second=3 (all 3 present)
    W(cat + 3 * 356 + 0x84) = 1;
    W(cat + 3 * 356 + 0xd0) = 2;
    W(cat + 3 * 356 + 0xe0) = 3;
    // Def 4: front occluder (body=4, first=0, second=0)
    W(cat + 4 * 356 + 0x84) = 4;
    // Def 5: row-0 sentinel tile on cell 0 (body=5, first=0, second=0)
    W(cat + 5 * 356 + 0x84) = 5;
    // Def 6: non-overlapping tile on cell 4 (body=6, first=0, second=0)
    W(cat + 6 * 356 + 0x84) = 6;

    // Clear all 16 cells cleanly (no residual actor/effect links, NO pre-set +10&0x40!).
    for (U i = 0; i < 16; ++i) {
        U c = cell + i * 12;
        H(c + 0) = 0;
        H(c + 2) = H(c + 4) = H(c + 6) = 0xffff;
        H(c + 8) = 0;
        H(c + 10) = 0;
    }
    W(pool + 0x228) = 0;
    assert(mnm_terrain_occ_init(&nativeOcc, nativeCellFlags, 16, nativeOccMask, sizeof(nativeOccMask)));
}

static void runTerrainCase(void) {
    prepareTerrainBase();

    if (scenario == tAbsentLayers) {
        // Cell 0: def 1 (first=0, second=0) -> sets 0x8004
        // Cell 1: def 2 (first=2, second=0) -> sets 0x8000
        // Cell 4: def 3 (body=1, first=2, second=3) -> sets no absent bits
        H(cell + 0 * 12 + 0) = 1;
        H(cell + 1 * 12 + 0) = 2;
        H(cell + 4 * 12 + 0) = 3;
        B(0x5e140c) = 0; // isolate traversal absent-layer writes from reverse sweep
        for (visit = 0; visit < 2; ++visit) {
            cells = 0;
            observe(1, world, arm);
            advance(world);
            observe(7, world, arm);
        }
        return;
    }

    if (scenario == tOccludeSkip) {
        // Cell 0: def 5 (row 0 excluded from 5015f0!)
        // Cell 1: def 3 (body=1, first=2, second=3 -> all 3 covered by front cell 5!)
        // Cell 5: def 4 (front occluder stamping cell 1's mask bits!)
        H(cell + 0 * 12 + 0) = 5;
        H(cell + 1 * 12 + 0) = 3;
        H(cell + 5 * 12 + 0) = 4;
        for (visit = 0; visit < 3; ++visit) {
            if (visit == 2) {
                // Pan camera (col 0 -> 1) to invalidate view cache!
                W(scene + 0x39) = 1;
            }
            cells = 0;
            observe(1, world, arm);
            advance(world);
            observe(7, world, arm);
        }
        return;
    }

    if (scenario == tUnoccludeTall) {
        // 800x600 tall=1 mode!
        // World 0: cell 5 opaque (kind=33) occludes cell 1 (sets BODY|FIRST|SECOND).
        // World 1: terrain edit makes cell 5 translucent (cell5+10 |= 8 => kind=31)
        //          and sets dirty flag (map+66ca=1 / mark_dirty) -> cell 1 UN-OCCLUDES!
        W(0x6de6d5) = 1; // tall = 1
        H(cell + 0 * 12 + 0) = 5; // row 0 excluded even in tall=1!
        H(cell + 1 * 12 + 0) = 3;
        H(cell + 5 * 12 + 0) = 4;
        for (visit = 0; visit < 2; ++visit) {
            if (visit == 1) {
                H(cell + 5 * 12 + 10) |= 8u; // translucent kind=31 does NOT stamp!
                if (arm == pristine || arm == original) W(map + 0x66ca) = 1;
                else if (arm == guarded) mnm_terrain_occ_mark_dirty(&nativeOcc);
            }
            cells = 0;
            observe(1, world, arm);
            advance(world);
            observe(7, world, arm);
        }
        return;
    }

    if (scenario == tCapacityBoundary) {
        // Cell 0 (def 5: 1 row) + Cell 1 (def 3: 3 rows) + Cell 5 (def 4: 1 row) = 5 rows.
        // World 0: capacity == 5 (count == capacity!) -> map+66ce stays 0 -> re-sweeps on World 1!
        // World 1: capacity == 24 (count < capacity!) -> map+66ce becomes 1 -> World 2 skips sweep!
        H(cell + 0 * 12 + 0) = 5;
        H(cell + 1 * 12 + 0) = 3;
        H(cell + 5 * 12 + 0) = 4;
        for (visit = 0; visit < 3; ++visit) {
            W(scene + 0x235) = (visit == 0) ? 5u : 24u;
            cells = 0;
            observe(1, world, arm);
            advance(world);
            observe(7, world, arm);
        }
        return;
    }

    if (scenario == tCutConceal) {
        // Test cutLevel boundary (cutLevel=1 => cutLevel-1 == 0 == level, so even fully
        // occluded cell 1 is STILL visited!) + concealment wall on cell 4
        // (flags8 & (8<<0) && flags10 & (0x200<<0)) + concealMode=1 admission on cell 0!
        H(cell + 0 * 12 + 0) = 5;
        H(cell + 1 * 12 + 0) = 3;
        H(cell + 4 * 12 + 0) = 6;
        H(cell + 5 * 12 + 0) = 4;
        // Cell 4 is a concealed wall (flags8 & 8, flags10 & 0x200 for concealPlayer=1).
        H(cell + 4 * 12 + 8) = 8u;
        H(cell + 4 * 12 + 10) = 0x200u;
        // World 0: cutLevel = 4 (cell 4 skipped by concealment wall; cell 1 occluded by cell 5).
        // World 1: cutLevel = 4, same camera (cell 1 skipped by occlusion, cell 4 skipped by wall).
        // World 2: cutLevel = 1 (cutLevel-1 == 0 == level => BOTH cell 1 and cell 4 drawn!).
        for (visit = 0; visit < 3; ++visit) {
            if (visit == 2) W(scene + 0x61) = 1;
            cells = 0;
            observe(1, world, arm);
            advance(world);
            observe(7, world, arm);
        }
        return;
    }

    if (scenario == tGameplayBits) {
        // Combine terrain occlusion with active gameplay bits on the SAME cells:
        //   Cell 0: def 5 (row 0) + active creature slot 0 with occupancy bit 0 initially CLEAR (0x00)!
        //   Cell 1: def 3 (occluded by cell 5!) + stale inactive effect head 0 -> live effect 1!
        //   Cell 5: def 4 (front occluder, sets +10&0x40 and +8&0x8004 on cell 1!)
        // Verify guarded visit preserves +10&0x01 (creature detach/placement) and stale effect
        // unlink (+8&0x80 after 00488330 on effect 1) while keeping PE32 occlusion bits untouched!
        H(cell + 0 * 12 + 0) = 5;
        H(cell + 1 * 12 + 0) = 3;
        H(cell + 5 * 12 + 0) = 4;

        // Actor 0 in cell 0 with occupancy bit 0 CLEAR so visit must set +10 & 1!
        W(pool + 0x228) = 1;
        memset((void*)actor, 0, 0xe4b);
        W(actor + 4) = 1;
        W(actor + 8) = 0; W(actor + 12) = 0; W(actor + 16) = 0;
        W(actor + 0xa8) = 7;
        W(actor + 0xac) = definition;
        W(actor + 0xb4) = descriptor;
        W(actor + 0xcc) = asset;
        W(actor + 0xcf7) = style;
        W(actor + 0xe4) = 0; // dead/simple body like SM03
        W(actor + 0x174) = player;
        W(actor + 0x24 + player * 4) = 30;
        W(actor + 0x5ec) = 1;
        W(actor + 0x600) = (U)neutral;
        W(definition) = 7;
        W(definition + 8) = W(definition + 12) = 1;
        W(asset + 0x110) = terrainBag;
        W(descriptor + 4) = 1;
        W(descriptor + 8) = 91;
        W(descriptor + 12) = 80;
        W(style) = 3;
        W(style + 120) = W(style + 240) = W(style + 360) = ~0u;
        H(cell + 0 * 12 + 4) = 0;
        H(cell + 0 * 12 + 10) = 0; // bit 0 CLEAR!

        // Effect chain on cell 1: slot 0 inactive stale head -> slot 1 active at (1,0,0).
        H(cell + 1 * 12 + 2) = 0;
        U e0 = effect, e1 = effect + 0x22e;
        memset((void*)effect, 0, 2 * 0x22e);
        W(e0 + 0) = 0; W(e0 + 4) = 0; W(e0 + 0x24) = 0x689498; H(e0 + 0x1a0) = 1;
        W(e1 + 0) = 1; W(e1 + 4) = 1; W(e1 + 8) = 1; W(e1 + 0x24) = 0x689498; H(e1 + 0x1a0) = 0xffff;

        visit = 0;
        cells = 0;
        observe(1, world, arm);
        advance(world);
        observe(7, world, arm);

        // Downstream gameplay readers:
        // 1. Unlink live effect 1 from cell 1 (00488330): expects empty cell (head=ffff, +8&0x80 set)
        //    ONLY if stale head 0 was removed during visit!
        ((void (METHOD *)(U, U))0x488330)(e1, cell + 1 * 12);
        // 2. Placement check (004f13f0) on cell 0 (x=0,y=0,z=0) before detach.
        U blockedBefore = ((U (METHOD *)(U, U, U, U, U, U, U))0x4f13f0)(map, 0, 0, 0, 1, 1, 0xfffe);
        // 3. Detach actor 0 from cell 0 (005093e0): clears cell0+4 ONLY if bit 0 (+10&1) was set!
        ((void (METHOD *)(U, U, U, U))0x5093e0)(actor, 0, 0, 0);
        // 4. Placement check on cell 0 after detach.
        U blockedAfter = ((U (METHOD *)(U, U, U, U, U, U, U))0x4f13f0)(map, 0, 0, 0, 1, 1, 0xfffe);
        observe(23, cell, (blockedBefore << 1) | blockedAfter);
    }
}

void terrainStart(void) {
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
    probe(0x46bbd3, (U)traverse, (U)terrainTraverse);
    output("SM10", 4);
    for (arm = pristine; arm <= omitted; ++arm) {
        if (arm == original) {
            probe(0x4f8741, 0x4f8960, (U)terrainCell);
            probe(0x4f87ce, 0x4f8960, (U)terrainCell);
        }
        for (scenario = 0; scenario < tCaseCount; ++scenario) runTerrainCase();
    }
    finish(0);
}
