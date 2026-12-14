#pragma once
/* Native-owned ground picking, hover resolution and box-selection state for
 * No-CD 40209ca7 scene traversal (SM11).
 *
 * Keeps all pick working state (ground/actor/artifact depths, proximity best
 * distance/active flag, native hover highlight metadata) outside PE32 memory
 * and produces the exact downstream interaction outputs without queuing or
 * consuming original draw rows:
 *   - Ground pick coordinates: 0x6c5488 (x), 0x6c5484 (y), 0x6cbb64 (z)
 *   - Picked creature / artifact pointers: 0x656600, 0x6dbea4
 *   - Resolved hover kind: 0x6a5134 (0=none, 1=ground, 2=creature, 3=artifact)
 *   - Box-selection actor mark: actor+0x74 (cleared before pass, set by
 *     0x57ddb0 overlap when 0x6903e8 == 3)
 *
 * Rendering-only queue-slot globals (0x6c3750, 0x657d40), scene pick fields
 * (scene+0x1e9/+0x1ed/+0x1f1, scene+0xb5/+0xb9/+0xbd), queue rows and
 * submission counters remain untouched by the native guarded pass.
 */
#include "creature_drawing.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned long long MnmPickU64;

enum {
    MNM_PICK_HOVER_NONE = 0,
    MNM_PICK_HOVER_GROUND = 1,
    MNM_PICK_HOVER_CREATURE = 2,
    MNM_PICK_HOVER_ARTIFACT = 3,

    MNM_PICK_MODE_BOX_SELECT = 3u,
    MNM_PICK_SPELL_RAISE_DEAD = 52u,
    MNM_PICK_ARTIFACT_PROX_RADIUS_SQ = 900u, /* 30.0 * 30.0 from 0x5c7140 */
    MNM_PICK_HOVER_SHADE_DELTA = 32,
    MNM_PICK_ENEMY_HOVER_PALETTE = 2u,

    MNM_PICK_ADDR_ACTOR = 0x656600u,
    MNM_PICK_ADDR_ACTOR_SLOT = 0x657d40u,
    MNM_PICK_ADDR_HOVER_KIND = 0x6a5134u,
    MNM_PICK_ADDR_GROUND_SLOT = 0x6c3750u,
    MNM_PICK_ADDR_GROUND_Y = 0x6c5484u,
    MNM_PICK_ADDR_GROUND_X = 0x6c5488u,
    MNM_PICK_ADDR_GROUND_Z = 0x6cbb64u,
    MNM_PICK_ADDR_ARTIFACT = 0x6dbea4u,
    MNM_PICK_ADDR_PLAYER_TABLE = 0x643a80u,
    MNM_PICK_ADDR_ACTOR_POOL_BASE = 0x6def58u,
    MNM_PICK_ADDR_ACTOR_POOL_COUNT = 0x6def5cu,
    MNM_PICK_PLAYER_STRIDE = 0x154u,
    MNM_PICK_ACTOR_STRIDE = 0xe4bu
};

typedef struct {
    int mouseX;
    int mouseY;
    int proxRadius;
    int proxDx;
    int proxDy;
    int proxActive;

    MnmDrawU32 mode; /* 0x6903e8 */
    int boxLeft;     /* 0x690438 */
    int boxTop;      /* 0x69043c */
    int boxRight;    /* 0x690440 */
    int boxBottom;   /* 0x690444 */

    int depthFloor;    /* -(mapWidth << 6) */
    int groundDepth;   /* mirrors scene+0x1ed */
    int actorDepth;    /* mirrors scene+0x1e9 */
    int artifactDepth; /* mirrors scene+0x1f1 */

    int groundX; /* mirrors 0x6c5488 */
    int groundY; /* mirrors 0x6c5484 */
    int groundZ; /* mirrors 0x6cbb64 */

    MnmDrawU32 pickedActor;    /* mirrors 0x656600 */
    MnmDrawU32 pickedArtifact; /* mirrors 0x6dbea4 */
    int hoverKind;             /* mirrors 0x6a5134 */

    /* Native rendering-only hover highlight metadata (mirrors 0x4fd35e..0x4fd3c4). */
    int actorHoverShadeDelta;
    MnmDrawU32 actorHoverPalette;
} MnmScenePickState;

