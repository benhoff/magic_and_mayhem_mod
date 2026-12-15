#pragma once

#include "../../protocols/include/mnm/live_scene_world_v1.h"
#include "../../protocols/include/mnm/terrain_handoff_ring.h"

typedef struct LiveSceneTerrainFootprint {
    unsigned width, height, layers;
    unsigned column, row, diagonal, span, cut, mode;
} LiveSceneTerrainFootprint;

typedef struct LiveSceneTerrainRange {
    unsigned begin, end;
} LiveSceneTerrainRange;

/* View zero advances at most span cells from (position-diagonal) on either
 * axis. When span covers the full extent, emit one contiguous [0, extent)
 * range; otherwise split wrapped ranges in ordinal order for the sorted stream. */
static inline unsigned live_scene_terrain_ranges(unsigned start, unsigned span,
        unsigned extent, LiveSceneTerrainRange ranges[2]) {
    if (span>=extent) {
        const LiveSceneTerrainRange full={0,extent};
        ranges[0]=full;
        return 1;
    }
    if (start+span<=extent) {
        const LiveSceneTerrainRange range={start,start+span};
        ranges[0]=range;
        return 1;
    }
    const LiveSceneTerrainRange low={0,start+span-extent}, high={start,extent};
    ranges[0]=low;
    ranges[1]=high;
    return 2;
}

static inline LiveSceneTerrainFootprint live_scene_full_map_footprint(
        unsigned width, unsigned height, unsigned layers, unsigned cut, unsigned mode) {
    const unsigned full_span=width>height?width:height;
    const LiveSceneTerrainFootprint footprint={width,height,layers,0,0,0,full_span,cut,mode};
    return footprint;
}

static inline void live_scene_put_terrain_word(unsigned char* dest,unsigned value) {
    for (unsigned byte=0;byte<4;++byte) dest[byte]=(unsigned char)(value>>(8*byte));
}

/* Capture a conservative superset of the view-zero traversal before any
 * terrain visibility writes. Oversized span/diagonal values clamp cleanly to
 * the map extent so wide native viewports scan the full <=128x128 grid. */
static inline int live_scene_collect_terrain_deltas(const LiveSceneTerrainFootprint* f,
        const unsigned char* live,const unsigned char* cached,unsigned definitions,
        unsigned char* edits,unsigned capacity,unsigned* count) {
    if (!f->width || !f->height || !f->layers ||
        f->width>MNM_TH_MAX_XY || f->height>MNM_TH_MAX_XY || f->layers>MNM_TH_MAX_Z ||
        f->column>=f->width || f->row>=f->height ||
        !f->span || !f->cut || f->cut>f->layers || f->mode>1 || capacity>MNM_LSW_MAX_EDITS)
        return 0;

    const unsigned max_extent=f->width<f->height?f->width:f->height;
    unsigned diag=f->diagonal;
    if (f->span>max_extent) {
        if (diag>max_extent/2) diag=max_extent/2;
    } else if (diag>max_extent) {
        diag=max_extent;
    }
    const unsigned start_x=(f->column+f->width-diag%f->width)%f->width;
    const unsigned start_y=(f->row+f->height-diag%f->height)%f->height;
    LiveSceneTerrainRange columns[2],rows[2];
    const unsigned x_ranges=live_scene_terrain_ranges(start_x,f->span,f->width,columns);
    const unsigned y_ranges=live_scene_terrain_ranges(start_y,f->span,f->height,rows);
    const unsigned layers=!f->mode && f->cut<f->layers?f->cut+1:f->layers;
    unsigned n=0;
    for (unsigned z=0;z<layers;++z) {
        for (unsigned j=0;j<y_ranges;++j) {
            for (unsigned y=rows[j].begin;y<rows[j].end;++y) {
                const unsigned first=(z*f->height+y)*f->width;
                for (unsigned i=0;i<x_ranges;++i) {
                    unsigned cell=first+columns[i].begin;
                    const unsigned last=first+columns[i].end;
                    const unsigned char* current=live+cell*MNM_TH_CELL;
                    const unsigned char* original=cached+cell*MNM_TH_CELL;
                    for (;cell<last;++cell,current+=MNM_TH_CELL,original+=MNM_TH_CELL) {
                        const unsigned definition=mnm_thr_word(current)&0xffffu;
                        const unsigned flags=mnm_thr_word(current+8);
                        if (definition==(mnm_thr_word(original)&0xffffu) &&
                            flags==mnm_thr_word(original+8)) continue;
                        if (definition>=definitions || n==capacity) return 0;
                        live_scene_put_terrain_word(edits,cell);
                        live_scene_put_terrain_word(edits+4,definition);
                        live_scene_put_terrain_word(edits+8,flags);
                        edits+=MNM_LSW_EDIT_BYTES;
                        ++n;
                    }
                }
            }
        }
    }
    *count=n;
    return 1;
}
