#include "engine_loop_benchmark.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace mnm::render {

namespace {

double quantileValue(const std::vector<double>& sorted, double q) {
    const std::size_t n = sorted.size();
    if (n == 0u)
        return 0.0;
    if (n == 1u)
        return sorted[0];
    if (q <= 0.0)
        return sorted.front();
    if (q >= 1.0)
        return sorted.back();
    if (std::abs(q - 0.5) < 1e-12) {
        return (n % 2u == 1u)
                   ? sorted[n / 2u]
                   : 0.5 * (sorted[n / 2u - 1u] + sorted[n / 2u]);
    }
    const std::size_t idx =
        std::min<std::size_t>(n - 1u, static_cast<std::size_t>(std::floor(q * static_cast<double>(n))));
    return sorted[idx];
}

std::string escapeJson(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8u);
    for (unsigned char ch : text) {
        switch (ch) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (ch < 0x20u) {
                std::ostringstream hex;
                hex << "\\u" << std::hex << std::setw(4) << std::setfill('0') << unsigned(ch);
                out += hex.str();
            } else {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    return out;
}

void writeDistJson(std::ostringstream& oss, const DistributionSummary& d) {
    oss << "{"
        << "\"samples\":" << d.samples << ","
        << "\"mean_ms\":" << d.meanMs << ","
        << "\"median_ms\":" << d.medianMs << ","
        << "\"p95_ms\":" << d.p95Ms << ","
        << "\"p99_ms\":" << d.p99Ms << ","
        << "\"min_ms\":" << d.minMs << ","
        << "\"max_ms\":" << d.maxMs
        << "}";
}

} // namespace

DistributionSummary summarizeDistributionMs(std::vector<double> samplesMs) {
    if (samplesMs.empty())
        throw std::invalid_argument("summarizeDistributionMs requires at least one sample");
    double sum = 0.0;
    for (double v : samplesMs) {
        if (!std::isfinite(v) || v < 0.0)
            throw std::invalid_argument("summarizeDistributionMs sample must be finite and non-negative");
        sum += v;
    }
    std::sort(samplesMs.begin(), samplesMs.end());
    DistributionSummary out;
    out.samples = samplesMs.size();
    out.meanMs = sum / static_cast<double>(samplesMs.size());
    out.medianMs = quantileValue(samplesMs, 0.5);
    out.p95Ms = quantileValue(samplesMs, 0.95);
    out.p99Ms = quantileValue(samplesMs, 0.99);
    out.minMs = samplesMs.front();
    out.maxMs = samplesMs.back();
    return out;
}

FixedStepFramePacer::FixedStepFramePacer(double targetPeriodMs)
    : targetPeriodMs_(targetPeriodMs) {
    if (!std::isfinite(targetPeriodMs_) || targetPeriodMs_ < 0.0)
        throw std::invalid_argument("FixedStepFramePacer targetPeriodMs must be finite and >= 0");
}

void FixedStepFramePacer::reset() {
    updateOpen_ = false;
}

void FixedStepFramePacer::beginWorldUpdate() {
    updateEntry_ = Clock::now();
    updateOpen_ = true;
}

PacerMeasurement FixedStepFramePacer::enterAndPace(bool acceptedAdvancing) {
    if (!updateOpen_)
        throw std::logic_error("FixedStepFramePacer::enterAndPace called before beginWorldUpdate");
    const auto pacerEntry = Clock::now();
    updateOpen_ = false;

    const double timeToPacerMs =
        std::chrono::duration<double, std::milli>(pacerEntry - updateEntry_).count();

    if (targetPeriodMs_ > 0.0) {
        const auto periodNs = std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double, std::milli>(targetPeriodMs_));
        const auto deadline = updateEntry_ + periodNs;
        if (pacerEntry < deadline)
            std::this_thread::sleep_until(deadline);
    }

    const auto pacerExit = Clock::now();
    const double pacerWaitMs =
        std::chrono::duration<double, std::milli>(pacerExit - pacerEntry).count();

    PacerMeasurement m;
    m.recorded = acceptedAdvancing;
    m.timeToPacerMs = std::max(0.0, timeToPacerMs);
    m.pacerWaitMs = std::max(0.0, pacerWaitMs);
    return m;
}