typedef struct {
    void* context;
    int (*write)(void* context, MnmDrawU32 address, const void* src, MnmDrawU32 size);
} MnmPickWriteMemory;

static inline int mnm_pick_i32(MnmDrawU32 v) {
    return v <= 0x7fffffffu ? (int)v : (int)(v - 0x80000000u) - 0x7fffffff - 1;
}

static inline int mnm_pick_read8(MnmCreatureDrawMemory m, MnmDrawU32 p,
                                 MnmDrawU32 offset, MnmDrawU8* value) {
    return p <= 0xffffffffu - offset && m.read(m.context, p + offset, value, 1u);
}

static inline int mnm_pick_abs_i32(int v) {
    return v < 0 ? -v : v;
}

static inline MnmPickU64 mnm_pick_dist_sq(int dx, int dy) {
    const MnmPickU64 ax = (MnmPickU64)(MnmDrawU32)mnm_pick_abs_i32(dx);
    const MnmPickU64 ay = (MnmPickU64)(MnmDrawU32)mnm_pick_abs_i32(dy);
    return ax * ax + ay * ay;
}

static inline int mnm_pick_write32(MnmPickWriteMemory w, MnmDrawU32 addr, MnmDrawU32 value) {
    MnmDrawU8 b[4];
    if (!w.write) return 0;
    b[0] = (MnmDrawU8)(value & 0xffu);
    b[1] = (MnmDrawU8)((value >> 8) & 0xffu);
    b[2] = (MnmDrawU8)((value >> 16) & 0xffu);
    b[3] = (MnmDrawU8)((value >> 24) & 0xffu);
    return w.write(w.context, addr, b, 4u);
}

/* Exact 0x57dcf0 RLE sprite point hit test (thiscall sprite, sx, sy, &mouse). */
static inline int mnm_pick_sprite_point(MnmCreatureDrawMemory m,
                                        MnmDrawU32 spriteAddr,
                                        int sx,
                                        int sy,
                                        int mouseX,
                                        int mouseY,
                                        int* outHit) {
    MnmDrawU32 rw = 0u, rh = 0u, rox = 0u, roy = 0u, rowOff = 0u;
    if (!outHit) return 0;
    *outHit = 0;
    if (!spriteAddr) return 0;
    if (!mnm_draw_read32(m, spriteAddr, 4u, &rw) ||
        !mnm_draw_read32(m, spriteAddr, 8u, &rh) ||
        !mnm_draw_read32(m, spriteAddr, 12u, &rox) ||
        !mnm_draw_read32(m, spriteAddr, 16u, &roy)) {
        return 0;
    }
    const int w = mnm_pick_i32(rw);
    const int h = mnm_pick_i32(rh);
    const int ox = mnm_pick_i32(rox);
    const int oy = mnm_pick_i32(roy);
    if (w <= 0 || h <= 0) return 1;

    const int left = sx - ox;
    const int top = sy - oy;
    if (mouseX < left || mouseX >= left + w || mouseY < top || mouseY >= top + h) {
        return 1;
    }
    const MnmDrawU32 localX = (MnmDrawU32)(mouseX - left);
    const MnmDrawU32 localY = (MnmDrawU32)(mouseY - top);
    if (localY > (0xffffffffu - 0x28u) / 8u) return 0;
    if (!mnm_draw_read32(m, spriteAddr, 0x28u + localY * 8u, &rowOff)) return 0;
    if (spriteAddr > 0xffffffffu - rowOff) return 0;

    const MnmDrawU32 rowAddr = spriteAddr + rowOff;
    MnmDrawU32 runIdx = 0u;
    MnmDrawU32 col = 0u;
    /* Guard bound: a valid RLE row of width w cannot need more than 2*w + 2 runs
     * unless malformed with zero-length runs; cap at 4096 bytes for safety. */
    const MnmDrawU32 maxRuns = (MnmDrawU32)w * 2u + 4u;
    const MnmDrawU32 limit = maxRuns < 4096u ? 4096u : maxRuns;
    while (runIdx < limit) {
        MnmDrawU8 runLen = 0u;
        if (!mnm_pick_read8(m, rowAddr, runIdx, &runLen)) return 0;
        col += (MnmDrawU32)runLen;
        runIdx += 1u;
        if (col > localX) {
            /* Original 0x57dcf0: eax starts at 1, increments each run, returns eax & 1.
             * runIdx == 1 (first byte = transparent run) -> (1 + 1) & 1 == 0 (miss).
             * runIdx == 2 (second byte = opaque run)    -> (2 + 1) & 1 == 1 (hit). */
            *outHit = (int)((runIdx + 1u) & 1u);
            return 1;
        }
    }
    return 0;
}

