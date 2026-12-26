#include "pe32_spatial_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace mnm::audio {

std::int32_t pe32DistanceVolumeMb(std::int32_t halfDist, std::int32_t maxRange) {
    if (maxRange <= 0 || halfDist > maxRange)
        return kPe32SilenceCutoffMb;
    const std::int64_t clampedDist = std::max<std::int64_t>(0, halfDist);
    return static_cast<std::int32_t>(
               ((std::int64_t(maxRange) - clampedDist) * 5000LL) / std::int64_t(maxRange)) -
           5000;
}

std::int32_t pe32ApplyFowMufflingMb(std::int32_t volMb,
                                    std::int8_t fowVisibility,
                                    std::int32_t fowThreshold) {
    const std::int32_t fowVal = static_cast<std::int32_t>(fowVisibility);
    if (fowVal >= fowThreshold)
        return volMb;
    if (fowThreshold <= -127 || fowVal <= -127)
        return kPe32SilenceCutoffMb;
    const double ratio =
        (static_cast<double>(fowVal) - static_cast<double>(fowThreshold)) /
        (-127.0 - static_cast<double>(fowThreshold));
    const double muffled = std::clamp(
        (1.0 - ratio) * static_cast<double>(volMb + 5000) - 5000.0,
        -10000.0, 0.0);
    return static_cast<std::int32_t>(std::trunc(muffled));
}

std::int32_t pe32IsometricScreenDx(std::int32_t dx,
                                   std::int32_t dy,
                                   std::uint8_t cameraRotation) {
    const std::int64_t x = dx;
    const std::int64_t y = dy;
    std::int64_t raw = 0;
    switch (cameraRotation & 3u) {
    case 0u: raw = (x - y) / 2; break;
    case 1u: raw = (x + y) / 2; break;
    case 2u: raw = -((x - y) / 2); break;
    default: raw = -((x + y) / 2); break;
    }
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        raw, std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max()));
}

std::int32_t pe32StereoPanMb(std::int32_t screenDx, std::int32_t panRange) {
    if (panRange <= 0)
        return 0;
    const std::int64_t absDx = std::abs(static_cast<std::int64_t>(screenDx));
    if (absDx >= static_cast<std::int64_t>(panRange))
        return (screenDx > 0) ? kPe32MaxPanMb : -kPe32MaxPanMb;
    return static_cast<std::int32_t>(
        (static_cast<std::int64_t>(kPe32MaxPanMb) * static_cast<std::int64_t>(screenDx)) /
        static_cast<std::int64_t>(panRange));
}

} // namespace mnm::audio