double FixedStepFramePacer::markPacerEntry() {
    if (!updateOpen_)
        throw std::logic_error("FixedStepFramePacer::markPacerEntry called before beginWorldUpdate");
    const auto pacerEntry = Clock::now();
    return std::max(0.0, std::chrono::duration<double, std::milli>(pacerEntry - updateEntry_).count());
}

PacerMeasurement FixedStepFramePacer::finishPaceAfterExternalWait(
    bool acceptedAdvancing, double timeToPacerMs) {
    if (!updateOpen_)
        throw std::logic_error(
            "FixedStepFramePacer::finishPaceAfterExternalWait called before beginWorldUpdate");
    const auto waitStart = Clock::now();
    updateOpen_ = false;

    if (targetPeriodMs_ > 0.0) {
        const auto periodNs = std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double, std::milli>(targetPeriodMs_));
        const auto deadline = updateEntry_ + periodNs;
        if (waitStart < deadline)
            std::this_thread::sleep_until(deadline);
    }

    const auto waitEnd = Clock::now();
    const double pacerWaitMs =
        std::chrono::duration<double, std::milli>(waitEnd - waitStart).count();

    PacerMeasurement m;
    m.recorded = acceptedAdvancing;
    m.timeToPacerMs = std::max(0.0, timeToPacerMs);
    m.pacerWaitMs = std::max(0.0, pacerWaitMs);
    return m;
}

EngineLoopArmSummary summarizeEngineLoopArm(
    const EngineLoopArmMetadata& meta,
    const std::vector<EngineLoopFrameSample>& samples) {
    EngineLoopArmSummary out;
    out.meta = meta;

    std::vector<double> ttp, pacerWait, swapBuf, sim, prep, ren, present, other;
    ttp.reserve(samples.size());
    pacerWait.reserve(samples.size());
    swapBuf.reserve(samples.size());
    sim.reserve(samples.size());
    prep.reserve(samples.size());
    ren.reserve(samples.size());
    present.reserve(samples.size());
    other.reserve(samples.size());

    for (const auto& s : samples) {
        if (!s.acceptedAdvancing) {
            ++out.rejectedOrStalledTicks;
            continue;
        }
        ttp.push_back(s.timeToPacerMs);
        pacerWait.push_back(s.pacerWaitMs);
        swapBuf.push_back(s.swapBuffersMs);
        sim.push_back(s.simulationMs);
        prep.push_back(s.prepareMs);
        ren.push_back(s.renderMs);
        present.push_back(s.presentGpuMs);
        const double accounted = s.simulationMs + s.prepareMs + s.renderMs + s.presentGpuMs;
        other.push_back(std::max(0.0, s.timeToPacerMs - accounted));

        out.totalDrawCalls += s.drawCalls;
        out.totalDrawInstances += s.drawInstances;
        out.totalUploads += s.uploads;
        out.totalPaletteUpdates += s.paletteUpdates;
        out.totalRgbaReadbacks += s.rgbaReadbacks;
        out.maxVfxDraws = std::max(out.maxVfxDraws, s.vfxDraws);
        out.maxDynamicLights = std::max(out.maxDynamicLights, s.dynamicLights);
        out.maxDynamicLightDraws = std::max(out.maxDynamicLightDraws, s.dynamicLightDraws);
        out.maxFowDraws = std::max(out.maxFowDraws, s.fowDraws);
        out.maxFowShadedTiles = std::max(out.maxFowShadedTiles, s.fowShadedTiles);
        out.maxColorLutActors = std::max(out.maxColorLutActors, s.colorLutActors);
        out.maxPrintFxActors = std::max(out.maxPrintFxActors, s.printFxActors);
    }

    if (ttp.empty())
        throw std::invalid_argument("summarizeEngineLoopArm requires at least one accepted advancing sample");

    out.acceptedAdvancingSamples = ttp.size();
    out.timeToPacerMs = summarizeDistributionMs(std::move(ttp));
    out.pacerWaitMs = summarizeDistributionMs(std::move(pacerWait));
    out.swapBuffersMs = summarizeDistributionMs(std::move(swapBuf));
    out.simulationMs = summarizeDistributionMs(std::move(sim));
    out.prepareMs = summarizeDistributionMs(std::move(prep));
    out.renderMs = summarizeDistributionMs(std::move(ren));
    out.presentGpuMs = summarizeDistributionMs(std::move(present));
    out.otherWorkMs = summarizeDistributionMs(std::move(other));
    out.meanDrawCalls =
        static_cast<double>(out.totalDrawCalls) / static_cast<double>(out.acceptedAdvancingSamples);
    out.meanDrawInstances =
        static_cast<double>(out.totalDrawInstances) / static_cast<double>(out.acceptedAdvancingSamples);
    return out;
}

