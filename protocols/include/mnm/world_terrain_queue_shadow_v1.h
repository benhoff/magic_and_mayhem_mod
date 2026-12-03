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
#define MNM_WQA_AUTO_SORT 4u
#define MNM_WQA_AUTO_ASSEMBLE 5u
#define MNM_WQA_AUTO_FORWARD 6u
#define MNM_WQA_INPUT 5u
#define MNM_WQA_COMPLETE 6u
#define MNM_WQA_DROP 7u
#define MNM_WQA_SORT_INPUT 8u
#define MNM_WQA_SORTED 9u
#define MNM_WQA_TICK 112u
#define MNM_WQA_DROPPED 116u
#define MNM_WQA_OBSERVATION_BYTES 120u
#define MNM_WQA_PLAN_TURN 124u
#define MNM_WQA_FORWARD_INPUT 10u

/* Forward layout has the same pick, flags and visit payload. The full
 * pre-sort witness belongs to qualification. There is no sorter reply. */
#define MNM_WQA_FORWARD_MAGIC "MNMWQF01"

/* AUTO_SORT first qualifies against the complete original witness. Subsequent
 * MIXED requests use the same header with MNMWQC01, one set of normalized
 * rows and the contiguous visit layout. The worker publishes only slot
 * indices, then the turn in COMMIT. Only the worker releases the terminal
 * lease. In this mode the wait counter records microseconds. */
#define MNM_WQA_SORT_MAGIC "MNMWQC01"
/* Same qualification and reply. Its pre-sort witness is one signed depth
 * key per original slot. All terrain positions and keys are reconstructed
 * independently from the visit layout and committed plan. */
#define MNM_WQA_ASSEMBLE_MAGIC "MNMWQD01"
#define MNM_WQA_QUALIFIED_REVISION MNM_WQ_LAYOUT_BYTES
#define MNM_WQA_WAIT_US MNM_WQ_WAIT_MS
#define MNM_WQA_SORT_WAIT_US 8000u

#define MNM_WQA_MAGIC "MNMWQS01"
#define MNM_WQA_HEADER 48u
#define MNM_WQA_SIZE 12u
#define MNM_WQA_ROWS 16u
#define MNM_WQA_LAYOUT_BYTES 20u
#define MNM_WQA_ASSEMBLY_BYTES 24u
#define MNM_WQA_PICK 28u
#define MNM_WQA_MAP_SAMPLES 4u
#define MNM_WQA_SAMPLES 8u

/* Fixed-size optional profile. Header is magic, row bytes, mode, QPC
 * frequency (64 bit), row count and overflow count. Each row consists of
 * generation, revision, tick, four camera coordinates, count, outcome bits,
 * entry QPC (64 bit), elapsed QPC ticks and CPU (100 ns) through consumer
 * entry, wait microseconds, traffic bytes and a pointer-free order hash.
 * Version 2 appends QPC ticks around the original sort call (zero when
 * bypassed), nonterrain rows, and adjacent equal-key terrain/legacy pairs
 * at sort return, before original visibility mutates the row kinds. */
#define MNM_WQA_PROFILE_WIRE "MNM_LIVE_TERRAIN_QUEUE_PROFILE_CHANNEL"
#define MNM_WQA_PROFILE_MAGIC "MNMWQP03"
#define MNM_WQA_PROFILE_ROW_BYTES 84u
#define MNM_WQA_PROFILE_LIMIT 8192u
#define MNM_WQA_PROFILE_COMMITTED 1u
#define MNM_WQA_PROFILE_REQUESTED 2u
#define MNM_WQA_PROFILE_READY 4u
