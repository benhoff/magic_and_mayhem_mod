#pragma once
/* Native-owned consumer callback classification, per-row clip/water-sink state,
 * trail clip helpers, and post-retirement non-rendering dependencies for No-CD
 * 40209ca7 scene consumption (SM12).
 *
 * Resolves the four original consumer / retirement dependencies identified
 * between queue consumption (0x5002a0) and scene exit (0x4fd5af..0x4fd778):
 *   1. Consumer callbacks (0x5002a0): kinds 0..7, 9..35 are pure software
 *      pixel blitters; kind 8 (vtable+0xc) has 17 particle/trail classes, none
 *      of which mutate simulation/pool/action-RNG state, while 3 classes
 *      (vtables 0x5c74e4, 0x5c74fc, 0x5c7514 -> 0x5492b0, 0x549730, 0x549ba0)
 *      advance particle R250 RNG (0x6574c8 via 0x54e200) once per sighted draw.
 *   2. Trails (0x4fd14b..0x4fd15f -> 0x4e0f50 -> 0x4e0480): screen-clip via
 *      0x4df9a0 against 0x6e0008/6a49b8/6cbb6c/656618, advance particle R250
 *      RNG (0x6574c8) for lightning jitter/branching, and submit kind 9 rows
 *      without mutating 0x6cd792, actors, effects or action RNG (0x6e1ac8).
 *   3. Clip state (0x57dc60 / 0x6c482c / 0x5002e1..0x500388 / 0x500d05):
 *      per-row bottom/water-sink clip narrowing and restoration stays native
 *      so viewport clip globals never retain stale narrowed bounds.
 *   4. Queue retirement & post-retirement dependencies:
 *      - Queue reset (0x4fd5af..0x4fd5c1): count=0, cursor=base, capacity kept.
 *      - Active target-marker clear (0x4fd5fa -> 0x52ab80): clears actor+0x6e4
 *        on active slots 0..pool+0x228, skipping inactive slots.
 *      - Deferred camera rotation (0x4fd604..0x4fd774): CW (scene+0x221) or
 *        CCW (scene+0x225) updates scene+0x31/+0x23d/+0x35/+0x99, 0x6e9850,
 *        0x5fed78, refreshes active actors (0x508a10), active effects
 *        (0x4945f0) and 0x689b80 (0x556330), and clears the pending flag.
 *      - Ambient water audio (0x4fd255 -> 0x4ff1d0): derives 0x6e8188 from
 *        SM10's non-water count (scene+0x1f5).
 */
#include "creature_drawing.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef long long MnmConsumerI64;

enum {
    MNM_CONSUMER_NO_CLIP = -30000, /* 0x8ad0 signed 16-bit sentinel */
    MNM_CONSUMER_KIND_VIRTUAL_CALLBACK = 8,
    MNM_CONSUMER_KIND_TRAIL_LINE = 9,

    /* The 3 kind-8 particle vtables whose draw(+0xc) calls 0x54e200(0x6574c8). */
    MNM_CONSUMER_VTBL_RNG_A = 0x5c74e4u, /* 0x5492b0, bank 0x6f2150 */
    MNM_CONSUMER_VTBL_RNG_B = 0x5c74fcu, /* 0x549730, bank 0x6f2268 */
    MNM_CONSUMER_VTBL_RNG_C = 0x5c7514u, /* 0x549ba0, bank 0x6f21e8 */
    MNM_CONSUMER_BANK_RNG_A = 0x6f2150u,
    MNM_CONSUMER_BANK_RNG_B = 0x6f2268u,
    MNM_CONSUMER_BANK_RNG_C = 0x6f21e8u,

