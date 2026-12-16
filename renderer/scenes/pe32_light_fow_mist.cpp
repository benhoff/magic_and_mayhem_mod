#include "pe32_light_fow_mist.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mnm::render {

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

int pe32KernelRadiusForIndex(int index) {
    if (index < kPe32MinKernelIndex || index > kPe32MaxKernelIndex) {
        throw std::out_of_range("PE32 light/FOW kernel index must be in 1..33");
    }
    return (index >> 1) + 1;
}

std::int8_t pe32KernelVoxelValue(int dx, int dy, int dz, int radius, int lightRamp) {
    const double dxyDouble =
        std::hypot(static_cast<double>(dx * lightRamp), static_cast<double>(dy * lightRamp));
    const int dxy = static_cast<int>(dxyDouble);
    const double d3dDouble =
        std::hypot(static_cast<double>(dxy), static_cast<double>(dz * lightRamp));
    const int d3d = static_cast<int>(d3dDouble);
    int att = d3d + (127 - radius * lightRamp);
    if (att <= 0) {
        att = 0;
    } else if (att >= 127) {
        att = 127;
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
    const int denom = period - subTick;
    if (denom <= 0) {
        throw std::invalid_argument("Invalid subTick for amortised batch period");
    }
    return (remaining + (period - 1)) / denom;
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
            if (!lightPassActive_ && !anyDynamicLight_) {
                displayGrid_ = fowScratch_;
                fowDirectToDisplay_ = true;
            } else {
                fowSnapshot_ = fowScratch_;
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
                lightScratch_ = fowDirectToDisplay_ ? displayGrid_ : fowSnapshot_;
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
            } else if (forceRefresh_) {
                lightSubTick_ = kPe32LightAmortizedTicks - 1;
            }

            lightSubTick_ = (lightSubTick_ + 1) % kPe32LightAmortizedTicks;
            if (lightSubTick_ == 0) {
                displayGrid_ = lightScratch_;
                lightPassActive_ = false;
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

} // namespace mnm::render
