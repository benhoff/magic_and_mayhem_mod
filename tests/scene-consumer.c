// SM12. Resolve consumer callbacks (0x5002a0 / kind 8 vtable+0xc), trails
// (0x4e0f50 / 0x4df9a0), per-row clip/water-sink state (0x57dc60 / 0x500d05),
// queue retirement (0x4fd5af), active marker clear (0x52ab80), deferred camera
// rotation (0x4fd604..0x4fd774) and ambient water audio (0x4ff1d0) on No-CD
// 40209ca7.
#include "scene-spawn.c"
#include "../reconstruction/rendering/scene_consumer_retire.h"

enum ConsumerCase {
    cKind8Callbacks = 0,
    cClipAndWaterSink = 1,
    cTrailsClipAndRng = 2,
    cRetireAndMarkers = 3,
    cDeferredRotation = 4,
    cWaterAudioContinuation = 5,
    cCaseCount = 6
};

enum {
    vpRect = 0x795000,
    testSpr = 0x795200,
    partObj = 0x795400,
    rngBankHdr = 0x795600,
    rngBankTbl = 0x795640,
    rngBankSpr = 0x795700,
    trailBagHdr = 0x795900,
    trailBagTbl = 0x795940,
    trailBagSpr = 0x795a00,
    waterChan = 0x79b000,
    audioMgr = 0x79b040,
    rotHelper = 0x689b80
};

static MnmSceneConsumerState nativeConsumer;
static int spyBlitCalls;
static int spyFirstRowY, spyFirstClipTop, spyFirstClipBottom;
static int spySecondClipTop, spySecondClipBottom;
static int origClipRet;
static int nativeAdjustedY;
static MnmClipRect nativeAppliedClip;
static int nativeTrailVisible;
static int nativeNeedsRng;
static U nativeBankAddr;

static short spyBlit(U spr, int x, int y) {
    (void)spr; (void)x;
    if (spyBlitCalls == 0) {
        spyFirstRowY = y;
        spyFirstClipTop = (int)W(MNM_CONSUMER_ADDR_CLIP_TOP);
        spyFirstClipBottom = (int)W(MNM_CONSUMER_ADDR_CLIP_BOT);
    } else if (spyBlitCalls == 1) {
        spySecondClipTop = (int)W(MNM_CONSUMER_ADDR_CLIP_TOP);
        spySecondClipBottom = (int)W(MNM_CONSUMER_ADDR_CLIP_BOT);
    }
    spyBlitCalls++;
    return 0;
}

static void METHOD stubDiag4d8ab0(U self, U a, U b, U c) {
    (void)self; (void)a; (void)b; (void)c;
}

static int readConsumerBytes(void* ctx, U p, void* dst, U n) {
    (void)ctx;
    if (p < data || p > end || n > end - p) return 0;
    memcpy(dst, (const void*)p, n);
    return 1;
}

static int writeConsumerBytes(void* ctx, U p, const void* src, U n) {
    (void)ctx;
    if (p < data || p > end || n > end - p) return 0;
    memcpy((void*)p, src, n);
    return 1;
}

static int callRefreshActor(void* ctx, U actorAddr) {
    (void)ctx;
    ((void (METHOD *)(U))0x508a10)(actorAddr);
    return 1;
}

static int callRefreshEffect(void* ctx, U effectAddr) {
    (void)ctx;
    ((void (METHOD *)(U))0x4945f0)(effectAddr);
    return 1;
}

static int callRefreshRotHelper(void* ctx, U helperAddr, U newView) {
    (void)ctx;
    ((void (METHOD *)(U, U))0x556330)(helperAddr, newView);
    return 1;
}

static MnmConsumerServices consumerServices(void) {
    MnmConsumerServices s;
    s.mem.context = 0;
    s.mem.read = readConsumerBytes;
    s.mem.write = writeConsumerBytes;
    s.refreshActor = callRefreshActor;
    s.refreshEffect = callRefreshEffect;
    s.refreshRotHelper = callRefreshRotHelper;
    return s;
}