/* Exact 0x57ddb0 sprite AABB overlap test (thiscall sprite, sx, sy, &rect).
 * Preserves the exact asymmetric bounds at 0x57ddd2..0x57dde2:
 *   x0 < rect.right && x1 >= rect.left && y0 < rect.bottom && y1 >= rect.top. */
static inline int mnm_pick_sprite_rect(MnmCreatureDrawMemory m,
                                       MnmDrawU32 spriteAddr,
                                       int sx,
                                       int sy,
                                       int rectLeft,
                                       int rectTop,
                                       int rectRight,
                                       int rectBottom,
                                       int* outHit) {
    MnmDrawU32 rw = 0u, rh = 0u, rox = 0u, roy = 0u;
    if (!outHit) return 0;
    *outHit = 0;
    if (!spriteAddr) return 0;
    if (!mnm_draw_read32(m, spriteAddr, 4u, &rw) ||
        !mnm_draw_read32(m, spriteAddr, 8u, &rh) ||
        !mnm_draw_read32(m, spriteAddr, 12u, &rox) ||
        !mnm_draw_read32(m, spriteAddr, 16u, &roy)) {
        return 0;
    }
    const int x0 = sx - mnm_pick_i32(rox);
    const int y0 = sy - mnm_pick_i32(roy);
    const int x1 = x0 + mnm_pick_i32(rw);
    const int y1 = y0 + mnm_pick_i32(rh);
    *outHit = (x0 < rectRight && x1 >= rectLeft && y0 < rectBottom && y1 >= rectTop) ? 1 : 0;
    return 1;
}

/* Exact pre-traversal initialization (0x4fd31a..0x4fd336, 0x4fcf8a..0x4fcfb4,
 * 0x4f8401..0x4f841b). */
static inline int mnm_pick_begin(MnmScenePickState* s,
                                 int mapWidth,
                                 int mouseX,
                                 int mouseY,
                                 int proxRadius,
                                 MnmDrawU32 mode,
                                 int boxLeft,
                                 int boxTop,
                                 int boxRight,
                                 int boxBottom) {
    if (!s || mapWidth < 0) return 0;
    const int floorDepth = -((int)((MnmDrawU32)mapWidth << 6));
    s->mouseX = mouseX;
    s->mouseY = mouseY;
    s->proxRadius = proxRadius;
    s->proxDx = proxRadius;
    s->proxDy = proxRadius;
    s->proxActive = 1;

    s->mode = mode;
    s->boxLeft = boxLeft;
    s->boxTop = boxTop;
    s->boxRight = boxRight;
    s->boxBottom = boxBottom;

    s->depthFloor = floorDepth;
    s->groundDepth = floorDepth;
    s->actorDepth = floorDepth;
    s->artifactDepth = floorDepth;

    s->groundX = -1;
    s->groundY = -1;
    s->groundZ = -1;

    s->pickedActor = 0u;
    s->pickedArtifact = 0u;
    s->hoverKind = MNM_PICK_HOVER_NONE;

    s->actorHoverShadeDelta = 0;
    s->actorHoverPalette = 0u;
    return 1;
}