    MNM_CONSUMER_ADDR_CLIP_BOT = 0x656618u,
    MNM_CONSUMER_ADDR_CLIP_RIGHT = 0x6a49b8u,
    MNM_CONSUMER_ADDR_CLIP_TOP = 0x6cbb6cu,
    MNM_CONSUMER_ADDR_CLIP_LEFT = 0x6e0008u,
    MNM_CONSUMER_ADDR_ACTOR_ROT_VIEW = 0x6e9850u,
    MNM_CONSUMER_ADDR_EFFECT_ROT_VIEW = 0x5fed78u,
    MNM_CONSUMER_ADDR_WATER_VOL = 0x6e8188u,
    MNM_CONSUMER_ADDR_ACTOR_CAP = 0x6df180u,
    MNM_CONSUMER_ADDR_EFFECT_CAP = 0x6898dcu,
    MNM_CONSUMER_ACTOR_STRIDE = 0xe4bu,
    MNM_CONSUMER_EFFECT_STRIDE = 0x22eu,

    MNM_CONSUMER_ROT_NONE = 0,
    MNM_CONSUMER_ROT_CW = 1,
    MNM_CONSUMER_ROT_CCW = 2
};

typedef struct {
    int left;
    int top;
    int right;
    int bottom;
} MnmClipRect;

typedef struct {
    MnmClipRect viewportClip;
    MnmClipRect activeClip;
    MnmClipRect secondPassClip;
    int hasSecondPass;
    MnmDrawU32 clipNarrowedCount;
    MnmDrawU32 clipRestoredCount;
    MnmDrawU32 waterSinkAdjustedCount;

    MnmDrawU32 rowsExamined;
    MnmDrawU32 kind8Callbacks;
    MnmDrawU32 kind8RngDraws;
    MnmDrawU32 trailSegmentsClipped;
    MnmDrawU32 trailSegmentsAccepted;

    MnmDrawU32 retiredRows;
    MnmDrawU32 markersCleared;
    int rotationApplied; /* MNM_CONSUMER_ROT_* */
    MnmDrawU32 newView;
    MnmDrawU32 actorsRefreshed;
    MnmDrawU32 effectsRefreshed;
    int hasWaterVolume;
    int waterVolumeDb;
} MnmSceneConsumerState;

typedef struct {
    MnmCreatureDrawMemory mem;
    int (*refreshActor)(void* context, MnmDrawU32 actorAddr);
    int (*refreshEffect)(void* context, MnmDrawU32 effectAddr);
    int (*refreshRotHelper)(void* context, MnmDrawU32 helperAddr, MnmDrawU32 newView);
} MnmConsumerServices;

static inline int mnm_consumer_i32(MnmDrawU32 v) {
    return v <= 0x7fffffffu ? (int)v : (int)(v - 0x80000000u) - 0x7fffffff - 1;
}

static inline int mnm_consumer_init(MnmSceneConsumerState* s, MnmClipRect viewport) {
    if (!s) return 0;
    if (viewport.left > viewport.right || viewport.top > viewport.bottom) return 0;
    s->viewportClip = viewport;
    s->activeClip = viewport;
    s->secondPassClip = viewport;
    s->hasSecondPass = 0;
    s->clipNarrowedCount = 0u;
    s->clipRestoredCount = 0u;
    s->waterSinkAdjustedCount = 0u;
    s->rowsExamined = 0u;
    s->kind8Callbacks = 0u;
    s->kind8RngDraws = 0u;
    s->trailSegmentsClipped = 0u;
    s->trailSegmentsAccepted = 0u;
    s->retiredRows = 0u;
    s->markersCleared = 0u;
    s->rotationApplied = MNM_CONSUMER_ROT_NONE;
    s->newView = 0u;
    s->actorsRefreshed = 0u;
    s->effectsRefreshed = 0u;
    s->hasWaterVolume = 0;
    s->waterVolumeDb = 0;
    return 1;
}

/* Exact 0x5002e1..0x500388 per-row bottom/water-sink clip calculation and
 * 0x500d05 viewport clip restoration, kept completely in native state. */