EngineLoopArmComparison compareEngineLoopArms(
    const EngineLoopArmSummary& baseline,
    const EngineLoopArmSummary& candidate) {
    if (baseline.acceptedAdvancingSamples == 0u || candidate.acceptedAdvancingSamples == 0u)
        throw std::invalid_argument("compareEngineLoopArms requires non-empty arms");
    if (baseline.meta.workloadId.empty() || baseline.meta.workloadId != candidate.meta.workloadId)
        throw std::invalid_argument("compareEngineLoopArms workloadId mismatch across arms");
    if (baseline.meta.boundaryId.empty() || baseline.meta.boundaryId != candidate.meta.boundaryId)
        throw std::invalid_argument("compareEngineLoopArms boundaryId mismatch across arms");

    EngineLoopArmComparison cmp;
    cmp.baselineArmId = baseline.meta.armId;
    cmp.candidateArmId = candidate.meta.armId;
    cmp.workloadId = baseline.meta.workloadId;
    cmp.boundaryId = baseline.meta.boundaryId;
    cmp.timeToPacerMedianDeltaMs = candidate.timeToPacerMs.medianMs - baseline.timeToPacerMs.medianMs;
    cmp.timeToPacerP95DeltaMs = candidate.timeToPacerMs.p95Ms - baseline.timeToPacerMs.p95Ms;
    cmp.pacerWaitMedianDeltaMs = candidate.pacerWaitMs.medianMs - baseline.pacerWaitMs.medianMs;
    cmp.simulationMedianDeltaMs = candidate.simulationMs.medianMs - baseline.simulationMs.medianMs;
    cmp.prepareMedianDeltaMs = candidate.prepareMs.medianMs - baseline.prepareMs.medianMs;
    cmp.renderMedianDeltaMs = candidate.renderMs.medianMs - baseline.renderMs.medianMs;
    cmp.renderP95DeltaMs = candidate.renderMs.p95Ms - baseline.renderMs.p95Ms;
    cmp.presentGpuMedianDeltaMs = candidate.presentGpuMs.medianMs - baseline.presentGpuMs.medianMs;
    cmp.drawCallsDelta =
        static_cast<std::int64_t>(candidate.totalDrawCalls) -
        static_cast<std::int64_t>(baseline.totalDrawCalls);
    cmp.rgbaReadbacksDelta =
        static_cast<std::int64_t>(candidate.totalRgbaReadbacks) -
        static_cast<std::int64_t>(baseline.totalRgbaReadbacks);
    return cmp;
}

