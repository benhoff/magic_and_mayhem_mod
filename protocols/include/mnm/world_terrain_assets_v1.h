#pragma once
#include "world_terrain_draws_v1.h"
#include <stdint.h>

/* Suffix of the nonce-paired terrain source catalog. The World owner submits
 * a bounded list of frame/style misses with the map label and palette inputs.
 * It never waits for the worker. Only the native writer publishes handles;
 * source entries remain immutable until the session ends. */
#define MNM_TA_MAGIC "MNMWTA01"
#define MNM_TA_READY (MNM_TS_BYTES+8u)
#define MNM_TA_STATE (MNM_TS_BYTES+12u)
#define MNM_TA_REQUESTS (MNM_TS_BYTES+16u)
#define MNM_TA_REQUEST_BYTES (MNM_TS_BYTES+20u)
#define MNM_TA_REQUEST_GENERATION (MNM_TS_BYTES+24u)
#define MNM_TA_GENERATION (MNM_TS_BYTES+28u)
#define MNM_TA_COUNT (MNM_TS_BYTES+32u)
#define MNM_TA_LABEL_SIZE (MNM_TS_BYTES+36u)
#define MNM_TA_LABEL (MNM_TS_BYTES+40u)
#define MNM_TA_MAX_LABEL 256u
#define MNM_TA_MISSES (MNM_TA_LABEL+MNM_TA_MAX_LABEL)
#define MNM_TA_MAX_MISSES 1024u
#define MNM_TA_INDEX (MNM_TA_MISSES+MNM_TA_MAX_MISSES*8u)
#define MNM_TA_SLOTS 16384u
#define MNM_TA_PROBES 32u
#define MNM_TA_BYTES (MNM_TA_INDEX+MNM_TA_SLOTS*4u)
#define MNM_TA_REQUEST 1u

/* Optional plan suffix. The source worker owns rows until REPLY. PE32
 * binds them to the live sorted queue and supplies ranks before publishing
 * World commands. The slot stays leased until the resident World ACK. */
#define MNM_TA_PLAN_MAGIC "MNMWTAR1"
#define MNM_TA_PLAN_OFFSET MNM_TA_BYTES
#define MNM_TA_PLAN_BYTES (MNM_TA_PLAN_OFFSET+MNM_TD_RANK+MNM_TD_MAX_ROWS*4u)

static inline uint32_t mnm_ta_bucket(uint32_t frame, uint32_t style) {
    const uint32_t hash=(frame*0x9e3779b1u)^(style*0x85ebca6bu);
    return (hash^(hash>>16))&(MNM_TA_SLOTS-1);
}

/* A context gives the bounds and origin of the view-zero projection, then
 * canvas, extent and clip. The packed grid has width, height and layers in
 * successive bytes and one reserved byte. Start column and row occupy the
 * lowest bytes of the packed start. Placements carry a source handle and cell
 * ordinal in the original mixed draw order. */
#define MNM_TA_CONTEXT 0x31434154u
#define MNM_TA_CONTEXT_BYTES 60u
#define MNM_TA_PLACEMENT 0x31504154u
/* Same payload and logical raster, emitted at the guarded caller splice. */
#define MNM_TA_BYPASSED_PLACEMENT 0x31424154u
#define MNM_TA_PLACEMENT_BYTES 20u

static inline int mnm_ta_project(uint32_t grid, uint32_t start, uint32_t cell,
                                 int32_t* x, int32_t* y) {
    const uint32_t width=grid&255u, height=(grid>>8)&255u, layers=(grid>>16)&255u;
    const uint32_t start_x=start&255u, start_y=(start>>8)&255u;
    if (!width || width>128 || !height || height>128 || !layers || layers>32 ||
        grid>>24 || start>>16 || start_x>=width || start_y>=height ||
        cell>=width*height*layers)
        return 0;
    const uint32_t row=cell/width;
    const int32_t dx=(int32_t)(cell-row*width)-(int32_t)start_x;
    const int32_t dy=(int32_t)(row%height)-(int32_t)start_y;
    const int32_t col=dx<0?dx+(int32_t)width:dx;
    const int32_t local_row=dy<0?dy+(int32_t)height:dy;
    *x=(col-local_row)*32;
    *y=(col+local_row-(int32_t)(row/height))*16;
    return 1;
}
