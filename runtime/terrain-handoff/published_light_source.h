#pragma once

#include "../../protocols/include/mnm/published_light_v1.h"

/* Private ABI between the two pinned PE32 adapters. The pointer stays in the
 * game process and is valid only for the current call on the map owner. */
typedef struct MnmPublishedLightSource {
    u32 serial, generation, tick, layers;
    const u8* original;
} MnmPublishedLightSource;

typedef int (*MnmPublishedLightAcquire)(u32, u32, MnmPublishedLightSource*);
typedef void (*MnmPublishedLightUsed)(u32, u32, u32);