/* Exact terrain cell hit test (0x4f8ae0..0x4f8d48).
 * Tests bodySprite, then optional firstSprite and secondSprite.
 * On hit: unconditionally updates groundX/Y/Z (last hit wins), and updates
 * groundDepth only when bodyDepth > groundDepth. */
static inline int mnm_pick_test_terrain(MnmCreatureDrawMemory m,
                                        MnmScenePickState* s,
                                        int cellX,
                                        int cellY,
                                        int level,
                                        int sx,
                                        int sy,
                                        int bodyDepth,
                                        MnmDrawU32 bodySprite,
                                        MnmDrawU32 firstSprite,
                                        MnmDrawU32 secondSprite,
                                        int* outHit) {
    int hit = 0;
    if (!s || !outHit) return 0;
    *outHit = 0;
    if (!bodySprite) return 1;
    if (!mnm_pick_sprite_point(m, bodySprite, sx, sy, s->mouseX, s->mouseY, &hit))
        return 0;
    if (!hit && firstSprite) {
        if (!mnm_pick_sprite_point(m, firstSprite, sx, sy, s->mouseX, s->mouseY, &hit))
            return 0;
    }
    if (!hit && secondSprite) {
        if (!mnm_pick_sprite_point(m, secondSprite, sx, sy, s->mouseX, s->mouseY, &hit))
            return 0;
    }
    if (hit) {
        s->groundX = cellX;
        s->groundY = cellY;
        s->groundZ = level;
        if (bodyDepth > s->groundDepth) {
            s->groundDepth = bodyDepth;
        }
    }
    *outHit = hit;
    return 1;
}

/* Exact artifact hit test (0x4f972d..0x4f9832, 0x4f99b0..0x4f99d7).
 * First artifact in a cell tests squared distance < 900 (hypot < 30.0) from
 * (sx + w/2 - ox, sy + h/4 - oy); subsequent artifacts test 0x57dcf0.
 * On hit: unconditionally updates pickedArtifact, and compares depth against
 * groundDepth (scene+0x1ed) to update artifactDepth (scene+0x1f1). */
static inline int mnm_pick_test_artifact(MnmCreatureDrawMemory m,
                                         MnmScenePickState* s,
                                         MnmDrawU32 artAddr,
                                         MnmDrawU32 spriteAddr,
                                         int sx,
                                         int sy,
                                         int depth,
                                         int isFirstInCell,
                                         int* outHit) {
    int hit = 0;
    if (!s || !outHit || !artAddr || !spriteAddr) return 0;
    *outHit = 0;
    if (isFirstInCell) {
        MnmDrawU32 rw = 0u, rh = 0u, rox = 0u, roy = 0u;
        if (!mnm_draw_read32(m, spriteAddr, 4u, &rw) ||
            !mnm_draw_read32(m, spriteAddr, 8u, &rh) ||
            !mnm_draw_read32(m, spriteAddr, 12u, &rox) ||
            !mnm_draw_read32(m, spriteAddr, 16u, &roy)) {
            return 0;
        }
        const int cx = sx + (int)(rw >> 1) - mnm_pick_i32(rox);
        const int cy = sy + (int)(rh >> 2) - mnm_pick_i32(roy);
        hit = (mnm_pick_dist_sq(s->mouseX - cx, s->mouseY - cy) <
               (MnmPickU64)MNM_PICK_ARTIFACT_PROX_RADIUS_SQ)
                  ? 1
                  : 0;
    } else {
        if (!mnm_pick_sprite_point(m, spriteAddr, sx, sy, s->mouseX, s->mouseY, &hit))
            return 0;
    }
    if (hit) {
        s->pickedArtifact = artAddr;
        if (depth > s->groundDepth) {
            s->artifactDepth = depth;
        }
    }
    *outHit = hit;
    return 1;
}

/* Exact creature pick eligibility (0x4fa346..0x4fa398 + 0x466870):
 * eligible iff actor+0xe4 != 0 (living) OR local player's wizard has selected
 * spell 52 (0x34, Raise Dead). */
