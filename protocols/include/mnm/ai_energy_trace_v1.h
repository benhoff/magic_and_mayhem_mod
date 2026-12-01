#pragma once

#include "ai_energy_v1.h"

/* Optional little-endian tail on the owned v1 scoring channel. Guest and
 * worker write separate fields for each request ordinal. Collection is finite. */
#define MNM_AI_TRACE_MAGIC 0x31525441u /* ATR1 */
#define MNM_AI_TRACE_VERSION 1u
#define MNM_AI_TRACE_ROWS 8192u
#define MNM_AI_TRACE_MODELS 16u
#define MNM_AI_TRACE_UNSEEN 0xffffffffu
#define MNM_AI_TRACE_APPLIED 1u
#define MNM_AI_TRACE_SHADOW 2u
#define MNM_AI_TRACE_TIMEOUT 3u
#define MNM_AI_TRACE_REFUSED 4u
#define MNM_AI_TRACE_CLOCK_ERROR 5u

typedef struct {
    unsigned int tick, prepare_ticks, wait_ticks, pickup_ticks, outcome;
    unsigned int compute_ns, model_check_ns, model;
} MnmAiEnergyTraceRowV1;

typedef struct {
    unsigned int dimension;
    unsigned int matrix[MNM_AI_ENERGY_MAX * MNM_AI_ENERGY_MAX];
} MnmAiEnergyTraceModelV1;

typedef struct {
    unsigned int magic, version, bytes, capacity, model_capacity;
    unsigned int guest_frequency, guest_count, host_count, picked_ordinal;
    unsigned int models, prepare_refused;
    unsigned int reserved[5];
    MnmAiEnergyTraceRowV1 rows[MNM_AI_TRACE_ROWS];
    MnmAiEnergyTraceModelV1 snapshots[MNM_AI_TRACE_MODELS];
} MnmAiEnergyTraceV1;

#define MNM_AI_TRACE_BYTES (64u + 32u * MNM_AI_TRACE_ROWS + \
                            (4u + 4u * MNM_AI_ENERGY_MAX * MNM_AI_ENERGY_MAX) * MNM_AI_TRACE_MODELS)
_Static_assert(sizeof(MnmAiEnergyTraceV1) == MNM_AI_TRACE_BYTES, "AI energy timing extent");
