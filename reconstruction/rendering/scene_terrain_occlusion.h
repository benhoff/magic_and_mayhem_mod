#pragma once
/* Native-owned terrain rendering flags, reverse visibility and occlusion state
 * for No-CD 40209ca7 scene traversal.
 *
 * Moves all rendering-only terrain occlusion state outside PE32 memory:
 *   - Per-cell absent/occluded bits (PE32 cell+10 & 0x0040, cell+8 & 0x0004,
 *     cell+8 & 0x8000)
 *   - Occlusion view cache (0x5e4558..0x5e4568), force-visible flag (0x5e41b0),
 *     map dirty/complete flags (map+0x66ca, map+0x66ce)
 *   - 43-byte-stride diagonal occlusion bitmask workspace (0x38f1 bytes)
 *   - Water-layer non-water tile counter (scene+0x1f5)
 *
 * Gameplay/authored cell bits (+8 & 0x0003 concealment threshold,
 * +8 & 0x0078 concealment directions, +8 & 0x0080 empty-cell, +10 & 0x0001
 * occupied, +10 & 0x0008 translucent, +10 & 0x1e00 concealment visibility,
 * +10 & 0x2000 secondary occupants) remain strictly separated and untouched.
 */
#include "creature_drawing.h"
#include "scene_visual_state.h"

enum {
    MNM_TERRAIN_OCC_BODY = 0x01u,   /* PE32 cell+10 & 0x0040 */
    MNM_TERRAIN_OCC_FIRST = 0x02u,  /* PE32 cell+8  & 0x0004 */
    MNM_TERRAIN_OCC_SECOND = 0x04u, /* PE32 cell+8  & 0x8000 */
    MNM_TERRAIN_OCC_ALL = 0x07u,
    MNM_TERRAIN_OCC_MASK_PITCH = 43u,
    MNM_TERRAIN_OCC_MASK_BYTES = 0x38f1u
};

typedef struct {
    MnmDrawU8* cellFlags;
    MnmDrawU32 cellCapacity;
    MnmDrawU8* mask;
    MnmDrawU32 maskBytes;
    MnmDrawU32 maskPitch;
    MnmDrawU32 cachedCol;
    MnmDrawU32 cachedRow;
    MnmDrawU32 cachedCut;
    MnmDrawU32 cachedView;
    MnmDrawU32 cachedPlayer;
    MnmDrawU32 hasCache;
    MnmDrawU32 forceVisible;       /* mirrors 0x5e41b0 */
    MnmDrawU32 mapDirty;           /* mirrors map+0x66ca */
    MnmDrawU32 visibilityComplete; /* mirrors map+0x66ce */
    MnmDrawU32 nonWaterCount;      /* mirrors scene+0x1f5 */
} MnmTerrainOcclusionState;

typedef struct {
    int depth;
    MnmDrawU32 sprite;
    int x;
    int y;
    int shade;
    MnmDrawU32 palette;
    MnmDrawU32 kind;
    MnmDrawU32 cellIndex; /* 0xffffffffu if non-terrain / ownerless */
    MnmDrawU32 cellAddr;  /* PE32 cell address (read-only lookup of def) */
} MnmTerrainQueueRow;

static inline MnmDrawU32 mnm_occ_bswap32(MnmDrawU32 v) {
    return (v >> 24) | ((v & 0x00ff0000u) >> 8) |
           ((v & 0x0000ff00u) << 8) | (v << 24);
}

static inline int mnm_occ_read16(MnmCreatureDrawMemory m, MnmDrawU32 p,
                                 MnmDrawU32 offset, MnmDrawU32* value) {
    MnmDrawU8 b[2];
    if (p > 0xffffffffu - offset || !m.read(m.context, p + offset, b, 2))
        return 0;
    *value = (MnmDrawU32)b[0] | ((MnmDrawU32)b[1] << 8);
    return 1;
}

static inline int mnm_occ_read8(MnmCreatureDrawMemory m, MnmDrawU32 p,
                                MnmDrawU32 offset, MnmDrawU8* value) {
    return p <= 0xffffffffu - offset && m.read(m.context, p + offset, value, 1);
}

