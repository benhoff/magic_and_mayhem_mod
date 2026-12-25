#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace mnm::game::spell_handler_detail {

inline std::int32_t clampI32(std::int64_t v) noexcept {
    constexpr std::int64_t kMin = std::numeric_limits<std::int32_t>::min();
    constexpr std::int64_t kMax = std::numeric_limits<std::int32_t>::max();
    if (v < kMin)
        return static_cast<std::int32_t>(kMin);
    if (v > kMax)
        return static_cast<std::int32_t>(kMax);
    return static_cast<std::int32_t>(v);
}

inline std::int64_t absI64(std::int64_t v) noexcept {
    return v < 0 ? -v : v;
}

inline std::uint32_t prngMod(std::uint32_t rawPrng, std::uint32_t modulus) {
    return (rawPrng & 0x7fffffffu) % modulus;
}

inline std::int32_t wrapAxis64(std::int64_t v, std::int32_t span) {
    if (span <= 0)
        return 0;
    const std::int64_t s = span;
    const std::int64_t m = v % s;
    return static_cast<std::int32_t>(m < 0 ? (m + s) : m);
}

inline std::int32_t wrapAxis(std::int32_t v, std::int32_t span) {
    return wrapAxis64(v, span);
}

inline std::int32_t torusSignedDelta(std::int32_t dst, std::int32_t src, std::int32_t span) {
    std::int64_t d = static_cast<std::int64_t>(dst) - static_cast<std::int64_t>(src);
    if (span > 0) {
        const std::int64_t s = span;
        const std::int64_t half = s / 2;
        if (d > half)
            d -= s;
        else if (d < -half)
            d += s;
    }
    return clampI32(d);
}

} // namespace mnm::game::spell_handler_detail
