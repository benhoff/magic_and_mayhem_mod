#pragma once

#include <cstdint>

namespace mnm::game::los_detail {

// Exact wrap helper used by LOS, ballistic/linear/vertical-drop, and placement
// routines (returns v unchanged when span <= 0).
inline std::int32_t wrapPositive(std::int32_t v, std::int32_t span) noexcept {
    if (span <= 0)
        return v;
    std::int32_t r = v % span;
    if (r < 0)
        r += span;
    return r;
}

// Exact wrap helper used by blast-wave, blast-damage, coordinate ranged fire,
// group spread, and observation-point routines (returns 0 when span <= 0).
inline std::int32_t pe32BlastWrapCoord(std::int32_t v, std::int32_t span) noexcept {
    if (span <= 0)
        return 0;
    if (v < 0) {
        v += span;
        if (v < 0) {
            v %= span;
            if (v < 0)
                v += span;
        }
    } else if (v >= span) {
        v -= span;
        if (v >= span)
            v %= span;
    }
    return v;
}

} // namespace mnm::game::los_detail