static inline int mnm_terrain_occ_init(MnmTerrainOcclusionState* s,
                                       MnmDrawU8* cellFlags,
                                       MnmDrawU32 cellCapacity,
                                       MnmDrawU8* mask,
                                       MnmDrawU32 maskBytes) {
    if (!s || (!cellFlags && cellCapacity) || (!mask && maskBytes)) return 0;
    if (maskBytes < MNM_TERRAIN_OCC_MASK_BYTES) return 0;
    s->cellFlags = cellFlags;
    s->cellCapacity = cellCapacity;
    s->mask = mask;
    s->maskBytes = maskBytes;
    s->maskPitch = MNM_TERRAIN_OCC_MASK_PITCH;
    s->cachedCol = 0;
    s->cachedRow = 0;
    s->cachedCut = 0;
    s->cachedView = 0;
    s->cachedPlayer = 0;
    s->hasCache = 0;
    s->forceVisible = 1u;
    s->mapDirty = 0u;
    s->visibilityComplete = 0u;
    s->nonWaterCount = 0u;
    for (MnmDrawU32 i = 0; i < cellCapacity; ++i) cellFlags[i] = 0u;
    for (MnmDrawU32 i = 0; i < maskBytes; ++i) mask[i] = 0u;
    return 1;
}

static inline int mnm_terrain_occ_sync_cell(MnmTerrainOcclusionState* s,
                                            MnmDrawU32 cellIndex,
                                            MnmDrawU32 peFlags8,
                                            MnmDrawU32 peFlags10) {
    if (!s || !s->cellFlags || cellIndex >= s->cellCapacity) return 0;
    MnmDrawU8 bits = 0u;
    if (peFlags10 & 0x0040u) bits |= MNM_TERRAIN_OCC_BODY;
    if (peFlags8 & 0x0004u) bits |= MNM_TERRAIN_OCC_FIRST;
    if (peFlags8 & 0x8000u) bits |= MNM_TERRAIN_OCC_SECOND;
    s->cellFlags[cellIndex] = bits;
    return 1;
}

static inline void mnm_terrain_occ_mark_dirty(MnmTerrainOcclusionState* s) {
    if (s) s->mapDirty = 1u;
}

/* Native equivalent of 004fd091..004fd0fc view/dirty cache check. */
static inline int mnm_terrain_occ_begin_frame(MnmTerrainOcclusionState* s,
                                              MnmDrawU32 col,
                                              MnmDrawU32 row,
                                              MnmDrawU32 cutLevel,
                                              MnmDrawU32 view,
                                              MnmDrawU32 player) {
    if (!s || view >= 4u) return 0;
    s->forceVisible = 1u;
    s->nonWaterCount = 0u;
    if (!s->mapDirty && s->hasCache &&
        s->cachedCol == col && s->cachedRow == row &&
        s->cachedCut == cutLevel && s->cachedView == view &&
        s->cachedPlayer == player) {
        s->forceVisible = 0u;
    } else {
        s->visibilityComplete = 0u;
    }
    return 1;
}

/* Exact 004ffd30 depth key calculation for a terrain cell (z < 500 uses height
 * table at 0x6e818c + 4*z, else z*82/100 with x+y across all views). */
static inline int mnm_terrain_occ_depth(MnmCreatureDrawMemory m,
                                        MnmDrawU32 view,
                                        MnmDrawU32 x,
                                        MnmDrawU32 y,
                                        MnmDrawU32 z,
                                        int priority,
                                        int* outDepth) {
    MnmDrawU32 rawHeight = 0u;
    int height = 0;
    if (!outDepth || view >= 4u) return 0;
    if ((int)z >= 500) {
        height = (int)((z * 82u) / 100u);
    } else {
        if (!mnm_draw_read32(m, 0x6e818cu, z * 4u, &rawHeight)) return 0;
        height = mnm_visual_i32(rawHeight);
    }
    MnmDrawU32 base = 0u;
    if ((int)z >= 500 || view == 0u) base = x + y + (MnmDrawU32)height;
    else if (view == 1u) base = y - x + (MnmDrawU32)height;
    else if (view == 2u) base = (MnmDrawU32)height - x - y;
    else base = x - y + (MnmDrawU32)height;
    *outDepth = mnm_visual_i32(base + (MnmDrawU32)priority);
    return 1;
}

static inline int mnm_terrain_occ_quantize_shade(int shade, int quantum) {
    int light = (int)(short)(shade & 0xffff);
    if (quantum != 1 && light != -127) {
        if (!quantum) return light;
        light = (light / quantum) * quantum;
    }
    return light;
}

/* Native equivalent of 004f8960 terrain() using ONLY native cellFlags for
 * occlusion/absent-layer bits and leaving PE32 cell+8/+10 completely untouched. */
