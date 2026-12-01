#pragma once

/* Optional little-endian evaluator tail on the owned energy channel. All
 * active layers are present and observed. Slots contain owned numeric bytes,
 * with no game addresses. The request ordinal protects the slot and result. */
#define MNM_AI_EVAL_MAGIC 0x31455641u /* AVE1 */
#define MNM_AI_EVAL_VERSION 1u
#define MNM_AI_EVAL_DIMENSION 128u
#define MNM_AI_EVAL_LAYERS 3u
#define MNM_AI_EVAL_SLOTS 4u
#define MNM_AI_EVAL_NODE_WORDS 12u
#define MNM_AI_EVAL_SHADOW 1u
#define MNM_AI_EVAL_APPLY 2u
#define MNM_AI_EVAL_MATCHES 32u

typedef struct {
    unsigned int outside;
    unsigned int nodes[MNM_AI_EVAL_DIMENSION * MNM_AI_EVAL_NODE_WORDS];
    unsigned int weights[MNM_AI_EVAL_DIMENSION * MNM_AI_EVAL_DIMENSION];
} MnmAiEvalLayerV1;

typedef struct {
    unsigned int dimension, layers;
    MnmAiEvalLayerV1 layer[MNM_AI_EVAL_LAYERS];
} MnmAiEvalModelV1;

typedef struct {
    unsigned int magic, version, bytes, mode, slot;
    unsigned int accepted, inexact, normalized, minimum;
    unsigned int matched, applied, disagreed, refused, uploaded, reused;
    unsigned int normalized_matched, normalized_disagreed, normalized_applied, reserved[2];
    unsigned int energy[MNM_AI_EVAL_LAYERS], probability[MNM_AI_EVAL_LAYERS];
    unsigned int features[MNM_AI_EVAL_DIMENSION];
    MnmAiEvalModelV1 models[MNM_AI_EVAL_SLOTS];
} MnmAiEvaluatorV1;

#define MNM_AI_EVAL_BYTES (4u * (20u + 2u * MNM_AI_EVAL_LAYERS + MNM_AI_EVAL_DIMENSION + \
    MNM_AI_EVAL_SLOTS * (2u + MNM_AI_EVAL_LAYERS * (1u + MNM_AI_EVAL_DIMENSION * \
    (MNM_AI_EVAL_NODE_WORDS + MNM_AI_EVAL_DIMENSION)))))
#ifdef __cplusplus
static_assert(sizeof(MnmAiEvaluatorV1) == MNM_AI_EVAL_BYTES, "AI evaluator extent");
extern "C" {
#else
_Static_assert(sizeof(MnmAiEvaluatorV1) == MNM_AI_EVAL_BYTES, "AI evaluator extent");
#endif

void mnm_ai_evaluate(MnmAiEvaluatorV1 *evaluator);

#ifdef __cplusplus
}
#endif
