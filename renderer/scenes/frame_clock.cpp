#include "frame_clock.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mnm::render {

FixedStepRenderClock::FixedStepRenderClock(FrameClockConfig config) : config_(config) {
    if (!std::isfinite(config_.simHz) || config_.simHz <= 0.0)
        throw std::invalid_argument("FixedStepRenderClock simHz must be finite and > 0");
    if (!std::isfinite(config_.targetRenderHz) || config_.targetRenderHz < 0.0)
        throw std::invalid_argument("FixedStepRenderClock targetRenderHz must be finite and >= 0");
    if (!std::isfinite(config_.maxFrameDeltaMs) || config_.maxFrameDeltaMs <= 0.0)
        throw std::invalid_argument("FixedStepRenderClock maxFrameDeltaMs must be finite and > 0");
    if (config_.maxStepsPerFrame == 0u)
        throw std::invalid_argument("FixedStepRenderClock maxStepsPerFrame must be >= 1");

    config_.speedMultiplier = std::clamp(
        std::isfinite(config_.speedMultiplier) ? config_.speedMultiplier : 1.0,
        0.25, 4.0);
    simStepMs_ = 1000.0 / config_.simHz;
}

void FixedStepRenderClock::reset() {
    accumulatorMs_ = 0.0;
    lastAlpha_ = 1.0;
}

void FixedStepRenderClock::setSpeedMultiplier(double speedMultiplier) {
    if (!std::isfinite(speedMultiplier))
        return;
    config_.speedMultiplier = std::clamp(speedMultiplier, 0.25, 4.0);
}

void FixedStepRenderClock::setTargetRenderHz(double targetRenderHz) {
    if (!std::isfinite(targetRenderHz) || targetRenderHz < 0.0)
        return;
    config_.targetRenderHz = targetRenderHz;
}

double FixedStepRenderClock::renderIntervalMs() const {
    if (config_.targetRenderHz <= 0.0)
        return 0.0;
    return 1000.0 / config_.targetRenderHz;
}

FrameClockAdvance FixedStepRenderClock::advance(double elapsedWallMs, bool paused) {
    ++totalRenderFrames_;
    FrameClockAdvance out;
    if (paused) {
        out.interpolationAlpha = lastAlpha_;
        return out;
    }

    const double safeElapsed =
        (std::isfinite(elapsedWallMs) && elapsedWallMs > 0.0) ? elapsedWallMs : 0.0;
    out.clampedDeltaMs = std::min(safeElapsed, config_.maxFrameDeltaMs);
    accumulatorMs_ += out.clampedDeltaMs * config_.speedMultiplier;
    if (!std::isfinite(accumulatorMs_))
        accumulatorMs_ = 0.0;

    while (accumulatorMs_ + 1e-9 >= simStepMs_ && out.simSteps < config_.maxStepsPerFrame) {
        accumulatorMs_ = std::max(0.0, accumulatorMs_ - simStepMs_);
        ++out.simSteps;
    }
    if (accumulatorMs_ >= simStepMs_) {
        // Drop excess backlog beyond maxStepsPerFrame to prevent spiral-of-death.
        const double rem = std::fmod(accumulatorMs_, simStepMs_);
        accumulatorMs_ = std::isfinite(rem) ? rem : 0.0;
        out.catchUpClamped = true;
    }

    totalSimSteps_ += out.simSteps;
    const double ratio = accumulatorMs_ / simStepMs_;
    lastAlpha_ = std::isfinite(ratio) ? std::clamp(ratio, 0.0, 1.0) : 0.0;
    out.interpolationAlpha = lastAlpha_;
    return out;
}

} // namespace mnm::render