static void emitConsumerWitness(U receiver, U ordinal) {
    // Fixed 24-word native witness on phase 16.
    U w[5 + 24];
    memset(w, 0, sizeof(w));
    w[0] = scenario;
    w[1] = visit;
    w[2] = 16;
    w[3] = receiver;
    w[4] = ordinal;
    U* p = &w[5];
    p[0] = nativeConsumer.rowsExamined;
    p[1] = nativeConsumer.kind8Callbacks;
    p[2] = nativeConsumer.kind8RngDraws;
    p[3] = (U)nativeNeedsRng;
    p[4] = nativeBankAddr;
    p[5] = (U)nativeAdjustedY;
    p[6] = (U)nativeAppliedClip.left;
    p[7] = (U)nativeAppliedClip.top;
    p[8] = (U)nativeAppliedClip.right;
    p[9] = (U)nativeAppliedClip.bottom;
    p[10] = (U)nativeConsumer.activeClip.bottom;
    p[11] = nativeConsumer.clipNarrowedCount;
    p[12] = nativeConsumer.clipRestoredCount;
    p[13] = nativeConsumer.waterSinkAdjustedCount;
    p[14] = (U)nativeTrailVisible;
    p[15] = nativeConsumer.trailSegmentsClipped;
    p[16] = nativeConsumer.trailSegmentsAccepted;
    p[17] = nativeConsumer.retiredRows;
    p[18] = nativeConsumer.markersCleared;
    p[19] = (U)nativeConsumer.rotationApplied;
    p[20] = nativeConsumer.newView;
    p[21] = nativeConsumer.actorsRefreshed;
    p[22] = (U)nativeConsumer.hasWaterVolume;
    p[23] = (U)nativeConsumer.waterVolumeDb;
    output((const char*)w, sizeof(w));
}

// Exact 0x4fd5af..0x4fd774 post-consumption retire, active-marker clear & deferred rotation.
static void originalRetireAndFinish(void) {
    // 0x4fd5af..0x4fd5c1: queue retire
    W(scene + 0x231) = 0;
    W(scene + 0x22d) = W(scene + 0x229);
    // 0x4fd5fa..0x4fd603: clear active actor +0x6e4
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
}

static void pushQueueRow(int depth, U spr, int x, int y, int kind,
                         short clipBot, short sinkDelta) {
    U idx = W(scene + 0x231);
    U row = W(scene + 0x229) + idx * 36u;
    memset((void*)row, 0, 36);
    W(row + 0x00) = (U)depth;
    W(row + 0x04) = spr;
    W(row + 0x08) = (U)x;
    W(row + 0x0c) = (U)y;
    W(row + 0x18) = (U)kind;
    H(row + 0x1c) = (Half)clipBot;
    H(row + 0x1e) = (Half)sinkDelta;
    W(scene + 0x231) = idx + 1u;
    W(scene + 0x22d) = row + 36u;
}

