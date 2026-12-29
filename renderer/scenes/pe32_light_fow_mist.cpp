#include "pe32_light_fow_mist.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>

namespace mnm::render {

namespace {

std::string trimAndUpper(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b])))
        ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1])))
        --e;
    std::string out;
    out.reserve(e - b);
    for (std::size_t i = b; i < e; ++i)
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(sv[i]))));
    return out;
}

std::string trimView(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b])))
        ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1])))
        --e;
    return std::string(sv.substr(b, e - b));
}

bool parseIntValue(const std::string& s, int& out) {
    if (s.empty())
        return false;
    char* end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 10);
    if (end == s.c_str())
        return false;
    out = static_cast<int>(v);
    return true;
}

} // namespace

std::int8_t clampPe32AmbientLight(int rawConfigValue) {
    const int clamped = std::clamp(rawConfigValue, -127, 127);
    return static_cast<std::int8_t>(-clamped);
}

std::int8_t clampPe32LightRamp(int rawConfigValue) {
    return static_cast<std::int8_t>(std::clamp(rawConfigValue, -127, 127));
}

std::int8_t clampPe32NegativeLightLevel(int rawConfigValue) {
    return static_cast<std::int8_t>(std::clamp(rawConfigValue, -127, 0));
}

Pe32LightConfig parsePe32LightConfigFromChaosCfg(std::string_view iniText, Pe32LightConfig base) {
    Pe32LightConfig cfg = base;
    std::string section;
    std::size_t pos = 0;
    while (pos < iniText.size()) {
        std::size_t nl = iniText.find('\n', pos);
        if (nl == std::string_view::npos)
            nl = iniText.size();
        std::string_view line = iniText.substr(pos, nl - pos);
        pos = nl + 1;

        const std::size_t comment = line.find(';');
        if (comment != std::string_view::npos)
            line = line.substr(0, comment);
        const std::string trimmed = trimView(line);
        if (trimmed.empty())
            continue;
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            section = trimAndUpper(std::string_view(trimmed).substr(1, trimmed.size() - 2));
            continue;
        }
        if (section != "GLOBAL_OPTIONS")
            continue;
        const std::size_t eq = trimmed.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = trimAndUpper(std::string_view(trimmed).substr(0, eq));
        const std::string rawVal = trimView(std::string_view(trimmed).substr(eq + 1));
        int parsed = 0;
        if (key == "AMBIENTLIGHT" && parseIntValue(rawVal, parsed)) {
            cfg.ambientLight = clampPe32AmbientLight(parsed);
        } else if (key == "LIGHTRAMP" && parseIntValue(rawVal, parsed)) {
            cfg.lightRamp = clampPe32LightRamp(parsed);
        } else if (key == "INDICATORLIGHTLEVEL" && parseIntValue(rawVal, parsed)) {
            cfg.indicatorLightLevel = clampPe32NegativeLightLevel(parsed);
        } else if (key == "OBJECTLIGHTLEVEL" && parseIntValue(rawVal, parsed)) {
            cfg.objectLightLevel = clampPe32NegativeLightLevel(parsed);
        } else if (key == "NOLIGHTSOURCES") {
            if (trimAndUpper(rawVal) == "TRUE") {
                cfg.fowAndLightsEnabled = false;
            }
        }
    }
    return cfg;
}

int pe32KernelRadiusForIndex(int index) {
    if (index < kPe32MinKernelIndex || index > kPe32MaxKernelIndex) {
        throw std::out_of_range("PE32 light/FOW kernel index must be in 1..33");
    }
    return (index >> 1) + 1;
}

std::int8_t pe32KernelVoxelValue(int dx, int dy, int dz, int radius, int lightRamp) {
    const double ramp = static_cast<double>(lightRamp);
    const double dxyDouble = std::hypot(static_cast<double>(dx) * ramp, static_cast<double>(dy) * ramp);
    const double dxy = std::trunc(dxyDouble);
    const double d3dDouble = std::hypot(dxy, static_cast<double>(dz) * ramp);
    const double d3d = std::trunc(d3dDouble);
    const double attDouble = d3d + (127.0 - static_cast<double>(radius) * ramp);
    int att = 0;
    if (!(attDouble > 0.0)) {
        att = 0;
    } else if (attDouble >= 127.0) {
        att = 127;
    } else {
        att = static_cast<int>(attDouble);
    }
    return static_cast<std::int8_t>(-att);
}

std::int8_t pe32BlendDynamicLight(std::int8_t existing, std::int8_t kernelValue) {
    const int sum = static_cast<int>(existing) + static_cast<int>(kernelValue) + 127;
    if (sum >= 0) {
        return 0;
    }
    if (sum <= -127) {
        return -127;
    }
    return static_cast<std::int8_t>(sum);
}

void pe32ApplyFowSample(std::int8_t& liveCell,
                        std::int8_t& shroudCell,
                        std::int8_t kernelValue,
                        std::int8_t ambientLight) {
    if (kernelValue > liveCell) {
        liveCell = kernelValue;
    }
    const std::int8_t shroudCandidate =
        kernelValue < ambientLight ? kernelValue : ambientLight;
    if (shroudCandidate > shroudCell) {
        shroudCell = shroudCandidate;
    }
}

