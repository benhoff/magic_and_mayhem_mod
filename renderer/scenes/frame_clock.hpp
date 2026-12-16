#pragma once

#include <cstdint>

namespace mnm::render {

struct FrameClockConfig {
    double simHz = 20.0;            // Canonical Magic & Mayhem fixed simulation rate.
    double targetRenderHz = 60.0;   // Display-rate / capped presentation rate (0 = uncapped).
    double speedMultiplier = 1.0;   // Gameplay speed scalar (clamped to [0.25, 4.0]).
    double maxFrameDeltaMs = 250.0; // Spiral-of-death clamp on wall-clock stalls.
    unsigned maxStepsPerFrame = 4u; // Catch-up cap per presentation frame.
};

struct FrameClockAdvance {
    unsigned simSteps = 0u;
    double interpolationAlpha = 1.0; // Sub-tick visual blend factor in [0.0, 1.0].
    double clampedDeltaMs = 0.0;
    bool catchUpClamped = false;
};

// Fixed-timestep simulation accumulator with decoupled display-rate
// presentation ("Fix Your Timestep"). Keeps simulation locked to 20 Hz while
// allowing smooth 60 Hz / 120 Hz interpolated rendering.
class FixedStepRenderClock {
public:
    explicit FixedStepRenderClock(FrameClockConfig config = {});

    void reset();
    void setSpeedMultiplier(double speedMultiplier);
    void setTargetRenderHz(double targetRenderHz);

    // Advances the fixed-step accumulator by `elapsedWallMs`.
    // When `paused` is true, returns 0 sim steps and preserves the last alpha.
    FrameClockAdvance advance(double elapsedWallMs, bool paused = false);

    double simHz() const { return config_.simHz; }
    double simStepMs() const { return simStepMs_; }
    double targetRenderHz() const { return config_.targetRenderHz; }
    double renderIntervalMs() const;
    double speedMultiplier() const { return config_.speedMultiplier; }
    double accumulatorMs() const { return accumulatorMs_; }
    double lastAlpha() const { return lastAlpha_; }
    std::uint64_t totalSimSteps() const { return totalSimSteps_; }
    std::uint64_t totalRenderFrames() const { return totalRenderFrames_; }

private:
    FrameClockConfig config_{};
    double simStepMs_ = 50.0;
    double accumulatorMs_ = 0.0;
    double lastAlpha_ = 1.0;
    std::uint64_t totalSimSteps_ = 0u;
    std::uint64_t totalRenderFrames_ = 0u;
};

} // namespace mnm::render
