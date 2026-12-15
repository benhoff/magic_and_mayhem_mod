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

static inline int mnm_rim_window_init(const MnmRimCamera* cam, MnmRimWindow* out) {
    if (!cam || !out) return 0;
    out->active = 0;
    if (!cam->width || !cam->height || !cam->layers ||
        cam->width > 128u || cam->height > 128u || cam->layers > 32u ||
        cam->view > 3u || !cam->cutLevel || cam->cutLevel > cam->layers ||
        cam->mode > 1u ||
        cam->column < 0 || cam->column >= (int)cam->width ||
        cam->row < 0 || cam->row >= (int)cam->height ||
        !cam->nativeWidth || !cam->nativeHeight ||
        cam->nativeWidth > 4096u || cam->nativeHeight > 4096u) {
        return 0;
    }
    if (cam->nativeWidth <= cam->pe32Width && cam->nativeHeight <= cam->pe32Height) {
        return 0;
    }

    const unsigned halfW = (cam->nativeWidth + 1u) / 2u + 96u;
    const unsigned halfH = (cam->nativeHeight + 1u) / 2u + 80u + cam->layers * 16u;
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
    /* Native viewport is {0, 0, nativeWidth, nativeHeight} -> f11=0, f15=0. */
    const int cx = (int)(cam->nativeWidth / 2u);
    const int cy = 16 * (cam->f41 - 2 * d) + (int)(cam->nativeHeight / 2u) + cam->f4d;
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

    /* Matches terrainTraversalViewport({0, 0, nativeW, nativeH}):
     * v = {32, 16, nativeW + 32, nativeH + 80}, margin = {v.left - 64, v.top - 48}. */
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
    out->vpRight = (int)cam->nativeWidth + 32;
    out->vpBottom = (int)cam->nativeHeight + 80;
    return 1;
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

#ifdef __cplusplus
}
#endif