int pe32AmortizedBatchSize(int remaining, int subTick, int period, bool forceRefresh) {
    if (remaining <= 0) {
        return 0;
    }
    if (forceRefresh) {
        return remaining;
    }
    const std::int64_t denom = static_cast<std::int64_t>(period) - static_cast<std::int64_t>(subTick);
    if (denom <= 0) {
        throw std::invalid_argument("Invalid subTick for amortised batch period");
    }
    const std::int64_t numer = static_cast<std::int64_t>(remaining) + (static_cast<std::int64_t>(period) - 1LL);
    const std::int64_t res = numer / denom;
    return static_cast<int>(std::clamp<std::int64_t>(
        res, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
}

std::uint8_t pe32LightToBrightnessU8(std::int8_t lightValue) {
    const int brightness = std::clamp(static_cast<int>(lightValue) + 127, 0, 127);
    return static_cast<std::uint8_t>((brightness * 255 + 63) / 127);
}

Pe32LightKernelTable::Pe32LightKernelTable(int lightRamp) {
    rebuild(lightRamp);
}

void Pe32LightKernelTable::rebuild(int lightRamp) {
    lightRamp_ = static_cast<int>(clampPe32LightRamp(lightRamp));
    // Radius 1..17 tables (0x004f1ac3 builds 17..2; R=1 is a 1x1x1 entry).
    for (int r = kPe32MinKernelRadius; r <= kPe32MaxKernelRadius; ++r) {
        auto& table = tables_[static_cast<std::size_t>(r)];
        table.resize(static_cast<std::size_t>(r * r * r));
        for (int dz = 0; dz < r; ++dz) {
            for (int dy = 0; dy < r; ++dy) {
                for (int dx = 0; dx < r; ++dx) {
                    const std::size_t off =
                        static_cast<std::size_t>((dz * r + dy) * r + dx);
                    table[off] = pe32KernelVoxelValue(dx, dy, dz, r, lightRamp_);
                }
            }
        }
    }
}

int Pe32LightKernelTable::radiusForIndex(int index) const {
    return pe32KernelRadiusForIndex(index);
}

std::int8_t Pe32LightKernelTable::sampleByRadius(int radius, int dx, int dy, int dz) const {
    if (radius < kPe32MinKernelRadius || radius > kPe32MaxKernelRadius) {
        return kPe32LightDarkest;
    }
    if (dx < 0 || dy < 0 || dz < 0 || dx >= radius || dy >= radius || dz >= radius) {
        return kPe32LightDarkest;
    }
    const auto& table = tables_[static_cast<std::size_t>(radius)];
    const std::size_t off = static_cast<std::size_t>((dz * radius + dy) * radius + dx);
    return table[off];
}

std::int8_t Pe32LightKernelTable::sampleByIndex(int index, int dx, int dy, int dz) const {
    if (index < kPe32MinKernelIndex || index > kPe32MaxKernelIndex) {
        return kPe32LightDarkest;
    }
    return sampleByRadius(pe32KernelRadiusForIndex(index), dx, dy, dz);
}

Pe32LightFowGrid::Pe32LightFowGrid(int width, int height, int depth, Pe32LightConfig config)
    : width_(width),
      height_(height),
      depth_(depth),
      halfDepth_(std::max(1, (depth + 1) / 2)),
      config_(config),
      kernels_(static_cast<int>(config.lightRamp)) {
    if (width_ <= 0 || height_ <= 0 || depth_ <= 0) {
        throw std::invalid_argument("Pe32LightFowGrid dimensions must be positive");
    }
    const std::size_t total =
        static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) *
        static_cast<std::size_t>(halfDepth_);
    displayGrid_.assign(total, kPe32LightDarkest);
    lightScratch_.assign(total, kPe32LightDarkest);
    fowSnapshot_.assign(total, kPe32LightDarkest);
    fowScratch_.assign(total, kPe32LightDarkest);
    shroudGrid_.assign(total, kPe32LightDarkest);
}

void Pe32LightFowGrid::reconfigure(const Pe32LightConfig& config) {
    const bool rampChanged = (config.lightRamp != config_.lightRamp);
    config_ = config;
    if (rampChanged) {
        kernels_.rebuild(static_cast<int>(config_.lightRamp));
    }
    forceRefresh_ = true;
}

void Pe32LightFowGrid::resetAll(std::int8_t fillValue) {
    std::fill(displayGrid_.begin(), displayGrid_.end(), fillValue);
    std::fill(lightScratch_.begin(), lightScratch_.end(), fillValue);
    std::fill(fowSnapshot_.begin(), fowSnapshot_.end(), fillValue);
    std::fill(fowScratch_.begin(), fowScratch_.end(), fillValue);
    std::fill(shroudGrid_.begin(), shroudGrid_.end(), fillValue);
    fowSubTick_ = 0;
    fowRemaining_ = 0;
    fowCursor_ = 0;
    lightSubTick_ = 0;
    lightRemaining_ = 0;
    lightCursor_ = 0;
    lightPassActive_ = false;
    anyDynamicLight_ = false;
    fowDirectToDisplay_ = true;
    forceRefresh_ = true;
}

void Pe32LightFowGrid::loadShroudGrid(const std::vector<std::int8_t>& shroud) {
    if (shroud.size() != shroudGrid_.size()) {
        return;
    }
    shroudGrid_ = shroud;
    fowScratch_ = shroud;
    fowSnapshot_ = shroud;
    displayGrid_ = shroud;
    lightScratch_ = shroud;
    fowSubTick_ = 0;
    fowRemaining_ = 0;
    fowCursor_ = 0;
    lightSubTick_ = 0;
    lightRemaining_ = 0;
    lightCursor_ = 0;
    lightPassActive_ = false;
    anyDynamicLight_ = false;
    fowDirectToDisplay_ = true;
    forceRefresh_ = true;
}

void Pe32LightFowGrid::alignMidCycleCursor(int subTick,
                                           const std::vector<Pe32FowUnitProbe>& units,
                                           const Pe32VisionRelations& vision) {
    const int sTarget =
        ((subTick % kPe32FowAmortizedTicks) + kPe32FowAmortizedTicks) % kPe32FowAmortizedTicks;
    fowSubTick_ = sTarget;
    forceRefresh_ = false;
    fowScratch_ = shroudGrid_;
    fowRemaining_ = 0;
    fowCursor_ = 0;
    if (sTarget == 0 || vision.localPlayer < 0) {
        return;
    }
    int rem = 0;
    for (const auto& u : units) {
        if (unitSharesVision(u, vision)) {
            ++rem;
        }
    }
    std::size_t cursor = 0;
    for (int s = 0; s < sTarget && rem > 0; ++s) {
        const int batch = pe32AmortizedBatchSize(rem, s, kPe32FowAmortizedTicks);
        int skipped = 0;
        while (cursor < units.size() && skipped < batch) {
            if (unitSharesVision(units[cursor], vision)) {
                ++skipped;
                --rem;
            }
            ++cursor;
        }
    }
    fowRemaining_ = rem;
    fowCursor_ = cursor;
}

int Pe32LightFowGrid::wrapCoord(int coord, int limit) const {
    int rem = coord % limit;
    if (rem < 0) {
        rem += limit;
    }
    return rem;
}

int Pe32LightFowGrid::clampHalfZ(int z) const {
    const int zHalf = (z >= 0) ? (z >> 1) : 0;
    return std::clamp(zHalf, 0, halfDepth_ - 1);
}

std::size_t Pe32LightFowGrid::indexAt(int x, int y, int zHalf) const {
    return (static_cast<std::size_t>(zHalf) * static_cast<std::size_t>(height_) +
            static_cast<std::size_t>(y)) *
               static_cast<std::size_t>(width_) +
           static_cast<std::size_t>(x);
}

bool Pe32LightFowGrid::unitSharesVision(const Pe32FowUnitProbe& unit,
                                        const Pe32VisionRelations& vision) const {
    if (!unit.active || !unit.alive) {
        return false;
    }
    if (vision.localPlayer < 0 || unit.owner < 0) {
        return false;
    }
    if (unit.owner == vision.localPlayer) {
        return true;
    }
    if (vision.alliedSharedVision) {
        return vision.alliedSharedVision(unit.owner, vision.localPlayer);
    }
    return false;
}

void Pe32LightFowGrid::stampFowAt(int cx, int cy, int cz, int radiusIndex) {
    if (radiusIndex < kPe32MinKernelIndex || radiusIndex > kPe32MaxKernelIndex) {
        return;
    }
    const int radius = kernels_.radiusForIndex(radiusIndex);
    const int x0 = wrapCoord(cx, width_);
    const int y0 = wrapCoord(cy, height_);
    const int z0 = clampHalfZ(cz);
    const std::int8_t ambient = config_.ambientLight;

    for (int dz = 0; dz < radius; ++dz) {
        const int zCandidates[2] = {z0 + dz, z0 - dz};
        const int zCount = (dz == 0) ? 1 : 2;
        for (int zi = 0; zi < zCount; ++zi) {
            const int z = zCandidates[zi];
            if (z < 0 || z >= halfDepth_) {
                continue;
            }
            for (int dy = 0; dy < radius; ++dy) {
                const int yPos = wrapCoord(y0 + dy, height_);
                const int yNeg = wrapCoord(y0 - dy, height_);
                const int yCandidates[2] = {yPos, yNeg};
                const int yCount = (dy == 0 || yNeg == yPos) ? 1 : 2;
                for (int yi = 0; yi < yCount; ++yi) {
                    const int y = yCandidates[yi];
                    for (int dx = 0; dx < radius; ++dx) {
                        const std::int8_t kval = kernels_.sampleByRadius(radius, dx, dy, dz);
                        if (kval <= kPe32LightDarkest) {
                            continue;
                        }
                        const int xPos = wrapCoord(x0 + dx, width_);
                        const std::size_t offPos = indexAt(xPos, y, z);
                        pe32ApplyFowSample(fowScratch_[offPos], shroudGrid_[offPos], kval, ambient);
                        if (dx != 0) {
                            const int xNeg = wrapCoord(x0 - dx, width_);
                            if (xNeg != xPos) {
                                const std::size_t offNeg = indexAt(xNeg, y, z);
                                pe32ApplyFowSample(fowScratch_[offNeg], shroudGrid_[offNeg], kval, ambient);
                            }
                        }
                    }
                }
            }
        }
    }
}

void Pe32LightFowGrid::stampImmediateFowReveal(int cx, int cy, int cz, int radiusIndex) {
    if (!config_.fowAndLightsEnabled || !config_.fowEnabled) {
        return;
    }
    if (radiusIndex < kPe32MinKernelIndex || radiusIndex > kPe32MaxKernelIndex) {
        return;
    }
    const int radius = kernels_.radiusForIndex(radiusIndex);
    const int x0 = wrapCoord(cx, width_);
    const int y0 = wrapCoord(cy, height_);
    const int z0 = clampHalfZ(cz);
    const std::int8_t ambient = config_.ambientLight;

    auto applyAt = [&](std::size_t off, std::int8_t kval) {
        pe32ApplyFowSample(fowScratch_[off], shroudGrid_[off], kval, ambient);
        if (kval > displayGrid_[off]) {
            displayGrid_[off] = kval;
        }
        if (kval > fowSnapshot_[off]) {
            fowSnapshot_[off] = kval;
        }
        if (kval > lightScratch_[off]) {
            lightScratch_[off] = kval;
        }
    };

    for (int dz = 0; dz < radius; ++dz) {
        const int zCandidates[2] = {z0 + dz, z0 - dz};
        const int zCount = (dz == 0) ? 1 : 2;
        for (int zi = 0; zi < zCount; ++zi) {
            const int z = zCandidates[zi];
            if (z < 0 || z >= halfDepth_) {
                continue;
            }
            for (int dy = 0; dy < radius; ++dy) {
                const int yPos = wrapCoord(y0 + dy, height_);
                const int yNeg = wrapCoord(y0 - dy, height_);
                const int yCandidates[2] = {yPos, yNeg};
                const int yCount = (dy == 0 || yNeg == yPos) ? 1 : 2;
                for (int yi = 0; yi < yCount; ++yi) {
                    const int y = yCandidates[yi];
                    for (int dx = 0; dx < radius; ++dx) {
                        const std::int8_t kval = kernels_.sampleByRadius(radius, dx, dy, dz);
                        if (kval <= kPe32LightDarkest) {
                            continue;
                        }
                        const int xPos = wrapCoord(x0 + dx, width_);
                        applyAt(indexAt(xPos, y, z), kval);
                        if (dx != 0) {
                            const int xNeg = wrapCoord(x0 - dx, width_);
                            if (xNeg != xPos) {
                                applyAt(indexAt(xNeg, y, z), kval);
                            }
                        }
                    }
                }
            }
        }
    }
}

void Pe32LightFowGrid::stampPe32ImmediateFowReveal(int cx, int cy, int cz, int radiusIndex) {
    if (!config_.fowAndLightsEnabled || !config_.fowEnabled) {
        return;
    }
    // Exact Chaos.exe 0x00567529..0x00567551 (Scenario::Dialogue Illuminate):
    // Map::StampFowCircle (0x004f2140) stamps fowScratch_ (0x6c5c68) & shroudGrid_
    // (0x6c5c6c), then rep movsd copies fowScratch_ -> displayGrid_ (0x6c5c5c)
    // WITHOUT modifying fowSnapshot_ (0x6c5c64).
    stampFowAt(cx, cy, cz, radiusIndex);
    displayGrid_ = fowScratch_;
}

void Pe32LightFowGrid::stampDynamicLightAt(int cx, int cy, int cz, int radiusIndex) {
    if (radiusIndex < kPe32MinKernelIndex || radiusIndex > kPe32MaxKernelIndex) {
        return;
    }
    const int radius = kernels_.radiusForIndex(radiusIndex);
    const int x0 = wrapCoord(cx, width_);
    const int y0 = wrapCoord(cy, height_);
    const int z0 = clampHalfZ(cz);

    for (int dz = 0; dz < radius; ++dz) {
        const int zCandidates[2] = {z0 + dz, z0 - dz};
        const int zCount = (dz == 0) ? 1 : 2;
        for (int zi = 0; zi < zCount; ++zi) {
            const int z = zCandidates[zi];
            if (z < 0 || z >= halfDepth_) {
                continue;
            }
            for (int dy = 0; dy < radius; ++dy) {
                const int yPos = wrapCoord(y0 + dy, height_);
                const int yNeg = wrapCoord(y0 - dy, height_);
                const int yCandidates[2] = {yPos, yNeg};
                const int yCount = (dy == 0 || yNeg == yPos) ? 1 : 2;
                for (int yi = 0; yi < yCount; ++yi) {
                    const int y = yCandidates[yi];
                    for (int dx = 0; dx < radius; ++dx) {
                        const std::int8_t kval = kernels_.sampleByRadius(radius, dx, dy, dz);
                        if (kval <= kPe32LightDarkest) {
                            continue;
                        }
                        const int xPos = wrapCoord(x0 + dx, width_);
                        const std::size_t offPos = indexAt(xPos, y, z);
                        lightScratch_[offPos] = pe32BlendDynamicLight(lightScratch_[offPos], kval);
                        if (dx != 0) {
                            const int xNeg = wrapCoord(x0 - dx, width_);
                            if (xNeg != xPos) {
                                const std::size_t offNeg = indexAt(xNeg, y, z);
                                lightScratch_[offNeg] = pe32BlendDynamicLight(lightScratch_[offNeg], kval);
                            }
                        }
                    }
                }
            }
        }
    }
}

Pe32LightFowStepReport Pe32LightFowGrid::stepTick(
    const std::vector<Pe32FowUnitProbe>& units,
    const Pe32VisionRelations& vision,
    const std::vector<Pe32DynamicLightSource>& lights) {
    Pe32LightFowStepReport report;
    if (!config_.fowAndLightsEnabled) {
        report.fowSubTickAfter = fowSubTick_;
        report.lightSubTickAfter = lightSubTick_;
        return report;
    }

    // 1. Fog-of-War 8-tick amortised update (0x004f27d0).
    if (config_.fowEnabled) {
        if (fowSubTick_ == 0 || forceRefresh_) {
            fowScratch_ = shroudGrid_;
            fowRemaining_ = 0;
            if (vision.localPlayer >= 0) {
                for (const auto& u : units) {
                    if (unitSharesVision(u, vision)) {
                        ++fowRemaining_;
                    }
                }
            }
            fowCursor_ = 0;
        }
        report.fowUnitsEligible = fowRemaining_;

        if (fowRemaining_ > 0 && vision.localPlayer >= 0) {
            int batch = 0;
            if (forceRefresh_) {
                fowCursor_ = 0;
                batch = fowRemaining_;
                fowSubTick_ = kPe32FowAmortizedTicks - 1;
            } else {
                batch = pe32AmortizedBatchSize(fowRemaining_, fowSubTick_, kPe32FowAmortizedTicks);
            }

            int processed = 0;
            while (fowCursor_ < units.size() && processed < batch) {
                const auto& u = units[fowCursor_];
                if (unitSharesVision(u, vision)) {
                    stampFowAt(u.x, u.y, u.z, u.radiusIndex);
                    ++processed;
                    if (fowRemaining_ > 0) {
                        --fowRemaining_;
                    }
                }
                ++fowCursor_;
            }
            report.fowUnitsProcessed = processed;
        } else if (vision.localPlayer < 0) {
            // Spectator fallback (0x004f2a9f..0x004f2ac7).
            stampFowAt(vision.spectatorCameraX, vision.spectatorCameraY, depth_ / 2,
                       kPe32FowRadiusIndex);
            report.fowUnitsProcessed = 1;
            if (forceRefresh_) {
                fowSubTick_ = kPe32FowAmortizedTicks - 1;
            }
        } else if (forceRefresh_) {
            fowSubTick_ = kPe32FowAmortizedTicks - 1;
        }

        fowSubTick_ = (fowSubTick_ + 1) % kPe32FowAmortizedTicks;
        if (fowSubTick_ == 0) {
            fowSnapshot_ = fowScratch_;
            if (!lightPassActive_ && !anyDynamicLight_) {
                displayGrid_ = fowScratch_;
                fowDirectToDisplay_ = true;
            } else {
                fowDirectToDisplay_ = false;
            }
            report.fowCommitted = true;
        }
    }

    // 2. Dynamic Lighting 2-tick amortised update (0x004f2ad0).
    if (config_.dynamicLightsEnabled) {
        auto countEligibleLights = [&]() -> int {
            int count = 0;
            for (const auto& l : lights) {
                if (l.active && l.inViewport &&
                    l.radiusIndex >= kPe32MinKernelIndex &&
                    l.radiusIndex <= kPe32MaxKernelIndex) {
                    ++count;
                }
            }
            return count;
        };

        if (!lightPassActive_) {
            lightRemaining_ = countEligibleLights();
        }
        report.lightsEligible = lightRemaining_;

        if (lightPassActive_ || lightRemaining_ > 0 || anyDynamicLight_ || forceRefresh_) {
            if (lightSubTick_ == 0 || forceRefresh_) {
                // Always seed lightScratch_ from clean FOW (fowSnapshot_), never from
                // displayGrid_ which may still hold dynamic lights from the prior 2-tick pass.
                lightScratch_ = fowSnapshot_;
                lightPassActive_ = true;
                lightRemaining_ = countEligibleLights();
                anyDynamicLight_ = (lightRemaining_ != 0);
                lightCursor_ = 0;
                report.lightsEligible = lightRemaining_;
            }

            if (lightRemaining_ > 0) {
                int batch = 0;
                if (forceRefresh_) {
                    lightCursor_ = 0;
                    batch = lightRemaining_;
                    lightSubTick_ = kPe32LightAmortizedTicks - 1;
                } else {
                    batch = pe32AmortizedBatchSize(
                        lightRemaining_, lightSubTick_, kPe32LightAmortizedTicks);
                }

                int processed = 0;
                while (lightCursor_ < lights.size() && processed < batch) {
                    const auto& l = lights[lightCursor_];
                    if (l.active && l.inViewport &&
                        l.radiusIndex >= kPe32MinKernelIndex &&
                        l.radiusIndex <= kPe32MaxKernelIndex) {
                        stampDynamicLightAt(l.x, l.y, l.z, l.radiusIndex);
                        ++processed;
                        if (lightRemaining_ > 0) {
                            --lightRemaining_;
                        }
                    }
                    ++lightCursor_;
                }
                report.lightsProcessed = processed;
            }
            // Exact Chaos.exe 0x004f2c78..0x004f2d97: when lightRemaining_ == 0,
            // 0x4f2c7a jumps straight to 0x4f2d80 (lightSubTick = (lightSubTick + 1) % 2)
            // WITHOUT setting lightSubTick = 1 on forceRefresh_, leaving lightPassActive_
            // set for one extra tick so a follow-up forceRefresh on the next tick commits
            // FOW to fowSnapshot_ with fowDirectToDisplay_ = false (0x004f2a8e).

            lightSubTick_ = (lightSubTick_ + 1) % kPe32LightAmortizedTicks;
            if (lightSubTick_ == 0) {
                displayGrid_ = lightScratch_;
                lightPassActive_ = false;
                if (anyDynamicLight_) {
                    fowDirectToDisplay_ = false;
                }
                report.lightsCommitted = true;
            }
        }
    }

    // 3. Clear force-refresh flag at end of 0x004f27a0.
    if (forceRefresh_) {
        forceRefresh_ = false;
    }

    report.fowSubTickAfter = fowSubTick_;
    report.lightSubTickAfter = lightSubTick_;
    return report;
}

std::int8_t Pe32LightFowGrid::displayAt(int x, int y, int z) const {
    return displayGrid_[indexAt(wrapCoord(x, width_), wrapCoord(y, height_), clampHalfZ(z))];
}

std::int8_t Pe32LightFowGrid::shroudAt(int x, int y, int z) const {
    return shroudGrid_[indexAt(wrapCoord(x, width_), wrapCoord(y, height_), clampHalfZ(z))];
}

std::int8_t Pe32LightFowGrid::fowSnapshotAt(int x, int y, int z) const {
    return fowSnapshot_[indexAt(wrapCoord(x, width_), wrapCoord(y, height_), clampHalfZ(z))];
}

std::vector<std::uint8_t> Pe32LightFowGrid::exportLayerVisibilityU8(int z) const {
    const int zHalf = clampHalfZ(z);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_), 0);
    for (int y = 0; y < height_; ++y) {
        for (int x = 0; x < width_; ++x) {
            const std::size_t flat = static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                                     static_cast<std::size_t>(x);
            out[flat] = pe32LightToBrightnessU8(displayGrid_[indexAt(x, y, zHalf)]);
        }
    }
    return out;
}