static void prepareConsumerBase(void) {
    prepare();
    W(scene + 0x25) = map;
    W(scene + 0x235) = 24;
    W(scene + 0x31) = 0;
    W(scene + 0x23d) = 0;
    W(scene + 0x11) = 200;
    W(scene + 0x15) = 120;
    W(scene + 0x65) = 1;
    W(scene + 0x75) = 0;
    W(scene + 0x1f5) = 0;
    W(scene + 0x1f9) = 0;
    W(scene + 0x1fd) = 0;
    W(scene + 0x221) = 0;
    W(scene + 0x225) = 0;

    W(0x5e1404) = 1; // enable fog path in 0x5002a0 (supports per-row clip + kind 8!)
    W(0x644520) = 0; // localPlayer = 0
    W(0x6e1f24) = 0; // diagnostics off by default
    W(0x6e1f70) = 0; // surface offsetX = 0
    W(0x6e1f74) = 0; // surface offsetY = 0
    W(0x6de6d5) = 0; // 640x480 mode
    W(0x6db8d2) = 0; // water audio enabled gate

    // Viewport rect at 0x6c482c -> {10, 20, 490, 380}
    W(0x6c482c) = vpRect;
    W(vpRect + 0) = 10;
    W(vpRect + 4) = 20;
    W(vpRect + 8) = 490;
    W(vpRect + 12) = 380;

    // Install viewport clip via real 0x57dc60(top=20, left=10, right=490, bottom=380).
    ((void (__attribute__((fastcall)) *)(int, int, int, int))0x57dc60)(20, 10, 490, 380);

    // Install neutral spy blitter at 0x6903dc (used by kind 32 and 0x5492b0!).
    W(0x6903dc) = (U)spyBlit;

    // Dummy sprite at testSpr (w=32, h=40, ox=0, oy=10, +0x1c = -1 so 0x5492b0 calls *0x6903dc).
    memset((void*)testSpr, 0, 0x40);
    W(testSpr + 4) = 32;
    W(testSpr + 8) = 40;
    W(testSpr + 12) = 0;
    W(testSpr + 16) = 10;
    W(testSpr + 0x1c) = ~0u;

    // Bank for 0x5492b0 (vtable 0x5c74e4) at 0x6f2150.
    W(0x6f2150) = rngBankHdr;
    W(0x6f2158) = rngBankTbl;
    W(0x6f215c) = rngBankSpr;
    W(rngBankHdr + 0x0c) = 4; // 4 frames (> 0)
    for (U f = 0; f < 4; ++f) {
        W(rngBankTbl + f * 4) = 0;
    }
    memcpy((void*)rngBankSpr, (const void*)testSpr, 0x40);

    // Trail sprite bank at 0x6ddd30..0x6ddd3c for 0x4e0f50.
    W(0x6ddd30) = trailBagHdr;
    W(0x6ddd38) = trailBagTbl;
    W(0x6ddd3c) = trailBagSpr;
    W(trailBagHdr + 0x0c) = 2;
    W(trailBagTbl + 0) = 0;
    memcpy((void*)trailBagSpr, (const void*)testSpr, 0x40);

    // Clear trail pools (0x6cd792 count at +0xa000, 0x6d7796 count at +0x4000).
    W(0x6cd792 + 0xa000) = 0;
    W(0x6d7796 + 0x4000) = 0;

    // Actor pool & effect pool defaults.
    W(pool + 0) = actor;
    W(pool + 4) = 4;
    W(pool + 0x228) = 2;
    W(0x6df180) = 2;
    W(0x689498) = effect;
    W(0x6898dc) = 0;
    memset((void*)actor, 0, 2 * 0xe4b);
    memset((void*)rotHelper, 0, 0xe0);

    // Water audio structs.
    memset((void*)waterChan, 0, 0x40);
    memset((void*)audioMgr, 0, 0x40);
    W(0x6f437c) = audioMgr;
    W(audioMgr + 0x1c) = 0; // skip DirectSound COM call cleanly after writing 0x6e8188

    // Reset native witness trackers.
    spyBlitCalls = 0;
    spyFirstRowY = spyFirstClipTop = spyFirstClipBottom = 0;
    spySecondClipTop = spySecondClipBottom = 0;
    origClipRet = 0;
    nativeAdjustedY = 0;
    nativeAppliedClip.left = nativeAppliedClip.top = nativeAppliedClip.right = nativeAppliedClip.bottom = 0;
    nativeTrailVisible = 0;
    nativeNeedsRng = 0;
    nativeBankAddr = 0;
    MnmClipRect vp = { 10, 20, 490, 380 };
    assert(mnm_consumer_init(&nativeConsumer, vp));
}

