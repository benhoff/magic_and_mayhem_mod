#include "../renderer/scenes/engine_loop_benchmark.hpp"

#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

void testDistributionSummary() {
    // Odd count: 1..100 -> median = 50.5 for even (100), let's test odd=5 first.
    {
        const auto d = mnm::render::summarizeDistributionMs({5.0, 1.0, 4.0, 2.0, 3.0});
        require(d.samples == 5u, "odd sample count");
        require(std::abs(d.meanMs - 3.0) < 1e-9, "odd mean");
        require(std::abs(d.medianMs - 3.0) < 1e-9, "odd median");
        require(std::abs(d.minMs - 1.0) < 1e-9 && std::abs(d.maxMs - 5.0) < 1e-9, "odd min/max");
        require(std::abs(d.p95Ms - 5.0) < 1e-9, "odd p95");
    }
    // Even count: 20 samples 1..20 -> median = 10.5, p95 = index 19 -> 20.0.
    {
        std::vector<double> vals;
        for (int i = 20; i >= 1; --i)
            vals.push_back(static_cast<double>(i));
        const auto d = mnm::render::summarizeDistributionMs(std::move(vals));
        require(d.samples == 20u, "even sample count");
        require(std::abs(d.medianMs - 10.5) < 1e-9, "even median");
        require(std::abs(d.p95Ms - 20.0) < 1e-9, "even p95");
    }
    // Negative and empty inputs must be rejected.
    bool threwEmpty = false;
    try {
        (void)mnm::render::summarizeDistributionMs({});
    } catch (const std::invalid_argument&) {
        threwEmpty = true;
    }
    require(threwEmpty, "empty sample vector must throw");

    bool threwNeg = false;
    try {
        (void)mnm::render::summarizeDistributionMs({1.0, -0.5});
    } catch (const std::invalid_argument&) {
        threwNeg = true;
    }
    require(threwNeg, "negative sample must throw");

    bool threwNan = false;
    try {
        (void)mnm::render::summarizeDistributionMs({std::numeric_limits<double>::quiet_NaN()});
    } catch (const std::invalid_argument&) {
        threwNan = true;
    }
    require(threwNan, "NaN sample must throw");
}

void testFixedStepFramePacerSeparation() {
    // 1. Uncapped pacer: pacerWaitMs near zero while timeToPacerMs reflects work.
    {
        mnm::render::FixedStepFramePacer pacer(0.0);
        pacer.beginWorldUpdate();
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        const auto m = pacer.enterAndPace(true);
        require(m.recorded, "advancing tick recorded");
        require(m.timeToPacerMs >= 2.0, "uncapped timeToPacerMs captured work duration");
        require(m.pacerWaitMs < 2.0, "uncapped pacerWaitMs stayed near zero");
    }

    // 2. Paced (10 ms period) with ~2 ms work: timeToPacerMs stays ~2 ms while
    //    pacerWaitMs separately captures the ~8 ms sleep inside the pacer.
    {
        mnm::render::FixedStepFramePacer pacer(10.0);
        pacer.beginWorldUpdate();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        const auto m = pacer.enterAndPace(true);
        require(m.recorded, "paced advancing tick recorded");
        require(m.timeToPacerMs >= 1.5 && m.timeToPacerMs < 8.0,
                "paced timeToPacerMs excluded pacer sleep");
        require(m.pacerWaitMs >= 4.0,
                "paced pacerWaitMs captured sleep time inside the pacer separately");
    }

    // 3. Rejected/non-advancing tick returns recorded == false.
    {
        mnm::render::FixedStepFramePacer pacer(0.0);
        pacer.beginWorldUpdate();
        const auto m = pacer.enterAndPace(false);
        require(!m.recorded, "non-advancing tick must not be marked recorded");
    }

    // 4. External swap wait separation: timeToPacerMs excludes external swap
    //    and pacerWaitMs only sleeps for the residual period after external swap.
    {
        mnm::render::FixedStepFramePacer pacer(12.0);
        pacer.beginWorldUpdate();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        const double ttp = pacer.markPacerEntry();
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        const auto m = pacer.finishPaceAfterExternalWait(true, ttp);
        require(m.recorded, "external-wait advancing tick recorded");
        require(m.timeToPacerMs >= 1.5 && m.timeToPacerMs < 6.0,
                "external-wait timeToPacerMs excluded swap and pacer sleep");
        require(m.pacerWaitMs >= 2.0 && m.pacerWaitMs < 10.0,
                "external-wait pacerWaitMs captured residual sleep separately");
    }
}