std::vector<std::uint8_t> Pe32LightFowGrid::exportMaxColumnVisibilityU8() const {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_), 0);
    for (int y = 0; y < height_; ++y) {
        for (int x = 0; x < width_; ++x) {
            std::int8_t best = kPe32LightDarkest;
            for (int zh = 0; zh < halfDepth_; ++zh) {
                const std::int8_t v = displayGrid_[indexAt(x, y, zh)];
                if (v > best)
                    best = v;
            }
            const std::size_t flat = static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                                     static_cast<std::size_t>(x);
            out[flat] = pe32LightToBrightnessU8(best);
        }
    }
    return out;
}

std::vector<std::uint8_t> Pe32LightFowGrid::exportFowOverlayVisibilityU8() const {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_), 0);
    const int ambient = static_cast<int>(config_.ambientLight);
    const int fullVisThreshold = std::min(0, ambient + 14);
    const int shroudSpan = std::max(1, ambient - static_cast<int>(kPe32LightDarkest));
    const int liveSpan = std::max(1, fullVisThreshold - ambient);
    for (int y = 0; y < height_; ++y) {
        for (int x = 0; x < width_; ++x) {
            std::int8_t bestDisplay = kPe32LightDarkest;
            for (int zh = 0; zh < halfDepth_; ++zh) {
                const std::size_t idx = indexAt(x, y, zh);
                if (displayGrid_[idx] > bestDisplay)
                    bestDisplay = displayGrid_[idx];
            }
            const int v = static_cast<int>(bestDisplay);
            std::uint8_t vis = 0u;
            if (v >= fullVisThreshold) {
                vis = 255u;
            } else if (v > ambient) {
                const int num = (v - ambient) * 127;
                vis = static_cast<std::uint8_t>(std::clamp(128 + (num + liveSpan / 2) / liveSpan, 128, 255));
            } else if (v > static_cast<int>(kPe32LightDarkest)) {
                const int num = (v - static_cast<int>(kPe32LightDarkest)) * 128;
                vis = static_cast<std::uint8_t>(std::clamp((num + shroudSpan / 2) / shroudSpan, 0, 128));
            }
            const std::size_t flat = static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                                     static_cast<std::size_t>(x);
            out[flat] = vis;
        }
    }
    return out;
}