static inline int mnm_pick_actor_eligible(MnmCreatureDrawMemory m,
                                          MnmDrawU32 actorAddr,
                                          int localPlayer,
                                          MnmDrawU32 playerTableAddr,
                                          MnmDrawU32 actorPoolBaseAddr,
                                          MnmDrawU32 actorPoolCountAddr,
                                          int* outEligible) {
    MnmDrawU32 alive = 0u;
    if (!outEligible || !actorAddr) return 0;
    *outEligible = 0;
    if (!mnm_draw_read32(m, actorAddr, 0xe4u, &alive)) return 0;
    if (alive != 0u) {
        *outEligible = 1;
        return 1;
    }
    if (localPlayer < 0) return 1;
    const MnmDrawU32 playerEntry =
        playerTableAddr + (MnmDrawU32)localPlayer * MNM_PICK_PLAYER_STRIDE;
    MnmDrawU32 active = 0u, wizSlot = 0u, poolBase = 0u, poolCount = 0u;
    if (!mnm_draw_read32(m, playerEntry, 0u, &active) || active == 0u) return 1;
    if (!mnm_draw_read32(m, playerEntry, 0x0cu, &wizSlot)) return 0;
    if (!mnm_draw_read32(m, actorPoolBaseAddr, 0u, &poolBase) ||
        !mnm_draw_read32(m, actorPoolCountAddr, 0u, &poolCount)) {
        return 0;
    }
    if (wizSlot >= poolCount || !poolBase) return 1;
    const MnmDrawU32 wizardAddr = poolBase + wizSlot * MNM_PICK_ACTOR_STRIDE;
    MnmDrawU32 spellSlotRaw = 0u;
    if (!mnm_draw_read32(m, wizardAddr, 0x5e8u, &spellSlotRaw)) return 0;
    const int spellSlot = mnm_pick_i32(spellSlotRaw);
    if (spellSlot < 0) return 1;
    MnmDrawU32 spellId = 0u;
    if (!mnm_draw_read32(m, wizardAddr, 0x570u + (MnmDrawU32)spellSlot * 4u, &spellId))
        return 0;
    if (spellId == MNM_PICK_SPELL_RAISE_DEAD) {
        *outEligible = 1;
    }
    return 1;
}

/* Exact creature hit test (0x4fa39c..0x4fa4db and 0x4fa991..0x4fa9c2).
 * Note: in mode == 3 (box select), an overlapping sprite sets *outBoxSelected = 1
 * (caller marks actor+0x74 = 1) and does NOT update pickedActor/actorDepth; a
 * non-overlapping sprite falls through to exact/prox updating proxActive/proxDx/Dy
 * while 0x4fa991 still suppresses pickedActor/actorDepth writes. */
