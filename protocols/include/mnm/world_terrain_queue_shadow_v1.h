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
#define MNM_WQA_AUTO_READY 7u
#define MNM_WQA_INPUT 5u
#define MNM_WQA_COMPLETE 6u
#define MNM_WQA_DROP 7u
#define MNM_WQA_SORT_INPUT 8u
#define MNM_WQA_SORTED 9u
#define MNM_WQA_TICK 112u
#define MNM_WQA_DROPPED 116u
#define MNM_WQA_OBSERVATION_BYTES 120u
#define MNM_WQA_PLAN_TURN 124u
#define MNM_WQA_QUALIFIED_ART 124u /* AUTO_ASSEMBLE only; worker owns it. */
#define MNM_WQA_FORWARD_INPUT 10u
#define MNM_WQA_REUSED 11u

/* READY can reuse an earlier qualified forward reply. Its depth vector and
 * identity occupy a reserved tail of the request area. Both arrays are
 * written only by the worker while it owns FORWARD_INPUT and become
 * immutable before IDLE. The next owner can read them while holding INPUT.
 * Keys are stored in original insertion order, including exact tie inputs. */
#define MNM_WQA_READY_DEPTH (MNM_WQ_REPLY_DATA-4u*MNM_WT_MAX_QUEUE)
#define MNM_WQA_READY_ART (MNM_WQA_READY_DEPTH-4u)
#define MNM_WQA_READY_REVISION (MNM_WQA_READY_ART-4u)
#define MNM_WQA_READY_GENERATION (MNM_WQA_READY_REVISION-4u)
#define MNM_WQA_READY_REQUEST_LIMIT (MNM_WQA_READY_GENERATION-MNM_WQ_DATA)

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
#define MNM_WQA_PROFILE_MAGIC "MNMWQP04"
#define MNM_WQA_PROFILE_ROW_BYTES 96u
/* V3 appends scene publication timing and bytes. V4 appends three elapsed
 * QPC spans. Plan pickup can be inside the original traversal span. */
#define MNM_WQA_PROFILE_TRAVERSAL 21u
#define MNM_WQA_PROFILE_PLAN_PICKUP 22u
#define MNM_WQA_PROFILE_VISIBILITY 23u
#define MNM_WQA_PROFILE_LIMIT 8192u
#define MNM_WQA_PROFILE_COMMITTED 1u
#define MNM_WQA_PROFILE_REQUESTED 2u
#define MNM_WQA_PROFILE_READY 4u

/* V5 is used by the continuous visit arm. It appends the outcome at consumer
 * entry and the number of visits, bypassed appends and visit-reply bytes. */
#define MNM_WQA_VISIT_PROFILE_MAGIC "MNMWQP05"
#define MNM_WQA_VISIT_PROFILE_BYTES 112u
#define MNM_WQA_PROFILE_VISIT_STATUS 24u
#define MNM_WQA_PROFILE_VISITS 25u
#define MNM_WQA_PROFILE_VISIT_APPENDS 26u
#define MNM_WQA_PROFILE_VISIT_BYTES 27u
#define MNM_WQA_VISIT_NO_INPUT 0u
#define MNM_WQA_VISIT_UNQUALIFIED 1u
#define MNM_WQA_VISIT_NO_PLAN 2u
#define MNM_WQA_VISIT_STALE 3u
#define MNM_WQA_VISIT_BAD_REPLY 4u
#define MNM_WQA_VISIT_COMPLETE 5u