Pe32MagicMistGrid::Pe32MagicMistGrid(int width, int height, int frameCount, int delayReload)
    : width_(width),
      height_(height),
      frameCount_(std::max(1, frameCount)),
      delayReload_(std::clamp(delayReload, 1, 127)) {
    if (width_ <= 0 || height_ <= 0) {
        throw std::invalid_argument("Pe32MagicMistGrid dimensions must be positive");
    }
    cells_.resize(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_));
}

void Pe32MagicMistGrid::clear() {
    std::fill(cells_.begin(), cells_.end(), Pe32MagicMistCell{});
    phase_ = 0;
    active_ = false;
    activeCount_ = 0;
}

void Pe32MagicMistGrid::setCell(int x, int y, std::uint16_t ttl, std::int8_t zMin, std::int8_t zMax,
                                std::int8_t animFrame, std::int8_t animDelay) {
    if (x < 0 || x >= width_ || y < 0 || y >= height_) {
        return;
    }
    const std::size_t idx =
        static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
        static_cast<std::size_t>(x);
    auto& cell = cells_[idx];
    cell.ttl = ttl;
    cell.zMin = zMin;
    cell.zMax = zMax;
    cell.animFrame = static_cast<std::int8_t>(std::clamp<int>(animFrame, 0, frameCount_ - 1));
    cell.animDelay = (animDelay < 0) ? static_cast<std::int8_t>(delayReload_) : animDelay;
    if (ttl > 0) {
        active_ = true;
    }
}

