#pragma once

#include "../../protocols/include/mnm/terrain_handoff_ring.h"
#include "../../protocols/include/mnm/world_terrain_plan_reference_v1.h"

typedef struct WorldPlanOverrides {
    unsigned definitions, flags;
    int sparse;
} WorldPlanOverrides;

static inline void world_plan_put_word(unsigned char* dest, unsigned value) {
    for (unsigned i=0; i<4; ++i) dest[i]=(unsigned char)(value>>(8*i));
}

/* The caller reserves dense flag space followed by the maximum definition
 * list. Stage definitions at that fixed offset while scanning both grids. */
static inline int world_plan_collect_overrides(const unsigned char* live,
        const unsigned char* cached, unsigned cells, unsigned definitions,
        int sparse, unsigned char* payload, WorldPlanOverrides* result) {
    const unsigned dense_bytes=cells*MNM_WPR_FLAG_BYTES;
    unsigned char* const staged=payload+dense_bytes;
    unsigned flag_count=0, definition_count=0;
    for (unsigned i=0; i<cells; ++i) {
        const unsigned offset=i*MNM_TH_CELL;
        const unsigned definition=mnm_thr_word(live+offset)&0xffffu;
        if (definition!=(mnm_thr_word(cached+offset)&0xffffu)) {
            if (definition>=definitions || definition_count==MNM_WPR_MAX_OVERRIDES)
                return 0;
            unsigned char* entry=staged+definition_count++*MNM_WPR_OVERRIDE_BYTES;
            world_plan_put_word(entry,i);
            world_plan_put_word(entry+4,definition);
        }
        if (sparse) {
            const unsigned flags=mnm_thr_word(live+offset+8);
            if (flags!=mnm_thr_word(cached+offset+8)) {
                if ((flag_count+1)*MNM_WPR_SPARSE_FLAG_BYTES>=dense_bytes) {
                    sparse=0;
                } else {
                    unsigned char* entry=payload+flag_count++*MNM_WPR_SPARSE_FLAG_BYTES;
                    world_plan_put_word(entry,i);
                    world_plan_put_word(entry+4,flags);
                }
            }
        }
    }
    if (sparse) {
        unsigned char* dest=payload+flag_count*MNM_WPR_SPARSE_FLAG_BYTES;
        /* Destination precedes the staged list, including when they overlap. */
        for (unsigned i=0; i<definition_count*MNM_WPR_OVERRIDE_BYTES; ++i)
            dest[i]=staged[i];
    } else {
        for (unsigned i=0; i<cells; ++i)
            world_plan_put_word(payload+i*MNM_WPR_FLAG_BYTES,
                                mnm_thr_word(live+i*MNM_TH_CELL+8));
        flag_count=0;
    }
    const WorldPlanOverrides collected={definition_count,flag_count,sparse};
    *result=collected;
    return 1;
}