static inline int mnm_consumer_eval_row_clip(MnmCreatureDrawMemory m,
                                             MnmSceneConsumerState* s,
                                             MnmDrawU32 spriteAddr,
                                             int rowY,
                                             int clipBottomDelta,
                                             int sinkDelta,
                                             int offsetX,
                                             int* outAdjustedY,
                                             MnmClipRect* outAppliedClip) {
    if (!s || !outAdjustedY || !outAppliedClip) return 0;
    *outAdjustedY = rowY;
    *outAppliedClip = s->viewportClip;
    s->activeClip = s->viewportClip;
    s->rowsExamined += 1u;

    int narrowed = 0;
    int splitSecondPass = 0;
    int splitY = 0;
    int curY = rowY;
    s->hasSecondPass = 0;
    s->secondPassClip = s->viewportClip;
    if (clipBottomDelta != MNM_CONSUMER_NO_CLIP) {
        MnmDrawU32 rh = 0u, roy = 0u;
        if (!spriteAddr ||
            !mnm_draw_read32(m, spriteAddr, 8u, &rh) ||
            !mnm_draw_read32(m, spriteAddr, 16u, &roy)) {
            return 0;
        }
        const int baseY = curY + mnm_consumer_i32(rh) - mnm_consumer_i32(roy);
        const int clipBot = baseY + clipBottomDelta;
        if (clipBot < s->viewportClip.bottom && clipBot > s->viewportClip.top) {
            const int clampedSplit = clipBot > 0 ? clipBot : 0;
            s->activeClip.left = s->viewportClip.left + offsetX;
            s->activeClip.top = s->viewportClip.top;
            s->activeClip.right = s->viewportClip.right + 2 * offsetX;
            s->activeClip.bottom = clampedSplit;
            narrowed = 1;
            splitSecondPass = 1;
            splitY = clampedSplit;
            s->clipNarrowedCount += 1u;
        }
    }

    if (sinkDelta != MNM_CONSUMER_NO_CLIP) {
        MnmDrawU32 rh = 0u, roy = 0u;
        if (!spriteAddr ||
            !mnm_draw_read32(m, spriteAddr, 8u, &rh) ||
            !mnm_draw_read32(m, spriteAddr, 16u, &roy)) {
            return 0;
        }
        const int h = mnm_consumer_i32(rh);
        const int oy = mnm_consumer_i32(roy);
        const int clipY = curY - oy + h;
        curY = curY - sinkDelta + h;
        s->waterSinkAdjustedCount += 1u;
        if (clipY < s->viewportClip.bottom && clipY > s->viewportClip.top) {
            s->activeClip.left = s->viewportClip.left + offsetX;
            s->activeClip.top = s->viewportClip.top;
            s->activeClip.right = s->viewportClip.right + 2 * offsetX;
            s->activeClip.bottom = clipY;
            narrowed = 1;
            s->clipNarrowedCount += 1u;
        }
    }

    *outAdjustedY = curY;
    *outAppliedClip = s->activeClip;

    /* Exact 0x50085c..0x500cf5 second pass when row+0x1c split clip is active:
     * draws the lower slice [splitY, viewport.bottom] before 0x500d05 restore. */
    if (splitSecondPass) {
        s->hasSecondPass = 1;
        s->secondPassClip.left = s->viewportClip.left + offsetX;
        s->secondPassClip.top = splitY;
        s->secondPassClip.right = s->viewportClip.right + 2 * offsetX;
        s->secondPassClip.bottom = s->viewportClip.bottom;
        s->clipNarrowedCount += 1u;
    }

    /* Exact 0x500d05 post-row restore back to viewportClip. */
    if (narrowed) {
        s->activeClip.left = s->viewportClip.left;
        s->activeClip.top = s->viewportClip.top;
        s->activeClip.right = s->viewportClip.right + 2 * offsetX;
        s->activeClip.bottom = s->viewportClip.bottom;
        s->clipRestoredCount += 1u;
    }
    return 1;
}

/* Exact classification of kind-8 virtual draw(+0xc) callbacks across all 17
 * particle/trail vtables (0x5c73a8..0x5c752c). Returns 1 on valid inspection;
 * sets *outNeedsRng = 1 iff 0x5492b0/0x549730/0x549ba0 would draw 1 word from
 * particle R250 RNG (0x6574c8 via 0x54e200). */