void Pe32MagicMistGrid::stampDisk(int cx, int cy, int radius, std::uint16_t ttl,
                                  std::int8_t zMin, std::int8_t zMax) {
    if (ttl == 0)
        return;
    const int r = std::clamp(radius, 0, 16);
    const int r2 = r * r;
    for (int dy = -r; dy <= r; ++dy) {
        const int y = cy + dy;
        if (y < 0 || y >= height_)
            continue;
        for (int dx = -r; dx <= r; ++dx) {
            const int x = cx + dx;
            if (x < 0 || x >= width_ || dx * dx + dy * dy > r2)
                continue;
            const auto& cur = cellAt(x, y);
            const std::uint16_t nextTtl = std::max(cur.ttl, ttl);
            const std::int8_t frame = cur.ttl > 0
                                          ? cur.animFrame
                                          : static_cast<std::int8_t>((std::abs(x + y)) % frameCount_);
            const std::int8_t delay = cur.ttl > 0 ? cur.animDelay : static_cast<std::int8_t>(-1);
            setCell(x, y, nextTtl, zMin, zMax, frame, delay);
        }
    }
}

void Pe32MagicMistGrid::stepTick() {
    if (!active_) {
        return;
    }
    const std::size_t total = cells_.size();
    const std::size_t half = total / 2;
    std::size_t start = 0;
    std::size_t stop = half;
    if (phase_ == 0) {
        activeCount_ = 0;
    } else {
        start = half;
        stop = total;
    }

    for (std::size_t i = start; i < stop; ++i) {
        auto& cell = cells_[i];
        if (cell.ttl == 0) {
            continue;
        }
        const int nextDelay = static_cast<int>(cell.animDelay) - 2;
        if (nextDelay <= 0) {
            int nextFrame = static_cast<int>(cell.animFrame) + 1;
            if (nextFrame >= frameCount_) {
                nextFrame = 0;
            }
            cell.animFrame = static_cast<std::int8_t>(nextFrame);
            cell.animDelay = static_cast<std::int8_t>(delayReload_);
        } else {
            cell.animDelay = static_cast<std::int8_t>(nextDelay);
        }

        if (cell.ttl > 2) {
            cell.ttl = static_cast<std::uint16_t>(cell.ttl - 2);
        } else {
            cell.ttl = 0;
        }
        ++activeCount_;
    }

    if (phase_ != 0 && activeCount_ == 0) {
        active_ = false;
    }
    phase_ = (phase_ + 1 > 1) ? 0 : (phase_ + 1);
}