void testArmSummaryComparisonAndFormatting() {
    mnm::render::EngineLoopArmMetadata metaA;
    metaA.armId = "celtic_vfx_off";
    metaA.workloadId = "CFsec01_2w_seed19_t4";
    metaA.boundaryId = "world_entry_to_pacer_entry_offscreen_gl";
    metaA.realm = "Celtic/Forest/CFsec01";
    metaA.seed = 19u;
    metaA.wizards = 2u;
    metaA.warmupTicks = 2u;
    metaA.targetPaceHz = 20.0;
    metaA.inWorldSpellVfx = false;
    metaA.inWorldFogOfWar = false;
    metaA.driverVendor = "Mesa";
    metaA.driverRenderer = "llvmpipe";
    metaA.driverVersion = "4.5";
    metaA.scopeLimitations = {"offscreen presentGpu without compositor swap", "software llvmpipe"};

    std::vector<mnm::render::EngineLoopFrameSample> samplesA = {
        {1u, true, 10.0, 40.0, 1.0, 2.0, 5.0, 1.0, 0u, 0u, 0u, 0u, 1u, 1u, 100u, 200u, 2u, 1u, 0u},
        {1u, false, 99.0, 0.0, 99.0, 0.0, 0.0, 0.0, 0u, 0u, 0u, 0u, 0u, 0u, 999u, 999u, 0u, 0u, 5u},
        {2u, true, 12.0, 38.0, 1.5, 2.5, 6.0, 1.0, 0u, 0u, 0u, 0u, 1u, 2u, 110u, 220u, 1u, 0u, 0u},
        {3u, true, 14.0, 36.0, 2.0, 3.0, 7.0, 1.0, 0u, 0u, 0u, 0u, 2u, 2u, 120u, 240u, 0u, 0u, 0u},
    };
    const auto sumA = mnm::render::summarizeEngineLoopArm(metaA, samplesA);
    require(sumA.acceptedAdvancingSamples == 3u && sumA.rejectedOrStalledTicks == 1u,
            "rejected tick excluded from advancing stats and counted separately");
    require(std::abs(sumA.timeToPacerMs.medianMs - 12.0) < 1e-9, "arm A time_to_pacer median");
    require(std::abs(sumA.pacerWaitMs.medianMs - 38.0) < 1e-9, "arm A pacer_wait median");
    require(sumA.totalRgbaReadbacks == 0u, "rejected tick readback excluded from arm A total");
    require(sumA.totalDrawCalls == 330u, "arm A totalDrawCalls");

    auto metaB = metaA;
    metaB.armId = "celtic_full_vfx";
    metaB.inWorldSpellVfx = true;
    metaB.inWorldFogOfWar = true;
    std::vector<mnm::render::EngineLoopFrameSample> samplesB = {
        {1u, true, 13.0, 37.0, 1.0, 2.0, 8.0, 1.0, 20u, 3u, 12u, 45u, 1u, 1u, 177u, 280u, 3u, 1u, 0u, 0.0, 320u},
        {2u, true, 15.0, 35.0, 1.5, 2.5, 9.0, 1.0, 24u, 4u, 16u, 48u, 1u, 2u, 198u, 310u, 2u, 0u, 0u, 0.0, 340u},
        {3u, true, 17.0, 33.0, 2.0, 3.0, 10.0, 1.0, 22u, 3u, 14u, 46u, 2u, 2u, 202u, 320u, 1u, 0u, 0u, 0.0, 330u},
    };
    const auto sumB = mnm::render::summarizeEngineLoopArm(metaB, samplesB);
    require(sumB.maxFowDraws == 48u && sumB.maxFowShadedTiles == 340u,
            "arm B maxFowDraws and maxFowShadedTiles");
    const auto cmp = mnm::render::compareEngineLoopArms(sumA, sumB);
    require(std::abs(cmp.timeToPacerMedianDeltaMs - 3.0) < 1e-9, "comparison timeToPacer delta");
    require(std::abs(cmp.renderMedianDeltaMs - 3.0) < 1e-9, "comparison render delta");
    require(std::abs(cmp.pacerWaitMedianDeltaMs - (-3.0)) < 1e-9, "comparison pacerWait delta");
    require(cmp.drawCallsDelta == 247, "comparison drawCallsDelta");
    require(cmp.rgbaReadbacksDelta == 0, "comparison rgbaReadbacksDelta");

    // Mismatched workload must throw.
    auto badMeta = metaB;
    badMeta.workloadId = "different_workload";
    const auto badSum = mnm::render::summarizeEngineLoopArm(badMeta, samplesB);
    bool threwMismatch = false;
    try {
        (void)mnm::render::compareEngineLoopArms(sumA, badSum);
    } catch (const std::invalid_argument&) {
        threwMismatch = true;
    }
    require(threwMismatch, "mismatched workloadId must fail comparison");

    // JSON & table format checks.
    const std::string json = mnm::render::formatEngineLoopReportJson({sumA, sumB}, {cmp});
    require(json.find("\"time_to_pacer_ms\"") != std::string::npos &&
                json.find("\"pacer_wait_ms\"") != std::string::npos &&
                json.find("\"swap_buffers_ms\"") != std::string::npos &&
                json.find("\"visible_window\"") != std::string::npos &&
                json.find("\"swap_interval\"") != std::string::npos &&
                json.find("\"scope_limitations\"") != std::string::npos &&
                json.find("\"max_fow_shaded_tiles\"") != std::string::npos &&
                json.find("\"time_to_pacer_median_delta_ms\"") != std::string::npos,
            "JSON output contains all required benchmark schema fields");
    const std::string table = mnm::render::formatEngineLoopReportTable({sumA, sumB}, {cmp});
    require(table.find("[arm] celtic_full_vfx") != std::string::npos &&
                table.find("fow_shaded_max=340") != std::string::npos &&
                table.find("[compare] celtic_full_vfx vs celtic_vfx_off") != std::string::npos,
            "table output contains arm and comparison rows");

    // Visible-window swap_buffers_ms summary check.
    auto metaVis = metaB;
    metaVis.armId = "celtic_visible_vsync1";
    metaVis.visibleWindow = true;
    metaVis.swapInterval = 1;
    std::vector<mnm::render::EngineLoopFrameSample> samplesVis = samplesB;
    samplesVis[0].swapBuffersMs = 8.0;
    samplesVis[1].swapBuffersMs = 9.0;
    samplesVis[2].swapBuffersMs = 10.0;
    const auto sumVis = mnm::render::summarizeEngineLoopArm(metaVis, samplesVis);
    require(std::abs(sumVis.swapBuffersMs.medianMs - 9.0) < 1e-9, "visible swapBuffers median");
    const std::string visTable = mnm::render::formatEngineLoopReportTable({sumVis}, {});
    require(visTable.find("swap_med=9.00ms") != std::string::npos &&
                visTable.find("vsync=1") != std::string::npos,
            "visible table row reports swap_buffers and vsync interval");
}

} // namespace

int main() try {
    testDistributionSummary();
    testFixedStepFramePacerSeparation();
    testArmSummaryComparisonAndFormatting();
    std::cout << "renderer-engine-loop-benchmark-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "renderer-engine-loop-benchmark-test failed: " << e.what() << '\n';
    return 1;
}