static inline int mnm_terrain_occ_visit_cell(
        MnmCreatureDrawMemory m,
        MnmTerrainOcclusionState* s,
        MnmDrawU32 cellAddr,
        MnmDrawU32 cellIndex,
        MnmDrawU32 cellX,
        MnmDrawU32 cellY,
        MnmDrawU32 level,
        MnmDrawU32 view,
        MnmDrawU32 cutLevel,
        MnmDrawU32 concealMode,
        MnmDrawU32 concealPlayer,
        MnmDrawU32 terrainCatalog,
        MnmDrawU32 terrainBag,
        int anchorX,
        int anchorY,
        int basePriority,
        int light,
        int layerRamp,
        int shadeQuantum,
        MnmDrawU32 palette,
        MnmDrawU32 waterEnabled,
        MnmDrawU32 waterLayer,
        MnmDrawU32 fogEnabled,
        MnmTerrainQueueRow outRows[4],
        MnmDrawU32* outCount,
        int* outAdmitted) {
    MnmDrawU32 defId, flags8, flags10, actorId, artId;
    MnmDrawU32 bodyIdx, firstIdx, secondIdx;
    if (!s || !s->cellFlags || cellIndex >= s->cellCapacity || view >= 4u ||
        !outRows || !outCount || !outAdmitted || !terrainCatalog)
        return 0;
    *outCount = 0u;
    *outAdmitted = 1;

    if (!mnm_occ_read16(m, cellAddr, 0u, &defId) ||
        !mnm_occ_read16(m, cellAddr, 4u, &actorId) ||
        !mnm_occ_read16(m, cellAddr, 6u, &artId) ||
        !mnm_occ_read16(m, cellAddr, 8u, &flags8) ||
        !mnm_occ_read16(m, cellAddr, 10u, &flags10))
        return 0;

    /* Combine map-authored concealment bits from PE32 with native occlusion bits. */
    const MnmDrawU8 occ = s->cellFlags[cellIndex];
    const int concealedWall =
        ((flags8 & (8u << (view & 31u))) != 0u) &&
        ((flags10 & (0x200u << ((concealPlayer - 1u) & 31u))) != 0u);
    const int occludedAll =
        ((occ & MNM_TERRAIN_OCC_ALL) == MNM_TERRAIN_OCC_ALL) && !s->forceVisible;
    const int ordinary = !concealedWall && !occludedAll;
    if (!ordinary && cutLevel > 0u && (cutLevel - 1u) > level) {
        return 1;
    }

    if (defId > (0xffffffffu - terrainCatalog) / 356u) return 0;
    const MnmDrawU32 def = terrainCatalog + defId * 356u;
    if (!mnm_draw_read32(m, def, 0x84u + 4u * view, &bodyIdx) ||
        !mnm_draw_read32(m, def, 0xd0u + 4u * view, &firstIdx) ||
        !mnm_draw_read32(m, def, 0xe0u + 4u * view, &secondIdx))
        return 0;

    const MnmDrawU32 wx = cellX * 32u + 16u;
    const MnmDrawU32 wy = cellY * 32u + 16u;
    const MnmDrawU32 wz = level << 4u;

    if (artId != 0xffffu || actorId != 0xffffu || bodyIdx != 0u) {
        if (concealMode == 1u && concealPlayer < (flags8 & 3u)) *outAdmitted = 0;
        if (bodyIdx != 0u && *outAdmitted) {
            if (!terrainBag) return 0;
            int shade = light - layerRamp;
            if (shade < -127) shade = -127;
            const int qShade = mnm_terrain_occ_quantize_shade(shade, shadeQuantum);
            int depth = 0;
            if (!mnm_terrain_occ_depth(m, view, wx, wy, wz, basePriority, &depth))
                return 0;
            MnmDrawU32 sprite = 0u;
            if (!mnm_visual_resolve_frame(m, terrainBag, bodyIdx, &sprite))
                return 0;
            outRows[*outCount].depth = depth;
            outRows[*outCount].sprite = sprite;
            outRows[*outCount].x = anchorX;
            outRows[*outCount].y = anchorY;
            outRows[*outCount].shade = qShade;
            outRows[*outCount].palette = palette & 0xffffu;
            outRows[*outCount].kind = (flags10 & 8u) ? 31u : 33u;
            outRows[*outCount].cellIndex = cellIndex;
            outRows[*outCount].cellAddr = cellAddr;
            *outCount += 1u;

            /* Update native absent-layer bits instead of PE32 cell+8. */
            if (!(s->cellFlags[cellIndex] & MNM_TERRAIN_OCC_FIRST)) {
                if (!firstIdx) {
                    s->cellFlags[cellIndex] |= (MNM_TERRAIN_OCC_FIRST | MNM_TERRAIN_OCC_SECOND);
                } else {
                    if (!mnm_visual_resolve_frame(m, terrainBag, firstIdx, &sprite))
                        return 0;
                    outRows[*outCount].depth = depth;
                    outRows[*outCount].sprite = sprite;
                    outRows[*outCount].x = anchorX;
                    outRows[*outCount].y = anchorY;
                    outRows[*outCount].shade = qShade;
                    outRows[*outCount].palette = palette & 0xffffu;
                    outRows[*outCount].kind = 33u;
                    outRows[*outCount].cellIndex = cellIndex;
                    outRows[*outCount].cellAddr = cellAddr;
                    *outCount += 1u;
                }
                if (!(s->cellFlags[cellIndex] & MNM_TERRAIN_OCC_SECOND)) {
                    if (!secondIdx) {
                        s->cellFlags[cellIndex] |= MNM_TERRAIN_OCC_SECOND;
                    } else {
                        if (!mnm_visual_resolve_frame(m, terrainBag, secondIdx, &sprite))
                            return 0;
                        outRows[*outCount].depth = depth;
                        outRows[*outCount].sprite = sprite;
                        outRows[*outCount].x = anchorX;
                        outRows[*outCount].y = anchorY;
                        outRows[*outCount].shade = qShade;
                        outRows[*outCount].palette = palette & 0xffffu;
                        outRows[*outCount].kind = 33u;
                        outRows[*outCount].cellIndex = cellIndex;
                        outRows[*outCount].cellAddr = cellAddr;
                        *outCount += 1u;
                    }
                }
            }
        }
    }

    if (waterEnabled && waterLayer && level == waterLayer) {
        MnmDrawU8 defFlags = 0u;
        if (!mnm_occ_read8(m, def, 0xa8u, &defFlags)) return 0;
        const int isWater = (defFlags & 0x20u) != 0u;
        if (!isWater) s->nonWaterCount += 1u;
        if ((light > -70 || !fogEnabled) && (!defId || !isWater)) {
            MnmDrawU32 waterFrameIdx = 0u, sprite = 0u;
            int depth = 0;
            if (!terrainBag ||
                !mnm_draw_read32(m, terrainCatalog, 0x1e8u, &waterFrameIdx) ||
                !mnm_visual_resolve_frame(m, terrainBag, waterFrameIdx, &sprite) ||
                !mnm_terrain_occ_depth(m, view, wx, wy, wz, basePriority - 1, &depth))
                return 0;
            outRows[*outCount].depth = depth;
            outRows[*outCount].sprite = sprite;
            outRows[*outCount].x = anchorX;
            outRows[*outCount].y = anchorY;
            outRows[*outCount].shade = mnm_terrain_occ_quantize_shade(light, shadeQuantum);
            outRows[*outCount].palette = 0u;
            outRows[*outCount].kind = 6u;
            outRows[*outCount].cellIndex = 0xffffffffu;
            outRows[*outCount].cellAddr = 0u;
            *outCount += 1u;
        }
    }
    return 1;
}