std::string formatEngineLoopReportJson(
    const std::vector<EngineLoopArmSummary>& arms,
    const std::vector<EngineLoopArmComparison>& comparisons) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(4);
    oss << "{\n  \"schema\": 1,\n  \"arms\": [\n";
    for (std::size_t i = 0; i < arms.size(); ++i) {
        const auto& a = arms[i];
        oss << "    {\n"
            << "      \"arm_id\": \"" << escapeJson(a.meta.armId) << "\",\n"
            << "      \"workload_id\": \"" << escapeJson(a.meta.workloadId) << "\",\n"
            << "      \"observation_boundary\": \"" << escapeJson(a.meta.boundaryId) << "\",\n"
            << "      \"realm\": \"" << escapeJson(a.meta.realm) << "\",\n"
            << "      \"seed\": " << a.meta.seed << ",\n"
            << "      \"wizards\": " << a.meta.wizards << ",\n"
            << "      \"warmup_ticks\": " << a.meta.warmupTicks << ",\n"
            << "      \"target_pace_hz\": " << a.meta.targetPaceHz << ",\n"
            << "      \"in_world_spell_vfx\": " << (a.meta.inWorldSpellVfx ? "true" : "false") << ",\n"
            << "      \"in_world_fog_of_war\": " << (a.meta.inWorldFogOfWar ? "true" : "false") << ",\n"
            << "      \"visible_window\": " << (a.meta.visibleWindow ? "true" : "false") << ",\n"
            << "      \"swap_interval\": " << a.meta.swapInterval << ",\n"
            << "      \"driver\": {\"vendor\": \"" << escapeJson(a.meta.driverVendor)
            << "\", \"renderer\": \"" << escapeJson(a.meta.driverRenderer)
            << "\", \"version\": \"" << escapeJson(a.meta.driverVersion) << "\"},\n"
            << "      \"accepted_advancing_samples\": " << a.acceptedAdvancingSamples << ",\n"
            << "      \"rejected_or_stalled_ticks\": " << a.rejectedOrStalledTicks << ",\n"
            << "      \"time_to_pacer_ms\": ";
        writeDistJson(oss, a.timeToPacerMs);
        oss << ",\n      \"pacer_wait_ms\": ";
        writeDistJson(oss, a.pacerWaitMs);
        oss << ",\n      \"swap_buffers_ms\": ";
        writeDistJson(oss, a.swapBuffersMs);
        oss << ",\n      \"subsystems_ms\": {\n"
            << "        \"simulation\": ";
        writeDistJson(oss, a.simulationMs);
        oss << ",\n        \"prepare\": ";
        writeDistJson(oss, a.prepareMs);
        oss << ",\n        \"render\": ";
        writeDistJson(oss, a.renderMs);
        oss << ",\n        \"present_gpu\": ";
        writeDistJson(oss, a.presentGpuMs);
        oss << ",\n        \"other_work\": ";
        writeDistJson(oss, a.otherWorkMs);
        oss << "\n      },\n"
            << "      \"counters\": {\n"
            << "        \"total_draw_calls\": " << a.totalDrawCalls << ",\n"
            << "        \"mean_draw_calls\": " << a.meanDrawCalls << ",\n"
            << "        \"total_draw_instances\": " << a.totalDrawInstances << ",\n"
            << "        \"mean_draw_instances\": " << a.meanDrawInstances << ",\n"
            << "        \"total_uploads\": " << a.totalUploads << ",\n"
            << "        \"total_palette_updates\": " << a.totalPaletteUpdates << ",\n"
            << "        \"total_rgba_readbacks\": " << a.totalRgbaReadbacks << ",\n"
            << "        \"max_vfx_draws\": " << a.maxVfxDraws << ",\n"
            << "        \"max_dynamic_lights\": " << a.maxDynamicLights << ",\n"
            << "        \"max_dynamic_light_draws\": " << a.maxDynamicLightDraws << ",\n"
            << "        \"max_fow_draws\": " << a.maxFowDraws << ",\n"
            << "        \"max_fow_shaded_tiles\": " << a.maxFowShadedTiles << ",\n"
            << "        \"max_color_lut_actors\": " << a.maxColorLutActors << ",\n"
            << "        \"max_print_fx_actors\": " << a.maxPrintFxActors << "\n"
            << "      },\n"
            << "      \"scope_limitations\": [";
        for (std::size_t j = 0; j < a.meta.scopeLimitations.size(); ++j) {
            if (j > 0u)
                oss << ", ";
            oss << "\"" << escapeJson(a.meta.scopeLimitations[j]) << "\"";
        }
        oss << "]\n    }" << (i + 1u < arms.size() ? "," : "") << "\n";
    }
    oss << "  ],\n  \"comparisons\": [\n";
    for (std::size_t i = 0; i < comparisons.size(); ++i) {
        const auto& c = comparisons[i];
        oss << "    {\n"
            << "      \"baseline_arm_id\": \"" << escapeJson(c.baselineArmId) << "\",\n"
            << "      \"candidate_arm_id\": \"" << escapeJson(c.candidateArmId) << "\",\n"
            << "      \"workload_id\": \"" << escapeJson(c.workloadId) << "\",\n"
            << "      \"observation_boundary\": \"" << escapeJson(c.boundaryId) << "\",\n"
            << "      \"time_to_pacer_median_delta_ms\": " << c.timeToPacerMedianDeltaMs << ",\n"
            << "      \"time_to_pacer_p95_delta_ms\": " << c.timeToPacerP95DeltaMs << ",\n"
            << "      \"pacer_wait_median_delta_ms\": " << c.pacerWaitMedianDeltaMs << ",\n"
            << "      \"simulation_median_delta_ms\": " << c.simulationMedianDeltaMs << ",\n"
            << "      \"prepare_median_delta_ms\": " << c.prepareMedianDeltaMs << ",\n"
            << "      \"render_median_delta_ms\": " << c.renderMedianDeltaMs << ",\n"
            << "      \"render_p95_delta_ms\": " << c.renderP95DeltaMs << ",\n"
            << "      \"present_gpu_median_delta_ms\": " << c.presentGpuMedianDeltaMs << ",\n"
            << "      \"draw_calls_delta\": " << c.drawCallsDelta << ",\n"
            << "      \"rgba_readbacks_delta\": " << c.rgbaReadbacksDelta << "\n"
            << "    }" << (i + 1u < comparisons.size() ? "," : "") << "\n";
    }
    oss << "  ]\n}\n";
    return oss.str();
}