bool Pe32MagicMistGrid::isInMist(int x, int y, int z) const {
    if (x < 0 || x >= width_ || y < 0 || y >= height_) {
        return false;
    }
    const auto& cell = cellAt(x, y);
    return cell.ttl != 0 && z >= static_cast<int>(cell.zMin) && z <= static_cast<int>(cell.zMax);
}

bool Pe32MagicMistGrid::isOnMistBoundary(int x, int y, int z) const {
    if (x < 0 || x >= width_ || y < 0 || y >= height_) {
        return false;
    }
    const auto& cell = cellAt(x, y);
    return cell.ttl != 0 &&
           (z == static_cast<int>(cell.zMin) || z == static_cast<int>(cell.zMax));
}

const Pe32MagicMistCell& Pe32MagicMistGrid::cellAt(int x, int y) const {
    if (x < 0 || x >= width_ || y < 0 || y >= height_) {
        throw std::out_of_range("Pe32MagicMistGrid coordinates out of range");
    }
    return cells_[static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                  static_cast<std::size_t>(x)];
}

void Pe32AnimatedTileScheduler::enqueue(const Pe32AnimatedTileNode& node) {
    Pe32AnimatedTileNode copy = node;
    copy.tileFlags = static_cast<std::uint16_t>(copy.tileFlags | kPe32AnimatedTileFlagBit);
    copy.ticksPerFrame = std::max(1, copy.ticksPerFrame);
    nodes_.push_back(copy);
}