/* Native equivalent of 005013c0 diagonal mask query and opaque stamp. */
static inline int mnm_terrain_occ_query_and_stamp(MnmCreatureDrawMemory m,
                                                  MnmTerrainOcclusionState* s,
                                                  MnmDrawU32 spriteAddr,
                                                  int x,
                                                  int y,
                                                  MnmDrawU32 kind,
                                                  int tall,
                                                  int* outCovered) {
    MnmDrawU32 spriteSize, coverage, stamp, ox, oy;
    MnmDrawU8 height, stampDx, stampDy;
    if (!s || !s->mask || !outCovered) return 0;
    *outCovered = 0;
    if (kind == 8u || kind == 9u || kind == 1u) return 1;
    if (!spriteAddr ||
        !mnm_draw_read32(m, spriteAddr, 0u, &spriteSize) ||
        !mnm_draw_read32(m, spriteAddr, 36u, &coverage))
        return 0;
    if (!coverage || coverage >= spriteSize) return 1;
    if (!mnm_draw_read32(m, spriteAddr, 32u, &stamp) ||
        !mnm_draw_read32(m, spriteAddr, 12u, &ox) ||
        !mnm_draw_read32(m, spriteAddr, 16u, &oy) ||
        !mnm_occ_read8(m, spriteAddr, stamp + 1u, &height) ||
        !mnm_occ_read8(m, spriteAddr, stamp + 2u, &stampDx) ||
        !mnm_occ_read8(m, spriteAddr, stamp + 3u, &stampDy))
        return 0;

    x = mnm_visual_i32((MnmDrawU32)x - ox - (MnmDrawU32)stampDx);
    y = mnm_visual_i32((MnmDrawU32)y - oy - (MnmDrawU32)stampDy);
    if (x < -32 || x >= (tall ? 832 : 672) || y < -32 || y >= (tall ? 632 : 512))
        return 1;

    const int bit = (2 * y + x) / 8 + 24;
    const int row = (2 * y - x + (tall ? 160 : 0) + 647) / 8 + 24;
    const int column = bit / 8;
    const MnmDrawU32 shift = ((MnmDrawU32)(bit % 8)) & 31u;
    if (row < 0 || column < 0) return 0;
    const MnmDrawU32 first = (MnmDrawU32)row * s->maskPitch + (MnmDrawU32)column;
    if (first > s->maskBytes ||
        (height && (MnmDrawU32)(height - 1u) * s->maskPitch + 4u > s->maskBytes - first))
        return 0;

    MnmDrawU32 covered = 0u;
    for (MnmDrawU32 i = 0; i < height; ++i) {
        MnmDrawU32 covWord = 0u;
        if (!mnm_draw_read32(m, spriteAddr, coverage + i * 4u, &covWord)) return 0;
        const MnmDrawU32 bits = mnm_occ_bswap32(covWord >> shift);
        const MnmDrawU32 at = first + i * s->maskPitch;
        const MnmDrawU32 cur =
            (MnmDrawU32)s->mask[at] | ((MnmDrawU32)s->mask[at + 1u] << 8) |
            ((MnmDrawU32)s->mask[at + 2u] << 16) | ((MnmDrawU32)s->mask[at + 3u] << 24);
        if ((cur & bits) != bits) break;
        covered += 1u;
    }

    if (kind == 0u || kind == 33u) {
        for (MnmDrawU32 i = 0; i < height; ++i) {
            MnmDrawU32 stampWord = 0u;
            if (!mnm_draw_read32(m, spriteAddr, stamp + 4u + i * 4u, &stampWord))
                return 0;
            const MnmDrawU32 add = mnm_occ_bswap32(stampWord >> shift);
            const MnmDrawU32 at = first + i * s->maskPitch;
            const MnmDrawU32 cur =
                (MnmDrawU32)s->mask[at] | ((MnmDrawU32)s->mask[at + 1u] << 8) |
                ((MnmDrawU32)s->mask[at + 2u] << 16) | ((MnmDrawU32)s->mask[at + 3u] << 24);
            const MnmDrawU32 val = cur | add;
            s->mask[at] = (MnmDrawU8)(val & 0xffu);
            s->mask[at + 1u] = (MnmDrawU8)((val >> 8) & 0xffu);
            s->mask[at + 2u] = (MnmDrawU8)((val >> 16) & 0xffu);
            s->mask[at + 3u] = (MnmDrawU8)((val >> 24) & 0xffu);
        }
    }

    *outCovered = (covered == height) ? 1 : 0;
    return 1;
}

