#pragma once

/* Optional sidecar for the original-to-native request hint. The PE32
 * adapter overwrites the hint with WriteFile. The worker records wake
 * observations in the separate counter words. The score channel's request
 * and reply ordinals remain the sole ownership and data authority. */
#define MNM_AI_WAKE_SUFFIX ".request-wake-v1"
#define MNM_AI_WAKE_MAGIC 0x3157414du /* MAW1 */
#define MNM_AI_WAKE_VERSION 1u
#define MNM_AI_WAKE_BYTES 24u
#define MNM_AI_WAKE_HINT_OFFSET 8u

typedef struct {
    unsigned int magic, version, hint, notifications, missed, disabled;
} MnmAiRequestWakeV1;

#ifdef __cplusplus
static_assert(sizeof(MnmAiRequestWakeV1) == MNM_AI_WAKE_BYTES, "AI wake extent");
#else
_Static_assert(sizeof(MnmAiRequestWakeV1) == MNM_AI_WAKE_BYTES, "AI wake extent");
#endif
