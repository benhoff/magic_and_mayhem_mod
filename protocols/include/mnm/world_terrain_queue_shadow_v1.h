#pragma once

#include "world_terrain_queue_v1.h"

/* AUTO uses the same private mapping and a single leased turn. The producer
 * publishes an immutable MNMWTR02/03 prefix before traversal. At consumer
 * entry it commits the diagnostic suffix, or drops the turn. Only the
 * worker releases either terminal state back to IDLE. There is no reply.
 *
 * The suffix starts at DATA + REQUEST_BYTES. Its payload is the packed
 * post-traversal flag bits (0x0004, 0x8000 per cell), original pre-sort
 * and sorted witnesses, a MNMWTL01 layout, and a zero-binding MNMWAS01
 * visibility/consumer witness. All fields are little endian. */
#define MNM_WQA_AUTO 3u
#define MNM_WQA_INPUT 5u
#define MNM_WQA_COMPLETE 6u
#define MNM_WQA_DROP 7u
#define MNM_WQA_TICK 112u
#define MNM_WQA_DROPPED 116u
#define MNM_WQA_OBSERVATION_BYTES 120u

#define MNM_WQA_MAGIC "MNMWQS01"
#define MNM_WQA_HEADER 48u
#define MNM_WQA_SIZE 12u
#define MNM_WQA_ROWS 16u
#define MNM_WQA_LAYOUT_BYTES 20u
#define MNM_WQA_ASSEMBLY_BYTES 24u
#define MNM_WQA_PICK 28u
#define MNM_WQA_MAP_SAMPLES 4u
#define MNM_WQA_SAMPLES 8u
