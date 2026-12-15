#pragma once
/* Pure C99 expanded native-viewport cell traversal helper for guarded PE32
 * rim cell maintenance (SM14 + widescreen native viewport):
 *   - #1 Local first-discovery sight propagation (0x506220 / 0x466870 / 0x508ca0)
 *   - #2 Creature occupancy bit-0 repair (cell+10 |= 1)
 *   - #3 Effect stale-head unlink (0x49bd20) and cut check (0x49a600)
 *
 * Matches reconstruction/rendering/terrain_camera.cpp (expandTerrainCameraWindow)
 * and reconstruction/rendering/terrain_traversal.{hpp,cpp} (TerrainViewProjection
 * + clipped row traversal) across all four camera orientations (view 0..3).
 */
#ifdef __cplusplus
extern "C" {
#endif

typedef struct MnmRimCamera {
    unsigned width, height, layers;
    unsigned view;
    unsigned cutLevel, mode;
    int column, row;
    int f41, f45, f49, f4d;
    unsigned nativeWidth, nativeHeight;
    unsigned pe32Width, pe32Height;
} MnmRimCamera;

typedef struct MnmRimWindow {
    int active;
    unsigned width, height, layers;
    unsigned view;
    unsigned span, diagonal;
    unsigned maxLayers;
    int startX, startY;
    int originX, originY;
    int marginX, marginY;
    int vpRight, vpBottom;
} MnmRimWindow;

typedef struct MnmRimRowRange {
    unsigned colBegin;
    unsigned colEnd;
    int anchorX;
    int anchorY;
} MnmRimRowRange;

static inline int mnm_rim_wrap(int value, unsigned period) {
    const int p = (int)period;
    const int rem = value % p;
    return rem < 0 ? rem + p : rem;
}

static inline int mnm_rim_window_init_extent(const MnmRimCamera* cam,
                                             unsigned effW, unsigned effH,
                                             MnmRimWindow* out) {
    if (!cam || !out) return 0;
    out->active = 0;
    if (!cam->width || !cam->height || !cam->layers ||
        cam->width > 128u || cam->height > 128u || cam->layers > 32u ||
        cam->view > 3u || !cam->cutLevel || cam->cutLevel > cam->layers ||
        cam->mode > 1u ||
        cam->column < 0 || cam->column >= (int)cam->width ||
        cam->row < 0 || cam->row >= (int)cam->height ||
        !effW || !effH || effW > 4096u || effH > 4096u) {
        return 0;
    }

    const unsigned halfW = (effW + 1u) / 2u + 96u;
    const unsigned halfH = (effH + 1u) / 2u + 80u + cam->layers * 16u;
    unsigned diag = (halfW + 63u) / 64u + (halfH + 31u) / 32u + 2u;
    unsigned span = diag * 2u + 1u;
    const unsigned maxExt = cam->width < cam->height ? cam->width : cam->height;
    if (span > maxExt) {
        span = maxExt;
        if (diag > maxExt / 2u) diag = maxExt / 2u;
    } else if (diag > maxExt) {
        diag = maxExt;
    }

    const int d = (int)diag;
    const int offX = (cam->view == 1u || cam->view == 2u) ? d : -d;
    const int offY = (cam->view >= 2u) ? d : -d;
    const int startX = mnm_rim_wrap(cam->column + offX, cam->width);
    const int startY = mnm_rim_wrap(cam->row + offY, cam->height);

    const int sum = cam->f45 + cam->f49;
    const int diff = cam->f45 - cam->f49;
    /* Unified viewport is {0, 0, effW, effH} -> f11=0, f15=0. */
    const int cx = (int)(effW / 2u);
    const int cy = 16 * (cam->f41 - 2 * d) + (int)(effH / 2u) + cam->f4d;
    const int halfSum = (int)((unsigned)sum >> 1);
    int ox = 0, oy = 0;
    switch (cam->view) {
    case 0u:
        ox = cx - diff;
        oy = cy - halfSum;
        break;
    case 1u:
        ox = cx - sum;
        oy = cy + diff / 2;
        break;
    case 2u:
        ox = cx + diff;
        oy = cy + halfSum;
        break;
    default:
        ox = cx + sum;
        oy = cy - diff / 2;
        break;
    }

    /* Matches terrainTraversalViewport({0, 0, effW, effH}):
     * v = {32, 16, effW + 32, effH + 80}, margin = {v.left - 64, v.top - 48}. */
    out->active = 1;
    out->width = cam->width;
    out->height = cam->height;
    out->layers = cam->layers;
    out->view = cam->view;
    out->span = span;
    out->diagonal = diag;
    out->maxLayers = (cam->view == 0u)
        ? ((cam->mode == 0u && cam->cutLevel < cam->layers) ? (cam->cutLevel + 1u) : cam->layers)
        : cam->cutLevel;
    out->startX = startX;
    out->startY = startY;
    out->originX = ox;
    out->originY = oy;
    out->marginX = -32;
    out->marginY = -32;
    out->vpRight = (int)effW + 32;
    out->vpBottom = (int)effH + 80;
    return 1;
}

static inline int mnm_rim_window_init(const MnmRimCamera* cam, MnmRimWindow* out) {
    if (!cam || !out) return 0;
    out->active = 0;
    if (!cam->nativeWidth || !cam->nativeHeight ||
        (cam->nativeWidth <= cam->pe32Width && cam->nativeHeight <= cam->pe32Height)) {
        return 0;
    }
    return mnm_rim_window_init_extent(cam, cam->nativeWidth, cam->nativeHeight, out);
}

/* Full unified window for direct host-pick state-only maintenance (skipping
 * PE32 0x4f83f0..0x4fc930 traversal). Covers max(native, pe32) at all sizes. */
static inline int mnm_rim_window_init_direct(const MnmRimCamera* cam, MnmRimWindow* out) {
    if (!cam || !out) return 0;
    out->active = 0;
    const unsigned effW = cam->nativeWidth > cam->pe32Width ? cam->nativeWidth : cam->pe32Width;
    const unsigned effH = cam->nativeHeight > cam->pe32Height ? cam->nativeHeight : cam->pe32Height;
    return mnm_rim_window_init_extent(cam, effW, effH, out);
}

static inline int mnm_rim_row_range(const MnmRimWindow* w, unsigned layer,
                                    unsigned r, MnmRimRowRange* out) {
    if (!w || !out || !w->active || layer >= w->maxLayers || r >= w->span) return 0;
    int x = w->originX - 32 * (int)r;
    int y = w->originY + 16 * (int)r - 16 * (int)layer;
    int skip = 0;
    if (x <= w->marginX) {
        const int n = (w->marginX - x) / 32;
        skip += n;
        x += 32 * n;
        y += 16 * n;
    }
    if (y <= w->marginY) {
        const int n = (w->marginY - y) / 16;
        skip += n;
        x += 32 * n;
        y += 16 * n;
    }
    if (skip < 0) skip = 0;
    if ((unsigned)skip >= w->span || x >= w->vpRight || y >= w->vpBottom) return 0;
    const int endX = skip + (w->vpRight - x + 32) / 32;
    const int endY = skip + (w->vpBottom - y + 16) / 16;
    int end = (int)w->span;
    if (endX < end) end = endX;
    if (endY < end) end = endY;
    if (end <= skip) return 0;
    out->colBegin = (unsigned)skip;
    out->colEnd = (unsigned)end;
    out->anchorX = x;
    out->anchorY = y;
    return 1;
}

static inline void mnm_rim_map_cell(const MnmRimWindow* w, unsigned r, unsigned col,
                                    unsigned* outX, unsigned* outY) {
    switch (w->view) {
    case 0u:
        *outX = (unsigned)mnm_rim_wrap(w->startX + (int)col, w->width);
        *outY = (unsigned)mnm_rim_wrap(w->startY + (int)r, w->height);
        break;
    case 1u:
        *outX = (unsigned)mnm_rim_wrap(w->startX - (int)r, w->width);
        *outY = (unsigned)mnm_rim_wrap(w->startY + (int)col, w->height);
        break;
    case 2u:
        *outX = (unsigned)mnm_rim_wrap(w->startX - (int)col, w->width);
        *outY = (unsigned)mnm_rim_wrap(w->startY - (int)r, w->height);
        break;
    default:
        *outX = (unsigned)mnm_rim_wrap(w->startX + (int)r, w->width);
        *outY = (unsigned)mnm_rim_wrap(w->startY - (int)col, w->height);
        break;
    }
}

typedef struct MnmDirectMaintParams {
    unsigned char* cells;
    unsigned totalCells;
    const unsigned char* catalog;
    unsigned definitions;
    unsigned waterEnabled;
    unsigned waterLayer;
    int useHostWaterCount;
    unsigned hostNonWaterCount;
    unsigned concealMode;
    unsigned concealPlayer;
    unsigned localPlayer;
    unsigned char* actorBase;
    unsigned actorCap;
    unsigned char* effectBase;
    unsigned effectCap;
    unsigned* visitedBits;
    int runJitterRng;
} MnmDirectMaintParams;

typedef struct MnmDirectMaintCallbacks {
    void* ctx;
    void (*unlinkEffect)(void* ctx, unsigned char* effect, unsigned char* cell);
    int (*cutEffect)(void* ctx, unsigned char* effect, unsigned char* cell);
    int (*isLocalActor)(void* ctx, unsigned char* actor);
    unsigned (*findCommander)(void* ctx, unsigned player);
    void (*propagateSight)(void* ctx, unsigned char* actor, unsigned flag,
                           unsigned player, unsigned source);
    void (*drawParticleRng)(void* ctx);
} MnmDirectMaintCallbacks;

typedef struct MnmDirectMaintStats {
    unsigned cellsVisited;
    unsigned entityCells;
    unsigned effectsUnlinked;
    unsigned effectsCut;
    unsigned occupancyRepaired;
    unsigned sightDiscoveries;
    unsigned jitterRngDraws;
    unsigned nonWaterCount;
} MnmDirectMaintStats;

static inline unsigned mnm_rim_r16(const unsigned char* p) {
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static inline unsigned mnm_rim_r32(const unsigned char* p) {
    return (unsigned)p[0] | ((unsigned)p[1] << 8) |
           ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

/* Freestanding state-only cell maintenance pass over a validated MnmRimWindow.
 * Preserves all non-rendering gameplay side effects without PE32 draw-queue
 * submission or legacy picking:
 *   - Water-layer nonWaterCount (either taken directly from host SceneSession
 *     in O(1) or counted on layer == waterLayer as fallback)
 *   - Effect stale-head unlink (0x49bd20) and cut check (0x49a600)
 *   - Creature occupancy bit-0 repair (occCell+10 |= 1)
 *   - Local first-discovery sight propagation (0x506220/0x466870/0x508ca0)
 *   - Conditional creature particle R250 jitter draw (0x54e200)
 *
 * When visitedBits == NULL (direct host-pick mode), every (z, r, col) in the
 * window already maps injectively onto (cx, cy, z) since span <= min(W, H),
 * eliminating the 64 KiB visited-cell bitmap completely. */
static inline int mnm_rim_maintain_window(const MnmRimWindow* w,
                                          const MnmDirectMaintParams* p,
                                          const MnmDirectMaintCallbacks* cb,
                                          MnmDirectMaintStats* outStats) {
    MnmDirectMaintStats st;
    st.cellsVisited = 0u;
    st.entityCells = 0u;
    st.effectsUnlinked = 0u;
    st.effectsCut = 0u;
    st.occupancyRepaired = 0u;
    st.sightDiscoveries = 0u;
    st.jitterRngDraws = 0u;
    st.nonWaterCount = 0u;

    if (!w || !w->active || !p || !p->cells || !p->totalCells || !cb) {
        if (outStats) *outStats = st;
        return 0;
    }

    if (p->useHostWaterCount) {
        st.nonWaterCount = (p->waterEnabled && p->waterLayer) ? p->hostNonWaterCount : 0u;
    }

    const unsigned width = w->width;
    const unsigned height = w->height;
    const unsigned layers = w->layers;

    for (unsigned z = 0u; z < w->maxLayers; ++z) {
        const unsigned layerBase = z * height;
        const int needWaterOnLayer =
            !p->useHostWaterCount && p->waterEnabled && p->waterLayer &&
            z == p->waterLayer && p->catalog && p->definitions;

        for (unsigned r = 0u; r < w->span; ++r) {
            MnmRimRowRange range;
            if (!mnm_rim_row_range(w, z, r, &range)) continue;

            for (unsigned col = range.colBegin; col < range.colEnd; ++col) {
                unsigned cx = 0u, cy = 0u;
                mnm_rim_map_cell(w, r, col, &cx, &cy);
                const unsigned cellIdx = (layerBase + cy) * width + cx;
                if (cellIdx >= p->totalCells) continue;

                if (p->visitedBits) {
                    const unsigned bit = 1u << (cellIdx & 31u);
                    if (p->visitedBits[cellIdx >> 5] & bit) continue;
                    p->visitedBits[cellIdx >> 5] |= bit;
                }
                ++st.cellsVisited;

                unsigned char* const here = p->cells + cellIdx * 12u;
                const unsigned entityPair = mnm_rim_r32(here + 2u);
                if (!needWaterOnLayer && entityPair == 0xffffffffu) continue;

                const unsigned flags8 = mnm_rim_r16(here + 8u);
                const unsigned flags10 = mnm_rim_r16(here + 10u);
                if ((flags10 & 0x4000u) || (z != p->waterLayer && (flags8 & 0x80u)))
                    continue;

                if (needWaterOnLayer) {
                    const unsigned defId = mnm_rim_r16(here);
                    if (defId < p->definitions &&
                        !(p->catalog[defId * 356u + 0xa8u] & 0x20u)) {
                        ++st.nonWaterCount;
                    }
                }

                if (entityPair == 0xffffffffu) continue;
                ++st.entityCells;

                const unsigned effHead = entityPair & 0xffffu;
                const unsigned actorId = entityPair >> 16;

                if (effHead != 0xffffu && p->effectBase && p->effectCap) {
                    unsigned guard = 0u;
                    for (unsigned slot = effHead;
                         slot != 0xffffu && slot < p->effectCap && guard < p->effectCap;
                         ++guard) {
                        unsigned char* const ep = p->effectBase + slot * 0x22eu;
                        if (!mnm_rim_r32(ep + 4u) ||
                            mnm_rim_r32(ep + 8u) != cx ||
                            mnm_rim_r32(ep + 12u) != cy ||
                            mnm_rim_r32(ep + 16u) != z) {
                            if (cb->unlinkEffect) cb->unlinkEffect(cb->ctx, ep, here);
                            ++st.effectsUnlinked;
                        } else if (cb->cutEffect && cb->cutEffect(cb->ctx, ep, here)) {
                            ++st.effectsCut;
                            break;
                        }
                        slot = mnm_rim_r16(ep + 0x1a0u);
                    }
                }

                if (actorId != 0xffffu && p->actorBase && actorId < p->actorCap) {
                    unsigned char* const a = p->actorBase + actorId * 0xe4bu;
                    if (mnm_rim_r32(a + 4u)) {
                        const unsigned ax0 = mnm_rim_r32(a + 8u);
                        const unsigned ay0 = mnm_rim_r32(a + 12u);
                        const unsigned az0 = mnm_rim_r32(a + 16u);
                        const unsigned behavior = mnm_rim_r32(a + 0x5ecu);
                        unsigned char* occCell = here;
                        if (ax0 < width && ay0 < height && az0 < layers) {
                            const unsigned occIdx = (az0 * height + ay0) * width + ax0;
                            if (occIdx < p->totalCells) {
                                occCell = p->cells + occIdx * 12u;
                                if (behavior == 1u && !(mnm_rim_r16(occCell + 10u) & 1u)) {
                                    occCell[10] |= 1u;
                                    ++st.occupancyRepaired;
                                }
                            }
                        }

                        int sighted = 0;
                        if (p->localPlayer < 8u) {
                            const unsigned sightOff = 0x24u + p->localPlayer * 4u;
                            if (!mnm_rim_r32(a + sightOff) &&
                                cb->isLocalActor && cb->findCommander && cb->propagateSight &&
                                cb->isLocalActor(cb->ctx, a)) {
                                const unsigned src = cb->findCommander(cb->ctx, p->localPlayer);
                                cb->propagateSight(cb->ctx, a, 1u, p->localPlayer, src);
                                ++st.sightDiscoveries;
                            }
                            sighted = mnm_rim_r32(a + sightOff) != 0u;
                        }

                        if (p->runJitterRng && cb->drawParticleRng && sighted) {
                            const int admitted = !(p->concealMode == 1u &&
                                                   p->concealPlayer < (flags8 & 3u));
                            const unsigned refreshedF10 = mnm_rim_r16(here + 10u);
                            const int isBody = (occCell == here) || ((refreshedF10 & 1u) != 0u);
                            if (admitted && isBody &&
                                mnm_rim_r32(a + 0x798u) &&
                                mnm_rim_r32(a + 0xa0u) != 1u &&
                                mnm_rim_r32(a + 0x7cdu) != 3u) {
                                cb->drawParticleRng(cb->ctx);
                                ++st.jitterRngDraws;
                            }
                        }
                    }
                }
            }
        }
    }

    if (outStats) *outStats = st;
    return 1;
}

#ifdef __cplusplus
}
#endif