static void setupConsumerCase(U c) {
    prepareConsumerBase();
    if (c == cKind8Callbacks) {
        W(actor + 4) = 1;
        W(actor + 0x24 + 0) = 30; // player 0 sight > 0 on turn 0
        W(partObj + 0) = MNM_CONSUMER_VTBL_RNG_A; // real vtable 0x5c74e4 -> 0x5492b0!
        W(partObj + 0x1c) = actor;
    } else if (c == cClipAndWaterSink) {
        // Nothing extra needed beyond base viewport & testSpr.
    } else if (c == cTrailsClipAndRng) {
        // 1 trail entry in 0x6cd792 (stride 0x28):
        //   +0..+20 (6 dwords): start (x,y,z), end (x,y,z)
        //   +0x1c: frame idx (0), +0x20: arg1, +0x24: arg2
        memset((void*)0x6cd792, 0, 0x28);
        W(0x6cd792 + 0x00) = 16;  W(0x6cd792 + 0x04) = 16; W(0x6cd792 + 0x08) = 0;
        W(0x6cd792 + 0x0c) = 48;  W(0x6cd792 + 0x10) = 48; W(0x6cd792 + 0x14) = 0;
        W(0x6cd792 + 0x1c) = 0;
        W(0x6cd792 + 0x20) = 0xffffffffu; // single-segment trail (no jitter branch)
        W(0x6cd792 + 0x24) = 0;
        W(0x6cd792 + 0xa000) = 1;
    } else if (c == cRetireAndMarkers) {
        W(actor + 4) = 1; // actor 0 active
        W(actor + 0x6e4) = 5;
        W(actor + 0xe4b + 4) = 0; // actor 1 inactive
        W(actor + 0xe4b + 0x6e4) = 9; // MUST remain 9!
    } else if (c == cDeferredRotation) {
        W(scene + 0x31) = 1;
        W(scene + 0x23d) = 1;
        W(scene + 0x35) = 7;
        W(scene + 0x99) = 0;
        W(scene + 0x221) = 1; // CW pending
        W(scene + 0x225) = 1; // CCW also pending -> CW runs turn 0, CCW runs turn 1!
        W(actor + 4) = 1;
        W(actor + 0xb0) = 0;
        W(actor + 0xb4) = descriptor;
        W(actor + 0xc8) = descriptor;
        W(actor + 0xcc) = asset;
        W(asset + 4) = 0x79b100;
        W(asset + 8) = descriptor;
        memset((void*)0x79b100, 0, 64);
        memset((void*)descriptor, 0, 16 * 44);
        for (U k = 0; k < 8; ++k) W(0x79b100 + k * 4) = k;
        W(actor + 0x608) = 5;
        W(actor + 0x60c) = 0;
        W(actor + 0x722) = 0;
        W(actor + 0x7cd) = 0;
        W(actor + 0xe4b + 4) = 0; // actor 1 inactive
        W(actor + 0xe4b + 0x60c) = 7;
        W(rotHelper + 0x8d) = 9;
        W(rotHelper + 0xc5) = 1;
    } else if (c == cWaterAudioContinuation) {
        W(scene + 0x75) = 1;
        W(scene + 0x1f9) = waterChan;
        W(waterChan + 0x14) = 0;
    }
    memset(previous, 0, sizeof(previous));
}

