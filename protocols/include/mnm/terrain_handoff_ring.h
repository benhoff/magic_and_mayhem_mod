#pragma once

#include "terrain_handoff_v1.h"

/* One original producer and one native consumer. The producer publishes a slot
 * with a release store to WRITTEN. The consumer owns it until acknowledging it
 * with a release store to READ. Both counters are checked before reuse.
 * Status words have separate owners. The producer marks EDIT_PENDING while
 * edits are coalescing and clears it only after publishing the resulting
 * record or establishing that terrain is unchanged. Slots carry the unchanged
 * V1 record. A coalesced edit carries the first observed edit kind.
 */
#define MNM_THR_MAGIC "MNMTR001"
#define MNM_THR_HEADER 64u
#define MNM_THR_SLOTS 4u
#define MNM_THR_STRIDE ((MNM_TH_HEADER + MNM_TH_LABEL + (MNM_TH_MAX_XY + MNM_TH_MAX_Z)*4u + \
                        MNM_TH_MAX_DEFINITIONS*MNM_TH_CATALOG + \
                        2u*MNM_TH_MAX_XY*MNM_TH_MAX_XY*MNM_TH_MAX_Z*MNM_TH_CELL + \
                        MNM_TH_TRAILER + 63u) & ~63u)
#define MNM_THR_BYTES (MNM_THR_HEADER + MNM_THR_SLOTS*MNM_THR_STRIDE)
#define MNM_THR_WRITTEN 16u
#define MNM_THR_READ 20u
#define MNM_THR_PRODUCER 24u
#define MNM_THR_CONSUMER 28u
#define MNM_THR_EDIT_PENDING 32u

#define MNM_THR_ACTIVE 1u
#define MNM_THR_UNAVAILABLE 2u
#define MNM_THR_OVERRUN 3u

/* Read only an acknowledged and current record. The game must finish using
 * the slot before publishing again. A worker must recheck the sequence after
 * reading because the producer may advance once a route deadline expires. */
static inline unsigned mnm_thr_committed(const unsigned char* ring) {
    if (!ring ||
        __atomic_load_n((const unsigned*)(ring+MNM_THR_PRODUCER),__ATOMIC_ACQUIRE)!=MNM_THR_ACTIVE ||
        __atomic_load_n((const unsigned*)(ring+MNM_THR_CONSUMER),__ATOMIC_ACQUIRE)!=MNM_THR_ACTIVE ||
        __atomic_load_n((const unsigned*)(ring+MNM_THR_EDIT_PENDING),__ATOMIC_ACQUIRE)) return 0;
    const unsigned sequence=__atomic_load_n((const unsigned*)(ring+MNM_THR_READ),__ATOMIC_ACQUIRE);
    return sequence==__atomic_load_n((const unsigned*)(ring+MNM_THR_WRITTEN),__ATOMIC_ACQUIRE) ? sequence : 0;
}

static inline unsigned mnm_thr_word(const unsigned char* p) {
    return (unsigned)p[0] | (unsigned)p[1]<<8 | (unsigned)p[2]<<16 | (unsigned)p[3]<<24;
}

static inline const unsigned char* mnm_thr_catalog(const unsigned char* ring,unsigned sequence,
                                                    unsigned width,unsigned height,unsigned layers,
                                                    unsigned count) {
    if (!sequence || sequence!=mnm_thr_committed(ring)) return 0;
    const unsigned char* record=ring+MNM_THR_HEADER+((sequence-1)%MNM_THR_SLOTS)*MNM_THR_STRIDE;
    const unsigned kind=mnm_thr_word(record+MNM_TH_KIND);
    const unsigned definitions=mnm_thr_word(record+MNM_TH_DEFINITIONS);
    const unsigned size=mnm_thr_word(record+MNM_TH_SIZE);
    const unsigned offset=MNM_TH_HEADER+MNM_TH_LABEL+(height+layers)*4;
    if (mnm_thr_word(record+8)!=MNM_TH_VERSION ||
        mnm_thr_word(record+MNM_TH_SEQUENCE)!=sequence ||
        kind<MNM_TH_INITIALIZED || kind>MNM_TH_RESET ||
        mnm_thr_word(record+MNM_TH_WIDTH)!=width || mnm_thr_word(record+MNM_TH_HEIGHT)!=height ||
        mnm_thr_word(record+MNM_TH_LAYERS)!=layers ||
        !count || count>definitions || definitions>MNM_TH_MAX_DEFINITIONS ||
        size<offset+definitions*MNM_TH_CATALOG+MNM_TH_TRAILER || size>MNM_THR_STRIDE ||
        mnm_thr_word(record+size-MNM_TH_TRAILER)!=sequence || mnm_thr_word(record+size-4)!=size) return 0;
    return record+offset;
}
