#pragma once

#include <stdint.h>

#define MNM_AI_LAYER_MAX 128u

#ifdef __cplusplus
extern "C" {
#endif

/* IEEE binary32 inputs as bit patterns, with count contiguous weights per row.
 * Run under the default non-trapping, round-to-nearest floating-point mode.
 * Returns zero on refusal and leaves the outputs untouched. */
int mnm_ai_energy_layer(unsigned count, const uint32_t *values, const uint32_t *matrix,
                        uint32_t *result, uint32_t *inexact);

#ifdef __cplusplus
}
#endif
