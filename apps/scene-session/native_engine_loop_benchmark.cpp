#include "encounter_scene.hpp"
#include "../native-encounter/encounter.hpp"
#include "../../renderer/scenes/engine_loop_benchmark.hpp"
#include <QGuiApplication>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace mnm;

void require(bool cond, const char *msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

struct ArmSpec {
  std::string armId;
  std::string workloadTag;
  std::string realm;
  std::string section;
  std::uint32_t seed = 19u;
  unsigned wizardCount = 2u;
  bool team2v2 = false;
  bool inWorldSpellVfx = true;
  bool inWorldFogOfWar = true;
  bool scriptShowcaseSpells = false;
};

encounter::RealmBattleRequest buildRequest(const ArmSpec &spec) {
  encounter::RealmBattleRequest req;
  req.realm = spec.realm;
  req.section = spec.section;
  req.summonRoster = {1u, 2u, 4u, 5u, 7u, 11u, 16u, 19u, 21u};
  req.poolCapacity = 24u;
  req.startingMana = 600u;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.defaultCastWindup = 2u;
  req.talismans = {5u, 5u, 5u};
  req.playerControlLimit = 14u;
  req.grantIngredients = {1u, 2u, 3u, 5u, 6u, 7u, 8u, 12u, 13u, 14u, 15u, 16u, 17u, 18u};
  req.extraSpells = {33u, 34u, 38u, 43u, 46u, 52u, 54u, 55u, 58u, 65u, 69u,
                     70u, 71u, 72u, 74u, 78u, 80u, 82u, 83u, 84u, 85u, 86u, 87u};
  if (spec.wizardCount > 2u) {
    req.wizards.clear();
    for (unsigned i = 0; i < spec.wizardCount; ++i) {
      const unsigned team = spec.team2v2 ? (i % 2u) : i;
      req.wizards.push_back({"", team, i == 0u, false});
    }
  }
  return req;
}

void triggerDeterministicShowcaseSpell(scene::EncounterScene &scene, unsigned stepIndex) {
  const auto status = scene.battle();
  if (!status || status->result != scene::BattleResult::playing ||
      status->pendingCast.has_value())
    return;
  const auto &creatures = scene.committed().world.creatures;
  if (creatures.empty())
    return;
  const auto wizPos = creatures.at(0).ai.position;
  const auto dims = scene.committed().world.dimensions;
  const auto clampCell = [&](int dx, int dy) -> game::Point {
    return game::Point{
        std::clamp(wizPos.x + dx, 1, std::max(1, dims.x - 2)),
        std::clamp(wizPos.y + dy, 1, std::max(1, dims.y - 2)),
        wizPos.z};
  };

  // Fixed tick schedule exercising Summon PrintFX, Invisibility PrintFX,
  // Iron Skin Colour-LUT, Fire hazard + Totem FXA dynamic lights, and Fireball.
  try {
    switch (stepIndex) {
    case 0u:
      scene.cast(status->wizard, 4u); // Summon Griffin (PrintFX::summon)
      break;
    case 5u:
      scene.cast(status->wizard, 85u, status->wizard); // Invisibility (trans25)
      break;
    case 10u:
      scene.cast(status->wizard, 74u, status->wizard); // Iron Skin (metal LUT)
      break;
    case 15u:
      scene.castAtCell(status->wizard, 58u, clampCell(2, 0)); // Fire hazard + FXA light
      break;
    case 20u:
      scene.castAtCell(status->wizard, 69u, clampCell(0, 2)); // Totem of Life + FXA light
      break;
    case 26u:
      scene.castAtCell(status->wizard, 52u, clampCell(3, 1)); // Fireball + FXA light
      break;
    case 32u:
      scene.cast(status->wizard, 2u); // Additional Summon (PrintFX::summon)
      break;
    default:
      break;
    }
  } catch (const std::exception &) {
    // Wizard may be mid-animation or interrupted by combat; keep workload deterministic.
  }
}

render::EngineLoopArmSummary runArm(const std::filesystem::path &install,
                                    const ArmSpec &spec,
                                    unsigned measuredTicks,
                                    unsigned warmupTicks,
                                    double paceHz,
                                    double simHz,
                                    double renderHz) {
  auto req = buildRequest(spec);
  auto state = encounter::newRealmBattle(install, req, spec.seed);
  scene::EncounterScene scene(install, std::move(state));
  scene.setInWorldSpellVfx(spec.inWorldSpellVfx);
  scene.setInWorldFogOfWar(spec.inWorldFogOfWar);
  scene.setInWorldAmbientEnvironment(spec.inWorldSpellVfx);

  const bool decoupled = simHz > 0.0;
  const double effectiveRenderHz =
      decoupled ? (renderHz > 0.0 ? renderHz : (paceHz > 0.0 ? paceHz : simHz)) : 0.0;
  const unsigned subframesPerTick =
      decoupled ? std::max(1u, static_cast<unsigned>(std::lround(effectiveRenderHz / simHz))) : 1u;

  const double targetPeriodMs = paceHz > 0.0 ? (1000.0 / paceHz) : 0.0;
  render::FixedStepFramePacer pacer(targetPeriodMs);

  std::vector<render::EngineLoopFrameSample> samples;
  samples.reserve(std::size_t(measuredTicks) * std::size_t(subframesPerTick));

  const unsigned totalSteps = warmupTicks + measuredTicks;
  for (unsigned step = 0u; step < totalSteps; ++step) {
    if (spec.scriptShowcaseSpells)
      triggerDeterministicShowcaseSpell(scene, step);

    if (!decoupled) {
      const std::uint32_t tickBefore = scene.tick();
      const auto statsBefore = scene.renderStats();

      pacer.beginWorldUpdate();
      scene.step();

      const auto presentStart = std::chrono::steady_clock::now();
      auto gpuFrame = scene.presentGpu();
      const double presentGpuMs =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - presentStart)
              .count();
      require(!gpuFrame.size().isEmpty(), "EncounterScene::presentGpu returned empty frame");

      const std::uint32_t tickAfter = scene.tick();
      const bool acceptedAdvancing = (tickAfter > tickBefore);
      const auto paced = pacer.enterAndPace(acceptedAdvancing);

      if (step < warmupTicks)
        continue;

      const auto statsAfter = scene.renderStats();
      const auto timing = scene.lastStepTiming();
      const auto vfx = scene.lastVfxStats();

      render::EngineLoopFrameSample sample;
      sample.tick = tickAfter;
      sample.acceptedAdvancing = acceptedAdvancing;
      sample.timeToPacerMs = paced.timeToPacerMs;
      sample.pacerWaitMs = paced.pacerWaitMs;
      sample.simulationMs = timing.simulationMs;
      sample.prepareMs = timing.prepareMs;
      sample.renderMs = timing.renderMs;
      sample.presentGpuMs = presentGpuMs;
      sample.vfxDraws = vfx.vfxDraws;
      sample.dynamicLights = vfx.dynamicLights;
      sample.dynamicLightDraws = vfx.dynamicLightDraws;
      sample.fowDraws = vfx.fowDraws;
      sample.colorLutActors = scene.lastColorLutActorCount();
      sample.printFxActors = scene.lastPrintFxActorCount();
      sample.drawCalls = statsAfter.drawCalls - statsBefore.drawCalls;
      sample.drawInstances = statsAfter.drawInstances - statsBefore.drawInstances;
      sample.uploads = statsAfter.uploads - statsBefore.uploads;
      sample.paletteUpdates = statsAfter.paletteUpdates - statsBefore.paletteUpdates;
      sample.rgbaReadbacks = statsAfter.rgbaReadbacks - statsBefore.rgbaReadbacks;
      samples.push_back(sample);
      continue;
    }

    // Decoupled fixed-rate simulation (simHz) + interpolated render frames (effectiveRenderHz).
    for (unsigned sub = 0u; sub < subframesPerTick; ++sub) {
      const bool didSimStep = (sub == 0u);
      const double alpha = double(sub + 1u) / double(subframesPerTick);
      const std::uint32_t tickBefore = scene.tick();
      const std::uint64_t renderedBefore = scene.renderedFrameCount();
      const auto statsBefore = scene.renderStats();

      pacer.beginWorldUpdate();
      if (didSimStep)
        (void)scene.stepSimulationOnly();
      scene.renderInterpolated(alpha);

      const auto presentStart = std::chrono::steady_clock::now();
      auto gpuFrame = scene.presentGpu();
      const double presentGpuMs =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - presentStart)
              .count();
      require(!gpuFrame.size().isEmpty(), "EncounterScene::presentGpu returned empty frame");

      const std::uint32_t tickAfter = scene.tick();
      const bool acceptedAdvancing =
          didSimStep ? (tickAfter > tickBefore) : (scene.renderedFrameCount() > renderedBefore);
      const auto paced = pacer.enterAndPace(acceptedAdvancing);

      if (step < warmupTicks)
        continue;

      const auto statsAfter = scene.renderStats();
      const auto timing = scene.lastStepTiming();
      const auto vfx = scene.lastVfxStats();

      render::EngineLoopFrameSample sample;
      sample.tick = tickAfter;
      sample.acceptedAdvancing = acceptedAdvancing;
      sample.timeToPacerMs = paced.timeToPacerMs;
      sample.pacerWaitMs = paced.pacerWaitMs;
      sample.simulationMs = didSimStep ? timing.simulationMs : 0.0;
      sample.prepareMs = timing.prepareMs;
      sample.renderMs = timing.renderMs;
      sample.presentGpuMs = presentGpuMs;
      sample.vfxDraws = vfx.vfxDraws;
      sample.dynamicLights = vfx.dynamicLights;
      sample.dynamicLightDraws = vfx.dynamicLightDraws;
      sample.fowDraws = vfx.fowDraws;
      sample.colorLutActors = scene.lastColorLutActorCount();
      sample.printFxActors = scene.lastPrintFxActorCount();
      sample.drawCalls = statsAfter.drawCalls - statsBefore.drawCalls;
      sample.drawInstances = statsAfter.drawInstances - statsBefore.drawInstances;
      sample.uploads = statsAfter.uploads - statsBefore.uploads;
      sample.paletteUpdates = statsAfter.paletteUpdates - statsBefore.paletteUpdates;
      sample.rgbaReadbacks = statsAfter.rgbaReadbacks - statsBefore.rgbaReadbacks;
      samples.push_back(sample);
    }
  }

  const auto drv = scene.driver();
  render::EngineLoopArmMetadata meta;
  meta.armId = spec.armId;
  meta.workloadId = spec.workloadTag + "_t" + std::to_string(measuredTicks) +
                    "_w" + std::to_string(warmupTicks) +
                    (decoupled ? ("_s" + std::to_string(int(std::lround(simHz))) +
                                  "_r" + std::to_string(int(std::lround(effectiveRenderHz))))
                               : "");
  meta.boundaryId = decoupled
                        ? ("decoupled_sim" + std::to_string(int(std::lround(simHz))) +
                           "hz_render" + std::to_string(int(std::lround(effectiveRenderHz))) +
                           "hz_frame_entry_to_pacer_entry_offscreen_gl")
                        : "world_update_entry_to_pacer_entry_offscreen_gl";
  meta.realm = spec.realm + "/" + spec.section;
  meta.seed = spec.seed;
  meta.wizards = spec.wizardCount;
  meta.warmupTicks = warmupTicks;
  meta.targetPaceHz = paceHz;
  meta.inWorldSpellVfx = spec.inWorldSpellVfx;
  meta.inWorldFogOfWar = spec.inWorldFogOfWar;
  meta.driverVendor = drv.vendor;
  meta.driverRenderer = drv.renderer;
  meta.driverVersion = drv.version;
  meta.scopeLimitations = {
      "Measures pure-native EncounterScene World update + SceneSession prepare/render + offscreen presentGpu on one engine thread; excludes window-system compositor swap-buffer wait and QWidget HUD paint.",
      "Pure-native benchmark only; does not assert original PE32 live_equivalence or live_replacement.",
  };
  if (decoupled) {
    meta.scopeLimitations.push_back(
        "Decoupled presentation mode: 1 fixed-" + std::to_string(int(std::lround(simHz))) +
        "Hz stepSimulationOnly() tick per " + std::to_string(subframesPerTick) +
        " renderInterpolated(alpha) frames (" + std::to_string(int(std::lround(effectiveRenderHz))) +
        "Hz nominal render cadence); simulationMs is 0.0 on intermediate interpolated frames.");
  }
  if (drv.renderer.find("llvmpipe") != std::string::npos ||
      drv.renderer.find("softpipe") != std::string::npos) {
    meta.scopeLimitations.push_back(
        "Executed on software OpenGL (" + drv.renderer + "); GPU render timings reflect CPU rasterization rather than hardware GPU submission.");
  }

  return render::summarizeEngineLoopArm(meta, samples);
}

} // namespace

