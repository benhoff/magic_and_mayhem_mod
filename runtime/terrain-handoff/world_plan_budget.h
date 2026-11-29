#pragma once

#include <stdint.h>

/* Reserve part of the original 50 ms period for traversal and drawing.
 * Unsigned subtraction matches the original clock at DWORD wrap. */
static inline uint32_t world_plan_wait_budget(uint32_t now, uint32_t previous,
                                               uint32_t period) {
    const uint32_t reserve = 4, maximum_wait = 25;
    const uint32_t elapsed = now - previous;
    if (period != 50 || elapsed >= period - reserve)
        return 0;
    const uint32_t available = period - reserve - elapsed;
    return available < maximum_wait ? available : maximum_wait;
}
