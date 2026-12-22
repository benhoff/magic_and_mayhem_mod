#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mnm::render {

struct DistributionSummary {
    std::size_t samples = 0;
    double meanMs = 0.0;
    double medianMs = 0.0;
    double p95Ms = 0.0;
    double p99Ms = 0.0;
    double minMs = 0.0;
    double maxMs = 0.0;
};

// Summarizes a non-empty list of finite, non-negative millisecond samples.
// Throws std::invalid_argument on empty, negative, or non-finite samples.
DistributionSummary summarizeDistributionMs(std::vector<double> samplesMs);

// Per-tick engine-loop measurement captured on a single engine thread.
// `timeToPacerMs` measures elapsed wall time from an accepted, advancing World
// update's entry to the following pacer entry on the same engine thread.
// `pacerWaitMs` measures wall time spent inside the pacer separately.
struct EngineLoopFrameSample {
    std::uint32_t tick = 0;
    bool acceptedAdvancing = true;
    double timeToPacerMs = 0.0;
    double pacerWaitMs = 0.0;
    double simulationMs = 0.0;
    double prepareMs = 0.0;
    double renderMs = 0.0;
    double presentGpuMs = 0.0;
    std::size_t vfxDraws = 0;
    std::size_t dynamicLights = 0;
    std::size_t dynamicLightDraws = 0;
    std::size_t fowDraws = 0;
    std::size_t colorLutActors = 0;
    std::size_t printFxActors = 0;
    std::uint64_t drawCalls = 0;
    std::uint64_t drawInstances = 0;
    std::uint64_t uploads = 0;
    std::uint64_t paletteUpdates = 0;
    std::uint64_t rgbaReadbacks = 0;
    double swapBuffersMs = 0.0;
    std::size_t fowShadedTiles = 0;
};

struct PacerMeasurement {
    bool recorded = false;
    double timeToPacerMs = 0.0;
    double pacerWaitMs = 0.0;
};

// Same-thread engine-loop pacer separating active World-to-pacer work from
// time spent inside the pacer wait (and optional external compositor swap).
class FixedStepFramePacer {
public:
    explicit FixedStepFramePacer(double targetPeriodMs = 0.0);

    void reset();
    void beginWorldUpdate();
    PacerMeasurement enterAndPace(bool acceptedAdvancing);
    // Marks pacer entry before an external compositor swap/wait, then sleeps
    // only for any remaining targetPeriodMs after the external wait finishes.
    double markPacerEntry();
    PacerMeasurement finishPaceAfterExternalWait(bool acceptedAdvancing, double timeToPacerMs);

    double targetPeriodMs() const { return targetPeriodMs_; }

private:
    using Clock = std::chrono::steady_clock;

    double targetPeriodMs_ = 0.0;
    bool updateOpen_ = false;
    Clock::time_point updateEntry_{};
};

struct EngineLoopArmMetadata {
    std::string armId;
    std::string workloadId;
    std::string boundaryId;
    std::string realm;
    std::uint32_t seed = 0;
    unsigned wizards = 0;
    unsigned warmupTicks = 0;
    double targetPaceHz = 0.0;
    bool inWorldSpellVfx = true;
    bool inWorldFogOfWar = true;
    bool visibleWindow = false;
    int swapInterval = -1;
    std::string driverVendor;
    std::string driverRenderer;
    std::string driverVersion;
    std::vector<std::string> scopeLimitations;
};

struct EngineLoopArmSummary {
    EngineLoopArmMetadata meta;
    std::size_t acceptedAdvancingSamples = 0;
    std::size_t rejectedOrStalledTicks = 0;
    DistributionSummary timeToPacerMs;
    DistributionSummary pacerWaitMs;
    DistributionSummary swapBuffersMs;
    DistributionSummary simulationMs;
    DistributionSummary prepareMs;
    DistributionSummary renderMs;
    DistributionSummary presentGpuMs;
    DistributionSummary otherWorkMs;
    std::uint64_t totalDrawCalls = 0;
    std::uint64_t totalDrawInstances = 0;
    std::uint64_t totalUploads = 0;
    std::uint64_t totalPaletteUpdates = 0;
    std::uint64_t totalRgbaReadbacks = 0;
    double meanDrawCalls = 0.0;
    double meanDrawInstances = 0.0;
    std::size_t maxVfxDraws = 0;
    std::size_t maxDynamicLights = 0;
    std::size_t maxDynamicLightDraws = 0;
    std::size_t maxFowDraws = 0;
    std::size_t maxFowShadedTiles = 0;
    std::size_t maxColorLutActors = 0;
    std::size_t maxPrintFxActors = 0;
};

// Aggregates accepted, advancing engine-loop samples for one benchmark arm.
EngineLoopArmSummary summarizeEngineLoopArm(
    const EngineLoopArmMetadata& meta,
    const std::vector<EngineLoopFrameSample>& samples);

struct EngineLoopArmComparison {
    std::string baselineArmId;
    std::string candidateArmId;
    std::string workloadId;
    std::string boundaryId;
    double timeToPacerMedianDeltaMs = 0.0;
    double timeToPacerP95DeltaMs = 0.0;
    double pacerWaitMedianDeltaMs = 0.0;
    double simulationMedianDeltaMs = 0.0;
    double prepareMedianDeltaMs = 0.0;
    double renderMedianDeltaMs = 0.0;
    double renderP95DeltaMs = 0.0;
    double presentGpuMedianDeltaMs = 0.0;
    std::int64_t drawCallsDelta = 0;
    std::int64_t rgbaReadbacksDelta = 0;
};

// Compares two arms with identical workloadId and boundaryId.
// Throws std::invalid_argument if workloadId or boundaryId do not match.
EngineLoopArmComparison compareEngineLoopArms(
    const EngineLoopArmSummary& baseline,
    const EngineLoopArmSummary& candidate);

std::string formatEngineLoopReportJson(
    const std::vector<EngineLoopArmSummary>& arms,
    const std::vector<EngineLoopArmComparison>& comparisons);

std::string formatEngineLoopReportTable(
    const std::vector<EngineLoopArmSummary>& arms,
    const std::vector<EngineLoopArmComparison>& comparisons);

} // namespace mnm::render