static inline int mnm_consumer_classify_kind8(MnmCreatureDrawMemory m,
                                              MnmSceneConsumerState* s,
                                              MnmDrawU32 particleAddr,
                                              int localPlayer,
                                              int* outNeedsRng,
                                              MnmDrawU32* outBankAddr) {
    MnmDrawU32 vtbl = 0u;
    if (!s || !outNeedsRng || !outBankAddr || !particleAddr) return 0;
    *outNeedsRng = 0;
    *outBankAddr = 0u;
    if (!mnm_draw_read32(m, particleAddr, 0u, &vtbl)) return 0;
    s->kind8Callbacks += 1u;

    MnmDrawU32 bankGlobal = 0u;
    if (vtbl == MNM_CONSUMER_VTBL_RNG_A) bankGlobal = MNM_CONSUMER_BANK_RNG_A;
    else if (vtbl == MNM_CONSUMER_VTBL_RNG_B) bankGlobal = MNM_CONSUMER_BANK_RNG_B;
    else if (vtbl == MNM_CONSUMER_VTBL_RNG_C) bankGlobal = MNM_CONSUMER_BANK_RNG_C;
    else return 1;

    *outBankAddr = bankGlobal;
    MnmDrawU32 bankHdr = 0u;
    if (!mnm_draw_read32(m, bankGlobal, 0u, &bankHdr) || !bankHdr) return 1;
    if (localPlayer < 0 || localPlayer >= 8) return 1;

    MnmDrawU32 owner = 0u, sight = 0u, frameCount = 0u;
    if (!mnm_draw_read32(m, particleAddr, 0x1cu, &owner) || !owner) return 1;
    if (!mnm_draw_read32(m, owner, 0x24u + (MnmDrawU32)localPlayer * 4u, &sight) || !sight)
        return 1;
    if (!mnm_draw_read32(m, bankHdr, 0x0cu, &frameCount) || !frameCount) return 1;

    *outNeedsRng = 1;
    s->kind8RngDraws += 1u;
    return 1;
}

/* Exact 0x4df9a0 Cohen-Sutherland 4-bit outcode for trail segment clipping. */
static inline MnmDrawU32 mnm_consumer_clip_outcode(MnmClipRect clip, int x, int y) {
    MnmDrawU32 code = 0u;
    if (x < clip.left) code |= 8u;
    if (x > clip.right) code |= 4u;
    if (y < clip.top) code |= 2u;
    if (y > clip.bottom) code |= 1u;
    return code;
}

/* Trivial accept/reject check for trail segments against viewport clip. */
static inline int mnm_consumer_trail_visible(MnmSceneConsumerState* s,
                                             int x0, int y0, int x1, int y1,
                                             int* outVisible) {
    if (!s || !outVisible) return 0;
    const MnmDrawU32 c0 = mnm_consumer_clip_outcode(s->viewportClip, x0, y0);
    const MnmDrawU32 c1 = mnm_consumer_clip_outcode(s->viewportClip, x1, y1);
    if ((c0 & c1) != 0u) {
        *outVisible = 0;
        s->trailSegmentsClipped += 1u;
    } else {
        *outVisible = 1;
        s->trailSegmentsAccepted += 1u;
    }
    return 1;
}

/* Exact 0x4ff1fe..0x4ff235 ambient water volume (dB * 100) from scene+0x1f5.
 * Matches: count >= 100 -> -1666 (0xfffff97e);
 *          1 <= count < 100 -> floor((count * 20000 * 0x1b4e81b5) / 2^38) - 4500. */
static inline int mnm_consumer_water_volume_db(int nonWaterCount, int* outHasVolume, int* outDb) {
    if (!outHasVolume || !outDb) return 0;
    if (nonWaterCount <= 0) {
        *outHasVolume = 0;
        *outDb = 0;
        return 1;
    }
    *outHasVolume = 1;
    if (nonWaterCount >= 100) {
        *outDb = -1666;
        return 1;
    }
    const MnmConsumerI64 scaled = (MnmConsumerI64)nonWaterCount * 20000ll;
    const MnmConsumerI64 q = (scaled * (MnmConsumerI64)0x1b4e81b5ll) >> 38;
    *outDb = (int)q - 4500;
    return 1;
}