static void runConsumerTurn(U c, U t) {
    visit = t;
    spyBlitCalls = 0;
    spyFirstRowY = spyFirstClipTop = spyFirstClipBottom = 0;
    spySecondClipTop = spySecondClipBottom = 0;
    origClipRet = 0;
    nativeAdjustedY = 0;
    nativeAppliedClip.left = nativeAppliedClip.top = nativeAppliedClip.right = nativeAppliedClip.bottom = 0;
    nativeTrailVisible = 0;
    nativeNeedsRng = 0;
    nativeBankAddr = 0;
    MnmClipRect vp = { 10, 20, 490, 380 };
    assert(mnm_consumer_init(&nativeConsumer, vp));

    // Per-turn fixture configuration before observe(1).
    if (c == cKind8Callbacks) {
        W(actor + 0x24 + 0) = (t == 0) ? 30u : 0u;
        W(scene + 0x231) = 0;
        W(scene + 0x22d) = queue;
        if (arm == pristine || arm == original) {
            pushQueueRow(10, testSpr, 50, 60, 32, -30000, -30000);
            pushQueueRow(20, partObj, 80, 90, 8, -30000, -30000);
        }
    } else if (c == cClipAndWaterSink) {
        W(scene + 0x231) = 0;
        W(scene + 0x22d) = queue;
        if (arm == pristine || arm == original) {
            if (t == 0) pushQueueRow(10, testSpr, 50, 100, 32, -5, -30000);
            else pushQueueRow(10, testSpr, 50, 200, 32, -30000, 12);
        }
    } else if (c == cTrailsClipAndRng) {
        W(scene + 0x231) = 0;
        W(scene + 0x22d) = queue;
    } else if (c == cRetireAndMarkers) {
        W(scene + 0x231) = 0;
        W(scene + 0x22d) = queue;
        if (t == 0) {
            W(actor + 0x6e4) = 5;
            W(actor + 0xe4b + 0x6e4) = 9;
            if (arm == pristine || arm == original || arm == guarded) {
                pushQueueRow(10, testSpr, 50, 60, 32, -30000, -30000);
                pushQueueRow(20, testSpr, 60, 70, 32, -30000, -30000);
                pushQueueRow(30, testSpr, 70, 80, 32, -30000, -30000);
            }
        } else {
            W(0x6e1f24) = 1;
            W(0x6e8db0) = 7;
            W(0x6e8db4) = 2;
            W(0x6e8db8) = 1;
        }
    } else if (c == cWaterAudioContinuation) {
        static const U counts[3] = { 50, 99, 100 };
        W(0x6e8188) = 0;
        W(waterChan + 0x10) = 0;
        W(waterChan + 0x14) = 0;
        if (arm == pristine || arm == original) {
            W(scene + 0x1f5) = counts[t];
        } else {
            W(scene + 0x1f5) = 0;
        }
    }

    observe(1, world, arm);

    // Guard refusal checks on guarded arm (phase 14) — strictly side-effect free!
    if (arm == guarded) {
        MnmSceneConsumerState bad;
        MnmClipRect badVp = { 200, 0, 100, 100 };
        assert(!mnm_consumer_init(&bad, badVp));
        int tmpY = 0, tmpRng = 0, tmpVis = 0;
        U tmpBank = 0;
        MnmClipRect tmpClip;
        assert(!mnm_consumer_eval_row_clip(consumerServices().mem, &nativeConsumer,
                                           0u, 100, -5, -30000, 0, &tmpY, &tmpClip));
        assert(!mnm_consumer_classify_kind8(consumerServices().mem, &nativeConsumer,
                                            0u, 0, &tmpRng, &tmpBank));
        assert(!mnm_consumer_trail_visible(0, 0, 0, 10, 10, &tmpVis));
        observe(14, scene, 0);
    }

    // Consume / classify phase (phase 21).
    if (c == cKind8Callbacks) {
        if (arm == pristine || arm == original) {
            ((void (METHOD *)(U))0x5002a0)(scene + 0x229);
            W(scene + 0x231) = 0;
            W(scene + 0x22d) = queue;
        } else if (arm == guarded) {
            assert(mnm_consumer_classify_kind8(
                consumerServices().mem, &nativeConsumer, partObj,
                (int)W(0x644520), &nativeNeedsRng, &nativeBankAddr));
        }
        observe(21, scene, arm == guarded ? (U)nativeNeedsRng : (U)spyBlitCalls);
    } else if (c == cClipAndWaterSink) {
        if (arm == pristine || arm == original) {
            ((void (METHOD *)(U))0x5002a0)(scene + 0x229);
            W(scene + 0x231) = 0;
            W(scene + 0x22d) = queue;
            // Pack: [28..31]=calls, [16..27]=firstRowY, [8..15]=pass2Top(or 0), [0..7]=pass1Bot
            U packed = ((U)spyBlitCalls << 28) | ((U)(spyFirstRowY & 0xfff) << 16) |
                       ((U)(spySecondClipTop & 0xff) << 8) | (U)(spyFirstClipBottom & 0xff);
            observe(21, scene, packed);
        } else if (arm == guarded) {
            int rowY = (t == 0) ? 100 : 200;
            int cb = (t == 0) ? -5 : MNM_CONSUMER_NO_CLIP;
            int sk = (t == 0) ? MNM_CONSUMER_NO_CLIP : 12;
            assert(mnm_consumer_eval_row_clip(
                consumerServices().mem, &nativeConsumer, testSpr,
                rowY, cb, sk, (int)W(0x6e1f70), &nativeAdjustedY, &nativeAppliedClip));
            U calls = nativeConsumer.hasSecondPass ? 2u : 1u;
            U pass2Top = nativeConsumer.hasSecondPass ? (U)(nativeConsumer.secondPassClip.top & 0xff) : 0u;
            U packed = (calls << 28) | ((U)(nativeAdjustedY & 0xfff) << 16) |
                       (pass2Top << 8) | (U)(nativeAppliedClip.bottom & 0xff);
            observe(21, scene, packed);
        } else {
            observe(21, scene, 0);
        }
    } else if (c == cTrailsClipAndRng) {
        int x0 = (t == 0) ? -60 : 120;
        int y0 = (t == 0) ? 100 : 120;
        int x1 = (t == 0) ? -20 : 240;
        int y1 = (t == 0) ? 150 : 200;
        if (arm == pristine || arm == original) {
            origClipRet = ((int (__attribute__((fastcall)) *)(int*, int*, int*, int*))0x4df9a0)(
                &x0, &y0, &x1, &y1);
            if (t == 1) {
                W(0x6db796) = 0;
                ((void (METHOD *)(U, U))0x4e0f50)(0x6cd792, 0x6d7796);
                W(scene + 0x231) = 0;
                W(scene + 0x22d) = queue;
            }
            observe(21, scene, (U)origClipRet);
        } else if (arm == guarded) {
            assert(mnm_consumer_trail_visible(&nativeConsumer, x0, y0, x1, y1, &nativeTrailVisible));
            observe(21, scene, (U)nativeTrailVisible);
        } else {
            observe(21, scene, 0);
        }
    } else if (c == cRetireAndMarkers) {
        if (arm == pristine || arm == original) {
            if (t == 1) {
                ((void (METHOD *)(U))0x5002a0)(scene + 0x229);
            }
            originalRetireAndFinish();
        } else if (arm == guarded) {
            assert(mnm_consumer_retire_and_finish(
                consumerServices(), &nativeConsumer, scene, pool, 0x689498u,
                rotHelper, 1, 0, 0));
        }
        // omitted arm deliberately skips 0x52ab80 and queue retire!
        observe(21, scene, W(actor + 0x6e4));
    } else if (c == cDeferredRotation) {
        if (arm == pristine || arm == original) {
            originalRetireAndFinish();
        } else if (arm == guarded) {
            assert(mnm_consumer_retire_and_finish(
                consumerServices(), &nativeConsumer, scene, pool, 0x689498u,
                rotHelper, 1, 0, 0));
        }
        // omitted arm deliberately skips deferred rotation!
        observe(21, scene, (W(scene + 0x31) << 8) | (W(actor + 0x60c) & 0xff));
    } else if (c == cWaterAudioContinuation) {
        static const int counts[3] = { 50, 99, 100 };
        if (arm == pristine || arm == original) {
            ((void (METHOD *)(U))0x4ff1d0)(scene);
        } else if (arm == guarded) {
            assert(mnm_consumer_retire_and_finish(
                consumerServices(), &nativeConsumer, scene, pool, 0x689498u,
                rotHelper, 0, 1, counts[t]));
            // Feed native SM10 nonWaterCount into real 0x4ff1d0 audio continuation!
            W(scene + 0x1f5) = (U)counts[t];
            ((void (METHOD *)(U))0x4ff1d0)(scene);
            W(scene + 0x1f5) = 0;
        } else {
            // omitted arm calls 0x4ff1d0 with stale scene+0x1f5 == 0 -> diverges!
            ((void (METHOD *)(U))0x4ff1d0)(scene);
        }
        observe(21, scene, W(0x6e8188));
    }

    if (arm == guarded) {
        emitConsumerWitness(scene, c);
    }
    observe(7, world, arm);
}

void consumerStart(void) {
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
    // Neutralize 0x4d8ab0 sprite diagnostics callee inside 0x5002a0 for cRetireAndMarkers turn 1.
    probe(0x501167, 0x4d8ab0, (U)stubDiag4d8ab0);
    output("SM12", 4);
    static const U turnCounts[cCaseCount] = { 2, 2, 2, 2, 2, 3 };
    for (arm = pristine; arm <= omitted; ++arm) {
        for (scenario = 0; scenario < cCaseCount; ++scenario) {
            setupConsumerCase(scenario);
            for (U t = 0; t < turnCounts[scenario]; ++t) {
                runConsumerTurn(scenario, t);
            }
        }
    }
    finish(0);
}
