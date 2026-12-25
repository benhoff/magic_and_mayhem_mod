#pragma once
#include "pe32_spell_handlers.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mnm::game::spell_handler_detail {

inline std::uint32_t prngMod(std::uint32_t rawPrng, std::uint32_t modulus) {
    return (rawPrng & 0x7fffffffu) % modulus;
}

inline std::int32_t wrapAxis(std::int32_t v, std::int32_t span) {
    if (span <= 0)
        return 0;
    const std::int32_t m = v % span;
    return m < 0 ? (m + span) : m;
}

inline std::int32_t torusSignedDelta(std::int32_t dst, std::int32_t src, std::int32_t span) {
    std::int32_t d = dst - src;
    if (span > 0) {
        const std::int32_t half = span / 2;
        if (d > half)
            d -= span;
        else if (d < -half)
            d += span;
    }
    return d;
}

} // namespace mnm::game::spell_handler_detail