std::string formatEngineLoopReportTable(
    const std::vector<EngineLoopArmSummary>& arms,
    const std::vector<EngineLoopArmComparison>& comparisons) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2);
    for (const auto& a : arms) {
        oss << "[arm] " << a.meta.armId
            << " workload=" << a.meta.workloadId
            << " n=" << a.acceptedAdvancingSamples
            << " rejected=" << a.rejectedOrStalledTicks
            << " ttp_med=" << a.timeToPacerMs.medianMs << "ms"
            << " ttp_p95=" << a.timeToPacerMs.p95Ms << "ms"
            << " pacer_med=" << a.pacerWaitMs.medianMs << "ms"
            << " pacer_p95=" << a.pacerWaitMs.p95Ms << "ms";
        if (a.meta.visibleWindow) {
            oss << " swap_med=" << a.swapBuffersMs.medianMs << "ms"
                << " swap_p95=" << a.swapBuffersMs.p95Ms << "ms"
                << " vsync=" << a.meta.swapInterval;
        }
        oss << " sim_med=" << a.simulationMs.medianMs << "ms"
            << " prep_med=" << a.prepareMs.medianMs << "ms"
            << " ren_med=" << a.renderMs.medianMs << "ms"
            << " ren_p95=" << a.renderMs.p95Ms << "ms"
            << " gpu_med=" << a.presentGpuMs.medianMs << "ms"
            << " draws/f=" << a.meanDrawCalls
            << " vfx_max=" << a.maxVfxDraws
            << " lights_max=" << a.maxDynamicLights
            << " fow_max=" << a.maxFowDraws
            << " fow_shaded_max=" << a.maxFowShadedTiles
            << " lut_max=" << a.maxColorLutActors
            << " pfx_max=" << a.maxPrintFxActors
            << " readbacks=" << a.totalRgbaReadbacks
            << " driver=\"" << a.meta.driverRenderer << "\"\n";
    }
    for (const auto& c : comparisons) {
        oss << "[compare] " << c.candidateArmId << " vs " << c.baselineArmId
            << " (" << c.workloadId << ")"
            << " d_ttp_med=" << std::showpos << c.timeToPacerMedianDeltaMs << "ms"
            << " d_ttp_p95=" << c.timeToPacerP95DeltaMs << "ms"
            << " d_ren_med=" << c.renderMedianDeltaMs << "ms"
            << " d_ren_p95=" << c.renderP95DeltaMs << "ms"
            << " d_prep_med=" << c.prepareMedianDeltaMs << "ms"
            << " d_sim_med=" << c.simulationMedianDeltaMs << "ms"
            << " d_pacer_med=" << c.pacerWaitMedianDeltaMs << "ms"
            << std::noshowpos
            << " d_draws=" << c.drawCallsDelta
            << " d_readbacks=" << c.rgbaReadbacksDelta << "\n";
    }
    return oss.str();
}

} // namespace mnm::render