/* Exact post-consumption retirement & non-rendering continuation
 * (0x4fd5af..0x4fd778 + 0x4ff1d0 volume calculation).
 * Preserves:
 *   - queue retirement (0x4fd5af..0x4fd5c1) when non-empty
 *   - active target-marker clear (0x52ab80) when requested
 *   - deferred CW/CCW camera rotation (0x4fd604..0x4fd774): scene+0x31/+0x23d/+0x35/+0x99,
 *     0x6e9850, 0x5fed78, active actor 0x508a10 refresh, active effect 0x4945f0 refresh,
 *     0x689b80 0x556330 refresh, and clearing scene+0x221/+0x225
 *   - ambient water volume derivation from SM10 nonWaterCount. */
static inline int mnm_consumer_retire_and_finish(MnmConsumerServices svc,
                                                 MnmSceneConsumerState* s,
                                                 MnmDrawU32 sceneAddr,
                                                 MnmDrawU32 actorPoolAddr,
                                                 MnmDrawU32 effectPoolAddr,
                                                 MnmDrawU32 rotHelperAddr,
                                                 int clearActiveMarkers,
                                                 int waterEnabled,
                                                 int nonWaterCount) {
    MnmDrawU32 qBase = 0u, qCur = 0u, qCount = 0u;
    if (!s || !sceneAddr || !svc.mem.read || !svc.mem.write) return 0;

    /* 1. Queue retirement (0x4fd5af..0x4fd5c1): idempotent when already retired. */
    if (!mnm_draw_read32(svc.mem, sceneAddr, 0x229u, &qBase) ||
        !mnm_draw_read32(svc.mem, sceneAddr, 0x22du, &qCur) ||
        !mnm_draw_read32(svc.mem, sceneAddr, 0x231u, &qCount)) {
        return 0;
    }
    s->retiredRows = qCount;
    if (qCount != 0u || qCur != qBase) {
        if (!mnm_draw_write32(svc.mem, sceneAddr, 0x231u, 0u) ||
            !mnm_draw_write32(svc.mem, sceneAddr, 0x22du, qBase)) {
            return 0;
        }
    }

    /* 2. Active target-marker clear (0x52ab80 on 0x6def58). */
    s->markersCleared = 0u;
    if (clearActiveMarkers && actorPoolAddr) {
        MnmDrawU32 aBase = 0u, aActiveCap = 0u;
        if (!mnm_draw_read32(svc.mem, actorPoolAddr, 0u, &aBase) ||
            !mnm_draw_read32(svc.mem, actorPoolAddr, 0x228u, &aActiveCap)) {
            return 0;
        }
        for (MnmDrawU32 i = 0u; i < aActiveCap; ++i) {
            const MnmDrawU32 a = aBase + i * MNM_CONSUMER_ACTOR_STRIDE;
            MnmDrawU32 active = 0u;
            if (!mnm_draw_read32(svc.mem, a, 4u, &active)) return 0;
            if (active != 0u) {
                if (!mnm_draw_write32(svc.mem, a, 0x6e4u, 0u)) return 0;
                s->markersCleared += 1u;
            }
        }
    }

    /* 3. Deferred camera rotation (0x4fd604..0x4fd774): CW takes priority over CCW. */
    MnmDrawU32 cw = 0u, ccw = 0u, view = 0u;
    if (!mnm_draw_read32(svc.mem, sceneAddr, 0x221u, &cw) ||
        !mnm_draw_read32(svc.mem, sceneAddr, 0x225u, &ccw) ||
        !mnm_draw_read32(svc.mem, sceneAddr, 0x31u, &view)) {
        return 0;
    }
    s->rotationApplied = MNM_CONSUMER_ROT_NONE;
    s->newView = view;
    s->actorsRefreshed = 0u;
    s->effectsRefreshed = 0u;

    if (cw != 0u || ccw != 0u) {
        const MnmDrawU32 nextView = cw != 0u ? ((view + 1u) & 3u) : ((view + 3u) & 3u);
        s->rotationApplied = cw != 0u ? MNM_CONSUMER_ROT_CW : MNM_CONSUMER_ROT_CCW;
        s->newView = nextView;

        if (!mnm_draw_write32(svc.mem, sceneAddr, 0x31u, nextView) ||
            !mnm_draw_write32(svc.mem, sceneAddr, 0x23du, nextView) ||
            !mnm_draw_write32(svc.mem, sceneAddr, 0x35u, 0u) ||
            !mnm_draw_write32(svc.mem, sceneAddr, 0x99u, 3u) ||
            !mnm_draw_write32(svc.mem, MNM_CONSUMER_ADDR_ACTOR_ROT_VIEW, 0u, nextView)) {
            return 0;
        }

        if (actorPoolAddr) {
            MnmDrawU32 aBase = 0u, aCount = 0u;
            if (!mnm_draw_read32(svc.mem, actorPoolAddr, 0u, &aBase) ||
                !mnm_draw_read32(svc.mem, MNM_CONSUMER_ADDR_ACTOR_CAP, 0u, &aCount)) {
                return 0;
            }
            for (MnmDrawU32 i = 0u; i < aCount; ++i) {
                const MnmDrawU32 a = aBase + i * MNM_CONSUMER_ACTOR_STRIDE;
                MnmDrawU32 active = 0u;
                if (!mnm_draw_read32(svc.mem, a, 4u, &active)) return 0;
                if (active != 0u) {
                    if (svc.refreshActor) {
                        if (!svc.refreshActor(svc.mem.context, a)) return 0;
                    }
                    s->actorsRefreshed += 1u;
                }
            }
        }

        if (!mnm_draw_write32(svc.mem, MNM_CONSUMER_ADDR_EFFECT_ROT_VIEW, 0u, nextView))
            return 0;

        if (effectPoolAddr) {
            MnmDrawU32 eBase = 0u, eCount = 0u;
            if (!mnm_draw_read32(svc.mem, effectPoolAddr, 0u, &eBase) ||
                !mnm_draw_read32(svc.mem, MNM_CONSUMER_ADDR_EFFECT_CAP, 0u, &eCount)) {
                return 0;
            }
            for (MnmDrawU32 i = 0u; i < eCount; ++i) {
                const MnmDrawU32 e = eBase + i * MNM_CONSUMER_EFFECT_STRIDE;
                MnmDrawU32 active = 0u;
                if (!mnm_draw_read32(svc.mem, e, 4u, &active)) return 0;
                if (active != 0u) {
                    if (svc.refreshEffect) {
                        if (!svc.refreshEffect(svc.mem.context, e)) return 0;
                    }
                    s->effectsRefreshed += 1u;
                }
            }
        }

        if (rotHelperAddr) {
            if (svc.refreshRotHelper) {
                if (!svc.refreshRotHelper(svc.mem.context, rotHelperAddr, nextView)) return 0;
            } else {
                if (!mnm_draw_write32(svc.mem, rotHelperAddr, 0x8du, 0u) ||
                    !mnm_draw_write32(svc.mem, rotHelperAddr, 0xc5u, nextView)) {
                    return 0;
                }
            }
        }

        const MnmDrawU32 clearOff = cw != 0u ? 0x221u : 0x225u;
        if (!mnm_draw_write32(svc.mem, sceneAddr, clearOff, 0u)) return 0;
    }

    /* 4. Ambient water audio volume derivation (0x4ff1d0). */
    s->hasWaterVolume = 0;
    s->waterVolumeDb = 0;
    if (waterEnabled) {
        if (!mnm_consumer_water_volume_db(nonWaterCount, &s->hasWaterVolume, &s->waterVolumeDb))
            return 0;
    }
    return 1;
}

#ifdef __cplusplus
}
#endif