static inline int mnm_terrain_occ_should_sweep(const MnmTerrainOcclusionState* s,
                                               int occlusionEnabled5e140c) {
    return s && occlusionEnabled5e140c && (!s->visibilityComplete || s->mapDirty);
}

/* Native equivalent of 004fd3d1..004fd42e + 005015f0 reverse visibility pass.
 * Scans sorted rows backwards from count-1 down to 1 (excluding row 0), updates
 * culled row kinds to 0xfffffffeu, updates ONLY native cellFlags (never PE32
 * map cells), and sets visibilityComplete = (count != capacity). */
static inline int mnm_terrain_occ_sweep(MnmCreatureDrawMemory m,
                                        MnmTerrainOcclusionState* s,
                                        MnmTerrainQueueRow* rows,
                                        MnmDrawU32 count,
                                        MnmDrawU32 capacity,
                                        MnmDrawU32 view,
                                        int tall,
                                        MnmDrawU32 terrainCatalog,
                                        MnmDrawU32 terrainBag,
                                        int occlusionEnabled5e140c,
                                        MnmDrawU32* outSwept,
                                        MnmDrawU32* outCulled) {
    if (outSwept) *outSwept = 0u;
    if (outCulled) *outCulled = 0u;
    if (!s || !s->mask || !s->cellFlags || view >= 4u) return 0;
    if (!mnm_terrain_occ_should_sweep(s, occlusionEnabled5e140c)) return 1;

    for (MnmDrawU32 i = 0; i < MNM_TERRAIN_OCC_MASK_BYTES; ++i) s->mask[i] = 0u;
    if (outSwept) *outSwept = 1u;

    for (MnmDrawU32 at = count; at > 1u; ) {
        --at;
        int covered = 0;
        if (!mnm_terrain_occ_query_and_stamp(
                m, s, rows[at].sprite, rows[at].x, rows[at].y, rows[at].kind,
                tall, &covered))
            return 0;
        if (covered) {
            rows[at].kind = 0xfffffffeu;
            if (outCulled) *outCulled += 1u;
        }
        if (rows[at].cellIndex == 0xffffffffu) continue;
        if (rows[at].cellIndex >= s->cellCapacity || !rows[at].cellAddr ||
            !terrainCatalog || !terrainBag)
            return 0;
        MnmDrawU32 defId = 0u, bodyIdx = 0u, firstIdx = 0u, secondIdx = 0u;
        MnmDrawU32 bodySpr = 0u, firstSpr = 0u, secondSpr = 0u;
        if (!mnm_occ_read16(m, rows[at].cellAddr, 0u, &defId) ||
            defId > (0xffffffffu - terrainCatalog) / 356u)
            return 0;
        const MnmDrawU32 def = terrainCatalog + defId * 356u;
        if (!mnm_draw_read32(m, def, 0x84u + 4u * view, &bodyIdx) ||
            !mnm_visual_resolve_frame(m, terrainBag, bodyIdx, &bodySpr))
            return 0;
        if (rows[at].sprite == bodySpr) {
            if (covered) s->cellFlags[rows[at].cellIndex] |= MNM_TERRAIN_OCC_BODY;
            else s->cellFlags[rows[at].cellIndex] &= (MnmDrawU8)~MNM_TERRAIN_OCC_BODY;
            continue;
        }
        if (!mnm_draw_read32(m, def, 0xd0u + 4u * view, &firstIdx) ||
            !mnm_visual_resolve_frame(m, terrainBag, firstIdx, &firstSpr))
            return 0;
        if (rows[at].sprite == firstSpr) {
            if (covered) s->cellFlags[rows[at].cellIndex] |= MNM_TERRAIN_OCC_FIRST;
            else s->cellFlags[rows[at].cellIndex] &= (MnmDrawU8)~MNM_TERRAIN_OCC_FIRST;
            continue;
        }
        if (!mnm_draw_read32(m, def, 0xe0u + 4u * view, &secondIdx) ||
            !mnm_visual_resolve_frame(m, terrainBag, secondIdx, &secondSpr))
            return 0;
        if (rows[at].sprite == secondSpr) {
            if (covered) s->cellFlags[rows[at].cellIndex] |= MNM_TERRAIN_OCC_SECOND;
            else s->cellFlags[rows[at].cellIndex] &= (MnmDrawU8)~MNM_TERRAIN_OCC_SECOND;
        }
    }

    s->visibilityComplete = (count != capacity) ? 1u : 0u;
    return 1;
}