int main(int argc, char **argv) try {
  QGuiApplication app(argc, argv);
  if (argc < 2) {
    throw std::invalid_argument(
        "usage: native-engine-loop-benchmark <install-root> "
        "[--ticks N] [--warmup N] [--pace-hz HZ] [--sim-hz HZ] [--render-hz HZ] "
        "[--arm ID] [--json [PATH|-]] [--allow-readbacks]");
  }

  const std::filesystem::path install(argv[1]);
  unsigned ticks = 36u;
  unsigned warmup = 4u;
  double paceHz = 0.0;
  double simHz = 0.0;
  double renderHz = 0.0;
  std::string armFilter;
  bool emitJson = false;
  std::string jsonPath;
  bool requireZeroReadbacks = true;

  for (int i = 2; i < argc; ++i) {
    const std::string arg(argv[i]);
    if (arg == "--ticks" && i + 1 < argc) {
      const long v = std::stol(argv[++i]);
      require(v >= 5 && v <= 2000, "--ticks must be in [5, 2000]");
      ticks = static_cast<unsigned>(v);
    } else if (arg == "--warmup" && i + 1 < argc) {
      const long v = std::stol(argv[++i]);
      require(v >= 0 && v <= 200, "--warmup must be in [0, 200]");
      warmup = static_cast<unsigned>(v);
    } else if (arg == "--pace-hz" && i + 1 < argc) {
      paceHz = std::stod(argv[++i]);
      require(paceHz >= 0.0 && paceHz <= 240.0, "--pace-hz must be in [0, 240]");
    } else if (arg == "--sim-hz" && i + 1 < argc) {
      simHz = std::stod(argv[++i]);
      require(simHz >= 0.0 && simHz <= 120.0, "--sim-hz must be in [0, 120]");
    } else if (arg == "--render-hz" && i + 1 < argc) {
      renderHz = std::stod(argv[++i]);
      require(renderHz >= 0.0 && renderHz <= 240.0, "--render-hz must be in [0, 240]");
    } else if (arg == "--arm" && i + 1 < argc) {
      armFilter = argv[++i];
    } else if (arg == "--json") {
      emitJson = true;
      if (i + 1 < argc && argv[i + 1][0] != '-')
        jsonPath = argv[++i];
    } else if (arg == "--allow-readbacks") {
      requireZeroReadbacks = false;
    } else {
      throw std::invalid_argument("unknown argument: " + arg);
    }
  }

  const std::vector<ArmSpec> allSpecs = {
      {"celtic_forest_vfx_off", "CFsec01_2w_seed19", "Celtic/Forest", "CFsec01",
       19u, 2u, false, false, false, true},
      {"celtic_forest_full_vfx", "CFsec01_2w_seed19", "Celtic/Forest", "CFsec01",
       19u, 2u, false, true, true, true},
      {"greek_plains_2v2_full", "GPsec01_4w_seed29", "Greek/Plains", "GPsec01",
       29u, 4u, true, true, true, false},
      {"medieval_camelot_4ffa_full", "MCsec00_4w_seed41", "Medieval/Camelot", "MCsec00",
       41u, 4u, false, true, true, false},
  };

  std::vector<render::EngineLoopArmSummary> summaries;
  for (const auto &spec : allSpecs) {
    if (!armFilter.empty() && spec.armId != armFilter)
      continue;
    auto summary = runArm(install, spec, ticks, warmup, paceHz, simHz, renderHz);
    if (requireZeroReadbacks) {
      require(summary.totalRgbaReadbacks == 0u,
              "GPU-direct benchmark arm triggered unexpected CPU rgbaReadbacks");
    }
    summaries.push_back(std::move(summary));
  }
  require(!summaries.empty(), "No benchmark arms matched --arm filter");

  std::vector<render::EngineLoopArmComparison> comparisons;
  const render::EngineLoopArmSummary *celticOff = nullptr;
  const render::EngineLoopArmSummary *celticFull = nullptr;
  for (const auto &s : summaries) {
    if (s.meta.armId == "celtic_forest_vfx_off")
      celticOff = &s;
    else if (s.meta.armId == "celtic_forest_full_vfx")
      celticFull = &s;
  }
  if (celticOff && celticFull) {
    require(celticFull->maxVfxDraws > 0u && celticFull->maxDynamicLights > 0u &&
                celticFull->maxFowDraws > 0u && celticFull->maxColorLutActors > 0u &&
                celticFull->maxPrintFxActors > 0u,
            "celtic_forest_full_vfx arm did not exercise Spell VFX, FXA lights, FoW, Colour-LUTs, and PrintFX");
    comparisons.push_back(render::compareEngineLoopArms(*celticOff, *celticFull));
  }

  if (emitJson) {
    const std::string json = render::formatEngineLoopReportJson(summaries, comparisons);
    if (jsonPath.empty() || jsonPath == "-") {
      std::cout << json;
    } else {
      std::ofstream out(jsonPath, std::ios::binary | std::ios::trunc);
      require(bool(out), "Failed to open --json output file");
      out << json;
      out.close();
      std::cout << render::formatEngineLoopReportTable(summaries, comparisons);
    }
  } else {
    std::cout << render::formatEngineLoopReportTable(summaries, comparisons);
  }
  return 0;
} catch (const std::exception &e) {
  std::cerr << "native-engine-loop-benchmark failed: " << e.what() << '\n';
  return 1;
}
