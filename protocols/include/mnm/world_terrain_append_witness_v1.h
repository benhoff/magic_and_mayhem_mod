#pragma once

/* One capture framed by the PE32 owner at original draw-consumer entry.
 * The header is followed by the queue request prefix and full observation. */
#define MNM_WAE_MAGIC "MNMWAE01"
#define MNM_WAE_HEADER 64u
#define MNM_WAE_ORIGINAL 1u
#define MNM_WAE_HOST 2u
#define MNM_WAE_VISIT 3u
#define MNM_WAE_CONTINUOUS 4u /* Continuous route, with an optional selected-tick witness. */
#define MNM_WAE_ARM 8u
#define MNM_WAE_COUNT 12u
#define MNM_WAE_PICKS 16u
#define MNM_WAE_BYPASSES 20u
#define MNM_WAE_TICK 24u
#define MNM_WAE_QUEUE_TURN 28u
#define MNM_WAE_PLAN_TURN 32u
#define MNM_WAE_PREFIX_BYTES 36u
#define MNM_WAE_OBSERVATION_BYTES 40u
#define MNM_WAE_MAP_GENERATION 44u
#define MNM_WAE_RESIDENT_GENERATION 48u
#define MNM_WAE_RESIDENT_NONCE 56u
#define MNM_WAE_SETTING "MNM_NATIVE_TERRAIN_APPEND"
#define MNM_WAE_WIRE "MNM_NATIVE_TERRAIN_APPEND_CHANNEL"