/* Native equivalent of 004fd5c1..004fd5f4 cache update and 004fd24f dirty clear. */
static inline int mnm_terrain_occ_end_frame(MnmTerrainOcclusionState* s,
                                            MnmDrawU32 col,
                                            MnmDrawU32 row,
                                            MnmDrawU32 cutLevel,
                                            MnmDrawU32 view,
                                            MnmDrawU32 player,
                                            int occlusionEnabled5e140c) {
    if (!s || view >= 4u) return 0;
    if (occlusionEnabled5e140c) {
        s->cachedCol = col;
        s->cachedRow = row;
        s->cachedCut = cutLevel;
        s->cachedView = view;
        s->cachedPlayer = player;
        s->hasCache = 1u;
    }
    s->mapDirty = 0u;
    return 1;
}

/* Stable insertion sort matching depth ordering for small native row queues. */
static inline void mnm_terrain_occ_sort_rows(MnmTerrainQueueRow* rows,
                                             MnmDrawU32 count) {
    for (MnmDrawU32 i = 1u; i < count; ++i) {
        MnmTerrainQueueRow key = rows[i];
        MnmDrawU32 j = i;
        while (j > 0u && rows[j - 1u].depth > key.depth) {
            rows[j] = rows[j - 1u];
            --j;
        }
        rows[j] = key;
    }
}