static inline int mnm_pick_test_actor(MnmCreatureDrawMemory m,
                                      MnmScenePickState* s,
                                      MnmDrawU32 actorAddr,
                                      MnmDrawU32 bodySprite,
                                      int bodyX,
                                      int bodyY,
                                      int bodyDepth,
                                      int eligible,
                                      int* outPicked,
                                      int* outBoxSelected) {
    int picked = 0;
    if (!s || !outPicked || !outBoxSelected || !actorAddr || !bodySprite) return 0;
    *outPicked = 0;
    *outBoxSelected = 0;
    if (!eligible) return 1;

    if (s->mode == MNM_PICK_MODE_BOX_SELECT) {
        int boxHit = 0;
        if (!mnm_pick_sprite_rect(m, bodySprite, bodyX, bodyY,
                                  s->boxLeft, s->boxTop, s->boxRight, s->boxBottom,
                                  &boxHit)) {
            return 0;
        }
        if (boxHit) {
            *outPicked = 1;
            *outBoxSelected = 1;
            return 1;
        }
    }

    int exactHit = 0;
    if (!mnm_pick_sprite_point(m, bodySprite, bodyX, bodyY,
                               s->mouseX, s->mouseY, &exactHit)) {
        return 0;
    }
    if (exactHit) {
        picked = 1;
        s->proxActive = 0;
    } else if (s->proxActive) {
        MnmDrawU32 rw = 0u, rh = 0u, rox = 0u, roy = 0u;
        if (!mnm_draw_read32(m, bodySprite, 4u, &rw) ||
            !mnm_draw_read32(m, bodySprite, 8u, &rh) ||
            !mnm_draw_read32(m, bodySprite, 12u, &rox) ||
            !mnm_draw_read32(m, bodySprite, 16u, &roy)) {
            return 0;
        }
        const int cx = bodyX + (int)(rw >> 1) - mnm_pick_i32(rox);
        const int cy = bodyY + (int)(rh >> 2) - mnm_pick_i32(roy);
        const int dx = mnm_pick_abs_i32(s->mouseX - cx);
        const int dy = mnm_pick_abs_i32(s->mouseY - cy);
        if (mnm_pick_dist_sq(dx, dy) < mnm_pick_dist_sq(s->proxDx, s->proxDy)) {
            s->proxDx = dx;
            s->proxDy = dy;
            picked = 1;
        }
    }

    *outPicked = picked;
    if (picked && s->mode != MNM_PICK_MODE_BOX_SELECT) {
        s->actorDepth = bodyDepth;
        s->pickedActor = actorAddr;
    }
    return 1;
}

/* Exact post-traversal hover resolution (0x4fd160..0x4fd1c0) and native hover
 * highlight contract (0x4fd35e..0x4fd3c4). */
static inline int mnm_pick_resolve_hover(MnmScenePickState* s,
                                         int localPlayer,
                                         int pickedActorOwner) {
    if (!s) return 0;
    int kind = MNM_PICK_HOVER_NONE;
    if (s->artifactDepth < s->actorDepth &&
        s->actorDepth > s->groundDepth &&
        s->pickedActor != 0u) {
        kind = MNM_PICK_HOVER_CREATURE;
    } else if (s->artifactDepth > s->actorDepth &&
               s->artifactDepth > s->groundDepth &&
               s->pickedArtifact != 0u) {
        kind = MNM_PICK_HOVER_ARTIFACT;
    } else if (s->groundX != -1) {
        kind = MNM_PICK_HOVER_GROUND;
    }
    s->hoverKind = kind;
    if (kind == MNM_PICK_HOVER_CREATURE && s->mode != MNM_PICK_MODE_BOX_SELECT) {
        s->actorHoverShadeDelta = MNM_PICK_HOVER_SHADE_DELTA;
        s->actorHoverPalette =
            (s->pickedActor != 0u && pickedActorOwner != localPlayer)
                ? (MnmDrawU32)MNM_PICK_ENEMY_HOVER_PALETTE
                : 0u;
    } else {
        s->actorHoverShadeDelta = 0;
        s->actorHoverPalette = 0u;
    }
    return 1;
}

/* Commit ONLY the 6 gameplay/interaction globals (never queue-slot indices
 * 0x6c3750/0x657d40 or scene pick fields). */
static inline int mnm_pick_commit_interaction_outputs(MnmPickWriteMemory w,
                                                      const MnmScenePickState* s) {
    if (!s || !w.write) return 0;
    return mnm_pick_write32(w, MNM_PICK_ADDR_GROUND_X, (MnmDrawU32)s->groundX) &&
           mnm_pick_write32(w, MNM_PICK_ADDR_GROUND_Y, (MnmDrawU32)s->groundY) &&
           mnm_pick_write32(w, MNM_PICK_ADDR_GROUND_Z, (MnmDrawU32)s->groundZ) &&
           mnm_pick_write32(w, MNM_PICK_ADDR_ACTOR, s->pickedActor) &&
           mnm_pick_write32(w, MNM_PICK_ADDR_ARTIFACT, s->pickedArtifact) &&
           mnm_pick_write32(w, MNM_PICK_ADDR_HOVER_KIND, (MnmDrawU32)s->hoverKind);
}

#ifdef __cplusplus
}
#endif
