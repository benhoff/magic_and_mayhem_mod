#include "../renderer/scenes/frame_clock.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

void test60HzAnd120HzDecoupledCadence() {
    // 60 Hz presentation (60 frames x 16.6667 ms = 1000 ms) -> exactly 20 sim ticks!
    {
        mnm::render::FrameClockConfig cfg;
        cfg.simHz = 20.0;
        cfg.targetRenderHz = 60.0;
        mnm::render::FixedStepRenderClock clock(cfg);
        require(std::abs(clock.simStepMs() - 50.0) < 1e-9, "20 Hz simStepMs == 50 ms");
        require(std::abs(clock.renderIntervalMs() - (1000.0 / 60.0)) < 1e-9, "60 Hz render interval");

        unsigned totalSteps = 0;
        unsigned zeroStepFrames = 0;
        for (int f = 0; f < 60; ++f) {
            const auto adv = clock.advance(1000.0 / 60.0);
            totalSteps += adv.simSteps;
            if (adv.simSteps == 0u)
                ++zeroStepFrames;
            require(adv.interpolationAlpha >= 0.0 && adv.interpolationAlpha <= 1.0,
                    "alpha must remain in [0, 1]");
        }
        require(totalSteps == 20u && clock.totalSimSteps() == 20u,
                "60 Hz render over 1s must execute exactly 20 fixed sim ticks");
        require(zeroStepFrames == 40u && clock.totalRenderFrames() == 60u,
                "40 of 60 frames must be pure interpolated render frames");
    }

    // 120 Hz presentation (120 frames x 8.3333 ms = 1000 ms) -> still exactly 20 sim ticks!
    {
        mnm::render::FrameClockConfig cfg;
        cfg.simHz = 20.0;
        cfg.targetRenderHz = 120.0;
        mnm::render::FixedStepRenderClock clock(cfg);
        unsigned totalSteps = 0;
        for (int f = 0; f < 120; ++f)
            totalSteps += clock.advance(1000.0 / 120.0).simSteps;
        require(totalSteps == 20u, "120 Hz render over 1s must execute exactly 20 fixed sim ticks");
    }
}

void testSpeedScalingPauseAndClamp() {
    mnm::render::FrameClockConfig cfg;
    cfg.simHz = 20.0;
    cfg.targetRenderHz = 60.0;
    cfg.maxFrameDeltaMs = 250.0;
    cfg.maxStepsPerFrame = 4u;
    mnm::render::FixedStepRenderClock clock(cfg);

    // 2.0x speed over 1 second -> 40 sim ticks.
    clock.setSpeedMultiplier(2.0);
    unsigned steps2x = 0;
    for (int f = 0; f < 60; ++f)
        steps2x += clock.advance(1000.0 / 60.0).simSteps;
    require(steps2x == 40u, "2.0x speed over 1s must execute 40 sim ticks");

    // 0.5x speed over 1 second -> 10 sim ticks.
    clock.reset();
    clock.setSpeedMultiplier(0.5);
    unsigned stepsHalf = 0;
    for (int f = 0; f < 60; ++f)
        stepsHalf += clock.advance(1000.0 / 60.0).simSteps;
    require(stepsHalf == 10u, "0.5x speed over 1s must execute 10 sim ticks");

    // Pause freezes simulation and preserves alpha.
    clock.reset();
    clock.setSpeedMultiplier(1.0);
    const auto prePause = clock.advance(25.0, false); // alpha = 0.5
    require(prePause.simSteps == 0u && std::abs(prePause.interpolationAlpha - 0.5) < 1e-6,
            "half-tick advance yields alpha == 0.5");
    const auto pausedAdv = clock.advance(200.0, true);
    require(pausedAdv.simSteps == 0u && std::abs(pausedAdv.interpolationAlpha - 0.5) < 1e-6,
            "paused advance preserves alpha and runs 0 sim steps");

    // Spiral-of-death clamp: a 5-second wall stall caps simSteps to maxStepsPerFrame (4).
    const auto stall = clock.advance(5000.0, false);
    require(stall.simSteps == 4u && stall.catchUpClamped &&
                std::abs(stall.clampedDeltaMs - 250.0) < 1e-9,
            "wall stall clamped to maxFrameDeltaMs and maxStepsPerFrame");
}

} // namespace

int main() try {
    test60HzAnd120HzDecoupledCadence();
    testSpeedScalingPauseAndClamp();
    std::cout << "renderer-frame-clock-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "renderer-frame-clock-test failed: " << e.what() << '\n';
    return 1;
}