Pe32AnimatedTileStepReport Pe32AnimatedTileScheduler::stepTick() {
    Pe32AnimatedTileStepReport report;
    std::vector<Pe32AnimatedTileNode> remaining;
    remaining.reserve(nodes_.size());
    for (auto node : nodes_) {
        ++report.stepped;
        ++node.subTick;
        if (node.subTick >= node.ticksPerFrame) {
            node.subTick = 0;
            ++node.currentFrame;
            if (node.loop && node.finalFrame > 0 && node.currentFrame > node.finalFrame) {
                node.currentFrame = 0;
            }
        }
        bool done = false;
        if (!node.loop) {
            if (node.ticksRemaining > 0) {
                --node.ticksRemaining;
            }
            if (node.ticksRemaining == 0) {
                done = true;
            }
        }
        if (done) {
            // Exact 0x004f2e20 completion: clear bit 0x0008, apply final frame, unlink node.
            node.tileFlags = static_cast<std::uint16_t>(node.tileFlags & ~kPe32AnimatedTileFlagBit);
            node.currentFrame = node.finalFrame;
            ++report.completed;
            report.finishedNodes.push_back(node);
        } else {
            remaining.push_back(node);
        }
    }
    nodes_.swap(remaining);
    return report;
}

void Pe32PowerPointTimers::resetAll() {
    for (auto& site : timers_) {
        site.fill(0u);
    }
}

