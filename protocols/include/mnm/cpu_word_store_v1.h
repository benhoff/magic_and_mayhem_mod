#pragma once
#include <stdint.h>

/* Synchronous PE32-local call data. Offsets are bytes from the public surface
 * base; the provider borrows this ordered array only for the call. */
struct MnmCpuWordStore {
    uint32_t offset;
    uint16_t value;
};
