#pragma once

#include "terrain_handoff_v1.h"

/* One original producer and one native consumer. The producer publishes a slot
 * with a release store to WRITTEN. The consumer owns it until acknowledging it
 * with a release store to READ. Both counters are checked before reuse.
 * Status words have separate owners. Slots carry the unchanged V1 record.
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

#define MNM_THR_ACTIVE 1u
#define MNM_THR_UNAVAILABLE 2u
#define MNM_THR_OVERRUN 3u