void Pe32PowerPointTimers::stepTick() {
    // Exact 0x004f3900: increment all 15 x 8 = 120 DWORD timers by +1 every tick.
    for (auto& site : timers_) {
        for (auto& v : site) {
            ++v;
        }
    }
}

void Pe32PowerPointTimers::resetTimer(std::size_t powerPointIndex, std::size_t wizardSlot) {
    if (powerPointIndex < kPe32PowerPointSlots && wizardSlot < kPe32WizardSlots) {
        timers_[powerPointIndex][wizardSlot] = 0u;
    }
}

std::uint32_t Pe32PowerPointTimers::timer(std::size_t powerPointIndex, std::size_t wizardSlot) const {
    if (powerPointIndex >= kPe32PowerPointSlots || wizardSlot >= kPe32WizardSlots) {
        return 0u;
    }
    return timers_[powerPointIndex][wizardSlot];
}

Pe32ManaSpriteSpawner::Pe32ManaSpriteSpawner(Pe32ManaSpriteSpawnerConfig config) {
    configure(config);
}

void Pe32ManaSpriteSpawner::configure(Pe32ManaSpriteSpawnerConfig config) {
    // Exact 0x0052db54: ManaSpriteRegenRate defaults to 4000 (0x0fa0) ticks when zero.
    if (config.manaSpriteRegenRate == 0u) {
        config.manaSpriteRegenRate = kPe32DefaultManaSpriteRegenTicks;
    }
    config_ = config;
}

void Pe32ManaSpriteSpawner::reset(std::uint32_t initialNextSpawnTick) {
    nextSpawnTick_ = initialNextSpawnTick;
    activeManaSprites_ = 0u;
}

Pe32ManaSpriteSpawnResult Pe32ManaSpriteSpawner::stepTick(
    std::uint32_t gameTick,
    const std::vector<Pe32ManaSpriteAnchor>& anchors,
    const std::function<std::uint32_t()>& nextPrng) {
    Pe32ManaSpriteSpawnResult result;
    // Exact 0x0046b8ce: fires strictly when g_gameTick > world->0xfdea.
    if (gameTick <= nextSpawnTick_) {
        return result;
    }
    result.timerFired = true;
    nextSpawnTick_ = gameTick + config_.manaSpriteRegenRate;

    // Exact 0x004f7540 early exits: [map+0x7f8] >= MaxManaSprites or anchor count == 0.
    if (activeManaSprites_ >= config_.maxManaSprites || anchors.empty()) {
        return result;
    }
    const std::uint32_t rawRand = nextPrng ? (nextPrng() & 0x7fffffffu) : 0u;
    const std::size_t idx = static_cast<std::size_t>(rawRand % static_cast<std::uint32_t>(anchors.size()));
    const auto& anchor = anchors[idx];
    result.anchorIndex = idx;
    result.x = anchor.x;
    result.y = anchor.y;
    result.z = anchor.z;

    // Exact 0x004f7540 admission: objectHead == 0xffff and TerrainCatalog[kind].prop94 != 0x10.
    if (!anchor.objectHeadEmpty || anchor.terrainProp94 == kPe32BlockedTerrainProp94) {
        return result;
    }
    result.spawned = true;
    result.objectId = kPe32ManaSpriteObjectId;
    ++activeManaSprites_;
    return result;
}

} // namespace mnm::render
